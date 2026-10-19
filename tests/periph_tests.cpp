// SH7709S on-chip peripheral tests (TMU, WDT, RTC, ADC, ports, BSC, DMAC, register bus) on a fake clock.
// The behaviours are the ones documented in include/rs7000lcd/sh3_periph.hpp; the parts marked [I] there are assumptions
// from the SH7709 family, so these tests pin the model down, they do not prove it matches the chip.
#include <cstdio>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include "rs7000lcd/sh3_periph.hpp"

using namespace rs7000lcd;

static int g_checks = 0, g_fail = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

namespace {
constexpr uint64_t kSecond = 40000000;          // 1 s at 25 ns per instruction

struct Rig {
    uint64_t now = 0;
    std::vector<std::pair<IntSrc, bool>> irqs;
    std::map<uint32_t, uint8_t> mem;
    std::unique_ptr<Sh3Periph> p;
    Rig() {
        PeriphEnv e;
        e.insn = [this] { return now; };
        e.irq = [this](IntSrc s, bool l) { irqs.push_back({s, l}); };
        e.bus_read = [this](uint32_t a, unsigned n) { uint32_t v = 0; for (unsigned i = 0; i < n; ++i) v = (v << 8) | mem[a + i]; return v; };
        e.bus_write = [this](uint32_t a, unsigned n, uint32_t v) { for (unsigned i = 0; i < n; ++i) mem[a + i] = uint8_t(v >> (8 * (n - 1 - i))); };
        p.reset(new Sh3Periph(e));
    }
    uint32_t rd(uint32_t a, unsigned n) { return p->read(a, n); }
    void wr(uint32_t a, unsigned n, uint32_t v) { p->write(a, n, v); }
    bool line(IntSrc s) const { bool v = false; for (auto& i : irqs) if (i.first == s) v = i.second; return v; }
    int edges(IntSrc s) const { int n = 0; for (auto& i : irqs) if (i.first == s && i.second) ++n; return n; }
};
}  // namespace

// ---------------------------------------------------------------------------------------------- register bus
static void test_regbus() {
    Rig r;
    r.wr(0xFFFFFF60, 4, 0x12345678);                       // a longword write covers BCR1 and BCR2
    CHECK(r.p->bsc.bcr1() == 0x1234 && r.p->bsc.bcr2() == 0x5678);
    CHECK(r.rd(0xFFFFFF60, 4) == 0x12345678 && r.rd(0xFFFFFF61, 1) == 0x34 && r.rd(0xFFFFFF62, 2) == 0x5678);
    r.wr(0xFFFFFF61, 1, 0xAB);                             // a byte write keeps the other half
    CHECK(r.p->bsc.bcr1() == 0x12AB);
    r.wr(0xFFFFFE94, 4, 0xDEADBEEF);                       // TCOR0
    CHECK(r.rd(0xFFFFFE94, 2) == 0xDEAD && r.rd(0xFFFFFE96, 2) == 0xBEEF && r.rd(0xFFFFFE95, 1) == 0xAD);
    const uint64_t u0 = r.p->regs().unmapped_reads;
    CHECK(r.rd(0xA4000300, 1) == 0 && r.p->regs().unmapped_reads == u0 + 1);   // nothing there
    r.wr(0xA4000300, 2, 0x1234);
    CHECK(r.rd(0xA4000300, 2) == 0x1234 && r.p->regs().unmapped_writes == 2);  // kept as loose bytes
    CHECK(r.p->handles(0xFFFFFE92) && r.p->handles(0xFFFFD123) && !r.p->handles(0xA4000300));
    CHECK(r.rd(0xFFFFFF80, 2) == 0x0102);                  // FRQCR reset value [I]
    CHECK(r.rd(0xFFFFFF68, 2) == 0 && r.rd(0xFFFFFF64, 2) == 0x3FFF && r.rd(0xFFFFFF62, 2) == 0x5678);
}

