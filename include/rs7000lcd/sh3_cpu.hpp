// SH-3 (SH7709S) CPU core.
//
// Instruction set: every SH-3 opcode (checked against a disassembler over all
// 65536 encodings), delay slots with slot-illegal detection, register banks,
// DIV1/MAC/DMUL, SHAD/SHLD, privilege checks.  No FPU (the part has none).
//
// System side:
//   * exceptions with the real vectors (VBR+0x100 general, +0x400 TLB miss,
//     +0x600 interrupts, 0xA0000000 reset): address errors, illegal and
//     slot-illegal instructions, TRAPA, TLB miss / protection / initial write;
//     SPC/SSR/EXPEVT/INTEVT/TRA/TEA/PTEH are updated as the hardware does.
//   * interrupts through Sh3Intc (IRL pins, on-chip sources, NMI), accepted at
//     instruction boundaries against SR.IMASK/BL; SLEEP waits for one.
//   * MMU: 4-way x 32-entry TLB, MMUCR/PTEH/PTEL/TTB/TEA, LDTLB, TLB address and
//     data arrays at 0xF2000000/0xF3000000.
//   * cache control register and the cache address/data arrays (storage only;
//     the cache itself is not simulated, every access goes to the bus).
//
// By default an exception vectors like the hardware.  set_exception_mode(Stop)
// turns synchronous exceptions into a stop with a message instead (the way the
// boot harness runs, so a missing kernel shows up as a clear stop rather than
// as a jump into empty memory).  Interrupts always vector.
#pragma once

#include <cstdint>
#include <memory>
#include <array>
#include <functional>
#include <string>
#include <unordered_map>

#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/sh3_intc.hpp"

namespace rs7000lcd { class StateIO; }
namespace rs7000lcd {

enum class StopReason { None, MaxInstructions, Sleep, Trapa, Illegal, Breakpoint, Halt, Exception };
enum class ExceptionMode { Vector, Stop };

// EXPEVT / INTEVT codes.
namespace sh3exc {
constexpr uint32_t PowerOnReset = 0x000, ManualReset = 0x020;
constexpr uint32_t TlbMissRead = 0x040, TlbMissWrite = 0x060, InitialPageWrite = 0x080;
constexpr uint32_t TlbProtRead = 0x0A0, TlbProtWrite = 0x0C0;
constexpr uint32_t AddrErrRead = 0x0E0, AddrErrWrite = 0x100;
constexpr uint32_t Trapa = 0x160, Illegal = 0x180, SlotIllegal = 0x1A0, Nmi = 0x1C0;
}  // namespace sh3exc

// Thrown inside the core by anything that raises a synchronous exception.
struct Sh3Fault {
    uint32_t code = 0;
    uint32_t addr = 0;
    bool has_addr = false;     // sets TEA
    bool tlb = false;          // also sets PTEH.VPN
    unsigned imm = 0;          // TRAPA operand
};

struct TlbEntry {
    uint32_t vpn = 0;          // virtual address bits [31:10]
    uint32_t ppn = 0;          // physical address bits [28:10]
    uint8_t asid = 0, pr = 0;
    bool v = false, sz4k = false, c = false, d = false, sh = false;
};

struct Sh3State {
    uint32_t r[16] = {};
    uint32_t rother[8] = {};     // the register bank R0-R7 that is not selected by SR.RB
    uint32_t pc = 0, pr = 0, gbr = 0, vbr = 0, ssr = 0, spc = 0, mach = 0, macl = 0;
    uint32_t sr = 0x400000F0;    // MD=1, IMASK=15
    // on-chip CPU-core registers (all in the 0xFFFFFFxx P4 window)
    uint32_t tra = 0, expevt = 0, intevt = 0, intevt2 = 0;
    uint32_t mmucr = 0, ccr = 0, pteh = 0, ptel = 0, ttb = 0, tea = 0;
};

class Sh3Jit;

class Sh3Cpu {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    explicit Sh3Cpu(Sh3Bus& bus);              // (out of line: Sh3Jit is incomplete here)
    ~Sh3Cpu();
    Sh3Cpu(const Sh3Cpu&) = delete;
    Sh3Cpu& operator=(const Sh3Cpu&) = delete;

    // Power-on (true) or manual reset: PC=0xA0000000, SR=MD|RB|BL|IMASK=15, VBR=0,
    // MMU and cache off, TLB invalidated.  General registers are left alone.
    void reset(bool power_on = true);
    void set_exception_mode(ExceptionMode m) { mode_ = m; }
    ExceptionMode exception_mode() const { return mode_; }

