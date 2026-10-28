// SH-3 block JIT (x86-64; arm64 in sh3_jit_a64.inc).  See include/rs7000lcd/sh3_jit.hpp for the design.
//
// Generated code, per block:
//   prologue   push rbx/r12/r13, sub rsp,32 (16-byte aligned, Windows shadow space), rbx = Sh3Cpu*,
//              r12 = bus read page table, r13 = bus write page table
//   body       per SH-3 instruction either native code (guest registers live in Sh3Cpu::s_, nothing is kept in host
//              registers across instructions) or a call of exec_one(cpu, op, pc, remaining) that runs the interpreter
//              for that one instruction and returns nonzero if the block must stop
//   exits      native exit: count_ += pending, pc/last_pc_/cur_pc_/cur_op_/branch_pc_ as the interpreter leaves them
//   stubs      out-of-line slow paths of native memory instructions: the whole instruction is run by exec_one
//
// count_ (the emulator's clock) is only advanced at helper calls and exits: "pending" counts the native instructions
// run since the last update.  It is exact whenever anything outside generated code can look at it.
#include "rs7000lcd/sh3_jit.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <cstdio>
#include <string>

#include "rs7000lcd/sh3_cpu.hpp"
#if defined(__linux__)
#include <unistd.h>
#endif

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
// iOS kills a process that jumps into generated code, so there the SH-3 is interpreted (RS7000_NO_JIT does the same).
#if (defined(__x86_64__) || defined(_M_X64) || defined(__aarch64__)) && !TARGET_OS_IPHONE && !defined(RS7000_NO_JIT)
#define RS7000_SH3_JIT 1
// The two S-MU2000 headers only need MAME's integer type names; their mamecompat.h is C++20, this library is C++17.
#include <cstdint>
#include <cstring>
#define S_MU2000_MAMECOMPAT_H
using u8 = std::uint8_t; using u16 = std::uint16_t; using u32 = std::uint32_t; using u64 = std::uint64_t;
using s8 = std::int8_t; using s16 = std::int16_t; using s32 = std::int32_t; using s64 = std::int64_t;
#include "exec_mem.h"
#if defined(__aarch64__)
#include "a64asm.h"
#else
#include "x64asm.h"
#endif
#endif

namespace rs7000lcd {

namespace {
constexpr uint32_t SR_T = 1u, SR_Q = 1u << 8, SR_M = 1u << 9, SR_MD = 1u << 30;
constexpr uint32_t kWatchSr = 0x700000F0u;          // MD | RB | BL | IMASK: what interrupt acceptance / translation use
constexpr size_t kBufSize = size_t(64) << 20;
constexpr unsigned kMaxInsns = 64;
constexpr size_t kFastSize = size_t(1) << 16;
constexpr uint32_t kHotPage = 64;                   // invalidations after which a page is left to the interpreter

inline int32_t sx8(uint32_t v) { return int32_t(int8_t(v)); }
inline int32_t sx12(uint32_t v) { return int32_t(v << 20) >> 20; }

// Instructions after which a block ends (control flow the block cannot follow, or SLEEP / TRAPA).
bool ends_block(uint16_t op) {
    switch (op >> 12) {
    case 0x0: return (op & 0xF0FF) == 0x0003 || (op & 0xF0FF) == 0x0023 || op == 0x000B || op == 0x002B || op == 0x001B;
    case 0x4: return (op & 0xFF) == 0x0B || (op & 0xFF) == 0x2B;
    case 0x8: { const unsigned n = (op >> 8) & 0xF; return n == 0x9 || n == 0xB; }   // BT / BF (BT/S, BF/S continue if not taken)
    case 0xA: case 0xB: return true;
    case 0xC: return ((op >> 8) & 0xF) == 0x3;                                       // TRAPA
    default: return false;
    }
}
}  // namespace

bool Sh3Jit::supported() {
#ifdef RS7000_SH3_JIT
    return true;
#else
    return false;
#endif
}

#ifdef RS7000_SH3_JIT

#if defined(__aarch64__)
#include "sh3_jit_a64.inc"
#else
using namespace x64asm;

// One block's code generator.
static unsigned dbg_off() { static unsigned v = [] { const char* e = std::getenv("RS7000_JIT_OFF"); return e ? unsigned(std::atoi(e)) : 0u; }(); return v; }
struct JitEmitter {
    Sh3Jit& j;
    bool md;
    assembler a;
    struct Stub { std::vector<size_t> from; size_t join = 0; unsigned pending = 0; uint16_t op = 0; uint32_t at = 0, remaining = 0; bool exit_after = false; };
    std::vector<Stub> stubs;
    std::vector<size_t> to_epilogue;                 // jumps to patch to the epilogue
    unsigned pending = 0;                            // native instructions not yet added to count_
    static constexpr int kFrame = 48;                // stack frame below the pushes: 32 shadow + 16 scratch
    static constexpr uint32_t kBranch = 0x80000000u; // exec_one: the instruction ends the block

    JitEmitter(Sh3Jit& jit, bool md_) : j(jit), md(md_) {}

    mem cpu(int off) const { return mem{RBX, NOREG, 1, off}; }
    mem R(unsigned n) const { return cpu(j.o_r_ + int(4 * (n & 15))); }
    mem SR() const { return cpu(j.o_sr_); }
    mem PC() const { return cpu(j.o_pc_); }
    mem PR() const { return cpu(j.o_pr_); }
    mem GBR() const { return cpu(j.o_gbr_); }
    mem MACH() const { return cpu(j.o_mach_); }
    mem MACL() const { return cpu(j.o_macl_); }
    mem COUNT() const { return cpu(j.o_count_); }
    mem VBR() const { return cpu(j.o_vbr_); }
    mem SSR() const { return cpu(j.o_ssr_); }
    mem SPC() const { return cpu(j.o_spc_); }
    mem BANK(unsigned k) const { return cpu(j.o_rother_ + int(4 * (k & 7))); }   // the register bank not selected by SR.RB
    mem TEMP() const { return mem{RSP, NOREG, 1, 32}; }
    mem TEMP2() const { return mem{RSP, NOREG, 1, 36}; }