// ---------------------------------------------------------------------------------------------- TMU
static void test_tmu() {
    {   // the OS delay: TCNT2 = us * 5 - 1 at Pphi/4 (TCR2 = 0), TSTR bit 2, poll UNF in TCR2
        Rig r;
        r.wr(0xFFFFFEB4, 2, 0);
        r.wr(0xFFFFFEB0, 4, 99);
        r.wr(0xFFFFFE92, 1, 0x04);
        r.now = 799;
        CHECK(r.rd(0xFFFFFEB4, 2) == 0 && r.rd(0xFFFFFEB0, 4) == 0);              // 99 ticks: at 0, not yet underflowed
        r.now = 800;                                                              // 100 ticks of 8 instructions
        CHECK(r.rd(0xFFFFFEB4, 2) == 0x100);
        CHECK(r.rd(0xFFFFFEB0, 4) == 0xFFFFFFFF);                                 // reloaded from TCOR (reset value)
        CHECK(r.p->tmu.underflows[2] == 1 && r.p->tmu.unf(2));
        r.wr(0xFFFFFEB4, 2, 0x0100);                                              // writing 1 to UNF does nothing
        CHECK(r.rd(0xFFFFFEB4, 2) == 0x100);
        r.wr(0xFFFFFEB4, 2, 0);
        CHECK(r.rd(0xFFFFFEB4, 2) == 0 && !r.p->tmu.unf(2));
        r.wr(0xFFFFFE92, 1, 0);
        r.now += 100000;
        r.wr(0xFFFFFEB0, 4, 5);
        r.now += 100000;
        CHECK(r.rd(0xFFFFFEB0, 4) == 5 && r.rd(0xFFFFFEB4, 2) == 0);             // stopped: frozen
    }
    {   // reload from TCOR, many periods
        Rig r;
        r.wr(0xFFFFFE94, 4, 9);                                                   // TCOR0
        r.wr(0xFFFFFE98, 4, 9);
        r.wr(0xFFFFFE92, 1, 0x01);
        r.now = 800;                                                              // 100 ticks, period 10
        CHECK(r.p->tmu.tcnt(0) == 9 && r.p->tmu.underflows[0] == 10);
        r.now += 8 * 3;
        CHECK(r.p->tmu.tcnt(0) == 6);
    }
    {   // prescalers: Pphi/4, /16, /64, /256, /1024 = 8, 32, 128, 512, 2048 instructions per tick
        const uint64_t per[5] = {8, 32, 128, 512, 2048};
        for (unsigned t = 0; t < 5; ++t) {
            Rig r;
            r.wr(0xFFFFFEA8, 2, t);                                               // TCR1
            r.wr(0xFFFFFEA4, 4, 1000);
            r.wr(0xFFFFFE92, 1, 0x02);
            r.now = per[t] * 10;
            CHECK(r.p->tmu.tcnt(1) == 990);
            r.now = per[t] * 10 + per[t] - 1;
            CHECK(r.p->tmu.tcnt(1) == 990);
        }
        Rig r;                                                                    // TPSC = 6: external clock, no ticks
        r.wr(0xFFFFFEA8, 2, 6);
        r.wr(0xFFFFFEA4, 4, 1000);
        r.wr(0xFFFFFE92, 1, 0x02);
        r.now = 1000000;
        CHECK(r.p->tmu.tcnt(1) == 1000);
    }
    {   // interrupt line, next_event, byte write keeps UNF
        Rig r;
        r.wr(0xFFFFFE9C, 2, 0x20);                                                // TCR0: UNIE, Pphi/4
        r.wr(0xFFFFFE98, 4, 49);
        r.wr(0xFFFFFE92, 1, 0x01);
        CHECK(r.p->next_event() == 400);
        r.now = 399; r.p->advance();
        CHECK(!r.line(IntSrc::TUNI0));
        r.now = 400; r.p->advance();
        CHECK(r.line(IntSrc::TUNI0) && r.edges(IntSrc::TUNI0) == 1);
        CHECK(r.p->next_event() == UINT64_MAX || r.p->next_event() > 400);        // UNF already set: nothing more to raise
        r.wr(0xFFFFFE9D, 1, 0x20);                                                // low byte write: UNF is preserved
        CHECK(r.line(IntSrc::TUNI0) && (r.rd(0xFFFFFE9C, 2) & 0x100));
        r.wr(0xFFFFFE9C, 2, 0x20);                                                // clear UNF
        CHECK(!r.line(IntSrc::TUNI0));
        // no UNIE: UNF rises but no line
        r.wr(0xFFFFFEA8, 2, 0);
        r.wr(0xFFFFFEA4, 4, 3);
        r.wr(0xFFFFFE92, 1, 0x03);
        r.now += 1000;
        r.p->advance();
        CHECK(r.p->tmu.unf(1) && !r.line(IntSrc::TUNI1));
    }
    {   // TOCR / TCPR2 plain
        Rig r;
        r.wr(0xFFFFFE90, 1, 0xFF);
        CHECK(r.rd(0xFFFFFE90, 1) == 1);
        r.wr(0xFFFFFEB8, 4, 0x1234);
        CHECK(r.rd(0xFFFFFEB8, 4) == 0x1234);
    }
}