    Sh3Intc& intc() { return intc_; }
    bool sleeping() const { return sleeping_; }
    void wake() { sleeping_ = false; }          // leave SLEEP without an interrupt (debugger / tests)

    // MMU
    static constexpr uint32_t MMUCR_AT = 1, MMUCR_IX = 2, MMUCR_TF = 4, MMUCR_SV = 0x100;
    const TlbEntry& tlb(unsigned way, unsigned index) const { return tlb_[way & 3][index & 31]; }
    // Translate without side effects (debugger); false if it would fault.
    bool translate_debug(uint32_t va, bool write, uint32_t* pa);

    Sh3State& state() { return s_; }
    const Sh3State& state() const { return s_; }
    uint64_t instructions() const { return count_; }
    uint64_t interrupts_taken() const { return interrupts_; }   // interrupts accepted so far (src/fast_io.cpp's idle wait)
    // ---- JIT -----------------------------------------------------------------------------------------------------
    // Block translation to x86-64 or arm64 (src/sh3_jit.cpp; a port of S-MU2000's SH-2 JIT design).  On by default
    // where it is built (x86-64, arm64), unless the environment says RS7000_JIT=0.  Results are identical to the interpreter; it is
    // used only inside run() when no hooks or breakpoints are set and the MMU is off.
    void set_jit(bool on);
    bool jit_on() const { return jit_wanted_; }
    struct JitStats { uint64_t blocks = 0, entries = 0, chained = 0, insns_native = 0, insns_helper = 0, helper_calls = 0, invalidations = 0, flushes = 0, declined = 0, code_bytes = 0, hot_pages = 0; };
    JitStats jit_stats() const;
    // Bus wait states: the harness's clock is instructions() x 25 ns, so a stall of n adds n instruction slots of time
    // without executing anything (used for SWP30 write waits; run() returns once its budget is used up as usual).
    void stall(uint64_t n) { count_ += n; }
    // The instruction count the current run() stops at (step(): the current count, so nothing may be skipped).  The
    // harness cuts every run() at the next peripheral event, so time skipped up to here moves no interrupt.
    uint64_t run_end() const { return run_end_; }

    // Run until a stop condition.  A hook registered for the current PC runs
    // first and may return true to skip the instruction (it is expected to
    // have set the PC itself) - used to stub out things like timer waits.
    StopReason run(uint64_t max_instructions);
    StopReason step();

    // TRAPA handler (high-level emulation of kernel calls).  Return true if the
    // call was handled; execution then continues after the TRAPA.
    using TrapHandler = std::function<bool(Sh3Cpu&, unsigned imm)>;
    void set_trap_handler(TrapHandler h) { trap_ = std::move(h); }

    using Hook = std::function<bool(Sh3Cpu&)>;
    void add_hook(uint32_t pc, Hook h) { hooks_[pc] = std::move(h); }
    void add_breakpoint(uint32_t pc) { breaks_[pc] = true; }

    // Native routines: like a hook, but the JIT stays on.  The function runs when execution reaches `pc` (never from
    // the middle of a translated block: blocks end before such a pc and are never translated at it).  It returns
    // true if it did the work (and set the pc), false to let the code at `pc` run as usual.  Used for high-level
    // versions of the OS's own loops (src/fast_io.cpp); it costs no instructions.
    using Native = std::function<bool(Sh3Cpu&)>;
    void add_native(uint32_t pc, Native n) { natives_[pc] = std::move(n); native_filter_[(pc >> 1) & 1023] = true; natives_changed(); }
    void clear_natives() { natives_.clear(); native_filter_.fill(false); natives_changed(); }
    bool native_at(uint32_t pc) const { return native_filter_[(pc >> 1) & 1023] && natives_.count(pc); }
    void set_t_flag(bool v) { set_t(v); }

    std::string stop_message() const { return msg_; }
    uint32_t last_pc() const { return last_pc_; }

    // Convenience for hooks: behave like RTS (return to PR).
    void do_return() { s_.pc = s_.pr; }

    // register accessors (current bank)
    bool T() const { return s_.sr & 1; }

