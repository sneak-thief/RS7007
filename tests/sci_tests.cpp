// SCI0 (console serial port) model tests.  The firmware-facing part is a C++ replica of the OS's console
// driver (init, ISRs, putc, getc) as read from the ROM by the owner (docs/SCI0_register_model.md,
// tools/sci0_model.py); the checks mirror that script's self-test and add timing.
#include <cstdio>
#include <vector>

#include "rs7000lcd/sh3_sci.hpp"

using namespace rs7000lcd;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; auto va = (a); auto vb = (b); if (!(va == vb)) { ++g_fail; \
    std::printf("  FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, (long long)va, (long long)vb); } } while (0)

enum : uint32_t { SMR = 0, BRR = 2, SCR = 4, TDR = 6, SSR = 8, RDR = 0xA };
static constexpr uint64_t kFrameNs = 256000;       // 10 bits at Pphi/512 = 39062.5 baud

// Software's way of clearing flags: read SCSSR, AND, write back.
static void clear_flag(Sci& s, uint8_t bit) { s.write8(SSR, s.read8(SSR) & uint8_t(~bit)); }

// The OS's console driver (RS7000 ROM 0x26228-0x26458).
struct Console {
    static constexpr unsigned RING = 16;
    enum : uint8_t { E_FULL = 1, E_ORER = 2, E_FER = 4, E_PER = 8 };
    Sci& s; uint8_t scbrr;
    uint8_t ring[RING] = {}; unsigned head = 0, tail = 0; uint8_t err = 0; bool waiting = false;
    unsigned iprb = 0, wakes = 0, txi_flags = 0;
    Console(Sci& sci, uint8_t brr = 15) : s(sci), scbrr(brr) {}

    void init() {
        iprb = (iprb & 0xFF0F) | 0x00F0;
        s.write8(SCR, s.read8(SCR) & uint8_t(~Sci::RE));
        s.write8(SCR, s.read8(SCR) & uint8_t(~Sci::TE));
        s.write8(SCR, s.read8(SCR) & 0xFC);
        s.write8(SMR, 0);
        s.write8(BRR, scbrr);
        for (uint8_t bit : {Sci::TE, Sci::TIE, Sci::RE, Sci::RIE}) s.write8(SCR, s.read8(SCR) | bit);
    }
    void eri() {
        bool fail = false;
        const uint8_t ssr = s.read8(SSR);
        if (ssr & Sci::ORER) { err |= E_ORER; fail = true; }
        if (s.read8(SSR) & Sci::FER) { err |= E_FER; fail = true; }
        if (s.read8(SSR) & Sci::PER) { err |= E_PER; fail = true; }
        for (uint8_t b : {Sci::PER, Sci::FER, Sci::ORER}) clear_flag(s, b);
        if (fail && waiting) { ++wakes; waiting = false; }
    }
    void rxi() {
        if (!(s.read8(SSR) & Sci::RDRF)) return;
        ring[head] = s.read8(RDR);
        clear_flag(s, Sci::RDRF);
        head = (head + 1) & (RING - 1);
        if (head == tail && !(err & E_FULL)) err |= E_FULL;
        if (waiting) { ++wakes; waiting = false; }
    }
    void txi() { s.write8(SCR, s.read8(SCR) & 0x7F); ++txi_flags; }
    unsigned pump() {                                    // interrupts at priority 15: ERI > RXI > TXI
        unsigned n = 0;
        for (;;) {
            if (s.irq_eri()) eri(); else if (s.irq_rxi()) rxi(); else if (s.irq_txi()) txi(); else return n;
            if (++n > 1000) { std::printf("interrupt storm\n"); ++g_fail; return n; }
        }
    }
    void putc_block(const char* d, size_t n) {           // ROM 0x262F4
        for (size_t i = 0; i < n; ++i) {
            if (s.read8(SSR) & Sci::TDRE) { s.write8(TDR, uint8_t(d[i])); clear_flag(s, Sci::TDRE); }
            s.write8(SCR, s.read8(SCR) | Sci::TIE);
            pump();
            s.advance_ns(kFrameNs);                       // the task sleeps on event flag 8 until the byte is out
            pump();
        }
    }
    // returns false = nothing yet; v = byte or -1 with `e` the error byte
    bool getc(int* v, uint8_t* e) {
        *e = 0;
        if (err) { *e = err; err = 0; tail = head; *v = -1; return true; }
        if (tail == head) return false;
        *v = ring[tail]; tail = (tail + 1) & (RING - 1); return true;
    }
};

static void t_reset_and_baud() {
    Sci s;
    CHECK_EQ(s.read8(SSR), 0x84u);
    CHECK_EQ(s.read8(BRR), 0xFFu);
    CHECK_EQ(s.read8(SCR), 0u);
    CHECK_EQ(s.read8(TDR), 0xFFu);
    CHECK_EQ(s.read8(SMR), 0u);
    CHECK(!s.any_irq());
    s.write8(BRR, 15);
    CHECK(s.baud() > 39062.4 && s.baud() < 39062.6);
    CHECK_EQ(uint64_t(s.frame_ns() + 0.5), kFrameNs);
    s.write8(BRR, 26);                                   // the Motif ES value
    Sci es(33'177'600.0);
    es.write8(BRR, 26);
    CHECK(es.baud() > 38399.9 && es.baud() < 38400.1);
    Sci a(19'660'800.0); a.write8(BRR, 15);
    CHECK(a.baud() > 38399.9 && a.baud() < 38400.1);
    s.write8(SMR, 0x08);                                 // two stop bits
    CHECK_EQ(s.frame_bits(), 11u);
    s.write8(SMR, 0x20); CHECK_EQ(s.frame_bits(), 11u);  // parity
    s.write8(SMR, 0x40); CHECK_EQ(s.frame_bits(), 9u);   // 7-bit data
    s.write8(SMR, 0x01);                                 // CKS = 1: clock / 4
    s.write8(BRR, 15);
    CHECK(s.baud() > 9765.5 && s.baud() < 9765.7);
    CHECK_EQ(s.read8(0x1), 0u);                          // odd offsets are nothing
}

static void t_init_and_clear_rule() {
    Sci s; Console d(s);
    s.feed_rx(0x41);                                     // RE = 0: ignored (stays queued, never clocked in)
    s.advance_ns(10 * kFrameNs);
    CHECK_EQ(s.read8(SSR), 0x84u);
    d.init();
    CHECK_EQ(s.smr(), 0u); CHECK_EQ(s.brr(), 15u); CHECK_EQ(s.scr(), 0xF0u);
    CHECK_EQ(d.iprb & 0x00F0u, 0x00F0u);
    s.write8(SSR, 0xFF);                                 // writing 1s has no effect
    s.write8(SSR, 0);                                    // 0 without having read a 1: TDRE stays
    CHECK(s.ssr() & Sci::TDRE);
    CHECK(s.irq_txi());                                  // TIE = 1 and TDRE = 1: TXI at once
    CHECK_EQ(d.pump(), 1u);
    CHECK(!(s.scr() & Sci::TIE));
    CHECK_EQ(d.txi_flags, 1u);
}

static void t_transmit() {
    Sci s; Console d(s);
    std::vector<uint8_t> out; std::vector<uint64_t> at; uint64_t now = 0;
    s.on_tx = [&](uint8_t b) { out.push_back(b); at.push_back(now); };
    d.init(); d.pump();
    s.write8(TDR, 'O');
    s.write8(SSR, s.read8(SSR) & 0x7F);                  // start
    CHECK(s.ssr() & Sci::TDRE);                          // SCTDR is free again at once
    CHECK(!(s.ssr() & Sci::TEND));                       // but the frame is still going out
    CHECK(s.tx_busy());
    s.advance_ns(kFrameNs - 1000); CHECK_EQ(out.size(), size_t(0)); CHECK(!(s.ssr() & Sci::TEND));
    s.advance_ns(2000);
    CHECK_EQ(out.size(), size_t(1)); CHECK_EQ(out[0], uint8_t('O'));
    CHECK(s.ssr() & Sci::TEND); CHECK(!s.tx_busy());
    // two bytes back to back: the second waits for the shifter, TDRE stays low meanwhile
    s.write8(TDR, 'K'); s.write8(SSR, s.read8(SSR) & 0x7F);
    CHECK(s.ssr() & Sci::TDRE);
    s.write8(TDR, '\r'); s.write8(SSR, s.read8(SSR) & 0x7F);
    CHECK(!(s.ssr() & Sci::TDRE));
    CHECK(!s.irq_txi());
    s.advance_ns(kFrameNs + 10);
    CHECK_EQ(out.size(), size_t(2)); CHECK(s.ssr() & Sci::TDRE); CHECK(!(s.ssr() & Sci::TEND));
    s.advance_ns(kFrameNs);
    CHECK_EQ(out.size(), size_t(3)); CHECK(s.ssr() & Sci::TEND);
    CHECK(out[1] == 'K' && out[2] == '\r');
    // the driver's own path, "OK\r" again
    out.clear();
    d.putc_block("OK\r", 3);
    s.drain();
    CHECK_EQ(out.size(), size_t(3));
    CHECK(out[0] == 'O' && out[1] == 'K' && out[2] == '\r');
    CHECK(d.txi_flags >= 4);
    // TE = 0 mid-frame aborts the frame and holds TDRE/TEND at 1
    s.write8(TDR, 'X'); s.write8(SSR, s.read8(SSR) & 0x7F);
    CHECK(s.tx_busy());
    s.write8(SCR, s.scr() & uint8_t(~Sci::TE));
    CHECK(!s.tx_busy()); CHECK_EQ(unsigned(s.ssr() & 0x84), 0x84u);
    s.advance_ns(2 * kFrameNs);
    CHECK_EQ(out.size(), size_t(3)); CHECK_EQ(s.stats().tx_aborted, uint64_t(1));
    // with TE = 0 TDRE cannot be cleared
    s.write8(SSR, s.read8(SSR) & 0x7F); CHECK(s.ssr() & Sci::TDRE);
    // a byte written to SCTDR without clearing TDRE is never sent
    s.write8(SCR, s.scr() | Sci::TE); s.write8(TDR, 'Z'); s.advance_ns(3 * kFrameNs);
    CHECK_EQ(out.size(), size_t(3));
    (void)now;
}

static void t_receive() {
    Sci s; Console d(s);
    d.init(); d.pump();
    for (uint8_t c : {uint8_t('d'), uint8_t('b'), uint8_t('\r')}) {
        s.feed_rx(c);
        s.advance_ns(kFrameNs - 1000); CHECK(!s.irq_rxi());
        s.advance_ns(2000);
        CHECK(s.irq_rxi()); CHECK(!s.irq_eri());
        CHECK_EQ(d.pump(), 1u);
    }
    int v; uint8_t e;
    CHECK(d.getc(&v, &e) && v == 'd' && e == 0);
    CHECK(d.getc(&v, &e) && v == 'b');
    CHECK(d.getc(&v, &e) && v == '\r');
    CHECK(!d.getc(&v, &e));

    // overrun: the second byte arrives before the ISR ran -> ORER (and RXI still pending for the first)
    s.feed_rx(0x41); s.feed_rx(0x42);
    s.advance_ns(3 * kFrameNs);
    CHECK(s.ssr() & Sci::ORER); CHECK(s.irq_eri()); CHECK(s.irq_rxi());
    CHECK_EQ(s.read8(RDR), 0x41u);                       // the first byte stays, the second was lost
    d.pump();
    CHECK(d.getc(&v, &e) && v == -1 && e == Console::E_ORER);
    CHECK(!d.getc(&v, &e));

    // framing error: byte discarded, FER cleared by the ISR, error bit 2
    s.feed_rx(0x00, true);
    s.advance_ns(2 * kFrameNs); CHECK(s.irq_eri()); d.pump();
    CHECK(d.getc(&v, &e) && v == -1 && e == Console::E_FER);
    s.feed_rx(0x55, false, true);
    s.advance_ns(2 * kFrameNs); d.pump();
    CHECK(d.getc(&v, &e) && v == -1 && e == Console::E_PER);

    // ring full: 16 bytes without reading -> head == tail -> overflow bit
    for (int i = 0; i < 16; ++i) { s.feed_rx(uint8_t(i)); s.advance_ns(2 * kFrameNs); d.pump(); }
    CHECK(d.err & Console::E_FULL);

    // RE = 0 stops reception; queued bytes wait
    s.write8(SCR, s.scr() & uint8_t(~Sci::RE));
    s.feed_rx(0x77); s.advance_ns(5 * kFrameNs); CHECK(!(s.ssr() & Sci::RDRF)); CHECK_EQ(s.rx_pending(), size_t(1));
    s.write8(SCR, s.scr() | Sci::RE); s.advance_ns(2 * kFrameNs);
    CHECK(s.ssr() & Sci::RDRF); CHECK_EQ(s.read8(RDR), 0x77u);
}

static void t_interrupt_levels() {
    Sci s; unsigned last = 0, calls = 0;
    s.on_irq = [&](unsigned m) { last = m; ++calls; };
    s.write8(SCR, Sci::TE | Sci::TIE);
    CHECK_EQ(last, 4u);                                  // TXI
    s.write8(SCR, Sci::TE | Sci::TEIE);
    CHECK_EQ(last, 8u);                                  // TEI (TEND = 1)
    s.write8(SCR, Sci::TE | Sci::TEIE | Sci::TIE);
    CHECK_EQ(last, 12u);
    const unsigned before = calls;
    s.write8(SCR, Sci::TE | Sci::TEIE | Sci::TIE);       // no change, no callback
    CHECK_EQ(calls, before);
    s.write8(BRR, 15);
    s.write8(SCR, Sci::TE | Sci::RE | Sci::RIE);
    s.feed_rx(1); s.advance_ns(2 * kFrameNs);
    CHECK_EQ(last, 2u);                                  // RXI
    s.read8(RDR); s.read8(SSR); s.write8(SSR, 0xBF);     // RDRF cleared
    CHECK_EQ(last, 0u);
    // MPBT is the only writable low bit
    s.write8(SSR, 0xFF); CHECK_EQ(unsigned(s.read8(SSR) & 1), 1u);
    s.write8(SSR, 0xFE); CHECK_EQ(unsigned(s.read8(SSR) & 1), 0u);
}

int main() {
    t_reset_and_baud();
    t_init_and_clear_rule();
    t_transmit();
    t_receive();
    t_interrupt_levels();
    std::printf("sci_tests: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