    void add_count(uint32_t v) { if (v) { a.rm(0, true, {0x81}, 0, COUNT()); a.d32(v); } }
    void sub_count(uint32_t v) { if (v) { a.rm(0, true, {0x81}, 5, COUNT()); a.d32(v); } }
    void rol16(u8 r) { a.byte(0x66); if (r >= 8) a.byte(0x41); a.byte(0xC1); a.byte(u8(0xC0 | (r & 7))); a.byte(8); }
    void cmov(u8 cc, u8 d, u8 s) { a.rr(0, false, {0x0f, cc}, d, s); }      // cmovcc d, s
    void sar1_mem(const mem& m) { a.rm(0, false, {0xc1}, 7, m); a.byte(1); }
    void rol1_mem(const mem& m) { a.rm(0, false, {0xc1}, 0, m); a.byte(1); }
    void ror1_mem(const mem& m) { a.rm(0, false, {0xc1}, 1, m); a.byte(1); }
    void cmp_mem_imm(const mem& m, uint32_t v) { a.cmp32i_mem(m, v); }
    void sub1_mem(const mem& m) { a.sub32i_mem(m, 1); }
    // T = condition cc of the flags just set (setcc first: the and/or below change the flags)
    void set_t(u8 cc) { a.setcc(cc, RAX); a.movzx8(RAX, RAX); a.and32i_mem(SR(), ~SR_T); a.or32mr(SR(), RAX); }
    void mov_rr(unsigned n, unsigned m) { a.load32(RAX, R(m)); a.store32(R(n), RAX); }
    void mov_mm(const mem& d, const mem& s) { a.load32(RAX, s); a.store32(d, RAX); }
    void t_to_cf() { a.rm(0, false, {0x0f, 0xba}, 4, SR()); a.byte(0); }      // bt dword [sr], 0: CF = T
    // The interpreter's code for a register-only instruction (see Sh3Jit::exec_alu).
    bool alu_call(uint16_t op, uint32_t pc) {
        if (dbg_off() & 2) return false;
        a.mov64(ARG0, RBX);
        a.imm32(ARG1, op);
        a.imm32(ARG2, pc);
        a.call_abs(reinterpret_cast<void*>(&Sh3Jit::exec_alu));
        return true;
    }
    // DIV1 Rm,Rn.  With q = Rn bit 31 before the shift, M, and c = the carry / borrow of the add or subtract (subtract
    // when Q == M): Q' = q ^ c ^ M and T = !(q ^ c), the same as the interpreter's four cases.
    bool div1(unsigned n, unsigned m) {
        if (dbg_off() & 1) return false;
        a.load32(RAX, R(n));
        a.mov32(RDX, RAX); a.shr32(RDX, 31);                                  // q
        t_to_cf(); a.rr(0, false, {0xd1}, 2, RAX);                            // rcl eax,1: (Rn << 1) | T
        a.load32(RCX, SR()); a.and32i(RCX, SR_Q | SR_M);
        a.test32(RCX, RCX); const size_t s1 = a.jcc_fwd(0x84);               // Q == M == 0: subtract
        a.cmp32ri(RCX, SR_Q | SR_M); const size_t s2 = a.jcc_fwd(0x84);     // Q == M == 1: subtract
        a.add32rm(RAX, R(m)); a.setcc(0x92, RCX);
        const size_t j = a.jmp_fwd();
        a.patch_to(s1, a.code.size()); a.patch_to(s2, a.code.size());
        a.rm(0, false, {0x2b}, RAX, R(m)); a.setcc(0x92, RCX);              // sub eax,[Rm]
        a.patch_to(j, a.code.size());
        a.store32(R(n), RAX);
        a.movzx8(RCX, RCX); a.xor32(RDX, RCX);                                // q ^ c
        a.load32(RCX, SR()); a.shr32(RCX, 9); a.and32i(RCX, 1);              // M
        a.xor32(RCX, RDX); a.shl32(RCX, 8);                                   // Q'
        a.xor32ri(RDX, 1); a.or32(RCX, RDX);                                  // | T
        a.and32i_mem(SR(), ~(SR_Q | SR_T)); a.or32mr(SR(), RCX);
        return true;
    }

    // What the interpreter leaves in last_pc_/cur_pc_/cur_op_/branch_pc_ after the block's last instruction.
    struct Bk { uint32_t last_pc, cur_pc; uint16_t cur_op; uint32_t branch_pc; };
    void bookkeeping(const Bk& b) {
        a.store32i(cpu(j.o_last_pc_), b.last_pc);
        a.store32i(cpu(j.o_cur_pc_), b.cur_pc);
        a.store32i(cpu(j.o_branch_pc_), b.branch_pc);
        a.imm32(RAX, b.cur_op);
        a.store16(cpu(j.o_cur_op_), RAX);
    }
    // Block exit with count_ and pc up to date: go straight on to the next block if this exit's cell (or the block
    // map) has it and it fits the budget, else return to run() (after the bookkeeping, if any).
    void chain_exit(const Bk* bk) {
        Sh3Jit::Cell* cell = j.new_cell();
        a.imm64(RAX, uint64_t(uintptr_t(cell)));
        a.imm64(RCX, uint64_t(uintptr_t(&j.chain_gen_)));
        a.load64(RCX, mem{RCX});
        a.rm(0, true, {0x3b}, RCX, mem{RAX, NOREG, 1, 8});                // cmp rcx, [cell.gen]
        const size_t m1 = a.jcc_fwd(0x85);
        a.load32(RCX, PC());
        a.cmp32rm(RCX, mem{RAX, NOREG, 1, 16});                          // cmp ecx, [cell.pc]
        const size_t m2 = a.jcc_fwd(0x85);
        a.load32(RCX, mem{RAX, NOREG, 1, 20});                           // cell.n
        a.rm(0, true, {0x03}, RCX, COUNT());                             // + count_
        a.imm64(RDX, uint64_t(uintptr_t(&j.end_)));
        a.rm(0, true, {0x3b}, RCX, mem{RDX});                            // > end_ ?
        const size_t o1 = a.jcc_fwd(0x87);
        a.rm(0, false, {0xff}, 4, mem{RAX});                             // jmp [cell.body]
        const size_t miss = a.code.size();
        a.patch_to(m1, miss); a.patch_to(m2, miss);
        a.mov64(ARG0, RBX);
        a.mov64(ARG1, RAX);
        a.call_abs(reinterpret_cast<void*>(&Sh3Jit::chain_lookup));
        a.test64(RAX, RAX);
        const size_t o2 = a.jcc_fwd(0x84);
        a.rr(0, false, {0xff}, 4, RAX);                                  // jmp rax
        const size_t out = a.code.size();
        a.patch_to(o1, out); a.patch_to(o2, out);
        if (bk) bookkeeping(*bk);
        to_epilogue.push_back(a.jmp_fwd());
    }
    // Native exit after a native instruction: count_ caught up, pc set (constant), then chain.
    void exit_native(const Bk& bk, uint32_t next_pc) {
        add_count(pending);
        pending = 0;
        a.store32i(PC(), next_pc);
        chain_exit(&bk);
    }

    void call_helper(uint16_t op, uint32_t at, uint32_t remaining) {
        a.mov64(ARG0, RBX);
        a.imm32(ARG1, op);
        a.imm32(ARG2, at);
        a.imm32(ARG3, remaining);
        a.call_abs(reinterpret_cast<void*>(&Sh3Jit::exec_one));
    }