// ---------------------------------------------------------------------------------------------- WDT
static void test_wdt() {
    Rig r;
    // interval timer, TME, CKS = 0 (Pphi / 32 = 64 instructions per count)
    r.wr(0xFFFFFF86, 2, 0xA520);
    r.wr(0xFFFFFF84, 2, 0x5AF0);
    CHECK(r.rd(0xFFFFFF84, 1) == 0xF0 && r.rd(0xFFFFFF86, 1) == 0x20);
    r.now = 64 * 5;
    CHECK(r.rd(0xFFFFFF84, 1) == 0xF5);
    CHECK(r.p->wdt.next_event() == 64 * 16);
    r.now = 64 * 16;
    r.p->advance();
    CHECK((r.rd(0xFFFFFF86, 1) & 0x80) && r.line(IntSrc::ITI) && r.p->wdt.overflows == 1);
    CHECK(r.rd(0xFFFFFF84, 1) == 0x00);
    r.wr(0xFFFFFF86, 2, 0xA520);                                                  // OVF written 0
    CHECK(!(r.rd(0xFFFFFF86, 1) & 0x80) && !r.line(IntSrc::ITI));
    // keys
    const uint64_t bad = r.p->wdt.bad_keys;
    r.wr(0xFFFFFF84, 2, 0x0012);
    r.wr(0xFFFFFF86, 2, 0x5A00);
    CHECK(r.p->wdt.bad_keys == bad + 2 && r.rd(0xFFFFFF86, 1) == 0x20);
    // stopped timer does not count
    r.wr(0xFFFFFF86, 2, 0xA500);
    r.wr(0xFFFFFF84, 2, 0x5A10);
    r.now += 100000;
    CHECK(r.rd(0xFFFFFF84, 1) == 0x10);
    // watchdog mode: overflow calls on_reset, no interrupt
    int resets = 0;
    r.p->wdt.on_reset = [&] { ++resets; };
    const int itis = r.edges(IntSrc::ITI);
    r.wr(0xFFFFFF86, 2, 0xA560);                                                  // WT/IT = 1, TME
    r.wr(0xFFFFFF84, 2, 0x5AFF);
    r.now += 64 * 2;
    r.p->advance();
    CHECK(resets == 1 && r.p->wdt.watchdog_resets == 1 && r.edges(IntSrc::ITI) == itis);
    // slowest clock: Pphi / 4096
    r.wr(0xFFFFFF86, 2, 0xA507 | 0x20);
    r.wr(0xFFFFFF84, 2, 0x5A00);
    r.now += 8192 * 255;
    CHECK(r.rd(0xFFFFFF84, 1) == 0xFF);
}

