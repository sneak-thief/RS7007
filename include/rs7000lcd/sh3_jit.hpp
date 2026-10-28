// Block JIT for the SH-3 core: SH-3 code is translated, one straight-line block at a time, into x86-64 or arm64
// machine code (the arm64 emitter is src/sh3_jit_a64.inc).
//
// The design follows S-MU2000's SH-2 JIT (src/mame/cpu/sh2_jit.cpp, BSD-3-Clause, tarboh) and uses its assembler
// (third_party/s-mu2000/src/compat/x64asm.h):
//   * a block runs from its entry up to a branch, a page end or 64 instructions;
//   * frequent instructions are emitted as machine code, everything else calls the interpreter for that one
//     instruction (Sh3Jit::exec_one, i.e. Sh3Cpu::exec with its exception handling);
//   * guest state stays in Sh3Cpu (rbx = the CPU), memory goes through the bus's own fast-path page tables, so plain
//     RAM/ROM is read and written directly and every device access takes the interpreter's path.
// What the SH-3 / this emulator need on top of the S-MU2000 design:
//   * C++ exceptions (Sh3Fault) never unwind through generated code: a memory access whose fast path does not apply
//     (unaligned, P4, privilege, device, unresolved page) re-executes the whole instruction in the interpreter before
//     any register has been changed, and the helpers catch everything;
//   * the OS runs from SDRAM, so code pages are write-watched on the bus (Sh3Bus::watch_page): any store into a page
//     with translations drops them, also in the middle of a block (the block then returns at once);
//   * delay slots run natively with their branch when the slot instruction is native (S-MU2000 always interprets them);
//   * exits chain straight into the next translated block through a per-exit cache cell (S-MU2000's next_block stub);
//   * the instruction count is the emulator's clock (peripherals read it during accesses), so it is exact at every
//     helper call and exit; a block only runs if all of its instructions start before the run() budget ends, so
//     time slices end at exactly the same instruction as in the interpreter;
//   * interrupts are checked at block entry and after every helper (native instructions cannot change interrupt
//     acceptance: they touch neither the interrupt controller nor SR.IMASK/BL), which is equivalent to the
//     interpreter's check before every instruction.
// Only used with the MMU off, without bus logging, hooks or breakpoints; otherwise the interpreter runs.
#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <unordered_map>
#include <vector>

namespace rs7000lcd {

class Sh3Cpu;

class Sh3Jit {
public:
    explicit Sh3Jit(Sh3Cpu& cpu);
    ~Sh3Jit();
    Sh3Jit(const Sh3Jit&) = delete;
    Sh3Jit& operator=(const Sh3Jit&) = delete;

    static bool supported();                       // built for x86-64 or arm64
    // Run the translated block at the CPU's pc (translating it first if needed).  `end` is run()'s instruction
    // budget.  Returns false if nothing ran (the caller then interprets one instruction).
    bool run_block(uint64_t end);
    void flush();                                  // drop every translation
    void invalidate_page(uint32_t phys_page);      // drop the translations of one physical page

    struct Stats { uint64_t blocks = 0, entries = 0, chained = 0, insns_native = 0, insns_helper = 0, helper_calls = 0, invalidations = 0, flushes = 0, declined = 0, code_bytes = 0, hot_pages = 0; };
    const Stats& stats() const { return stats_; }

    // Called from generated code.  `remaining` = instructions of the block after this one; bit 31 set = this
    // instruction ends the block (a branch), so a changed pc is expected.
    static uint32_t exec_one(Sh3Cpu* c, uint32_t op, uint32_t at, uint32_t remaining) noexcept;
    // Called from generated code for register-only instructions that cannot fault, change control flow or touch the
    // SR bits a block watches (SHAD, SHLD, ADDC, SUBC, ...): the interpreter's own code, without exec_one's bookkeeping
    // and exit checks.
    static void exec_alu(Sh3Cpu* c, uint32_t op, uint32_t at) noexcept;
    // LDC Rm,SR / the SR load of RTE from generated code: sets SR; returns nonzero if the block must return to run()
    // (MD changed, or the interrupt mask or block bit changed while a request is pending), else goes on.
    static uint32_t set_sr_go_on(Sh3Cpu* c, uint32_t v) noexcept;
    // Block chaining: an exit's cache cell names the block that ran after it last time.
    struct Cell { void* body = nullptr; uint64_t gen = 0; uint32_t pc = 0; uint32_t n = 0; };
    static void* chain_lookup(Sh3Cpu* c, Cell* cell) noexcept;

private:
    struct Entry { void* code = nullptr; void* body = nullptr; uint32_t n_insns = 0; uint32_t page = 0; };
    void* compile(uint32_t pc, bool md, uint32_t* n_insns, void** body);
    bool must_exit(uint32_t expect_pc, uint32_t remaining, bool check_pc) const;
    Cell* new_cell();

    Sh3Cpu& c_;
    std::unordered_map<uint64_t, Entry> map_;                      // (pc << 1 | MD) -> block (code nullptr = declined)
    struct Fast { uint64_t key = ~uint64_t(0); const Entry* e = nullptr; };
    std::vector<Fast> fast_;                                       // direct-mapped front of map_
    std::unordered_map<uint32_t, std::vector<uint64_t>> page_keys_; // physical page -> keys translated from it
    uint8_t* buf_ = nullptr;
    size_t used_ = 0;
    uint64_t content_epoch_ = 0, table_epoch_ = 0;
    // state of the running block (read by must_exit)
    uint64_t end_ = 0, entry_gen_ = 0;
    uint32_t entry_sr_ = 0;
    bool dirty_ = false;                                           // translations were dropped while running
    bool usable_ = false;                                          // the bus allows native memory access
    std::exception_ptr pending_exc_;                               // non-SH exception caught in a helper, rethrown
    std::unordered_map<uint32_t, uint32_t> page_inval_;            // physical page -> times invalidated
    // offsets of the CPU fields generated code touches
    int o_r_ = 0, o_sr_ = 0, o_pc_ = 0, o_pr_ = 0, o_gbr_ = 0, o_mach_ = 0, o_macl_ = 0, o_count_ = 0, o_last_pc_ = 0,
        o_cur_pc_ = 0, o_cur_op_ = 0, o_branch_pc_ = 0, o_vbr_ = 0, o_ssr_ = 0, o_spc_ = 0, o_rother_ = 0;
    void* chain_stub_ = nullptr;                                   // arm64: the shared block-exit chaining routine
    friend struct JitEmitter;
    uint64_t chain_gen_ = 1;                                       // bumped when any translation is dropped
    std::vector<std::unique_ptr<Cell[]>> cells_;                   // chaining cells, 4096 per chunk
    size_t cells_used_ = 0;
    Stats stats_;
};

}  // namespace rs7000lcd