    uint8_t  rd8(uint32_t a)  { return bus_.read8(a); }
    uint16_t rd16(uint32_t a) { return bus_.read16(a); }
    uint32_t rd32(uint32_t a) { return bus_.read32(a); }
    void wr8(uint32_t a, uint8_t v)   { bus_.write8(a, v); }
    void wr16(uint32_t a, uint16_t v) { bus_.write16(a, v); }
    void wr32(uint32_t a, uint32_t v) { bus_.write32(a, v); }

private:
    friend class Sh3Jit;
    uint64_t interrupts_ = 0;
    std::unique_ptr<Sh3Jit> jit_;
    bool jit_wanted_ = default_jit();
    static bool default_jit();
    enum class Acc { Read, Write, Fetch };
    bool exec(uint16_t op, uint32_t pc);           // returns false on stop
    // memory access as the program sees it: alignment, privilege, MMU, core registers
    uint32_t xlate(uint32_t va, unsigned size, Acc acc);
    uint32_t tlb_translate(uint32_t va, Acc acc, bool dry, bool* ok);
    [[noreturn]] void fault_addr(uint32_t va, Acc acc);
    uint8_t  ld8(uint32_t va);
    uint16_t ld16(uint32_t va);
    uint32_t ld32(uint32_t va);
    void st8(uint32_t va, uint8_t v);
    void st16(uint32_t va, uint16_t v);
    void st32(uint32_t va, uint32_t v);
    // Instruction fetch: the cached-page hit is inline, everything else goes through fetch16_slow().
    uint16_t fetch16(uint32_t va) {
        // (va & ~0xFFE) keeps bit 0, so an odd va never matches a (page-aligned) tag and still takes xlate's address error.
        if ((va & ~0xFFEu) == fc_tag_ && fc_epoch_ == bus_.epoch() && fc_md_ == (s_.sr & (1u << 30)) && !(s_.mmucr & MMUCR_AT)) {
            const uint8_t* p = fc_ptr_ + (va & 0xFFF);
            return uint16_t((p[0] << 8) | p[1]);
        }
        return fetch16_slow(va);
    }
    uint16_t fetch16_slow(uint32_t va);
    bool core_access(uint32_t a, unsigned size, bool write, uint32_t* v);
    bool onchip_access(uint32_t a, unsigned size, bool write, uint32_t* v);
    void ldtlb();
    void take_exception(const Sh3Fault& f);
    bool accept_interrupt();
    void enter_vector(uint32_t spc, uint32_t offset);
    static bool slot_illegal(uint16_t op);
    void branch_delay(uint32_t target);
    void set_sr(uint32_t v);
    void set_t(bool v) { s_.sr = (s_.sr & ~1u) | (v ? 1u : 0u); }
    bool getbit(uint32_t m) const { return (s_.sr & m) != 0; }
    void setbit(uint32_t m, bool v) { s_.sr = v ? (s_.sr | m) : (s_.sr & ~m); }
    uint32_t& bank(int n);                         // Rn of the *other* bank
    void stop(StopReason r, const std::string& m) { reason_ = r; msg_ = m; }

    Sh3Bus& bus_;
    Sh3State s_;
    // Instruction-fetch page cache (MMU off only): the page of the last fetch, the privilege bit it was checked
    // under and the bus epoch it was taken in.  All three are compared on every fetch, so state changes made from
    // outside the core (state(), set_logger, new mappings) are seen at once.
    uint32_t fc_tag_ = 0xFFFFFFFFu;       // page address of the cached fetch page (0xFFFFFFFF = none)
    const uint8_t* fc_ptr_ = nullptr;
    uint32_t fc_md_ = 0;
    uint64_t fc_epoch_ = 0;
    uint64_t count_ = 0;
    uint64_t run_end_ = 0;
    uint32_t last_pc_ = 0;
    uint32_t branch_pc_ = 0;   // address of the branch whose delay slot is executing
    StopReason reason_ = StopReason::None;
    std::string msg_;
    bool in_delay_ = false;
    uint32_t cur_pc_ = 0;      // instruction being executed (for faults)
    uint16_t cur_op_ = 0;
    ExceptionMode mode_ = ExceptionMode::Vector;
    bool sleeping_ = false;
    Sh3Intc intc_;
    TlbEntry tlb_[4][32];
    unsigned rc_ = 0;          // LDTLB way round-robin counter
    std::unordered_map<uint32_t, uint32_t> cache_addr_, cache_data_;
    TrapHandler trap_;
    std::unordered_map<uint32_t, Hook> hooks_;
    std::unordered_map<uint32_t, bool> breaks_;
    std::unordered_map<uint32_t, Native> natives_;
    std::array<bool, 1024> native_filter_{};
    bool run_native(uint32_t pc);
    void natives_changed();
};

}  // namespace rs7000lcd
