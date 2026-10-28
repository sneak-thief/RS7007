// Panel device, JSON reader, bridge and WebSocket server tests.  No firmware needed: tools/panel_probe.cpp checks the
// device against the OS's own routines; these tests check everything else, including a real TCP round trip.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
// Winsock stand-ins for the few POSIX calls the test client uses (the server calls WSAStartup before any dial()).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#define MSG_DONTWAIT 0                    // the test client's socket is made non-blocking instead (see dial())
inline int sock_poll(pollfd* p, unsigned long n, int ms) { return WSAPoll(p, n, ms); }
#define close(fd) closesocket(SOCKET(fd))
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
inline int sock_poll(pollfd* p, nfds_t n, int ms) { return ::poll(p, n, ms); }
#endif

#include "rs7000lcd/onchip.hpp"
#include "rs7000lcd/panel.hpp"
#include "rs7000lcd/panel_bridge.hpp"
#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/ws_server.hpp"

using namespace rs7000lcd;

static int g_checks = 0, g_fail = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::string hex(const std::vector<uint8_t>& v) {
    std::string s;
    char b[4];
    for (uint8_t x : v) { std::snprintf(b, sizeof b, "%02x", x); s += b; }
    return s;
}
static std::vector<uint8_t> bytes(const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); }

// ---------------------------------------------------------------------------------------------- crypto helpers
static void test_codecs() {
    CHECK(hex(sha1(bytes("abc").data(), 3)) == "a9993e364706816aba3e25717850c26c9cd0d89d");
    CHECK(hex(sha1(nullptr, 0)) == "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    const std::string two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK(hex(sha1(bytes(two).data(), two.size())) == "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    std::vector<uint8_t> million(1000000, 'a');
    CHECK(hex(sha1(million.data(), million.size())) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
    CHECK(base64_encode(bytes("")) == "");
    CHECK(base64_encode(bytes("f")) == "Zg==");
    CHECK(base64_encode(bytes("fo")) == "Zm8=");
    CHECK(base64_encode(bytes("foo")) == "Zm9v");
    CHECK(base64_encode(bytes("foob")) == "Zm9vYg==");
    CHECK(base64_encode(bytes("fooba")) == "Zm9vYmE=");
    CHECK(base64_encode(bytes("foobar")) == "Zm9vYmFy");
    CHECK(ws_accept_key("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");     // RFC 6455 section 1.3
}

// ---------------------------------------------------------------------------------------------- panel device
// Every key change is seen by the firmware for at least key_dwell reads of its column, in order: a tap whose press
// and release come in the same instant, and a quick second tap, both reach the OS.  One extra press may wait; more
// are dropped (with their releases), so nothing plays late.
static void test_key_dwell() {
    Panel p;                                                     // key_dwell 3 (the default)
    Sh3Bus bus;
    p.attach(bus);
    CHECK(p.key_dwell == 3);
    auto read_col = [&](unsigned c) { bus.write16(0xB4180000, uint16_t(1u << c)); return bus.read8(0xB8100000); };
    // TRACK 1 = 0x08: column 1, row 0
    p.set_switch(0x08, true); p.set_switch(0x08, false);         // a tap in one instant
    CHECK(p.switch_down(0x08) && p.switch_queued() == 1);        // the press is shown, the release waits
    CHECK(read_col(1) == 1 && read_col(1) == 1 && read_col(1) == 1);
    CHECK(read_col(0) == 0 && p.switch_queued() == 1);           // other columns do not count
    CHECK(read_col(1) == 0 && !p.switch_down(0x08) && p.switch_queued() == 0);   // the 4th read: released
    // a second tap at once: it waits until the release has been seen 3 times
    p.set_switch(0x08, true); p.set_switch(0x08, false);
    CHECK(!p.switch_down(0x08) && p.switch_queued() == 2);
    CHECK(read_col(1) == 0 && read_col(1) == 0 && read_col(1) == 1 && read_col(1) == 1 && read_col(1) == 1 && read_col(1) == 0);
    // taps faster than that: one waits, the rest are dropped with their releases; the key ends up released
    for (unsigned k = 0; k < 5; ++k) { p.set_switch(0x09, true); p.set_switch(0x09, false); }
    unsigned presses = 0; bool was = false;
    for (unsigned k = 0; k < 40; ++k) { const bool d = read_col(1) & 2; if (d && !was) ++presses; was = d; }
    CHECK(presses == 2 && !p.switch_down(0x09) && p.switch_queued() == 0);
    // a key held long enough changes at once
    for (unsigned k = 0; k < 4; ++k) read_col(1);
    p.set_switch(0x0A, true);
    CHECK(p.switch_down(0x0A) && p.switch_queued() == 0);
    for (unsigned k = 0; k < 3; ++k) read_col(1);
    p.set_switch(0x0A, false);
    CHECK(!p.switch_down(0x0A));
    // a repeated state is not a change
    p.set_switch(0x0B, false);
    CHECK(p.switch_queued() == 0 && !p.switch_down(0x0B));
}

static void test_matrix() {
    Panel p;
    p.key_dwell = 0;                                             // the wiring alone (the key queue: test_key_dwell)
    Sh3Bus bus;
    p.attach(bus);
    // Nothing pressed: every column reads 0.
    for (unsigned c = 0; c < 11; ++c) { bus.write16(0xB4180000, uint16_t(1u << c)); CHECK(bus.read8(0xB8100000) == 0); }
    p.set_switch(0x44, true);                                    // column 8, row 4
    for (unsigned c = 0; c < 11; ++c) {
        bus.write16(0xB4180000, uint16_t(1u << c));
        CHECK(bus.read8(0xB8100000) == (c == 8 ? 0x10 : 0));
    }
    CHECK(bus.read16(0xB4180000) == 0x400);                      // the strobe latch reads back
    p.set_switch(0x45, true);
    bus.write16(0xB4180000, 0x100);
    CHECK(bus.read8(0xB8100000) == 0x30);
    bus.write16(0xB4180000, 0);
    CHECK(bus.read8(0xB8100000) == 0);                           // no column strobed
    bus.write16(0xB4180000, 0x0FFF);                             // several columns at once: wired-OR
    p.set_switch(0x00, true);
    CHECK(bus.read8(0xB8100000) == 0x31);
    p.set_switch(0x44, false); p.set_switch(0x45, false); p.set_switch(0x00, false);
    CHECK(bus.read8(0xB8100000) == 0);
    CHECK(!p.set_switch(89, true) && !p.set_switch(0x59, true) && !p.set_switch(255, true));       // not matrix positions
    CHECK(p.switch_down(0x58) == false);
    p.set_switch(0x58, true);
    CHECK(p.switch_down(0x58) && p.ptd_pins() == 1);
    p.set_switch(0x58, false);
    CHECK(p.ptd_pins() == 0);
    // The SW-S latch is 11 bits wide; the OS never sets more.
    bus.write16(0xB4180000, 0xFFFF);
    CHECK(bus.read16(0xB4180000) == 0x7FF);
    // SW-IN lives at exactly 0x18100000: its neighbours are not the panel's.
    CHECK(bus.stats().unmapped_reads == 0);
    bus.read8(0x18100001);                                       // not an alias of SW-IN: unmapped here
    CHECK(bus.stats().unmapped_reads == 1);
}

static void refresh_cycle(Panel& p, Sh3Bus& bus, const uint16_t w[16]) {
    // What flash 0x4C304 does, ten phases.
    for (unsigned g = 0; g < 10; ++g) {
        bus.write16(0xB4100000, 0xFFFF);
        bus.write16(0xB4140000, 0);
        bus.write16(0xB4100000, uint16_t(~Panel::kStrobe[g]));
        const uint16_t d = g < 4 ? uint16_t((w[g + 6] & 0xFC00) | (w[g] & 0xFF)) : w[g];
        bus.write16(0xB4140000, d);
    }
    (void)p;
}

static void test_leds() {
    Panel p;
    Sh3Bus bus;
    p.attach(bus);
    std::vector<std::pair<unsigned, uint16_t>> seen;
    p.on_led_word = [&](unsigned g, uint16_t w) { seen.push_back({g, w}); };
    uint16_t w[16] = {};
    w[2] = 0x0004;                                               // PATTERN
    w[3] = 0x006D;                                               // 7-segment digit 1 shows 5
    w[9] = 0x0021;
    refresh_cycle(p, bus, w);
    CHECK(p.led(0x22) && p.led(0x30) && p.led(0x32) && p.led(0x33) && p.led(0x35) && p.led(0x36) && !p.led(0x31) && !p.led(0x34));
    CHECK(p.led(0x90) && p.led(0x95) && !p.led(0x91));
    CHECK(p.stats().led_commits == 10 && p.stats().led_blank == 10 && p.stats().led_unknown == 0);
    const size_t n = seen.size();
    refresh_cycle(p, bus, w);
    CHECK(seen.size() == n);                                     // unchanged words report nothing
    // bits 15..10 of groups 6..9 arrive twice (phase g and phase g - 6) and must agree
    w[6] = 0xFC00 | 0x01; w[7] = 0x8400; w[9] = 0x0400;
    refresh_cycle(p, bus, w);
    CHECK(p.led_word(6) == 0xFC01 && p.led_word(7) == 0x8400 && p.led_word(9) == 0x0400);
    CHECK(p.led(0x6A) && p.led(0x6F) && p.led(0x68 - 8) && !p.led(0x69));
    // Blanking alone changes nothing; a data write with no strobe is dropped; an unknown pattern is counted.
    bus.write16(0xB4100000, 0xFFFF); bus.write16(0xB4140000, 0xFFFF);
    CHECK(p.led_word(3) == 0x006D);
    bus.write16(0xB4100000, uint16_t(~0x0003)); bus.write16(0xB4140000, 0xFFFF);
    CHECK(p.stats().led_unknown == 1 && p.led_word(0) == 0);
    // EFFECT LED is GPIO PTC5, active low.
    p.on_pcdr_write(0x00);
    CHECK(p.led(Panel::kEffectLedId));
    p.on_pcdr_write(0x20);
    CHECK(!p.led(Panel::kEffectLedId));
    CHECK(seen.back().first == 10);
    // The LED registers read back what was written.
    bus.write16(0xB4100000, 0x1234);
    CHECK(bus.read16(0xB4100000) == 0x1234);
}

static void test_pad_curve() {
    // velocity -> reading falls monotonically from the lightest (255) to full velocity (152), measured points hold
    bool mono = true;
    for (unsigned v = 1; v < 128; ++v) mono = mono && Panel::pad_reading(v) <= Panel::pad_reading(v - 1);
    CHECK(mono);
    CHECK(Panel::pad_reading(1) == 255 && Panel::pad_reading(12) == 255 && Panel::pad_reading(18) == 254);
    CHECK(Panel::pad_reading(40) == 248 && Panel::pad_reading(64) == 232 && Panel::pad_reading(93) == 200);
    CHECK(Panel::pad_reading(117) == 168 && Panel::pad_reading(127) == 152 && Panel::pad_reading(200) == 152);
}

static void test_analog() {
    Panel p;
    for (unsigned s = 0; s < 24; ++s) p.set_pot(s, uint8_t(200 - s));
    p.set_pot(24, 9);                                            // out of range: ignored
    p.on_pcdr_write(0x00);
    CHECK(p.mux_bank() == 0 && p.adc(0) == 200 && p.adc(7) == 193);
    p.on_pcdr_write(0x40);
    CHECK(p.mux_bank() == 1 && p.adc(0) == 192 && p.adc(7) == 185);      // slot 15 = pad velocity, bank 1 AN7
    p.on_pcdr_write(0x80 | 0x20);
    CHECK(p.mux_bank() == 2 && p.adc(0) == 184 && p.adc(6) == 178);
    // bank 2 AN7 = BATT: half the cell voltage while IC22 is on (PE2 low), 0 V (R82) while it is off
    CHECK(p.adc(7) == 120);                                      // 3.1 V / 2 / 3.3 V * 255 = 119.8; the firmware accepts 104..133
    p.on_pedr_write(0x04);
    CHECK(p.adc(7) == 0);
    p.on_pedr_write(0x00);
    p.battery_volts = 0;
    CHECK(p.adc(7) == 0);                                        // no battery: "Backup Battery Low"
    p.battery_volts = 2.6;
    CHECK(p.adc(7) == 100);                                      // a weak cell is below the window too
    p.battery_volts = 3.1;
    p.on_pcdr_write(0xC0);
    CHECK(p.mux_bank() == 3 && p.adc(0) == 0 && p.adc(6) == 0xFF && p.adc(7) == 0xFF);   // 3Y / 3X = 3.3 V
    CHECK(p.adc(8) == 0);                                        // channel is taken modulo 8: 8 -> channel 0 of bank 3
    // Through the on-chip register model: ADDRxH at +0 (bits 9..2), conversions take time (266 Pphi cycles per channel).
    OnChip oc;
    uint64_t now = 0;
    oc.insn = [&] { return now; };
    oc.periph.adc.analog_in = [&](unsigned ch) { return uint16_t(p.adc(ch) << 2); };
    p.on_pcdr_write(0x40);
    oc.write(0x90, 1, 0x03);
    oc.write(0x90, 1, 0x33);                  // start, scan AN0..3 (MULTI)
    CHECK((oc.read(0x90, 1) & 0x80) == 0);    // not done yet
    now += 4 * 266 * 2 + 1;
    CHECK((oc.read(0x90, 1) & 0x80) != 0);
    CHECK(oc.read(0x0080, 1) == 192 && oc.read(0x0084, 1) == 191 && oc.read(0x0088, 1) == 190 && oc.read(0x008C, 1) == 189);
    CHECK(oc.read(0x0082, 1) == 0 && oc.read(0x0081, 1) == 0);
    oc.write(0x0090, 1, 0x07);                               // ADF and ADST cleared, channel select AN4..7
    oc.write(0x0090, 1, 0x37);
    now += 4 * 266 * 2 + 1;
    CHECK(oc.read(0x0080, 1) == 188 && oc.read(0x008C, 1) == 185);
}

static void test_encoders_pads_card() {
    Panel p;
    int irqs = 0;
    p.on_irq = [&](Panel::Irq) { ++irqs; };
    CHECK(p.ptf_pins() == 0);
    p.encoder_step(0, +1);
    CHECK(p.ptf_pins() == (0x80 | 0x08));                        // A = PTF7 pulse, B = PTF3 high
    p.encoder_step(3, -1);
    CHECK(p.ptf_pins() == (0x80 | 0x10 | 0x08));                 // encoder 3: A = PTF4, B = PTF0 low
    p.encoder_step(1, +1);
    CHECK(p.ptf_pins() == (0x80 | 0x40 | 0x10 | 0x08 | 0x04));
    CHECK(irqs == 3 && p.stats().encoder_steps == 3);
    p.on_pedr_write(0x01);
    p.on_pedr_write(0x01);                                       // no edge
    CHECK(p.encoder_latch() == 0x0B);
    p.on_pedr_write(0x00);                                       // falling edge clears the A pulses
    CHECK(p.encoder_latch() == 0 && (p.ptf_pins() & 0xF0) == 0 && p.stats().encoder_clears == 1);
    p.on_pedr_write(0x00);
    CHECK(p.stats().encoder_clears == 1);
    p.encoder_step(4, +1); p.encoder_step(0, 0);                 // ignored
    CHECK(p.encoder_latch() == 0);
    p.invert_encoders = true;
    p.encoder_step(0, +1);
    CHECK((p.ptf_pins() & 0x08) == 0);                           // inverted: +1 gives B low
    p.invert_encoders = false;
    p.on_pedr_write(0x01); p.on_pedr_write(0x00);               // clear
    // detents faster than the firmware reads them are queued, one handed over per clear, direction kept per detent
    p.encoder_step(2, +1); p.encoder_step(2, +1); p.encoder_step(2, +1);
    CHECK(p.encoder_latch() == 0x04 && (p.ptf_pins() & 0x02) && p.encoder_pending(2) == 2);
    int seen = 1;
    for (int i = 0; i < 5; ++i) { p.on_pedr_write(0x01); p.on_pedr_write(0x00); if (p.encoder_latch() & 0x04) { ++seen; CHECK(p.ptf_pins() & 0x02); } }
    CHECK(seen == 3 && p.encoder_pending(2) == 0);
    p.encoder_step(2, -1); p.encoder_step(2, -1);
    CHECK(!(p.ptf_pins() & 0x02) && p.encoder_pending(2) == -1);
    p.on_pedr_write(0x01); p.on_pedr_write(0x00);
    CHECK((p.encoder_latch() & 0x04) && !(p.ptf_pins() & 0x02) && p.encoder_pending(2) == 0);
    // pads
    CHECK(p.pth_pins() == 0);
    p.pad(0, true);
    CHECK(p.pth_pins() == 0x08);
    p.pad(1, true);
    CHECK(p.pth_pins() == 0x18 && p.stats().pad_hits == 2);
    p.pad(1, true);
    CHECK(p.stats().pad_hits == 2);                              // holding is not another hit
    p.pad(0, false);
    CHECK(p.pth_pins() == 0x10);
    p.pad(2, true);
    CHECK(p.pth_pins() == 0x10);
    // card detect: low = in by default, switchable
    CHECK(p.ptc_pins() == 1);
    bool cb = false; int cn = 0;
    p.on_card = [&](bool in) { cb = in; ++cn; };
    p.set_card(true);
    CHECK(p.ptc_pins() == 0 && cb && cn == 1);
    p.set_card(true);
    CHECK(cn == 1);
    p.card_detect_high = true;
    CHECK(p.ptc_pins() == 1);
    p.set_card(false);
    CHECK(p.ptc_pins() == 0 && !cb && cn == 2);
}

static void test_onchip_pins() {
    Panel p;
    OnChip oc;
    oc.add_pins(0xA4000126, 0x01, [&] { return p.ptd_pins(); });
    oc.add_pins(0xA400012E, 0x18, [&] { return p.pth_pins(); });
    oc.add_pins(0xA4000124, 0x01, [&] { return p.ptc_pins(); });
    oc.pcdr_mask = 0x0E;
    oc.pcdr_pins = [&] { return uint8_t(0x06); };
    oc.reg_written = [&](uint32_t k, uint8_t v) { if (k == 0xA4000124) p.on_pcdr_write(v); };
    oc.write(0x0126, 1, 0xF0);                               // output latch bits are kept, the pin bit is the panel's
    CHECK(oc.read(0x0126, 1) == 0xF0);
    p.set_switch(0x58, true);
    CHECK(oc.read(0x0126, 1) == 0xF1);
    p.pad(1, true);
    CHECK(oc.read(0x012E, 1) == 0x10);
    oc.write(0x0124, 1, 0xC0);
    CHECK(p.mux_bank() == 3);
    CHECK(oc.read(0x0124, 1) == (0xC0 | 0x06 | 0x01));       // bits 3..1 from the card, bit 0 = card absent (high), bit 7:6 as written
    p.set_card(true);
    CHECK(oc.read(0x0124, 1) == (0xC0 | 0x06));
}

// ---------------------------------------------------------------------------------------------- JSON and bridge
static void test_json() {
    Json j;
    CHECK(Json::parse("{\"t\":\"sw\",\"code\":68,\"down\":true}", &j));
    CHECK(j.get("t") && j.get("t")->str == "sw");
    long v = 0;
    CHECK(j.get("code")->as_int(0, 255, &v) && v == 68);
    CHECK(!j.get("code")->as_int(0, 10, &v));
    CHECK(j.get("down")->b);
    CHECK(Json::parse("  [1, 2.5, -3e2, \"a\\n\\u0041\\\"\", null, false, {\"k\": []}]  ", &j));
    CHECK(j.arr.size() == 7 && j.arr[2].num == -300 && j.arr[3].str == "a\nA\"" && j.arr[6].get("k")->arr.empty());
    CHECK(!j.arr[1].as_int(0, 10, &v));                          // 2.5 is not whole
    const char* bad[] = {"", "{", "{\"a\"}", "{\"a\":}", "[1,]", "tru", "{\"a\":1} x", "\"unterminated", "[1 2]", "{\"a\":1,}", "nan", "1e999", "\"\\q\"", "\"\\u12g4\"", "{'a':1}"};
    for (const char* b : bad) { Json x; CHECK(!Json::parse(b, &x)); }
    std::string deep(40, '['); deep += std::string(40, ']');
    CHECK(!Json::parse(deep, &j));                               // nesting limit
    std::string ok(10, '['); ok += std::string(10, ']');
    CHECK(Json::parse(ok, &j));
    std::string big = "[";
    for (int i = 0; i < 5000; ++i) big += i ? ",0" : "0";
    big += "]";
    CHECK(!Json::parse(big, &j));                                // element limit
}

static void test_bridge_messages() {
    Panel p;
    p.key_dwell = 0;
    WsServer ws;                                                 // not listening: only the message handler is used
    PanelBridge b(p, ws);
    b.handle_message("{\"t\":\"hello\",\"ui\":\"rs7000-panel\",\"v\":1}");
    b.handle_message("{\"t\":\"sw\",\"code\":68,\"down\":true}");
    CHECK(p.switch_down(0x44));
    b.handle_message("{\"t\":\"sw\",\"code\":68,\"down\":false}");
    CHECK(!p.switch_down(0x44));
    b.handle_message("{\"t\":\"sw\",\"code\":88,\"down\":true}");           // 0x58 EFFECT
    CHECK(p.switch_down(0x58));
    b.handle_message("{\"t\":\"sw\",\"code\":89,\"down\":true}");           // 0x59 is the card, which has its own message
    CHECK(!p.card());
    b.handle_message("{\"t\":\"pot\",\"slot\":5,\"v\":128}");
    CHECK(p.pot(5) == 128);
    b.handle_message("{\"t\":\"pot\",\"slot\":24,\"v\":1}");
    b.handle_message("{\"t\":\"pot\",\"slot\":5,\"v\":256}");
    b.handle_message("{\"t\":\"pot\",\"slot\":5,\"v\":1.5}");
    CHECK(p.pot(5) == 128);
    b.handle_message("{\"t\":\"enc\",\"k\":2,\"d\":1}");
    CHECK(p.encoder_latch() == 4);
    b.handle_message("{\"t\":\"enc\",\"k\":4,\"d\":1}");
    b.handle_message("{\"t\":\"enc\",\"k\":1,\"d\":0}");
    CHECK(p.encoder_latch() == 4);
    b.handle_message("{\"t\":\"pot\",\"slot\":15,\"v\":200}");     // the page sends vel x 2 first ...
    b.handle_message("{\"t\":\"pad\",\"n\":1,\"down\":true,\"vel\":100}");
    CHECK(p.pth_pins() == 0x10);
    CHECK(p.pot(15) == Panel::pad_reading(100) && p.pot(15) == 191);   // ... the pad message sets the real reading (harder = lower)
    b.handle_message("{\"t\":\"pad\",\"n\":1,\"down\":false,\"vel\":0}");
    CHECK(p.pth_pins() == 0);
    b.handle_message("{\"t\":\"card\",\"inserted\":true}");
    CHECK(p.card());
    b.handle_message("{\"t\":\"vol\",\"which\":\"master\",\"v\":0.8}");
    b.handle_message("{\"t\":\"vol\",\"which\":\"rec\",\"v\":0.25}");
    CHECK(b.master_volume_x1000 == 800 && b.rec_volume_x1000 == 250);
    // full state snapshot: matrix columns, EFFECT, pad velocity; the card flag is ignored (the emulator owns it), and
    // so are the knob positions (only a knob being turned changes the firmware's parameters, see handle_message)
    const uint8_t pot1_before = p.pot(1), pot23_before = p.pot(23);
    std::string st = "{\"t\":\"state\",\"pots\":[";
    for (int i = 0; i < 24; ++i) st += (i ? "," : "") + std::to_string(i * 10);
    st += "],\"sw\":[0,0,0,0,0,0,0,0,16,0,0],\"gpio\":{\"effect\":false,\"card\":false},\"fx\":0,\"vol\":{\"master\":0.8,\"rec\":0.5}}";
    b.handle_message(st);
    CHECK(p.pot(23) == pot23_before && p.pot(1) == pot1_before && p.pot(15) == 150 && p.switch_down(0x44) && !p.switch_down(0x58) && p.card());
    // junk
    const auto before = b.stats();
    b.handle_message("not json");
    b.handle_message("[1,2]");
    b.handle_message("{\"t\":5}");
    b.handle_message("{\"t\":\"sw\"}");
    b.handle_message("{\"t\":\"nope\"}");
    CHECK(b.stats().bad == before.bad + 4 && b.stats().unknown == before.unknown + 1);
}

static void test_bridge_encoding() {
    // 1bpp packing: rows padded to whole bytes, MSB = leftmost
    std::vector<uint8_t> on(12 * 2, 0);
    on[0] = 1; on[7] = 1; on[8] = 1; on[11] = 1; on[12 + 3] = 1;
    const auto packed = PanelBridge::pack_1bpp(on, 12, 2);
    CHECK(packed.size() == 4);
    CHECK(packed[0] == 0x81 && packed[1] == 0x90 && packed[2] == 0x10 && packed[3] == 0x00);
    const std::string m = PanelBridge::pack_lcd_message(packed, 12, 2);
    CHECK(m == "{\"t\":\"lcd\",\"w\":12,\"h\":2,\"fmt\":\"1bpp\",\"data\":\"gZAQAA==\"}");
    // LED set message
    Panel p;
    WsServer ws;
    PanelBridge b(p, ws);
    CHECK(b.leds_message() == "{\"t\":\"leds\",\"on\":[]}");
    Sh3Bus bus;
    p.attach(bus);
    uint16_t w[16] = {};
    w[2] = 4; w[9] = 0x21;
    refresh_cycle(p, bus, w);
    CHECK(b.leds_message() == "{\"t\":\"leds\",\"on\":[34,144,149]}");
}

// ---------------------------------------------------------------------------------------------- sockets
namespace {
int dial(uint16_t port) {
    const int fd = int(socket(AF_INET, SOCK_STREAM, 0));
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) { close(fd); return -1; }
#if defined(_WIN32)
    u_long on = 1; ioctlsocket(SOCKET(fd), FIONBIO, &on);
#endif
    return fd;
}
// Pump the server and read whatever the client socket has, for up to `ms`, until `until` returns true.
template <class F> std::string pump(WsServer& s, int fd, int ms, F until, PanelBridge* b = nullptr) {
    std::string got;
    for (int t = 0; t < ms; ++t) {
        if (b) b->service(); else s.poll();
        pollfd p{decltype(pollfd::fd)(fd), POLLIN, 0};
        if (sock_poll(&p, 1, 1) > 0 && (p.revents & POLLIN)) {
            char buf[8192];
            const ssize_t n = ::recv(fd, buf, sizeof buf, MSG_DONTWAIT);
            if (n > 0) got.append(buf, size_t(n));
            else if (n == 0) { break; }
        }
        if (until(got)) break;
    }
    return got;
}
std::string masked(uint8_t op, const std::string& payload, bool fin = true, const uint8_t key[4] = nullptr) {
    static const uint8_t k0[4] = {0x37, 0xfa, 0x21, 0x3d};
    const uint8_t* k = key ? key : k0;
    std::string f;
    f += char((fin ? 0x80 : 0) | op);
    const size_t n = payload.size();
    if (n < 126) f += char(0x80 | n);
    else if (n < 65536) { f += char(0x80 | 126); f += char(n >> 8); f += char(n & 255); }
    else { f += char(0x80 | 127); for (int i = 7; i >= 0; --i) f += char((uint64_t(n) >> (8 * i)) & 255); }
    f.append(reinterpret_cast<const char*>(k), 4);
    for (size_t i = 0; i < n; ++i) f += char(uint8_t(payload[i]) ^ k[i & 3]);
    return f;
}
std::string upgrade_request(const std::string& origin = "", const std::string& key = "dGhlIHNhbXBsZSBub25jZQ==", const std::string& path = "/") {
    std::string r = "GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: keep-alive, Upgrade\r\nSec-WebSocket-Key: " + key +
                    "\r\nSec-WebSocket-Version: 13\r\n";
    if (!origin.empty()) r += "Origin: " + origin + "\r\n";
    return r + "\r\n";
}
bool handshake(WsServer& s, int fd, const std::string& origin = "") {
    const std::string req = upgrade_request(origin);
    if (send(fd, req.data(), req.size(), 0) != ssize_t(req.size())) return false;
    const std::string got = pump(s, fd, 500, [](const std::string& g) { return g.find("\r\n\r\n") != std::string::npos; });
    return got.find("101 Switching Protocols") != std::string::npos && got.find("Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != std::string::npos;
}
// Decode unmasked server frames from a byte string.
std::vector<std::pair<int, std::string>> frames(const std::string& s) {
    std::vector<std::pair<int, std::string>> out;
    size_t i = 0;
    while (i + 2 <= s.size()) {
        const int op = uint8_t(s[i]) & 15;
        uint64_t n = uint8_t(s[i + 1]) & 0x7F;
        size_t pos = i + 2;
        if (n == 126) { if (pos + 2 > s.size()) break; n = (uint64_t(uint8_t(s[pos])) << 8) | uint8_t(s[pos + 1]); pos += 2; }
        else if (n == 127) { if (pos + 8 > s.size()) break; n = 0; for (int k = 0; k < 8; ++k) n = (n << 8) | uint8_t(s[pos + k]); pos += 8; }
        if (pos + n > s.size()) break;
        out.push_back({op, s.substr(pos, size_t(n))});
        i = pos + size_t(n);
    }
    return out;
}
}  // namespace

static void test_origin_and_frames() {
    CHECK(WsServer::origin_allowed(""));
    CHECK(WsServer::origin_allowed("null"));
    CHECK(WsServer::origin_allowed("http://localhost:8080"));
    CHECK(WsServer::origin_allowed("http://127.0.0.1"));
    CHECK(WsServer::origin_allowed("https://LOCALHOST"));
    CHECK(WsServer::origin_allowed("http://[::1]:3000"));
    CHECK(!WsServer::origin_allowed("http://evil.example"));
    CHECK(!WsServer::origin_allowed("http://localhost.evil.example"));
    CHECK(!WsServer::origin_allowed("http://127.0.0.1.evil.example"));
    CHECK(!WsServer::origin_allowed("file://foo"));
    CHECK(!WsServer::origin_allowed("garbage"));
    CHECK(WsServer::frame(1, "hi") == std::string("\x81\x02hi", 4));
    const std::string f200 = WsServer::frame(1, std::string(200, 'x'));
    CHECK(f200.size() == 204 && uint8_t(f200[1]) == 126 && uint8_t(f200[2]) == 0 && uint8_t(f200[3]) == 200);
    const std::string f70k = WsServer::frame(2, std::string(70000, 'x'));
    CHECK(f70k.size() == 70010 && uint8_t(f70k[1]) == 127 && uint8_t(f70k[7]) == 0x01 && uint8_t(f70k[8]) == 0x11 && uint8_t(f70k[9]) == 0x70);
}

static void test_server() {
    WsServer s;
    std::string err;
    CHECK(s.listen(0, &err) && s.port() != 0);
    std::vector<std::string> got;
    std::vector<int> opened, closed;
    s.on_open = [&](int id) { opened.push_back(id); };
    s.on_close = [&](int id) { closed.push_back(id); };
    s.on_text = [&](int, const std::string& t) { got.push_back(t); };

    // handshake, text round trip
    int c = dial(s.port());
    CHECK(c >= 0 && handshake(s, c));
    CHECK(opened.size() == 1 && s.clients() == 1);
    std::string m = masked(1, "{\"t\":\"hello\"}");
    send(c, m.data(), m.size(), 0);
    pump(s, c, 200, [&](const std::string&) { return !got.empty(); });
    CHECK(got.size() == 1 && got[0] == "{\"t\":\"hello\"}");
    s.broadcast_text("{\"t\":\"leds\",\"on\":[]}");
    auto fr = frames(pump(s, c, 200, [](const std::string& g) { return g.size() >= 2 + 22; }));
    CHECK(fr.size() == 1 && fr[0].first == 1 && fr[0].second == "{\"t\":\"leds\",\"on\":[]}");

    // a message split over three frames with a ping in the middle; one TCP segment cut mid-frame
    got.clear();
    const uint8_t k2[4] = {1, 2, 3, 4};
    std::string multi = masked(1, "{\"t\":\"", false, k2) + masked(9, "p!") + masked(0, "enc\",\"k\":", false, k2) + masked(0, "1,\"d\":1}", true, k2);
    send(c, multi.data(), 7, 0);
    pump(s, c, 20, [](const std::string&) { return false; });
    send(c, multi.data() + 7, multi.size() - 7, 0);
    std::string back = pump(s, c, 300, [&](const std::string& g) { return !got.empty() && !frames(g).empty(); });
    CHECK(got.size() == 1 && got[0] == "{\"t\":\"enc\",\"k\":1,\"d\":1}");
    fr = frames(back);
    CHECK(fr.size() == 1 && fr[0].first == 10 && fr[0].second == "p!");              // pong echoes the ping payload

    // a large message (16-bit and 64-bit length forms)
    got.clear();
    const std::string big(70000, 'z');
    m = masked(1, big);
    size_t sent = 0;
    while (sent < m.size()) {
        const ssize_t n = send(c, m.data() + sent, m.size() - sent, MSG_DONTWAIT);
        if (n > 0) sent += size_t(n);
        s.poll();
    }
    pump(s, c, 500, [&](const std::string&) { return !got.empty(); });
    CHECK(got.size() == 1 && got[0] == big);
    got.clear();
    m = masked(1, std::string(300, 'y'));
    send(c, m.data(), m.size(), 0);
    pump(s, c, 200, [&](const std::string&) { return !got.empty(); });
    CHECK(got.size() == 1 && got[0].size() == 300);

    // an unmasked client frame is a protocol error
    int bad = dial(s.port());
    CHECK(handshake(s, bad));
    const std::string um = std::string("\x81\x02hi", 4);
    send(bad, um.data(), um.size(), 0);
    pump(s, bad, 200, [](const std::string&) { return false; });
    CHECK(s.clients() == 1 && closed.size() == 1);
    close(bad);

    // reserved bits, unknown opcode, oversized declared length
    const std::string evil[] = {std::string("\xC1\x80\0\0\0\0", 6), std::string("\x83\x80\0\0\0\0", 6),
                                std::string("\x81\xFF\x00\x00\x00\x00\x10\x00\x00\x00\0\0\0\0", 14)};
    for (const auto& e : evil) {
        int x = dial(s.port());
        CHECK(handshake(s, x));
        send(x, e.data(), e.size(), 0);
        pump(s, x, 150, [](const std::string&) { return false; });
        close(x);
    }
    pump(s, c, 50, [](const std::string&) { return false; });
    CHECK(s.clients() == 1);

    // close handshake
    m = masked(8, std::string("\x03\xe8", 2));
    send(c, m.data(), m.size(), 0);
    back = pump(s, c, 300, [](const std::string& g) { return g.size() >= 4; });
    fr = frames(back);
    CHECK(!fr.empty() && fr[0].first == 8);
    close(c);
    pump(s, -1, 20, [](const std::string&) { return false; });
    CHECK(s.clients() == 0);

    // client that just disappears
    int d = dial(s.port());
    CHECK(handshake(s, d));
    close(d);
    for (int i = 0; i < 20; ++i) s.poll();
    CHECK(s.clients() == 0);

    // origin check and bad requests
    int o = dial(s.port());
    std::string req = upgrade_request("http://evil.example");
    send(o, req.data(), req.size(), 0);
    std::string r = pump(s, o, 300, [](const std::string& g) { return g.find("\r\n\r\n") != std::string::npos; });
    CHECK(r.find("403") != std::string::npos && s.clients() == 0);
    close(o);
    o = dial(s.port());
    req = upgrade_request("", "key", "/");
    req.replace(req.find("13"), 2, "12");
    send(o, req.data(), req.size(), 0);
    r = pump(s, o, 300, [](const std::string& g) { return g.find("\r\n\r\n") != std::string::npos; });
    CHECK(r.find("400") != std::string::npos);
    close(o);
    o = dial(s.port());
    req = "POST / HTTP/1.1\r\nHost: x\r\n\r\n";
    send(o, req.data(), req.size(), 0);
    r = pump(s, o, 300, [](const std::string& g) { return g.find("\r\n\r\n") != std::string::npos; });
    CHECK(r.find("400") != std::string::npos);
    close(o);
    o = dial(s.port());
    req = "GET /nothing HTTP/1.1\r\nHost: x\r\n\r\n";
    send(o, req.data(), req.size(), 0);
    r = pump(s, o, 300, [](const std::string& g) { return g.find("\r\n\r\n") != std::string::npos; });
    CHECK(r.find("404") != std::string::npos);
    close(o);
    // head that never ends
    o = dial(s.port());
    const std::string junk(70000, 'a');
    size_t js = 0;
    for (int i = 0; i < 200 && js < junk.size(); ++i) { const ssize_t n = send(o, junk.data() + js, junk.size() - js, MSG_DONTWAIT); if (n > 0) js += size_t(n); s.poll(); }
    for (int i = 0; i < 20; ++i) s.poll();
    char tmp[16];
    CHECK(recv(o, tmp, sizeof tmp, MSG_DONTWAIT) <= 0);          // dropped (closed or reset), no reply
    close(o);

    // the page: a bare GET / is redirected, with a query string the page is served
    s.set_page("<html>panel</html>");
    o = dial(s.port());
    req = "GET / HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(s.port()) + "\r\n\r\n";
    send(o, req.data(), req.size(), 0);
    r = pump(s, o, 300, [](const std::string& g) { return g.find("\r\n\r\n") != std::string::npos; });
    CHECK(r.find("302") != std::string::npos && r.find("Location: /?ws=ws://127.0.0.1:" + std::to_string(s.port()) + "/") != std::string::npos);
    close(o);
    o = dial(s.port());
    req = "GET /?ws=ws://127.0.0.1:" + std::to_string(s.port()) + "/ HTTP/1.1\r\nHost: x\r\n\r\n";
    send(o, req.data(), req.size(), 0);
    r = pump(s, o, 300, [](const std::string& g) { return g.find("</html>") != std::string::npos; });
    CHECK(r.find("200 OK") != std::string::npos && r.find("<html>panel</html>") != std::string::npos && r.find("text/html") != std::string::npos);
    close(o);
    CHECK(s.stats().pages == 1);

    // the listener can be closed and the port reused
    const uint16_t port = s.port();
    s.close_all();
    CHECK(!s.listening());
    WsServer s2;
    CHECK(s2.listen(port, &err));
    WsServer s3;
    CHECK(!s3.listen(port, &err) && !err.empty());              // already taken
}

static void test_end_to_end_bridge() {
    Panel p;
    Sh3Bus bus;
    p.attach(bus);
    WsServer s;
    std::string err;
    CHECK(s.listen(0, &err));
    PanelBridge b(p, s);
    int frame_no = 0;
    b.lcd_interval_ms = 1;
    b.set_lcd_source([&](std::vector<uint8_t>& packed, int& w, int& h) {
        w = 16; h = 2;
        packed = {uint8_t(frame_no), 0x00, 0xFF, 0x00};
        return true;
    });
    // a firmware-side LED already lit before the page connects
    uint16_t w[16] = {};
    w[2] = 4;
    refresh_cycle(p, bus, w);
    p.set_card(true);

    int c = dial(s.port());
    CHECK(c >= 0 && handshake(s, c));
    std::string all = pump(s, c, 500, [](const std::string& g) { return g.find("\"lcd\"") != std::string::npos; }, &b);
    auto fr = frames(all);
    bool card = false, leds = false, lcd = false;
    for (auto& f : fr) {
        if (f.second == "{\"t\":\"card\",\"inserted\":true}") card = true;
        if (f.second == "{\"t\":\"leds\",\"on\":[34]}") leds = true;
        if (f.second.find("\"t\":\"lcd\",\"w\":16,\"h\":2") != std::string::npos) lcd = true;
    }
    CHECK(card && leds && lcd);

    // user input travels to the panel
    const std::string in = masked(1, "{\"t\":\"sw\",\"code\":68,\"down\":true}") + masked(1, "{\"t\":\"pot\",\"slot\":3,\"v\":77}");
    send(c, in.data(), in.size(), 0);
    pump(s, c, 200, [&](const std::string&) { return p.switch_down(0x44) && p.pot(3) == 77; }, &b);
    CHECK(p.switch_down(0x44) && p.pot(3) == 77);

    // an LED change after connecting is pushed as a word, once
    w[2] = 0; w[3] = 0x0006;
    refresh_cycle(p, bus, w);
    all = pump(s, c, 300, [](const std::string& g) { return g.find("\"g\":3") != std::string::npos; }, &b);
    fr = frames(all);
    int ledw2 = 0, ledw3 = 0;
    for (auto& f : fr) { if (f.second == "{\"t\":\"ledw\",\"g\":2,\"w\":0}") ++ledw2; if (f.second == "{\"t\":\"ledw\",\"g\":3,\"w\":6}") ++ledw3; }
    CHECK(ledw2 == 1 && ledw3 == 1);

    // LCD frames only go out when the picture changes
    all = pump(s, c, 100, [](const std::string&) { return false; }, &b);
    CHECK(frames(all).empty());
    frame_no = 7;
    all = pump(s, c, 300, [](const std::string& g) { return g.find("\"lcd\"") != std::string::npos; }, &b);
    CHECK(all.find("BwD/AA==") != std::string::npos);            // 07 00 FF 00

    // the emulator can take the card back and tell the page
    p.set_card(false);
    b.send_card_state();
    all = pump(s, c, 200, [](const std::string& g) { return g.find("card") != std::string::npos; }, &b);
    CHECK(all.find("{\"t\":\"card\",\"inserted\":false}") != std::string::npos);
    close(c);
}

int main() {
    test_codecs();
    test_matrix();
    test_key_dwell();
    test_leds();
    test_analog();
    test_pad_curve();
    test_encoders_pads_card();
    test_onchip_pins();
    test_json();
    test_bridge_messages();
    test_bridge_encoding();
    test_origin_and_frames();
    test_server();
    test_end_to_end_bridge();
    std::printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