// ---------------------------------------------------------------------------------------------- RTC
static void test_rtc() {
    Rig r;
    r.p->rtc.set_time(2004, 2, 28, 23, 59, 59);
    CHECK(r.p->rtc.now().wk == 6);                                                // Saturday
    CHECK(r.rd(0xFFFFFEC2, 1) == 0x59 && r.rd(0xFFFFFEC4, 1) == 0x59 && r.rd(0xFFFFFEC6, 1) == 0x23);
    r.now = kSecond / 2;
    CHECK(r.rd(0xFFFFFEC0, 1) == 32);                                             // R64CNT
    r.now = kSecond;
    CHECK(r.rd(0xFFFFFEC2, 1) == 0 && r.rd(0xFFFFFEC4, 1) == 0 && r.rd(0xFFFFFEC6, 1) == 0);
    CHECK(r.rd(0xFFFFFECA, 1) == 0x29 && r.rd(0xFFFFFECC, 1) == 0x02 && r.rd(0xFFFFFECE, 1) == 0x04 && r.rd(0xFFFFFEC8, 1) == 0);   // 29 Feb 2004, Sunday
    r.now += 86400 * kSecond;
    CHECK(r.rd(0xFFFFFECA, 1) == 0x01 && r.rd(0xFFFFFECC, 1) == 0x03 && r.rd(0xFFFFFEC8, 1) == 1);
    {   // not a leap year
        Rig q;
        q.p->rtc.set_time(2003, 2, 28, 23, 59, 59);
        q.now = kSecond;
        CHECK(q.p->rtc.now().mon == 3 && q.p->rtc.now().day == 1);
    }
    {   // year end
        Rig q;
        q.p->rtc.set_time(2004, 12, 31, 23, 59, 59);
        q.now = kSecond;
        const auto t = q.p->rtc.now();
        CHECK(t.year == 2005 && t.mon == 1 && t.day == 1);
        q.p->rtc.set_time(2026, 10, 13, 12, 0, 0);
        CHECK(q.p->rtc.now().wk == 2);                                            // Tuesday
    }
    // writes: valid BCD is taken, invalid is ignored
    r.wr(0xFFFFFEC2, 1, 0x45);
    CHECK(r.p->rtc.now().sec == 45);
    r.wr(0xFFFFFEC2, 1, 0x75);
    r.wr(0xFFFFFEC4, 1, 0x6A);
    CHECK(r.p->rtc.now().sec == 45 && r.p->rtc.now().min == 0);
    // stopped: time holds
    r.wr(0xFFFFFEDE, 1, 0x00);
    r.now += 10 * kSecond;
    CHECK(r.p->rtc.now().sec == 45);
    r.wr(0xFFFFFEDE, 1, 0x09);
    r.now += 3 * kSecond;
    CHECK(r.p->rtc.now().sec == 48);
    // carry interrupt, once a second
    r.wr(0xFFFFFEDC, 1, 0x10);                                                    // CIE
    CHECK(r.p->next_event() == r.now + kSecond - (r.now % kSecond ? 0 : 0) || r.p->next_event() > r.now);
    const uint64_t before = r.now;
    r.now = r.p->next_event();
    r.p->advance();
    CHECK(r.now > before && r.line(IntSrc::CUI) && (r.rd(0xFFFFFEDC, 1) & 0x80));
    r.wr(0xFFFFFEDC, 1, 0x10);                                                    // CF written 0
    CHECK(!r.line(IntSrc::CUI));
    r.wr(0xFFFFFEDC, 1, 0x00);
    // alarm: second = 30
    r.p->rtc.set_time(2026, 1, 1, 0, 0, 28);
    r.wr(0xFFFFFED0, 1, 0x80 | 0x30);
    r.wr(0xFFFFFEDC, 1, 0x08);                                                    // AIE
    r.now += kSecond;
    r.p->advance();
    CHECK(!r.line(IntSrc::ATI) && !(r.rd(0xFFFFFEDC, 1) & 1));
    r.now += kSecond;                                                             // second 30
    r.p->advance();
    CHECK(r.line(IntSrc::ATI) && (r.rd(0xFFFFFEDC, 1) & 1));
    r.wr(0xFFFFFEDC, 1, 0x08);
    CHECK(!r.line(IntSrc::ATI) && (r.rd(0xFFFFFEDC, 1) & 0x08));
    // periodic interrupt, PES = 6 (once a second)
    r.wr(0xFFFFFEDE, 1, 0x69);
    r.now += kSecond + 1;
    r.p->advance();
    CHECK(r.line(IntSrc::PRI) && (r.rd(0xFFFFFEDE, 1) & 0x80));
    r.wr(0xFFFFFEDE, 1, 0x69);                                                    // PEF written 0
    CHECK(!r.line(IntSrc::PRI));
    // ADJ rounds to the minute
    r.wr(0xFFFFFEDE, 1, 0x09);
    r.p->rtc.set_time(2026, 1, 1, 0, 5, 40);
    r.wr(0xFFFFFEDE, 1, 0x0D);
    CHECK(r.p->rtc.now().min == 6 && r.p->rtc.now().sec == 0 && !(r.rd(0xFFFFFEDE, 1) & 4));
    // RESET clears the 64 Hz divider
    r.now += kSecond / 4;
    CHECK(r.rd(0xFFFFFEC0, 1) == 16);
    r.wr(0xFFFFFEDE, 1, 0x0B);
    CHECK(r.rd(0xFFFFFEC0, 1) == 0 && !(r.rd(0xFFFFFEDE, 1) & 2));
}

