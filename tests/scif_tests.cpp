// SCIF (MIDI serial port) model tests.
#include <cstdio>
#include <functional>
#include <vector>

#include "rs7000lcd/sh3_scif.hpp"

using namespace rs7000lcd;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; auto va = (a); auto vb = (b); if (!(va == vb)) { ++g_fail; \
    std::printf("  FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, (long long)va, (long long)vb); } } while (0)

// The OS's init for the MIDI ports: SCSMR=0, SCBRR=0x13, FCR reset then released, TE.
static void midi_init(Scif& s, bool rx = false) {
    s.write(0x0, 1, 0x00); s.write(0x2, 1, 0x13);
    s.write(0xC, 1, 0x36); s.write(0xC, 1, 0x30);
    s.write(0x4, 1, rx ? 0x30 : 0x20);
}
static constexpr uint64_t kByteNs = 320000;           // 10 bits at 31250 baud

// Software's way of clearing status flags: read SCSSR, then write 0 over the flags that were read as 1.
static void clear_flags(Scif& s, uint16_t mask) {
    (void)s.read(0x8, 2);
    s.write(0x8, 2, uint16_t(~mask));
}

static void t_registers_and_baud() {
    Scif s;
    CHECK_EQ(s.read(0x8, 2), 0x60u);                  // TDFE | TEND after reset
    CHECK_EQ(s.read(0x2, 1), 0xFFu);
    CHECK_EQ(s.read(0xE, 2), 0u);
    midi_init(s);
    CHECK(s.baud() > 31249.9 && s.baud() < 31250.1);
    CHECK_EQ(uint64_t(s.byte_ns() + 0.5), kByteNs);
    s.write(0x0, 1, 0x08);                            // two stop bits: 11 bits
    CHECK_EQ(uint64_t(s.byte_ns() + 0.5), uint64_t(352000));
    s.write(0x0, 1, 0x01);                            // CKS=1: clock / 4
    CHECK(s.baud() > 7812.4 && s.baud() < 7812.6);
}

static void t_transmit_timing() {
    Scif s; std::vector<uint8_t> out;
    s.on_tx = [&](uint8_t b) { out.push_back(b); };
    midi_init(s);
    s.write(0x6, 1, 0x90);
    CHECK_EQ(s.read(0x8, 2) & 0x40, 0u);              // TEND clear while sending
    CHECK(s.read(0x8, 2) & 0x20);                     // FIFO is empty: TDFE (the byte is in the shifter)
    s.advance_ns(kByteNs - 1000);
    CHECK_EQ(out.size(), size_t(0));
    s.advance_ns(2000);
    CHECK_EQ(out.size(), size_t(1));
    CHECK_EQ(out[0], 0x90u);
    CHECK(s.read(0x8, 2) & 0x40);                     // TEND again
}

static void t_fifo_trigger_and_order() {
    Scif s; std::vector<uint8_t> out;
    s.on_tx = [&](uint8_t b) { out.push_back(b); };
    midi_init(s);                                     // SCFCR=0x30: TTRG = 3 -> trigger of 1 byte
    for (uint8_t b : {1, 2, 3, 4}) s.write(0x6, 1, b);
    clear_flags(s, 0x20);                             // software clears TDFE after filling the FIFO
    CHECK_EQ(s.tx_count(), 3u);                       // first moved to the shifter
    CHECK_EQ(s.read(0xE, 2) >> 8, 3u);
    CHECK_EQ(s.read(0x8, 2) & 0x20, 0u);              // 3 > trigger 1
    s.advance_ns(kByteNs + 1000);                     // byte 1 out, 2 shifting, 2 queued
    CHECK_EQ(s.tx_count(), 2u);
    CHECK_EQ(s.read(0x8, 2) & 0x20, 0u);
    s.advance_ns(kByteNs);                            // byte 2 out, 3 shifting, 1 queued: <= trigger
    CHECK_EQ(s.tx_count(), 1u);
    CHECK(s.read(0x8, 2) & 0x20);
    s.advance_ns(4 * kByteNs);
    CHECK_EQ(out.size(), size_t(4));
    for (int i = 0; i < 4; ++i) CHECK_EQ(out[i], uint8_t(i + 1));
    CHECK_EQ(s.stats().tx_bytes, uint64_t(4));
}

static void t_tx_interrupt_level() {
    Scif s;
    midi_init(s);
    CHECK(!s.irq_tx());                               // TIE off
    s.write(0x4, 1, 0xA0);                            // TIE | TE: TDFE has been set since reset, so TXI at once
    CHECK(s.irq_tx());
    for (int i = 0; i < 8; ++i) s.write(0x6, 1, 0x55);
    CHECK(s.irq_tx());                                // a latch: stays up until software clears it
    clear_flags(s, 0x20);
    CHECK(!s.irq_tx());
    s.advance_ns(6 * kByteNs);                        // FIFO still holds 2 > trigger 1: nothing new
    CHECK(!s.irq_tx());
    s.advance_ns(kByteNs);                            // next byte moves to the shifter, 1 left <= trigger
    CHECK(s.irq_tx());
}

static void t_flag_clear_rules() {
    Scif s;
    midi_init(s);
    // Writing 0 without having read the flag as 1 changes nothing
    s.write(0x8, 2, 0x0000);
    CHECK(s.read(0x8, 2) & 0x20);
    // Read as 1, write 0: cleared, and it stays cleared while the FIFO is empty (no level re-assert)
    clear_flags(s, 0x20);
    CHECK_EQ(s.read(0x8, 2) & 0x20, 0u);
    s.advance_ns(5 * kByteNs);
    CHECK_EQ(s.read(0x8, 2) & 0x20, 0u);
    // TEND is read only
    CHECK(s.read(0x8, 2) & 0x40);
    s.write(0x8, 2, 0x0000);
    CHECK(s.read(0x8, 2) & 0x40);
    // A flag that came up after the read is not cleared by the write that follows it
    s.write(0x6, 1, 0x11);                            // goes straight to the shifter: TDFE set again
    (void)s.read(0x8, 2);
    s.advance_ns(kByteNs + 1000);
    s.write(0x6, 1, 0x22);                            // moves to the shifter at once: TDFE would be set (already is)
    clear_flags(s, 0x20);
    s.write(0x6, 1, 0x33);
    s.write(0x6, 1, 0x44);
    s.write(0x8, 2, 0xFFDF);                          // 0 over TDFE, but it was not read since...
    (void)s.read(0x8, 2);                             // ...this read: TDFE is 0 now
    s.advance_ns(2 * kByteNs);                        // 0x22 out, 0x33 to shifter (1 queued <= trigger): set
    CHECK(s.read(0x8, 2) & 0x20);
}

// The end of a frame sets TDFE again when the FIFO is at or below the trigger, even if software cleared it while
// the byte was in the shifter.  The RS7000 firmware depends on this: it clears TDFE after loading the FIFO and
// then waits for TXI, so without it the MIDI transmit queue never drains (cold boot stalls at "Backup Battery Low").
static void t_tdfe_after_frame() {
    Scif s;
    midi_init(s);
    s.write(0x4, 1, 0xA0);                            // TIE | TE
    s.write(0x6, 1, 0x90);                            // straight to the shifter: TDFE set
    clear_flags(s, 0x20);
    CHECK_EQ(s.read(0x8, 2) & 0x20, 0u);
    CHECK(!s.irq_tx());
    s.advance_ns(kByteNs / 2);
    CHECK_EQ(s.read(0x8, 2) & 0x20, 0u);              // still shifting
    s.advance_ns(kByteNs);
    CHECK(s.read(0x8, 2) & 0x20);                     // frame done, FIFO empty <= trigger
    CHECK(s.irq_tx());
    // Above the trigger it is not set: two queued behind the shifting byte
    clear_flags(s, 0x20);
    s.write(0x6, 1, 0x91); s.write(0x6, 1, 0x92); s.write(0x6, 1, 0x93);   // 0x91 shifting, 2 queued (> trigger 1)
    clear_flags(s, 0x20);
    s.advance_ns(kByteNs + 1000);                     // 0x91 out; 0x92 moves, 1 queued <= trigger
    CHECK(s.read(0x8, 2) & 0x20);
}

static void t_te_gates_transmission() {
    Scif s; std::vector<uint8_t> out;
    s.on_tx = [&](uint8_t b) { out.push_back(b); };
    s.write(0x2, 1, 0x13);
    s.write(0x6, 1, 0x42);                            // TE off: stays in the FIFO
    s.advance_ns(10 * kByteNs);
    CHECK_EQ(out.size(), size_t(0));
    CHECK_EQ(s.tx_count(), 1u);
    s.write(0x4, 1, 0x20);
    s.advance_ns(kByteNs + 1000);
    CHECK_EQ(out.size(), size_t(1));
}

static void t_overflow_and_reset() {
    Scif s;
    midi_init(s);
    for (int i = 0; i < 40; ++i) s.write(0x6, 1, uint8_t(i));
    CHECK_EQ(s.tx_count(), 16u);
    CHECK(s.stats().tx_dropped > 0);
    s.write(0xC, 1, 0x34);                            // TFRST
    CHECK_EQ(s.tx_count(), 0u);
}

static void t_receive() {
    Scif s;
    midi_init(s, true);
    s.feed_rx({0xF8, 0x90, 0x3C, 0x7F});
    s.advance_ns(kByteNs / 2);
    CHECK_EQ(s.rx_count(), 0u);
    s.advance_ns(kByteNs);                            // first byte arrives after one byte time
    CHECK_EQ(s.rx_count(), 1u);
    CHECK(s.read(0x8, 2) & 0x02);                     // RDF: trigger is 1 byte
    CHECK_EQ(s.read(0x8, 2) & 0x01, 0u);              // so not DR
    s.advance_ns(3 * kByteNs);
    CHECK_EQ(s.rx_count(), 4u);
    CHECK_EQ(s.read(0xE, 2) & 0x1F, 4u);
    CHECK_EQ(s.read(0xA, 1), 0xF8u);
    CHECK_EQ(s.read(0xA, 1), 0x90u);
    CHECK_EQ(s.read(0xA, 1), 0x3Cu);
    CHECK_EQ(s.read(0xA, 1), 0x7Fu);
    CHECK_EQ(s.read(0xA, 1), 0u);                     // empty
    CHECK_EQ(s.rx_count(), 0u);
}

static void t_receive_trigger_and_irq() {
    Scif s;
    s.write(0x2, 1, 0x13);
    s.write(0xC, 1, 0x40);                            // RTRG = 1: trigger of 4
    s.write(0x4, 1, 0x50);                            // RIE | RE
    s.feed_rx({1, 2});
    s.advance_ns(2 * kByteNs + 1000);
    CHECK_EQ(s.rx_count(), 2u);
    CHECK(!s.irq_rx());                               // below the trigger and the line has not been idle for 15 bits yet
    CHECK_EQ(s.read(0x8, 2) & 0x03, 0u);
    s.advance_ns(470000);                             // 471 us since the last byte: under 15 bit times (480 us)
    CHECK_EQ(s.read(0x8, 2) & 0x01, 0u);
    s.advance_ns(10000);                              // 481 us: DR
    CHECK(s.read(0x8, 2) & 0x01);                     // data present, below trigger
    CHECK_EQ(s.read(0x8, 2) & 0x02, 0u);              // not RDF
    CHECK(s.irq_rx());
    clear_flags(s, 0x01);
    CHECK(!s.irq_rx());
    s.feed_rx({3, 4});
    s.advance_ns(2 * kByteNs);
    CHECK_EQ(s.rx_count(), 4u);
    CHECK(s.read(0x8, 2) & 0x02);                     // RDF as the FIFO reaches the trigger
    CHECK(s.irq_rx());
    while (s.rx_count()) s.read(0xA, 1);
    CHECK(s.irq_rx());                                // RDF is a latch: reading the FIFO does not clear it
    clear_flags(s, 0x03);
    CHECK(!s.irq_rx());
}

static void t_receive_needs_re() {
    Scif s;
    midi_init(s);                                     // RE off
    s.feed_rx({0x90});
    s.advance_ns(5 * kByteNs);
    CHECK_EQ(s.rx_count(), 0u);
    s.write(0x4, 1, 0x30);
    s.advance_ns(2 * kByteNs);
    CHECK_EQ(s.rx_count(), 1u);
}

static void t_receive_overrun() {
    Scif s;
    midi_init(s, true);
    std::vector<uint8_t> bytes(20, 0x11);
    s.feed_rx(bytes);
    s.advance_ns(25 * kByteNs);
    CHECK_EQ(s.rx_count(), 16u);
    CHECK_EQ(s.stats().rx_dropped, uint64_t(4));
}

static void t_loopback() {
    Scif s;
    midi_init(s, true);
    s.write(0xC, 1, 0x31);                            // LOOP
    s.write(0x6, 1, 0xA5);
    s.advance_ns(2 * kByteNs);
    CHECK_EQ(s.rx_count(), 1u);
    CHECK_EQ(s.read(0xA, 1), 0xA5u);
}

int main() {
    struct T { const char* n; std::function<void()> f; } tests[] = {
        {"registers & baud", t_registers_and_baud}, {"transmit timing", t_transmit_timing},
        {"fifo trigger & order", t_fifo_trigger_and_order}, {"tx interrupt", t_tx_interrupt_level}, {"flag clear rules", t_flag_clear_rules},
        {"TDFE after frame", t_tdfe_after_frame}, {"TE gates transmission", t_te_gates_transmission}, {"overflow & reset", t_overflow_and_reset},
        {"receive", t_receive}, {"receive trigger & irq", t_receive_trigger_and_irq},
        {"receive needs RE", t_receive_needs_re}, {"receive overrun", t_receive_overrun}, {"loop-back", t_loopback},
    };
    for (auto& t : tests) {
        int before = g_fail;
        t.f();
        std::printf("[%s] %s\n", g_fail == before ? " ok " : "FAIL", t.n);
    }
    std::printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