    // ---- memory -----------------------------------------------------------------------------------------------
    // EA in EDX.  Falls through with RCX = host address when the bus's fast path applies, else jumps to the stub.
    void ea_check(unsigned size, bool write, Stub& st) {
        if (size > 1) { a.test32ri(RDX, size - 1); st.from.push_back(a.jcc_fwd(0x85)); }    // unaligned: address error
        if (md) { a.cmp32ri(RDX, 0xE0000000u); st.from.push_back(a.jcc_fwd(0x83)); }        // P4: core registers / P4 bus
        else { a.test32(RDX, RDX); st.from.push_back(a.jcc_fwd(0x88)); }                    // user mode: P1-P4 fault
        a.mov32(RAX, RDX);
        a.and32i(RAX, 0x1FFFFFFFu);
        a.shr32(RAX, 12);
        a.load64(RCX, mem{write ? R13 : R12, RAX, 8, 0});
        a.test64(RCX, RCX);
        st.from.push_back(a.jcc_fwd(0x84));                                                   // device / unresolved / watched
        a.mov32(RAX, RDX);
        a.and32i(RAX, 0xFFF);
        a.add64(RCX, RAX);
    }
    void load(unsigned size, Stub& st) {                // -> EAX (sign-extended like every SH load)
        ea_check(size, false, st);
        if (size == 1) a.loads8_32(RAX, mem{RCX});
        else if (size == 2) { a.loadu16(RAX, mem{RCX}); rol16(RAX); a.movsx16(RAX, RAX); }
        else { a.load32(RAX, mem{RCX}); a.bswap32(RAX); }
    }
    void store(unsigned size, const mem& value, Stub& st) {
        ea_check(size, true, st);
        a.load32(RAX, value);
        if (size == 1) a.store8(mem{RCX}, RAX);
        else if (size == 2) { rol16(RAX); a.store16(mem{RCX}, RAX); }
        else { a.bswap32(RAX); a.store32(mem{RCX}, RAX); }
    }
    void ea_reg(unsigned m, int32_t disp = 0) { a.load32(RDX, R(m)); if (disp) a.add32ri(RDX, uint32_t(disp)); }
    void ea_r0(unsigned m) { a.load32(RDX, R(m)); a.add32rm(RDX, R(0)); }
    void ea_gbr(uint32_t disp) { a.load32(RDX, GBR()); if (disp) a.add32ri(RDX, disp); }