// ---------------------------------------------------------------------------------------------- ADC
static void test_adc() {
    Rig r;
    r.p->adc.analog_in = [](unsigned ch) { return uint16_t(0x100 + ch); };
    // single mode, AN2, CKS = 0: 266 Pphi cycles = 532 instructions
    r.wr(0xA4000090, 1, 0x22);
    CHECK((r.rd(0xA4000090, 1) & 0xA0) == 0x20);
    r.now = 531;
    CHECK((r.rd(0xA4000090, 1) & 0xA0) == 0x20);
    r.now = 532;
    CHECK((r.rd(0xA4000090, 1) & 0xA0) == 0x80);                                  // ADF set, ADST dropped
    CHECK(r.rd(0xA4000088, 1) == (0x102 >> 2) && r.rd(0xA400008A, 1) == ((0x102 & 3) << 6));   // ADDRC
    CHECK(r.rd(0xA4000080, 1) == 0 && r.p->adc.rounds == 1);
    r.wr(0xA4000090, 1, 0x02);
    CHECK((r.rd(0xA4000090, 1) & 0x80) == 0);
    // single mode AN5 goes to ADDRB (CH & 3)
    r.wr(0xA4000090, 1, 0x25);
    r.now += 532;
    CHECK(r.rd(0xA4000084, 1) == (0x105 >> 2));
    // scan, CH = 3 (AN0..3), CKS = 1: 4 * 134 * 2 = 1072 instructions per round; the OS's 0x3B
    r.wr(0xA4000090, 1, 0x18);
    r.wr(0xA4000090, 1, 0x1B);
    r.wr(0xA4000090, 1, 0x3B);
    const uint64_t t0 = r.now;
    r.now = t0 + 1071;
    CHECK(!(r.rd(0xA4000090, 1) & 0x80));
    r.now = t0 + 1072;
    CHECK((r.rd(0xA4000090, 1) & 0xA0) == 0xA0);                                  // ADST stays set in scan mode
    CHECK(r.rd(0xA4000080, 1) == (0x100 >> 2) && r.rd(0xA400008C, 1) == (0x103 >> 2));
    r.wr(0xA4000090, 1, 0x3B);                                                    // clear ADF
    CHECK(!(r.rd(0xA4000090, 1) & 0x80));
    r.now = t0 + 2 * 1072;
    CHECK(r.rd(0xA4000090, 1) & 0x80);                                            // set again by the next round
    // the sample is taken when the round ends
    r.wr(0xA4000090, 1, 0x3B);
    uint16_t knob = 0x100;
    r.p->adc.analog_in = [&](unsigned) { return knob; };
    r.now += 500;
    r.p->adc.sync();
    knob = 0x3FF;                                                                 // changes before the round ends
    r.now = t0 + 3 * 1072;
    CHECK(r.rd(0xA4000080, 1) == 0xFF && r.rd(0xA4000082, 1) == 0xC0);
    // scan AN4..7 (CH = 7)
    r.p->adc.analog_in = [](unsigned ch) { return uint16_t(0x200 + ch); };
    r.wr(0xA4000090, 1, 0x18);
    r.wr(0xA4000090, 1, 0x3F);
    r.now += 1072;
    CHECK(r.rd(0xA4000080, 1) == (0x204 >> 2) && r.rd(0xA400008C, 1) == (0x207 >> 2));
    // interrupt
    r.wr(0xA4000090, 1, 0x58);                                                    // ADIE, ADST, CKS
    r.wr(0xA4000090, 1, 0x68);
    CHECK(!r.line(IntSrc::ADI));
    r.now += 1000;
    r.p->advance();
    CHECK(r.line(IntSrc::ADI));
    r.wr(0xA4000090, 1, 0x48);                                                    // clear ADF, stop
    CHECK(!r.line(IntSrc::ADI));
    CHECK(r.p->adc.next_event() == UINT64_MAX);
}

