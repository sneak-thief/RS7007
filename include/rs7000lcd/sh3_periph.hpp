// SH7709S on-chip peripherals other than the serial ports and the INTC: TMU, WDT, RTC, ADC, I/O ports, BSC (with its
// refresh timer), DMAC, plus plain storage for the registers nothing needs to react to (CPG, UBC, CMT, DAC, UDI).
//
// Register addresses follow the SH7709S layout as MAME's SH-3 core has it (devices/cpu/sh/sh4.cpp) and what the RS7000
// OS actually touches; register BEHAVIOUR is written from my knowledge of the SH7709/SH7708 family and has NOT been
// checked against the hardware manual (it is not among the files in this project).  Everything marked [I] below is an
// assumption of that kind.  The OS itself uses only: TMU (all three channels, TSTR, TCOR/TCNT/TCR), the ADC scan, the
// port data registers, the DMAC / UBC registers at start-up; BSC, RTC, WDT and CPG are programmed by the kernel, which
// is not in the update file.
//
// Time is the CPU instruction counter (PeriphEnv::insn): every module is lazy (state is brought up to date when a
// register is touched) and also offers advance() / next_event() so a harness can raise interrupts on time.
//
// Interrupt lines are reported through PeriphEnv::irq(source, level); nothing is delivered unless the owner connects
// that to an INTC.  Keys are 0xA4xxxxxx / 0xFFFFxxxx as in OnChip.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "rs7000lcd/sh3_intc.hpp"