    // Emits instruction `op` natively.  Returns false (nothing emitted) if it has to run in the interpreter.
    // Memory instructions register a stub in `st` (st.from non-empty).
    bool native(uint16_t op, uint32_t pc, Stub& st) {
        const unsigned n = (op >> 8) & 0xF, m = (op >> 4) & 0xF, d4 = op & 0xF, d8 = op & 0xFF;
        auto sz = [](unsigned k) { return 1u << (k & 3); };      // 0,1,2 -> 1,2,4
        switch (op >> 12) {
        case 0x0:
            switch (d4) {
            case 0x2:
                if (m == 1) { a.load32(RAX, GBR()); a.store32(R(n), RAX); return true; }                     // STC GBR,Rn
                if (!md || (dbg_off() & 8)) return false;                                                  // (privileged)
                if (m & 8) { mov_mm(R(n), BANK(m)); return true; }                                         // STC Rm_BANK,Rn
                if (m == 0) { mov_mm(R(n), SR()); return true; }                                           // STC SR,Rn
                if (m == 2) { mov_mm(R(n), VBR()); return true; }
                if (m == 3) { mov_mm(R(n), SSR()); return true; }
                if (m == 4) { mov_mm(R(n), SPC()); return true; }
                return false;
            case 0x4: case 0x5: case 0x6: ea_r0(n); store(sz(d4 - 4), R(m), st); return true;               // MOV.x Rm,@(R0,Rn)
            case 0x7: a.load32(RAX, R(n)); a.load32(RCX, R(m)); a.imul32(RAX, RCX); a.store32(MACL(), RAX); return true;   // MUL.L
            case 0x8:
                if (op == 0x0008) { a.and32i_mem(SR(), ~SR_T); return true; }                              // CLRT
                if (op == 0x0018) { a.or32i_mem(SR(), SR_T); return true; }                                // SETT
                if (op == 0x0028) { a.store32i(MACH(), 0); a.store32i(MACL(), 0); return true; }           // CLRMAC
                if (op == 0x0048) { a.and32i_mem(SR(), ~2u); return true; }                                // CLRS
                if (op == 0x0058) { a.or32i_mem(SR(), 2u); return true; }                                  // SETS
                return false;
            case 0x9:
                if (op == 0x0009) return true;                                                             // NOP
                if (op == 0x0019) { a.and32i_mem(SR(), ~(SR_M | SR_Q | SR_T)); return true; }              // DIV0U
                if (m == 2) { a.load32(RAX, SR()); a.and32i(RAX, 1); a.store32(R(n), RAX); return true; }  // MOVT
                return false;
            case 0xA:
                if (m > 2) return false;
                a.load32(RAX, m == 0 ? MACH() : m == 1 ? MACL() : PR()); a.store32(R(n), RAX); return true;   // STS
            case 0xC: case 0xD: case 0xE: {                                                                // MOV.x @(R0,Rm),Rn
                ea_r0(m); load(sz(d4 - 0xC), st); a.store32(R(n), RAX); return true;
            }
            }
            return false;
        case 0x1: ea_reg(n, int32_t(d4 * 4)); store(4, R(m), st); return true;                              // MOV.L Rm,@(d,Rn)
        case 0x2:
            switch (d4) {
            case 0x0: case 0x1: case 0x2: ea_reg(n); store(sz(d4), R(m), st); return true;                  // MOV.x Rm,@Rn
            case 0x4: case 0x5: case 0x6: {                                                                // MOV.x Rm,@-Rn
                const unsigned s = sz(d4 - 4);
                ea_reg(n, -int32_t(s)); store(s, R(m), st); a.store32(R(n), RDX); return true;             // value read before the decrement
            }
            case 0x7: {                                                                                    // DIV0S
                if (dbg_off() & 1) return false;
                a.load32(RAX, R(n)); a.shr32(RAX, 31); a.shl32(RAX, 8);                                    // Q
                a.load32(RCX, R(m)); a.shr32(RCX, 31); a.shl32(RCX, 9); a.or32(RAX, RCX);                  // M
                a.load32(RCX, R(n)); a.load32(RDX, R(m)); a.xor32(RCX, RDX); a.shr32(RCX, 31); a.or32(RAX, RCX);   // T
                a.and32i_mem(SR(), ~(SR_M | SR_Q | SR_T)); a.or32mr(SR(), RAX);
                return true;
            }
            case 0xC: return alu_call(op, pc);                                                             // CMP/STR
            case 0x8: a.load32(RAX, R(n)); a.test32rm(RAX, R(m)); set_t(0x94); return true;                // TST
            case 0x9: a.load32(RAX, R(m)); a.and32mr(R(n), RAX); return true;
            case 0xA: a.load32(RAX, R(m)); a.xor32mr(R(n), RAX); return true;
            case 0xB: a.load32(RAX, R(m)); a.or32mr(R(n), RAX); return true;
            case 0xD: a.load32(RAX, R(m)); a.shl32(RAX, 16); a.load32(RCX, R(n)); a.shr32(RCX, 16); a.or32(RAX, RCX); a.store32(R(n), RAX); return true;   // XTRCT
            case 0xE: a.loadu16(RAX, R(n)); a.loadu16(RCX, R(m)); a.imul32(RAX, RCX); a.store32(MACL(), RAX); return true;          // MULU.W
            case 0xF: a.loads16_32(RAX, R(n)); a.loads16_32(RCX, R(m)); a.imul32(RAX, RCX); a.store32(MACL(), RAX); return true;    // MULS.W
            }
            return false;
        case 0x3: {
            u8 cc = 0;
            switch (d4) {
            case 0x0: cc = 0x94; break;    // CMP/EQ  sete
            case 0x2: cc = 0x93; break;    // CMP/HS  setae
            case 0x3: cc = 0x9D; break;    // CMP/GE  setge
            case 0x6: cc = 0x97; break;    // CMP/HI  seta
            case 0x7: cc = 0x9F; break;    // CMP/GT  setg
            case 0x8: a.load32(RAX, R(m)); a.sub32mr(R(n), RAX); return true;                               // SUB
            case 0xC: a.load32(RAX, R(m)); a.add32mr(R(n), RAX); return true;                               // ADD
            case 0x4: return n == m ? alu_call(op, pc) : div1(n, m);                                        // DIV1 (Rn,Rn: the shifted value is the divisor)
            case 0x5: case 0xA: case 0xB: case 0xD: case 0xE: case 0xF: return alu_call(op, pc);           // DMULU SUBC SUBV DMULS ADDC ADDV
            default: return false;
            }
            a.load32(RAX, R(n)); a.cmp32rm(RAX, R(m)); set_t(cc); return true;
        }
        case 0x4:
            if ((op & 0x80) && ((op & 0xF) == 0x7 || (op & 0xF) == 0x3 || (op & 0xF) == 0xE)) {           // banked LDC/STC
                if (!md || (dbg_off() & 16)) return false;
                if ((op & 0xF) == 0xE) { mov_mm(BANK(m), R(n)); return true; }                                // LDC Rm,Rn_BANK
                if ((op & 0xF) == 0x3) { ea_reg(n, -4); store(4, BANK(m), st); a.store32(R(n), RDX); return true; }   // STC.L Rn_BANK,@-Rm
                ea_reg(n); load(4, st); a.add32i_mem(R(n), 4); a.store32(BANK(m), RAX); return true;          // LDC.L @Rm+,Rn_BANK
            }
            if (d4 == 0xC || d4 == 0xD) return alu_call(op, pc);                                              // SHAD / SHLD
            switch (d8) {
            case 0x24: if (dbg_off() & 1) return false; t_to_cf(); a.rm(0, false, {0xd1}, 2, R(n)); set_t(0x92); return true;                // ROTCL
            case 0x25: if (dbg_off() & 1) return false; t_to_cf(); a.rm(0, false, {0xd1}, 3, R(n)); set_t(0x92); return true;                // ROTCR
            case 0x03: case 0x23: case 0x33: case 0x43: {                                                  // STC.L SR/VBR/SSR/SPC,@-Rn
                if (!md || (dbg_off() & 8)) return false;
                const mem src = d8 == 0x03 ? SR() : d8 == 0x23 ? VBR() : d8 == 0x33 ? SSR() : SPC();
                ea_reg(n, -4); store(4, src, st); a.store32(R(n), RDX); return true;
            }
            case 0x27: case 0x37: case 0x47: {                                                             // LDC.L @Rm+,VBR/SSR/SPC
                if (!md || (dbg_off() & 8)) return false;
                const mem dst = d8 == 0x27 ? VBR() : d8 == 0x37 ? SSR() : SPC();
                ea_reg(n); load(4, st); a.add32i_mem(R(n), 4); a.store32(dst, RAX); return true;
            }
            case 0x0E: return md && ldc_sr(n, pc, op);                                                     // LDC Rm,SR
            case 0x2E: case 0x3E: case 0x4E:                                                               // LDC Rm,VBR/SSR/SPC
                if (!md || (dbg_off() & 8)) return false;
                mov_mm(d8 == 0x2E ? VBR() : d8 == 0x3E ? SSR() : SPC(), R(n)); return true;
            case 0x00: case 0x20: a.shl32i_mem(R(n), 1); set_t(0x92); return true;                         // SHLL / SHAL  (T = CF)
            case 0x01: a.shr32i_mem(R(n), 1); set_t(0x92); return true;                                    // SHLR
            case 0x21: sar1_mem(R(n)); set_t(0x92); return true;                                           // SHAR
            case 0x04: rol1_mem(R(n)); set_t(0x92); return true;                                           // ROTL
            case 0x05: ror1_mem(R(n)); set_t(0x92); return true;                                           // ROTR
            case 0x08: a.shl32i_mem(R(n), 2); return true;
            case 0x18: a.shl32i_mem(R(n), 8); return true;
            case 0x28: a.shl32i_mem(R(n), 16); return true;
            case 0x09: a.shr32i_mem(R(n), 2); return true;
            case 0x19: a.shr32i_mem(R(n), 8); return true;
            case 0x29: a.shr32i_mem(R(n), 16); return true;
            case 0x10: sub1_mem(R(n)); set_t(0x94); return true;                                           // DT
            case 0x11: cmp_mem_imm(R(n), 0); set_t(0x9D); return true;                                     // CMP/PZ
            case 0x15: cmp_mem_imm(R(n), 0); set_t(0x9F); return true;                                     // CMP/PL
            case 0x0A: a.load32(RAX, R(n)); a.store32(MACH(), RAX); return true;                           // LDS Rm,MACH
            case 0x1A: a.load32(RAX, R(n)); a.store32(MACL(), RAX); return true;
            case 0x2A: a.load32(RAX, R(n)); a.store32(PR(), RAX); return true;
            case 0x1E: a.load32(RAX, R(n)); a.store32(GBR(), RAX); return true;                            // LDC Rm,GBR
            case 0x02: case 0x12: case 0x22: case 0x13: {                                                  // STS.L / STC.L GBR  x,@-Rn
                const mem src = d8 == 0x02 ? MACH() : d8 == 0x12 ? MACL() : d8 == 0x22 ? PR() : GBR();
                ea_reg(n, -4); store(4, src, st); a.store32(R(n), RDX); return true;
            }
            case 0x06: case 0x16: case 0x26: case 0x17: {                                                  // LDS.L / LDC.L GBR  @Rm+,x
                const mem dst = d8 == 0x06 ? MACH() : d8 == 0x16 ? MACL() : d8 == 0x26 ? PR() : GBR();
                ea_reg(n); load(4, st); a.add32i_mem(R(n), 4); a.store32(dst, RAX); return true;
            }
            }
            return false;
        case 0x5: ea_reg(m, int32_t(d4 * 4)); load(4, st); a.store32(R(n), RAX); return true;               // MOV.L @(d,Rm),Rn
        case 0x6:
            switch (d4) {
            case 0x0: case 0x1: case 0x2: ea_reg(m); load(sz(d4), st); a.store32(R(n), RAX); return true;  // MOV.x @Rm,Rn
            case 0x3: if (n != m) mov_rr(n, m); return true;                                               // MOV Rm,Rn
            case 0x4: case 0x5: case 0x6: {                                                                // MOV.x @Rm+,Rn
                const unsigned s = sz(d4 - 4);
                ea_reg(m); load(s, st);
                if (n != m) a.add32i_mem(R(m), s);
                a.store32(R(n), RAX);
                return true;
            }
            case 0x7: a.load32(RAX, R(m)); a.not32(RAX); a.store32(R(n), RAX); return true;                 // NOT
            case 0xA: return alu_call(op, pc);                                                             // NEGC
            case 0x8: a.load32(RAX, R(m)); rol16(RAX); a.store32(R(n), RAX); return true;                   // SWAP.B
            case 0x9: a.load32(RAX, R(m)); a.rol32(RAX, 16); a.store32(R(n), RAX); return true;             // SWAP.W
            case 0xB: a.load32(RAX, R(m)); a.neg32(RAX); a.store32(R(n), RAX); return true;                 // NEG
            case 0xC: a.loadu8(RAX, R(m)); a.store32(R(n), RAX); return true;                               // EXTU.B
            case 0xD: a.loadu16(RAX, R(m)); a.store32(R(n), RAX); return true;                              // EXTU.W
            case 0xE: a.loads8_32(RAX, R(m)); a.store32(R(n), RAX); return true;                            // EXTS.B
            case 0xF: a.loads16_32(RAX, R(m)); a.store32(R(n), RAX); return true;                           // EXTS.W
            }
            return false;
        case 0x7: a.add32i_mem(R(n), uint32_t(sx8(d8))); return true;                                       // ADD #imm,Rn
        case 0x8:
            switch (n) {
            case 0x0: ea_reg(m, int32_t(d4)); store(1, R(0), st); return true;                              // MOV.B R0,@(d,Rn)
            case 0x1: ea_reg(m, int32_t(d4 * 2)); store(2, R(0), st); return true;
            case 0x4: ea_reg(m, int32_t(d4)); load(1, st); a.store32(R(0), RAX); return true;               // MOV.B @(d,Rm),R0
            case 0x5: ea_reg(m, int32_t(d4 * 2)); load(2, st); a.store32(R(0), RAX); return true;
            case 0x8: cmp_mem_imm(R(0), uint32_t(sx8(d8))); set_t(0x94); return true;                       // CMP/EQ #imm,R0
            }
            return false;
        case 0x9: a.imm32(RDX, pc + 4 + d8 * 2); load(2, st); a.store32(R(n), RAX); return true;            // MOV.W @(d,PC),Rn
        case 0xC:
            switch (n) {
            case 0x0: ea_gbr(d8); store(1, R(0), st); return true;
            case 0x1: ea_gbr(d8 * 2); store(2, R(0), st); return true;
            case 0x2: ea_gbr(d8 * 4); store(4, R(0), st); return true;
            case 0x4: ea_gbr(d8); load(1, st); a.store32(R(0), RAX); return true;
            case 0x5: ea_gbr(d8 * 2); load(2, st); a.store32(R(0), RAX); return true;
            case 0x6: ea_gbr(d8 * 4); load(4, st); a.store32(R(0), RAX); return true;
            case 0x7: a.store32i(R(0), ((pc + 4) & ~3u) + d8 * 4); return true;                              // MOVA
            case 0x8: a.test32i_mem(R(0), d8); set_t(0x94); return true;                                    // TST #imm,R0
            case 0x9: a.and32i_mem(R(0), d8); return true;
            case 0xA: a.xor32i_mem(R(0), d8); return true;
            case 0xB: a.or32i_mem(R(0), d8); return true;
            }
            return false;
        case 0xD: a.imm32(RDX, ((pc + 4) & ~3u) + d8 * 4); load(4, st); a.store32(R(n), RAX); return true;  // MOV.L @(d,PC),Rn
        case 0xE: a.store32i(R(n), uint32_t(sx8(d8))); return true;                                         // MOV #imm,Rn
        }
        return false;
    }

