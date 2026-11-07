// SH7709S interrupt controller (INTC).
//
// Peripheral models drive it with set_line(source, asserted); the CPU asks
// poll() at every instruction boundary.  Register layout and event codes follow
// the SH7709 family (checked against Linux's setup-sh770x.c tables):
//
//   ICR0  0xFFFFFEE0  16-bit  (NMIL bit 15 read-only, NMIE bit 8)
//   IPRA  0xFFFFFEE2  TMU0[15:12] TMU1[11:8] TMU2[7:4] RTC[3:0]
//   IPRB  0xFFFFFEE4  WDT[15:12]  REF[11:8]  SCI[7:4]
//   IRR0-2 0xA4000004/6/8 (8-bit), ICR1 0xA4000010, ICR2 0xA4000012, PINTER 0xA4000014
//   IPRC  0xA4000016  IRQ3[15:12] IRQ2[11:8] IRQ1[7:4] IRQ0[3:0]
//   IPRD  0xA4000018  PINT0-7[15:12] PINT8-15[11:8] IRQ5[7:4] IRQ4[3:0]
//   IPRE  0xA400001A  DMAC[15:12] SCIF-B[11:8] SCIF-A[7:4] ADC[3:0]
//
// IRR1 bits 3..0 read as the DEI3..DEI0 request lines [I] (the boot loader polls bit 0 after a DMA).
//
// Not modelled: IRQ edge/level selection (ICR1), IRR flag latching, IRL
// level-sensitive mode (IRLSEN), and the NMI block bit.
#pragma once

#include <cstdint>

namespace rs7000lcd { class StateIO; }
namespace rs7000lcd {

enum class IntSrc : uint8_t {
    TUNI0, TUNI1, TUNI2, TICPI2,
    ATI, PRI, CUI,                     // RTC
    ERI, RXI, TXI, TEI,                // SCI
    ITI,                               // WDT
    RCMI, ROVI,                        // refresh
    IRQ0, IRQ1, IRQ2, IRQ3, IRQ4, IRQ5,
    PINT0_7, PINT8_15,
    DEI0, DEI1, DEI2, DEI3,            // DMAC
    SCIFA_ERI, SCIFA_RXI, SCIFA_BRI, SCIFA_TXI,   // 0x880..  (IPRE[7:4])
    SCIFB_ERI, SCIFB_RXI, SCIFB_BRI, SCIFB_TXI,   // 0x900..  (IPRE[11:8])
    ADI,
    Count
};

class Sh3Intc {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    static constexpr int kSources = int(IntSrc::Count);

    Sh3Intc();
    void reset();

    // ---- inputs -----------------------------------------------------------
    void set_line(IntSrc s, bool asserted);
    bool line(IntSrc s) const { return asserted_[int(s)]; }
    // IRL pins as a level: 0 = no request, 1..15 = request of that level
    // (the hardware pins carry the complement; INTEVT = 0x200 + (15-level)*0x20).
    void set_irl(unsigned level) { if (irl_ != uint8_t(level & 15)) { irl_ = uint8_t(level & 15); ++gen_; } }
    unsigned irl() const { return irl_; }
    void nmi() { nmi_pending_ = true; ++gen_; }

    // ---- CPU side ---------------------------------------------------------
    // True if anything at all is asserted (cheap check for the CPU's fast path).
    bool any() const { return nmi_pending_ || irl_ || count_ != 0; }
    // Changes whenever anything poll() depends on changes (lines, IRL, NMI, priority registers); a JIT uses it to
    // see that interrupt acceptance cannot have changed.
    uint64_t generation() const { return gen_; }
    // Highest-priority acceptable request.  Returns false if none passes IMASK.
    // NMI is accepted regardless of IMASK.
    bool poll(unsigned imask, uint32_t* code, bool* is_nmi = nullptr);
    // Called by the CPU once it has taken the interrupt.
    void acknowledge(uint32_t code);

    unsigned priority(IntSrc s) const;
    static uint32_t event_code(IntSrc s);
    static const char* name(IntSrc s);

    // ---- registers --------------------------------------------------------
    static bool handles(uint32_t key);                      // key = 0xA4xxxxxx / 0xFFFFxxxx
    uint32_t read(uint32_t key, unsigned size) const;
    void write(uint32_t key, unsigned size, uint32_t v);

private:
    uint8_t& byte(uint32_t key);
    uint8_t byte_const(uint32_t key) const;

    // poll() result cache: everything poll() reads (lines, IRL, NMI, IPR registers) bumps gen_ when it changes,
    // so a repeated poll with the same IMASK and generation returns the stored answer instead of rescanning.
    uint64_t gen_ = 1, cache_gen_ = 0;
    unsigned cache_imask_ = ~0u;
    bool cache_found_ = false;
    uint32_t cache_code_ = 0;

    bool asserted_[kSources] = {};
    int count_ = 0;
    uint8_t irl_ = 0;
    bool nmi_pending_ = false;
    uint8_t regs_[0x40] = {};        // 0xA4000000..3F
    uint8_t fregs_[0x10] = {};       // 0xFFFFFEE0..EF
};

}  // namespace rs7000lcd