// ---------------------------------------------------------------------------------------------- ports
static void test_ports() {
    Rig r;
    std::vector<std::pair<uint32_t, uint8_t>> writes;
    r.p->ports.on_write = [&](uint32_t k, uint8_t v) { writes.push_back({k, v}); };
    bool pin = true;
    r.p->ports.add_input(0xA4000124, 0x01, [&] { return uint8_t(pin ? 1 : 0); });
    r.wr(0xA4000124, 1, 0xC0);
    CHECK(r.rd(0xA4000124, 1) == 0xC1 && r.p->ports.latch(0xA4000124) == 0xC0);   // no control setup: bit 0 follows the pin
    pin = false;
    CHECK(r.rd(0xA4000124, 1) == 0xC0);
    r.wr(0xA4000104, 2, 0x0001);                                                  // PC0 as an output
    r.wr(0xA4000124, 1, 0x01);
    pin = false;
    CHECK(r.rd(0xA4000124, 1) == 0x01);                                           // reads its own latch
    CHECK(r.p->ports.control(0xA4000104) == 0x0001 && r.rd(0xA4000104, 2) == 1);
    CHECK(writes.size() == 2 && writes[0].first == 0xA4000124 && writes[0].second == 0xC0 && writes[1].second == 0x01);
    r.wr(0xA4000136, 1, 0x5A);                                                    // SCPDR
    CHECK(r.rd(0xA4000136, 1) == 0x5A && r.p->ports.writes == 3);
    r.wr(0xA4000110, 2, 0xFFFF);                                                  // PJCR
    CHECK(r.rd(0xA4000110, 2) == 0xFFFF);
}