    // BT / BF: native, ends the block (both outcomes chain).
    void cond_branch(uint16_t op, uint32_t at) {
        const bool bt = ((op >> 8) & 0xF) == 0x9;
        add_count(pending + 1);
        pending = 0;
        const Bk bk{at, at, op, at};
        a.test32i_mem(SR(), SR_T);
        const size_t other = a.jcc_fwd(bt ? 0x84 : 0x85);              // BT: T clear -> fall through; BF: T set
        a.store32i(PC(), at + 4 + uint32_t(sx8(op & 0xFF)) * 2);
        chain_exit(&bk);
        a.patch_to(other, a.code.size());
        a.store32i(PC(), at + 2);
        chain_exit(&bk);
    }

    // LDC Rm,SR: set it through Sh3Jit::set_sr_go_on; the block goes on unless that says to return to run().
    bool ldc_sr(unsigned n, uint32_t at, uint16_t op) {
        if (dbg_off() & 32) return false;
        a.mov64(ARG0, RBX);
        a.load32(ARG1, R(n));
        a.call_abs(reinterpret_cast<void*>(&Sh3Jit::set_sr_go_on));
        a.test32(RAX, RAX);
        const size_t go_on = a.jcc_fwd(0x84);
        add_count(pending + 1);
        a.store32i(PC(), at + 2);
        bookkeeping(Bk{at, at, op, at});
        to_epilogue.push_back(a.jmp_fwd());
        a.patch_to(go_on, a.code.size());
        return true;
    }

    // RTE with a native delay slot: SPC and SSR are taken before the slot, SR is set after it (Sh3Cpu::exec).  Then
    // to run() if Sh3Jit::set_sr_go_on says so (an interrupt may be accepted now), else chained.
    bool rte(uint32_t at, uint16_t slot) {
        if (dbg_off() & 32) return false;
        const size_t mark = a.code.size();
        a.load32(RAX, SPC()); a.store32(TEMP(), RAX);
        a.load32(RAX, SSR()); a.store32(TEMP2(), RAX);
        Stub st;
        st.pending = pending; st.op = 0x002B; st.at = at; st.remaining = kBranch; st.exit_after = true;
        if (!native(slot, at + 2, st)) { a.code.resize(mark); return false; }
        if (!st.from.empty()) stubs.push_back(std::move(st));
        add_count(pending + 2);
        pending = 0;
        a.load32(RAX, TEMP()); a.store32(PC(), RAX);
        a.mov64(ARG0, RBX);
        a.load32(ARG1, TEMP2());
        a.call_abs(reinterpret_cast<void*>(&Sh3Jit::set_sr_go_on));
        const Bk bk{at, at + 2, slot, at};
        a.test32(RAX, RAX);
        const size_t go_on = a.jcc_fwd(0x84);
        bookkeeping(bk);
        to_epilogue.push_back(a.jmp_fwd());
        a.patch_to(go_on, a.code.size());
        chain_exit(&bk);
        return true;
    }

    // BT/S, BF/S with a native delay slot.  Taken: the slot runs, then the block exits to the target.  Not taken: the
    // block goes on, and the slot is the next instruction as usual.  The condition is T before the slot (the slot may
    // change it).  A slow memory access in the slot re-runs the branch in the interpreter, as in branch().  Returns false
    // (nothing emitted) if the slot is not native.
    bool cond_branch_delayed(uint16_t op, uint32_t at, uint16_t slot) {
        if (dbg_off() & 4) return false;
        const size_t mark = a.code.size();
        const bool bt = ((op >> 8) & 0xF) == 0xD;
        a.test32i_mem(SR(), SR_T);
        const size_t not_taken = a.jcc_fwd(bt ? 0x84 : 0x85);
        Stub st;
        st.pending = pending; st.op = op; st.at = at; st.remaining = kBranch; st.exit_after = true;
        if (!native(slot, at + 2, st)) { a.code.resize(mark); return false; }
        if (!st.from.empty()) stubs.push_back(std::move(st));
        add_count(pending + 2);                                          // the branch and its slot
        a.store32i(PC(), at + 4 + uint32_t(sx8(op & 0xFF)) * 2);
        const Bk bk{at, at + 2, slot, at};
        chain_exit(&bk);
        a.patch_to(not_taken, a.code.size());
        ++pending;                                                       // (not taken: the branch, then on)
        return true;
    }