namespace rs7000lcd { class StateIO; }
namespace rs7000lcd {

struct PeriphEnv {
    std::function<uint64_t()> insn = [] { return uint64_t(0); };            // time base
    std::function<void(IntSrc, bool)> irq;                                  // interrupt line level (may be empty)
    std::function<uint32_t(uint32_t addr, unsigned size)> bus_read;         // DMAC accesses (virtual address, 1/2/4)
    std::function<void(uint32_t addr, unsigned size, uint32_t v)> bus_write;
    unsigned ns_per_insn = 25;                                              // 80 MHz core, two cycles per instruction (as the harness assumes)
    uint32_t pclk_hz = 20000000;                                            // Pphi, from the SCI baud rate the OS programs
    uint64_t insn_per_pclk() const { return uint64_t(1000000000ull / pclk_hz) / ns_per_insn; }   // 2
    void set_irq(IntSrc s, bool level) const { if (irq) irq(s, level); }
};

// ---------------------------------------------------------------------------------------------- register bus
struct RegIO {
    unsigned width = 1;                                                     // bytes: 1, 2 or 4
    std::function<uint32_t()> rd;
    std::function<void(uint32_t)> wr;
};

// Maps byte addresses to registers; accesses of any size and alignment are split per register (big-endian).
class RegBus {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    void add(uint32_t base, unsigned width, std::function<uint32_t()> rd, std::function<void(uint32_t)> wr);
    // Plain storage register: reads return the stored value, writes keep the bits in `wmask`.
    uint32_t* add_plain(uint32_t base, unsigned width, uint32_t reset, uint32_t wmask);
    // A window of addresses handled as a whole (offset from `base`, access size); an access starting inside it goes there.
    void add_window(uint32_t base, uint32_t size, std::function<uint32_t(uint32_t off, unsigned size)> rd,
                    std::function<void(uint32_t off, unsigned size, uint32_t v)> wr);
    bool handles(uint32_t key) const;
    uint32_t read(uint32_t key, unsigned size);
    void write(uint32_t key, unsigned size, uint32_t v);
    uint64_t unmapped_reads = 0, unmapped_writes = 0;                       // bytes that no register claims (kept as loose storage)
private:
    const RegIO* find(uint32_t a, uint32_t* base) const;
    struct Window { uint32_t base, size; std::function<uint32_t(uint32_t, unsigned)> rd; std::function<void(uint32_t, unsigned, uint32_t)> wr; };
    const Window* window(uint32_t a) const { for (auto& w : windows_) if (a - w.base < w.size) return &w; return nullptr; }
    std::vector<Window> windows_;
    std::map<uint32_t, RegIO> regs_;
    std::deque<uint32_t> store_;
    std::map<uint32_t, uint8_t> loose_;
};

// ---------------------------------------------------------------------------------------------- TMU
// 0xFFFFFE90 TOCR(8)  FE92 TSTR(8)  FE94/98/9C TCOR0/TCNT0/TCR0  FEA0/A4/A8 ch1  FEAC/B0/B4 ch2  FEB8 TCPR2.
// Down counters; at 0 the next tick reloads TCOR and sets UNF; TUNIn is requested while UNF and UNIE (TCR bit 5).
// TPSC (TCR bits 2:0): 0..4 = Pphi/4, /16, /64, /256, /1024; 5 = RTC clock (16384 Hz) [I]; 6, 7 = external TCLK (no ticks here).
// Not modelled: TOCR/TCLK output, the channel 2 input capture (TCPR2 reads 0, TICPI2 never fires).
class Tmu {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    explicit Tmu(const PeriphEnv* e) : e_(e) {}
    void map(RegBus& b);
    void advance();
    uint64_t next_event();
    uint32_t tcnt(int ch);
    bool unf(int ch) { sync(ch); return c_[ch].unf; }
    uint64_t underflows[3] = {0, 0, 0};
private:
    struct Ch { uint32_t tcor = 0xFFFFFFFF, tcnt = 0xFFFFFFFF; uint16_t tcr = 0; bool unf = false; uint64_t base = 0; bool line = false; };
    uint64_t divisor(int ch) const;
    bool running(int ch) const { return (tstr_ >> ch) & 1; }
    void sync(int ch);
    void update_irq(int ch);
    void write_tcr(int ch, uint32_t v);
    void write_tcnt(int ch, uint32_t v);
    void write_tstr(uint32_t v);
    const PeriphEnv* e_;
    Ch c_[3];
    uint8_t tstr_ = 0, tocr_ = 0;
    uint32_t tcpr2_ = 0;
};

// ---------------------------------------------------------------------------------------------- WDT
// 0xFFFFFF84 WTCNT, 0xFFFFFF86 WTCSR: read as bytes; written as words with the key in the high byte (0x5A for WTCNT,
// 0xA5 for WTCSR).  WTCSR: bit 7 OVF, 6 WT/IT (1 = watchdog), 5 TME, 2:0 CKS (Pphi / 32 .. 4096) [I].  Interval mode:
// overflow sets OVF and requests ITI.  Watchdog mode: overflow sets OVF and calls on_reset (a reset is never performed).
class Wdt {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    explicit Wdt(const PeriphEnv* e) : e_(e) {}
    void map(RegBus& b);
    void advance();
    uint64_t next_event();
    std::function<void()> on_reset;
    uint64_t overflows = 0, watchdog_resets = 0, bad_keys = 0;
    uint8_t wtcnt() { sync(); return cnt_; }
    uint8_t wtcsr() { sync(); return csr_; }
private:
    uint64_t divisor() const;
    void sync();
    void update_irq();
    const PeriphEnv* e_;
    uint8_t cnt_ = 0, csr_ = 0;
    uint64_t base_ = 0;
    bool line_ = false;
};

// ---------------------------------------------------------------------------------------------- RTC
// 0xFFFFFEC0.. 8-bit registers on even addresses, BCD: R64CNT, RSECCNT, RMINCNT, RHRCNT, RWKCNT, RDAYCNT, RMONCNT,
// RYRCNT (2 digits, leap year = divisible by 4), alarms RSECAR..RMONAR (bit 7 = compare enable), RCR1 (CF 7, CIE 4,
// AIE 3, AF 0), RCR2 (PEF 7, PES 6:4, RTCEN 3, ADJ 2, RESET 1, START 0).  Counts only while START = 1.  Driven by the
// emulated clock, not the host's, so a run is repeatable; set_time() / set_from_host() choose the starting time.
// Interrupts: CUI (carry, once a second, with CIE), ATI (alarm, with AIE), PRI (periodic, PES != 0).
class Rtc {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    explicit Rtc(const PeriphEnv* e) : e_(e) { set_time(2004, 1, 1, 0, 0, 0); }
    void map(RegBus& b);
    void advance();
    uint64_t next_event();
    void set_time(int year, int mon, int day, int hour, int min, int sec);
    void set_from_host();
    struct Time { int year, mon, day, hour, min, sec, wk; };
    Time now();
private:
    void sync();
    void tick_seconds(uint64_t n);
    void check_alarm();
    void update_irq();
    uint64_t unit_insns() const;                                            // one 1/256 s unit
    const PeriphEnv* e_;
    int yr_ = 4, mon_ = 1, day_ = 1, hr_ = 0, min_ = 0, sec_ = 0, wk_ = 4;  // yr_ = year % 100
    unsigned frac_ = 0;                                                     // 1/256 s units within the second
    uint8_t alarm_[5] = {0, 0, 0, 0, 0};                                    // sec, min, hr, wk, day  (month alarm is mon_ar_)
    uint8_t mon_ar_ = 0, rcr1_ = 0, rcr2_ = 0x09;                         // RTCEN and START are set out of reset [I]
    uint64_t base_ = 0, units_total_ = 0;
    bool line_[3] = {false, false, false};
    static int days_in_month(int yr, int mon);
    static int weekday(int year, int mon, int day);
};

// ---------------------------------------------------------------------------------------------- ADC
// 0xA4000080 + 4n ADDRnH (bits 9..2) and +2 ADDRnL (bits 1..0 in 7..6), n = A..D; ADCSR 0xA4000090 (ADF 7, ADIE 6,
// ADST 5, MULTI 4, CKS 3, CH 2:0); ADCR 0xA4000092.  Single mode: channel CH (AN0..7) goes to data register CH & 3.
// Scan mode: CH 0..3 = AN0..AN0+CH, CH 4..7 = AN4..AN4+(CH-4), into A.. in order.  A conversion takes 266 (CKS 0) or 134
// (CKS 1) Pphi cycles per channel [I]; the analog levels are sampled when the conversion round ends.  Single mode clears
// ADST at the end; scan mode keeps going (ADF is set again every round, so software must clear it).  ADF is cleared by
// writing 0 to it.  ADI is requested while ADF and ADIE.
class Adc {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    explicit Adc(const PeriphEnv* e) : e_(e) {}
    void map(RegBus& b);
    void advance();
    uint64_t next_event();
    std::function<uint16_t(unsigned ch)> analog_in;                         // 10-bit sample for AN0..AN7
    uint64_t rounds = 0;
    void sync();                                                            // call before the analog inputs change
private:
    uint64_t round_insns() const;
    unsigned channels(unsigned* first) const;
    void update_irq();
    void write_csr(uint32_t v);
    const PeriphEnv* e_;
    uint8_t csr_ = 0, cr_ = 0;
    uint16_t data_[4] = {0, 0, 0, 0};
    uint64_t end_ = 0;
    bool running_ = false, line_ = false;
};

// ---------------------------------------------------------------------------------------------- ports
// Control registers 0xA4000100 (PACR) .. 0x116 (SCPCR), 16 bits, two bits per pin; data registers 0xA4000120 (PADR) ..
// 0x136 (SCPDR), 8 bits.  A data bit reads the output latch when its pin is configured as an output (01), otherwise the
// pin level from an input source registered for that bit, and the latch if there is none (the kernel, which
// programs the control registers, is not running in the harness).  Writes always go to the latch and then to on_write
// (also for pins not set as outputs, for the same reason).
class Ports {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    void map(RegBus& b);
    // The bits in `mask` of data register `key` (0xA4000124 = PCDR ...) read as fn() when the pin is not an output.
    void add_input(uint32_t key, uint8_t mask, std::function<uint8_t()> fn);
    std::function<void(uint32_t key, uint8_t value)> on_write;
    uint8_t latch(uint32_t key) const;
    uint16_t control(uint32_t key_of_cr) const;
    uint64_t writes = 0;
private:
    struct Port { uint16_t cr = 0; uint8_t dr = 0; std::vector<std::pair<uint8_t, std::function<uint8_t()>>> in; };
    Port p_[12];
    static int index_of_dr(uint32_t key) { return key >= 0xA4000120 && key <= 0xA4000136 && !(key & 1) ? int((key - 0xA4000120) / 2) : -1; }
    uint8_t read_dr(int i);
};

// ---------------------------------------------------------------------------------------------- BSC
// 0xFFFFFF60 BCR1, 62 BCR2, 64 WCR1, 66 WCR2, 68 MCR, 6A DCR, 6C PCR, 6E RTCSR, 70 RTCNT, 72 RTCOR, 74 RFCR, 50..5E
// MCSCR0..7, 0xFFFFD000.. SDMR (SDRAM mode set: a write to the address).  16 bits wide.  RTCSR / RTCNT / RTCOR / RFCR
// can only be written with 0xA5 / 0xA5 / 0xA5 / 0xA4 in the high byte [I]; the others are plain.  The refresh timer is
// modelled: RTCNT counts Pphi / (4, 16, 64, 256, 1024, 2048, 4096) [I] (CKS 001..111, 000 = stopped), compare match
// with RTCOR sets CMF, clears RTCNT and counts RFCR; RFCR passing 1024 (LMTS = 0) or 512 sets OVF.  RCMI / ROVI are
// requested while CMF&CMIE / OVF&OVIE.  The memory map itself does not depend on these registers.
class Bsc {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    explicit Bsc(const PeriphEnv* e) : e_(e) {}
    void map(RegBus& b);
    void advance();
    uint64_t next_event();
    uint64_t sdram_mode_writes = 0, bad_keys = 0, compare_matches = 0;
    uint16_t bcr1() const { return *bcr1_; }
    uint16_t bcr2() const { return *bcr2_; }
    uint16_t wcr1() const { return *wcr1_; }
    uint16_t wcr2() const { return *wcr2_; }
    uint16_t mcr() const { return *mcr_; }
private:
    uint64_t divisor() const;
    void sync();
    void update_irq();
    const PeriphEnv* e_;
    uint32_t *bcr1_ = nullptr, *bcr2_ = nullptr, *wcr1_ = nullptr, *wcr2_ = nullptr, *mcr_ = nullptr;
    uint8_t rtcsr_ = 0, rtcnt_ = 0, rtcor_ = 0;
    uint16_t rfcr_ = 0;
    uint64_t base_ = 0;
    bool line_[2] = {false, false};
};

// ---------------------------------------------------------------------------------------------- DMAC
// 0xA4000020 + 0x10 n: SAR, DAR, DMATCR (24 bits), CHCR (n = 0..3); DMAOR 0xA4000060 (16 bits).
// CHCR: DM 15:14, SM 13:12 (00 fixed, 01 increment, 10 decrement), RS 11:8, TS 4:3 [I] (byte, word, longword, 16 bytes),
// IE 2, TE 1 (cleared by writing 0), DE 0.  DMAOR: PR 9:8, AE 2 and NMIF 1 (cleared by writing 0), DME 0.
// Modelled: auto-request transfers (RS = 4) run to completion the moment DE and DME are both set (TE then rises and
// DEIn is requested if IE), and request(rs) moves one unit on every enabled channel whose RS matches, which is how a
// peripheral would pace a transfer.  Single-address mode (AM/AL), DREQ pins, burst timing, bus errors and the
// channel priority are not modelled.
class Dmac {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    explicit Dmac(const PeriphEnv* e) : e_(e) {}
    void map(RegBus& b);
    void request(unsigned rs);
    uint64_t units = 0, transfers_started = 0;
    uint32_t sar(int ch) const { return ch_[ch].sar; }
    uint32_t dar(int ch) const { return ch_[ch].dar; }
    uint32_t count(int ch) const { return ch_[ch].tcr; }
    uint32_t chcr(int ch) const { return ch_[ch].chcr; }
    uint16_t dmaor() const { return dmaor_; }
private:
    struct Ch { uint32_t sar = 0, dar = 0, tcr = 0, chcr = 0; };
    bool enabled(int ch) const { return (ch_[ch].chcr & 1) && (dmaor_ & 1) && !(ch_[ch].chcr & 2) && ch_[ch].tcr != 0; }
    void unit(int ch);
    void run(int ch);
    void kick();
    void update_irq(int ch);
    const PeriphEnv* e_;
    Ch ch_[4];
    uint16_t dmaor_ = 0;
    bool line_[4] = {false, false, false, false};
};

// ---------------------------------------------------------------------------------------------- everything
class Sh3Periph {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    explicit Sh3Periph(PeriphEnv env = {});
    Sh3Periph(const Sh3Periph&) = delete;
    Sh3Periph& operator=(const Sh3Periph&) = delete;
    PeriphEnv env;
    bool handles(uint32_t key) const { return bus_.handles(key); }
    uint32_t read(uint32_t key, unsigned size) { return bus_.read(key, size); }
    void write(uint32_t key, unsigned size, uint32_t v) { bus_.write(key, size, v); }
    void advance();                       // bring interrupt lines up to date at the current time
    uint64_t next_event();                // instruction count of the next time something needs advance(), or UINT64_MAX
    Tmu tmu{&env};
    Wdt wdt{&env};
    Rtc rtc{&env};
    Adc adc{&env};
    Ports ports;
    Bsc bsc{&env};
    Dmac dmac{&env};
    RegBus& regs() { return bus_; }
private:
    RegBus bus_;
};

}  // namespace rs7000lcd