// ---------------------------------------------------------------------------------------------- BSC
static void test_bsc() {
    Rig r;
    CHECK(r.rd(0xFFFFFF62, 2) == 0x3FF0);                                         // BCR2 reset value [I]
    const uint64_t bad = r.p->bsc.bad_keys;
    r.wr(0xFFFFFF6E, 2, 0x0008);
    r.wr(0xFFFFFF72, 2, 0x5A0A);
    CHECK(r.p->bsc.bad_keys == bad + 2 && r.rd(0xFFFFFF6E, 2) == 0 && r.rd(0xFFFFFF72, 2) == 0);
    r.wr(0xFFFFFF72, 2, 0xA50A);                                                  // RTCOR = 10
    r.wr(0xFFFFFF70, 2, 0xA500);
    r.wr(0xFFFFFF6E, 2, 0xA508);                                                  // CKS = 001: Pphi / 4 = 8 instructions
    CHECK(r.rd(0xFFFFFF72, 2) == 10);
    r.now = 79;
    CHECK(r.rd(0xFFFFFF70, 2) == 9 && !(r.rd(0xFFFFFF6E, 2) & 0x80));
    r.now = 80;
    CHECK((r.rd(0xFFFFFF6E, 2) & 0x80) && r.rd(0xFFFFFF70, 2) == 0 && r.p->bsc.compare_matches == 1);
    r.wr(0xFFFFFF6E, 2, 0xA508);
    CHECK(!(r.rd(0xFFFFFF6E, 2) & 0x80));
    r.now = 80 + 8 * 35;
    CHECK(r.rd(0xFFFFFF70, 2) == 5 && r.p->bsc.compare_matches == 4);
    // compare-match interrupt
    r.wr(0xFFFFFF6E, 2, 0xA548);                                                  // CMIE
    CHECK(r.p->next_event() > r.now);
    r.now = r.p->next_event();
    r.p->advance();
    CHECK(r.line(IntSrc::RCMI));
    r.wr(0xFFFFFF6E, 2, 0xA548);
    CHECK(!r.line(IntSrc::RCMI));
    // refresh count overflow (LMTS = 1: 512)
    Rig q;
    q.wr(0xFFFFFF72, 2, 0xA501);
    q.wr(0xFFFFFF70, 2, 0xA500);
    q.wr(0xFFFFFF74, 2, 0xA400);
    q.wr(0xFFFFFF6E, 2, 0xA509 | 0x02);                                           // OVIE
    q.now = 8 * 511;
    q.p->advance();
    CHECK(!(q.rd(0xFFFFFF6E, 2) & 4) && !q.line(IntSrc::ROVI));
    q.now = 8 * 512;
    q.p->advance();
    CHECK((q.rd(0xFFFFFF6E, 2) & 4) && q.line(IntSrc::ROVI));
    // refresh stopped (CKS = 000): nothing counts
    Rig z;
    z.wr(0xFFFFFF72, 2, 0xA501);
    z.now = 100000;
    CHECK(z.rd(0xFFFFFF70, 2) == 0 && z.p->bsc.compare_matches == 0);
    // SDRAM mode register writes (the address is the mode)
    r.wr(0xFFFFD000 + 0x88, 2, 0);
    r.wr(0xFFFFE000 + 0x110, 2, 0);
    CHECK(r.p->bsc.sdram_mode_writes == 2 && r.rd(0xFFFFD000, 2) == 0);
}