    // BRA, BSR, BRAF, BSRF, JMP, JSR, RTS with a native delay slot.  The target is taken before the slot runs (the
    // slot may change its register), PR is written before it (the slot may store it), as in Sh3Cpu::exec.  A slow
    // memory access in the slot re-runs the branch with its slot in the interpreter (nothing has changed that the
    // branch reads).  Returns false (nothing emitted) if the slot is not native.
    bool branch(uint16_t op, uint32_t at, uint16_t slot) {
        const size_t mark = a.code.size();
        const unsigned n = (op >> 8) & 0xF;
        bool dynamic = true, link = false;
        uint32_t target = 0;
        switch (op >> 12) {
        case 0xA: dynamic = false; target = at + 4 + uint32_t(sx12(op & 0xFFF)) * 2; break;               // BRA
        case 0xB: dynamic = false; link = true; target = at + 4 + uint32_t(sx12(op & 0xFFF)) * 2; break;  // BSR
        case 0x0:
            if (op == 0x000B) { a.load32(RAX, PR()); break; }                                             // RTS
            a.load32(RAX, R(n)); a.add32ri(RAX, at + 4); link = (op & 0xFF) == 0x03; break;             // BSRF / BRAF
        case 0x4: a.load32(RAX, R(n)); link = (op & 0xFF) == 0x0B; break;                                 // JSR / JMP
        default: return false;
        }
        if (dynamic) a.store32(TEMP(), RAX);
        if (link) a.store32i(PR(), at + 4);
        Stub st;
        st.pending = pending; st.op = op; st.at = at; st.remaining = kBranch; st.exit_after = true;
        if (!native(slot, at + 2, st)) { a.code.resize(mark); return false; }
        if (!st.from.empty()) stubs.push_back(std::move(st));
        add_count(pending + 2);                                          // the branch and its slot
        pending = 0;
        if (dynamic) { a.load32(RAX, TEMP()); a.store32(PC(), RAX); }
        else a.store32i(PC(), target);
        const Bk bk{at, at + 2, slot, at};
        chain_exit(&bk);
        return true;
    }
};

#endif  // x86-64 emitter

Sh3Jit::Sh3Jit(Sh3Cpu& cpu) : c_(cpu) {
    auto off = [&](const void* p) { return int(reinterpret_cast<const char*>(p) - reinterpret_cast<const char*>(&c_)); };
    o_r_ = off(&c_.s_.r[0]); o_sr_ = off(&c_.s_.sr); o_pc_ = off(&c_.s_.pc); o_pr_ = off(&c_.s_.pr);
    o_gbr_ = off(&c_.s_.gbr); o_mach_ = off(&c_.s_.mach); o_macl_ = off(&c_.s_.macl); o_count_ = off(&c_.count_);
    o_rother_ = off(&c_.s_.rother[0]); o_vbr_ = off(&c_.s_.vbr); o_ssr_ = off(&c_.s_.ssr); o_spc_ = off(&c_.s_.spc);
    o_last_pc_ = off(&c_.last_pc_); o_cur_pc_ = off(&c_.cur_pc_); o_cur_op_ = off(&c_.cur_op_); o_branch_pc_ = off(&c_.branch_pc_);
    o_vbr_ = off(&c_.s_.vbr); o_ssr_ = off(&c_.s_.ssr); o_spc_ = off(&c_.s_.spc); o_rother_ = off(&c_.s_.rother[0]);
    fast_.assign(kFastSize, Fast{});
    buf_ = static_cast<uint8_t*>(exec_mem::alloc_rwx(kBufSize));
    c_.bus_.code_write_hook = [this](uint32_t page) { invalidate_page(page); };
}

Sh3Jit::~Sh3Jit() {
    for (auto& kv : page_keys_) c_.bus_.unwatch_page(kv.first);
    c_.bus_.code_write_hook = nullptr;
    if (buf_) exec_mem::free_mem(buf_, kBufSize);
}

void Sh3Jit::flush() {
    if (!map_.empty()) ++stats_.flushes;
    for (auto& kv : page_keys_) c_.bus_.unwatch_page(kv.first);
    page_keys_.clear();
    map_.clear();
    std::fill(fast_.begin(), fast_.end(), Fast{});
    used_ = 0;
    chain_stub_ = nullptr;
    cells_used_ = 0;
    ++chain_gen_;
    dirty_ = true;
}

void Sh3Jit::invalidate_page(uint32_t page) {
    auto it = page_keys_.find(page);
    if (it != page_keys_.end()) {
        for (uint64_t key : it->second) {
            map_.erase(key);
            Fast& f = fast_[(key >> 2) & (kFastSize - 1)];
            if (f.key == key) f = Fast{};
        }
        page_keys_.erase(it);
        if (++page_inval_[page] == kHotPage) ++stats_.hot_pages;
    }
    ++chain_gen_;                                                    // every chaining cell may name a dropped block
    c_.bus_.unwatch_page(page);
    dirty_ = true;
    ++stats_.invalidations;
}

Sh3Jit::Cell* Sh3Jit::new_cell() {
    constexpr size_t kChunk = 4096;
    if (cells_used_ / kChunk >= cells_.size()) cells_.emplace_back(new Cell[kChunk]);
    Cell* c = &cells_[cells_used_ / kChunk][cells_used_ % kChunk];
    *c = Cell{};
    ++cells_used_;
    return c;
}

#if !defined(__aarch64__)
void* Sh3Jit::compile(uint32_t pc, bool md, uint32_t* n_insns, void** body) {
    *n_insns = 0;
    *body = nullptr;
    if (!buf_ || pc >= 0xE0000000u || (!md && pc >= 0x80000000u)) return nullptr;
    const uint8_t* page = c_.bus_.page_for_fetch(pc);
    if (!page) return nullptr;
    const uint32_t ppage = (pc & 0x1FFFFFFFu) >> 12;
    {
        auto hp = page_inval_.find(ppage);
        if (hp != page_inval_.end() && hp->second >= kHotPage) return nullptr;
    }
    auto fetch = [&](uint32_t at) { return uint16_t((page[at & 0xFFF] << 8) | page[(at & 0xFFF) + 1]); };
    std::vector<uint16_t> ops;
    for (uint32_t at = pc; (at & ~0xFFFu) == (pc & ~0xFFFu) && ops.size() < kMaxInsns; at += 2) {
        if (at != pc && c_.native_at(at)) break;                                // a native routine starts here: the block ends before it
        const uint16_t op = fetch(at);
        ops.push_back(op);
        if (ends_block(op)) break;
    }
    const uint32_t n = uint32_t(ops.size());
    const size_t cells_mark = cells_used_;

    JitEmitter e(*this, md);
    assembler& a = e.a;
    a.push(RBX); a.push(R12); a.push(R13);
    a.subrsp(JitEmitter::kFrame);
    a.mov64(RBX, ARG0); a.mov64(R12, ARG1); a.mov64(R13, ARG2);
    const size_t body_off = a.code.size();                            // chained blocks jump here

    bool exited = false, last_native = false;
    uint32_t n_native = 0;
    for (uint32_t i = 0; i < n && !exited; ++i) {
        const uint16_t op = ops[i];
        const uint32_t at = pc + 2 * i, remaining = n - 1 - i;
        const unsigned top = op >> 12, sub = (op >> 8) & 0xF;
        if (top == 0x8 && (sub == 0x9 || sub == 0xB)) {            // BT / BF
            e.cond_branch(op, at);
            ++n_native;
            exited = true;
            break;
        }
        if (top == 0x8 && (sub == 0xD || sub == 0xF) && ((at + 2) & 0xFFF) != 0 && !c_.native_at(at + 2)) {   // BT/S / BF/S
            const uint16_t slot = fetch(at + 2);
            if (!Sh3Cpu::slot_illegal(slot) && e.cond_branch_delayed(op, at, slot)) { ++n_native; last_native = true; continue; }
        }
        if (op == 0x002B && md && ((at + 2) & 0xFFF) != 0 && !c_.native_at(at + 2)) {                  // RTE
            const uint16_t slot = fetch(at + 2);
            if (!Sh3Cpu::slot_illegal(slot) && e.rte(at, slot)) { n_native += 2; exited = true; break; }
        }
        if (ends_block(op) && op != 0x002B && op != 0x001B && top != 0xC && ((at + 2) & 0xFFF) != 0) {   // branch, slot in this page
            const uint16_t slot = fetch(at + 2);
            if (!Sh3Cpu::slot_illegal(slot) && e.branch(op, at, slot)) { n_native += 2; exited = true; break; }
        }
        JitEmitter::Stub st;
        st.pending = e.pending; st.op = op; st.at = at; st.remaining = remaining;
        const size_t mark = a.code.size();
        if (e.native(op, at, st)) {
            if (!st.from.empty()) { st.join = a.code.size(); e.stubs.push_back(std::move(st)); }
            ++e.pending;
            ++n_native;
            last_native = true;
            continue;
        }
        a.code.resize(mark);                                         // (native() emits nothing when it declines)
        e.add_count(e.pending);
        e.pending = 0;
        last_native = false;
        if (ends_block(op)) {                                        // branch / RTE / SLEEP / TRAPA in the interpreter
            e.call_helper(op, at, JitEmitter::kBranch);
            a.test32(RAX, RAX);
            e.to_epilogue.push_back(a.jcc_fwd(0x85));
            e.chain_exit(nullptr);                                   // the helper did the bookkeeping
            exited = true;
            break;
        }
        e.call_helper(op, at, remaining);
        a.test32(RAX, RAX);
        e.to_epilogue.push_back(a.jcc_fwd(0x85));
    }
    if (!exited) {                                                   // fell off the end (page end / length limit)
        const uint32_t last = pc + 2 * (n - 1);
        if (last_native) e.exit_native(JitEmitter::Bk{last, last, ops[n - 1], last}, last + 2);
        else e.chain_exit(nullptr);                                  // the helper left everything in place
    }
    const size_t epilogue = a.code.size();
    a.addrsp(JitEmitter::kFrame);
    a.pop(R13); a.pop(R12); a.pop(RBX);
    a.ret();
    for (auto& st : e.stubs) {
        const size_t here = a.code.size();
        for (size_t f : st.from) a.patch_to(f, here);
        e.add_count(st.pending);
        e.call_helper(st.op, st.at, st.remaining);
        if (st.exit_after) { e.to_epilogue.push_back(a.jmp_fwd()); continue; }
        a.test32(RAX, RAX);
        e.to_epilogue.push_back(a.jcc_fwd(0x85));
        e.sub_count(st.pending + 1);                                 // back to "pending = st.pending + 1" at the join
        a.patch_to(a.jmp_fwd(), st.join);
    }
    for (size_t f : e.to_epilogue) a.patch_to(f, epilogue);

    const size_t size = (a.code.size() + 15) & ~size_t(15);
    if (used_ + size > kBufSize) { cells_used_ = cells_mark; *n_insns = ~0u; return nullptr; }   // full: flush, retry
    uint8_t* dst = buf_ + used_;
    exec_mem::copy_code(dst, a.code.data(), a.code.size());
    used_ += size;
    stats_.code_bytes += a.code.size();
    stats_.insns_native += n_native;
    stats_.insns_helper += n - std::min(n, n_native);
    *n_insns = n;
    *body = dst + body_off;
#if defined(__linux__)
    // RS7000_PERF_MAP=1: name each block for Linux perf (/tmp/perf-PID.map), so a profile shows its SH-3 address
    static FILE* perf_map = [] {
        const char* env = std::getenv("RS7000_PERF_MAP");
        if (!env || !*env || *env == '0') return static_cast<FILE*>(nullptr);
        char name[64];
        std::snprintf(name, sizeof name, "/tmp/perf-%d.map", int(::getpid()));
        return std::fopen(name, "w");
    }();
    if (perf_map) { std::fprintf(perf_map, "%llx %zx sh3_%08X_n%u\n", (unsigned long long)(uintptr_t)dst, a.code.size(), pc, n); std::fflush(perf_map); }
#endif
    return dst;
}

#endif  // x86-64 compile

bool Sh3Jit::must_exit(uint32_t expect_pc, uint32_t remaining, bool check_pc) const {
    const Sh3Cpu& c = c_;
    return c.reason_ != StopReason::None || c.sleeping_ || (check_pc && c.s_.pc != expect_pc) || dirty_ || pending_exc_ ||
           c.intc_.generation() != entry_gen_ || (c.s_.sr & kWatchSr) != entry_sr_ || (c.s_.mmucr & Sh3Cpu::MMUCR_AT) ||
           c.count_ + remaining > end_ || c.bus_.content_epoch() != content_epoch_ ||
           c.bus_.table_epoch() != table_epoch_ || c.bus_.has_logger();
}

uint32_t Sh3Jit::exec_one(Sh3Cpu* c, uint32_t op, uint32_t at, uint32_t remaining) noexcept {
    Sh3Jit* j = c->jit_.get();
    try {
        c->last_pc_ = at;
        c->cur_pc_ = at;
        c->cur_op_ = uint16_t(op);
        c->s_.pc = at + 2;
        ++c->count_;
        try {
            c->exec(uint16_t(op), at);
        } catch (const Sh3Fault& f) {
            c->take_exception(f);
        }
    } catch (...) {
        j->pending_exc_ = std::current_exception();
        return 1;
    }
    ++j->stats_.helper_calls;
    // An SR write (LDC SR, RTE, exception entry) or an INTC change only has to end the block when an interrupt could
    // now be accepted, or when the privilege mode changed (blocks are translated per mode).  With nothing pending, a
    // new IMASK / BL / RB is harmless here (RB: the helper call already dropped any cached register), so the watch is
    // re-armed and the block goes on -- or chains, for a branch.  The RS7000 kernel writes SR ~100 000 times a second
    // of unit time; each used to return to run().
    if (!c->intc_.any() && !((c->s_.sr ^ j->entry_sr_) & SR_MD)) {
        j->entry_sr_ = c->s_.sr & kWatchSr;
        j->entry_gen_ = c->intc_.generation();
    }
    const bool branch = (remaining & JitEmitter::kBranch) != 0;
    return j->must_exit(at + 2, branch ? 0 : remaining, !branch) ? 1 : 0;
}

void Sh3Jit::exec_alu(Sh3Cpu* c, uint32_t op, uint32_t at) noexcept {
    c->exec(uint16_t(op), at);                       // (only instructions that cannot throw: see JitEmitter::native)
}

// The interpreter checks for an interrupt before every instruction (Sh3Cpu::run).  After an SR change the block may
// go on only if that check would find nothing to do: the bits it reads are unchanged, or no request is pending at
// all.  A change of MD always returns to run(), since blocks are translated per mode.
uint32_t Sh3Jit::set_sr_go_on(Sh3Cpu* c, uint32_t v) noexcept {
    Sh3Jit* j = c->jit_.get();
    const uint32_t old = c->s_.sr;
    c->set_sr(v);
    const uint32_t now = c->s_.sr;
    ++j->stats_.helper_calls;
    if (((old ^ now) & kWatchSr) == 0) return 0;
    if (((old ^ now) & SR_MD) || c->intc_.any()) return 1;
    j->entry_sr_ = now & kWatchSr;
    return 0;
}

// The block to chain to at an exit (pc already stored): only blocks already translated, and only if they fit the
// budget.  Everything else a run_block() entry checks cannot have changed since the running chain was entered
// (any change goes through a helper, and the helper then makes the block return).
void* Sh3Jit::chain_lookup(Sh3Cpu* c, Cell* cell) noexcept {
    Sh3Jit* j = c->jit_.get();
    const uint32_t pc = c->s_.pc;
    if (pc & 1) return nullptr;
    const bool md = (c->s_.sr & SR_MD) != 0;
    const uint64_t key = (uint64_t(pc) << 1) | (md ? 1 : 0);
    Fast& f = j->fast_[(pc >> 1) & (kFastSize - 1)];
    const Entry* e;
    if (f.key == key) e = f.e;
    else {
        auto it = j->map_.find(key);
        if (it == j->map_.end()) return nullptr;
        f.key = key;
        f.e = &it->second;
        e = f.e;
    }
    if (!e->code) return nullptr;
    cell->body = e->body; cell->gen = j->chain_gen_; cell->pc = pc; cell->n = e->n_insns;
    if (c->count_ + e->n_insns > j->end_) return nullptr;
    ++j->stats_.chained;
    return e->body;
}

bool Sh3Jit::run_block(uint64_t end) {
    Sh3Cpu& c = c_;
    Sh3Bus& bus = c.bus_;
    if ((c.s_.mmucr & Sh3Cpu::MMUCR_AT) || bus.has_logger()) return false;
    const uint32_t pc = c.s_.pc;
    if (pc & 1) return false;
    if (c.native_at(pc)) return false;                             // (only when the native routine declined)
    if (bus.content_epoch() != content_epoch_ || bus.table_epoch() != table_epoch_) {
        flush();
        content_epoch_ = bus.content_epoch();
        table_epoch_ = bus.table_epoch();
        // Native memory access bypasses Sh3Cpu::onchip_access (INTC registers at physical 0x04000000): only allowed
        // while that page is not plain memory on the bus.
        usable_ = bus.rd_table() && bus.wr_table() && !bus.page_for_fetch(0xA4000000u);
    }
    if (!usable_) return false;
    const bool md = (c.s_.sr & SR_MD) != 0;
    const uint64_t key = (uint64_t(pc) << 1) | (md ? 1 : 0);
    Fast& f = fast_[(pc >> 1) & (kFastSize - 1)];
    const Entry* e;
    if (f.key == key) {
        e = f.e;
    } else {
        auto it = map_.find(key);
        if (it == map_.end()) {
            Entry ne;
            ne.page = (pc & 0x1FFFFFFFu) >> 12;
            ne.code = compile(pc, md, &ne.n_insns, &ne.body);
            if (ne.n_insns == ~0u) {                                  // buffer full: start over
                flush();
                ne.code = compile(pc, md, &ne.n_insns, &ne.body);
                if (!ne.code) ne.n_insns = 0;
            }
            if (ne.code) {
                ++stats_.blocks;
                auto& keys = page_keys_[ne.page];
                if (keys.empty()) bus.watch_page(ne.page);
                keys.push_back(key);
            } else {
                ++stats_.declined;
            }
            it = map_.emplace(key, ne).first;
        }
        f.key = key;
        f.e = &it->second;
        e = f.e;
    }
    if (!e->code || c.count_ + e->n_insns > end) return false;
    end_ = end;
    entry_gen_ = c.intc_.generation();
    entry_sr_ = c.s_.sr & kWatchSr;
    dirty_ = false;
    ++stats_.entries;
    using Fn = void (*)(Sh3Cpu*, uint8_t* const*, uint8_t* const*);
    reinterpret_cast<Fn>(e->code)(&c, bus.rd_table(), bus.wr_table());
    if (pending_exc_) {
        std::exception_ptr p = pending_exc_;
        pending_exc_ = nullptr;
        std::rethrow_exception(p);
    }
    return true;
}

#else  // no JIT on this host: the interpreter runs everything

Sh3Jit::Sh3Jit(Sh3Cpu& cpu) : c_(cpu) {}
Sh3Jit::~Sh3Jit() = default;
void Sh3Jit::flush() {}
void Sh3Jit::invalidate_page(uint32_t) {}
void* Sh3Jit::compile(uint32_t, bool, uint32_t* n, void** b) { *n = 0; *b = nullptr; return nullptr; }
bool Sh3Jit::must_exit(uint32_t, uint32_t, bool) const { return true; }
Sh3Jit::Cell* Sh3Jit::new_cell() { return nullptr; }
void* Sh3Jit::chain_lookup(Sh3Cpu*, Cell*) noexcept { return nullptr; }
uint32_t Sh3Jit::exec_one(Sh3Cpu*, uint32_t, uint32_t, uint32_t) noexcept { return 1; }
void Sh3Jit::exec_alu(Sh3Cpu*, uint32_t, uint32_t) noexcept {}
uint32_t Sh3Jit::set_sr_go_on(Sh3Cpu*, uint32_t) noexcept { return 1; }
bool Sh3Jit::run_block(uint64_t) { return false; }

#endif

// ---- Sh3Cpu side ------------------------------------------------------------------------------------------------

Sh3Cpu::Sh3Cpu(Sh3Bus& bus) : bus_(bus) {}
Sh3Cpu::~Sh3Cpu() = default;

bool Sh3Cpu::default_jit() {
    const char* e = std::getenv("RS7000_JIT");
    if (e && e[0] == '0' && e[1] == 0) return false;
    return Sh3Jit::supported();
}

void Sh3Cpu::natives_changed() {
    if (jit_) jit_->flush();                                       // blocks may run through the new entry points
}

void Sh3Cpu::set_jit(bool on) {
    jit_wanted_ = on && Sh3Jit::supported();
    if (!jit_wanted_) jit_.reset();
}

Sh3Cpu::JitStats Sh3Cpu::jit_stats() const {
    JitStats s;
    if (!jit_) return s;
    const auto& j = jit_->stats();
    s.blocks = j.blocks; s.entries = j.entries; s.chained = j.chained; s.insns_native = j.insns_native; s.insns_helper = j.insns_helper;
    s.helper_calls = j.helper_calls; s.invalidations = j.invalidations; s.flushes = j.flushes; s.declined = j.declined;
    s.code_bytes = j.code_bytes; s.hot_pages = j.hot_pages;
    return s;
}

}  // namespace rs7000lcd