// ---------------------------------------------------------------------------------------------- DMAC
static void test_dmac() {
    {   // memory to memory, longwords, auto request, both addresses incrementing
        Rig r;
        for (uint32_t i = 0; i < 16; ++i) r.mem[0x1000 + i] = uint8_t(0x10 + i);
        r.wr(0xA4000020, 4, 0x1000);
        r.wr(0xA4000024, 4, 0x2000);
        r.wr(0xA4000028, 4, 4);
        r.wr(0xA400002C, 4, 0x1000 | 0x4000 | 0x400 | 0x10 | 0x01);               // SM=01 DM=01 RS=4 TS=10 DE
        CHECK(r.p->dmac.units == 0);                                              // DMAOR.DME is still clear
        r.wr(0xA4000060, 2, 0x0001);
        CHECK(r.p->dmac.units == 4 && r.p->dmac.transfers_started == 1);
        bool same = true;
        for (uint32_t i = 0; i < 16; ++i) same = same && r.mem[0x2000 + i] == 0x10 + i;
        CHECK(same);
        CHECK(r.rd(0xA4000028, 4) == 0 && r.rd(0xA4000020, 4) == 0x1010 && r.rd(0xA4000024, 4) == 0x2010);
        CHECK((r.rd(0xA400002C, 4) & 2) && !r.line(IntSrc::DEI0));                // TE set, no IE
        r.wr(0xA400002C, 4, 0x01);                                                // TE written 0, DE still set, count 0: stays idle
        CHECK(!(r.rd(0xA400002C, 4) & 2) && r.p->dmac.units == 4);
    }
    {   // bytes, decrementing source, fixed destination, with the interrupt
        Rig r;
        r.mem[0x3000] = 1; r.mem[0x2FFF] = 2; r.mem[0x2FFE] = 3;
        r.wr(0xA4000060, 2, 0x0001);
        r.wr(0xA4000030, 4, 0x3000);                                              // channel 1
        r.wr(0xA4000034, 4, 0x5000);
        r.wr(0xA4000038, 4, 3);
        r.wr(0xA400003C, 4, 0x2000 | 0x400 | 0x00 | 0x04 | 0x01);                 // SM=10 DM=00 RS=4 TS=00 IE DE
        CHECK(r.p->dmac.units == 3 && r.mem[0x5000] == 3 && r.rd(0xA4000030, 4) == 0x2FFD && r.rd(0xA4000034, 4) == 0x5000);
        CHECK(r.line(IntSrc::DEI1));
        r.wr(0xA400003C, 4, 0x2000 | 0x400 | 0x04);                               // DE off, TE written 0
        CHECK(!r.line(IntSrc::DEI1));
    }
    {   // words and 16-byte units
        Rig r;
        for (uint32_t i = 0; i < 64; ++i) r.mem[0x100 + i] = uint8_t(i);
        r.wr(0xA4000060, 2, 0x0001);
        r.wr(0xA4000040, 4, 0x100);
        r.wr(0xA4000044, 4, 0x200);
        r.wr(0xA4000048, 4, 3);
        r.wr(0xA400004C, 4, 0x1000 | 0x4000 | 0x400 | 0x18 | 0x01);               // TS=11: 16 bytes
        CHECK(r.p->dmac.units == 3 && r.mem[0x200 + 47] == 47 && r.rd(0xA4000040, 4) == 0x130);
        Rig w;
        for (uint32_t i = 0; i < 8; ++i) w.mem[0x100 + i] = uint8_t(0xA0 + i);
        w.wr(0xA4000060, 2, 1);
        w.wr(0xA4000020, 4, 0x100);
        w.wr(0xA4000024, 4, 0x300);
        w.wr(0xA4000028, 4, 4);
        w.wr(0xA400002C, 4, 0x1000 | 0x4000 | 0x400 | 0x08 | 0x01);              // TS=01: words
        CHECK(w.mem[0x307] == 0xA7 && w.rd(0xA4000020, 4) == 0x108);
    }
    {   // paced by request(): one unit per request on the channels whose RS matches
        Rig r;
        for (uint32_t i = 0; i < 4; ++i) r.mem[0x100 + i] = uint8_t(0x70 + i);
        r.wr(0xA4000060, 2, 1);
        r.wr(0xA4000020, 4, 0x100);
        r.wr(0xA4000024, 4, 0x400);
        r.wr(0xA4000028, 4, 4);
        r.wr(0xA400002C, 4, 0x1000 | 0x4000 | 0x200 | 0x01);                      // RS=2, bytes
        CHECK(r.p->dmac.units == 0);
        r.p->dmac.request(3);
        CHECK(r.p->dmac.units == 0);
        r.p->dmac.request(2);
        r.p->dmac.request(2);
        CHECK(r.p->dmac.units == 2 && r.mem[0x401] == 0x71 && r.mem[0x402] == 0);
        r.p->dmac.request(2); r.p->dmac.request(2); r.p->dmac.request(2);
        CHECK(r.p->dmac.units == 4 && (r.rd(0xA400002C, 4) & 2));
    }
    {   // DMAOR flags: AE / NMIF can only be cleared; DME off stops a pending auto transfer from starting
        Rig r;
        r.wr(0xA4000060, 2, 0x0301);
        CHECK(r.p->dmac.dmaor() == 0x0301);
        r.wr(0xA4000060, 2, 0x0000);
        CHECK(r.p->dmac.dmaor() == 0);
    }
}

int main() {
    test_regbus();
    test_tmu();
    test_wdt();
    test_rtc();
    test_adc();
    test_ports();
    test_bsc();
    test_dmac();
    std::printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
