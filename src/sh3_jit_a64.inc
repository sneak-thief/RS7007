// SH-3 block JIT, arm64 back end: included by sh3_jit.cpp in place of the x86-64 JitEmitter and compile().
// Same design as the x86-64 one (see the top of sh3_jit.cpp): guest registers live in Sh3Cpu::s_ and nothing is kept
// in host registers across instructions -- except that R0-R15 are cached in host registers within a block (below).
// Pinned (callee-saved): x19 = Sh3Cpu*, x20 = bus read page table, x21 = bus write page table, w22 = a dynamic branch
// target across its delay slot.  Guest R0-R15 cache: w4-w15, w23-w26.  Scratch: w0-w3, x16, x17, w27, w28.
//
// Register cache: a guest register is loaded on first use and written back ("flushed") before anything outside the
// block's own code can look at Sh3Cpu::s_ -- a helper call (then the cache is dropped: the helper may change any
// register), a block exit or chain, and the slow path of a memory access (which flushes what was dirty when the
// instruction started, runs it in the interpreter, then reloads what the fast path had cached at the join).

using namespace a64;

struct JitEmitter {
    Sh3Jit& j;
    bool md;
    emitter a;
    struct Stub { std::vector<size_t> from; size_t join = 0; unsigned pending = 0; uint16_t op = 0; uint32_t at = 0, remaining = 0; bool exit_after = false;
                  uint32_t dirty_before = 0, valid_join = 0; };
    std::vector<Stub> stubs;
    std::vector<size_t> to_epilogue;                 // branches to patch to the epilogue
    unsigned pending = 0;                            // native instructions not yet added to count_
    static constexpr uint32_t kBranch = 0x80000000u; // exec_one: the instruction ends the block
    static constexpr u32 CPU = X19, RDT = X20, WRT = X21, TMP = W22, S16 = 16;

    JitEmitter(Sh3Jit& jit, bool md_) : j(jit), md(md_) {}

    // ---- guest register cache ----
    static constexpr u32 kHost[16] = {4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 23, 24, 25, 26};
    uint32_t valid = 0, dirty = 0;                   // bit k: guest Rk is in kHost[k] / differs from memory
    int gidx(int off) const { const int d = off - j.o_r_; return (d >= 0 && d < 64 && (d & 3) == 0) ? d / 4 : -1; }
    u32 hreg(unsigned k) { if (!(valid >> k & 1)) { raw_ldw(kHost[k], j.o_r_ + int(4 * k)); valid |= 1u << k; } return kHost[k]; }
    void flush_mask(uint32_t m) { for (unsigned k = 0; k < 16; ++k) if (m >> k & 1) raw_stw(kHost[k], j.o_r_ + int(4 * k)); }
    void reload_mask(uint32_t m) { for (unsigned k = 0; k < 16; ++k) if (m >> k & 1) raw_ldw(kHost[k], j.o_r_ + int(4 * k)); }
    void flush() { flush_mask(dirty); dirty = 0; }
    void drop() { valid = 0; dirty = 0; }

    int R(unsigned n) const { return j.o_r_ + int(4 * (n & 15)); }
    int SR() const { return j.o_sr_; }
    int PC() const { return j.o_pc_; }
    int PR() const { return j.o_pr_; }
    int GBR() const { return j.o_gbr_; }
    int MACH() const { return j.o_mach_; }
    int MACL() const { return j.o_macl_; }

    // Sh3Cpu field access: the scaled imm12 forms when they reach, else through x16
    void raw_ldw(u32 rt, int off) { if (off >= 0 && off % 4 == 0 && off < 16384) a.ldr_w(rt, CPU, u32(off)); else { a.add_off(X16, CPU, u32(off)); a.ldr_w(rt, X16, 0); } }
    void raw_stw(u32 rt, int off) { if (off >= 0 && off % 4 == 0 && off < 16384) a.str_w(rt, CPU, u32(off)); else { a.add_off(X16, CPU, u32(off)); a.str_w(rt, X16, 0); } }
    void ldx(u32 rt, int off) { if (off >= 0 && off % 8 == 0 && off < 32768) a.ldr_x(rt, CPU, u32(off)); else { a.add_off(X16, CPU, u32(off)); a.ldr_x(rt, X16, 0); } }
    void stx(u32 rt, int off) { if (off >= 0 && off % 8 == 0 && off < 32768) a.str_x(rt, CPU, u32(off)); else { a.add_off(X16, CPU, u32(off)); a.str_x(rt, X16, 0); } }
    void sth(u32 rt, int off) { if (off >= 0 && off % 2 == 0 && off < 8192) a.strh(rt, CPU, u32(off)); else { a.add_off(X16, CPU, u32(off)); a.strh(rt, X16, 0); } }
    void ldw(u32 rt, int off) {
        const int k = gidx(off);
        if (k < 0) { raw_ldw(rt, off); return; }
        const u32 h = hreg(unsigned(k));
        if (h != rt) a.mov_reg(rt, h);
    }
    void stw(u32 rt, int off) {
        const int k = gidx(off);
        if (k < 0) { raw_stw(rt, off); return; }
        if (kHost[k] != rt) a.mov_reg(kHost[k], rt);
        valid |= 1u << k; dirty |= 1u << k;
    }
    void stwi(int off, uint32_t v) {
        const int k = gidx(off);
        if (k < 0) { a.mov_imm32(W1, v); raw_stw(W1, off); return; }
        a.mov_imm32(kHost[k], v);
        valid |= 1u << k; dirty |= 1u << k;
    }

    // rd = rn + v (32-bit)
    void addc(u32 rd, u32 rn, int32_t v) {
        if (v == 0) { if (rd != rn) a.mov_reg(rd, rn); return; }
        if (v > 0 && v < 4096) a.add_imm(rd, rn, u32(v));
        else if (v < 0 && v > -4096) a.sub_imm(rd, rn, u32(-v));
        else { a.mov_imm32(S16, uint32_t(v)); a.add_reg(rd, rn, S16); }
    }
    void add_count(uint32_t v) {
        if (!v) return;
        ldx(X1, j.o_count_);
        if (v < 4096) a.add_imm64(X1, X1, v); else { a.mov_imm64(X16, v); a.add_x(X1, X1, X16); }
        stx(X1, j.o_count_);
    }
    void sub_count(uint32_t v) {
        if (!v) return;
        ldx(X1, j.o_count_);
        if (v < 4096) a.sub_imm64(X1, X1, v); else { a.mov_imm64(X16, v); a.sub_x(X1, X1, X16); }
        stx(X1, j.o_count_);
    }
    // T = r (0 or 1; r must not be w3)
    void set_t_reg(u32 r) { ldw(W3, SR()); a.and_imm(W3, W3, ~SR_T); a.orr_reg(W3, W3, r); stw(W3, SR()); }
    // T = condition of the flags just set (cset first: nothing below changes the flags before it)
    void set_t(u32 cond) { a.cset(W1, cond); set_t_reg(W1); }
    void mov_rr(unsigned n, unsigned m) { ldw(W0, R(m)); stw(W0, R(n)); }

    // Logical ops with a variable immediate go through a register: a64::emitter::encode_bitmask only compares the
    // first two elements of a pattern, so it accepts e.g. 0x22 as the replicated 0x22222222 (found by jit_tests'
    // differential fuzzing).  The fixed masks used elsewhere in this file are all genuine bitmask immediates.
    void andi(u32 rd, u32 rn, uint32_t v) { a.mov_imm32(S16, v); a.and_reg(rd, rn, S16); }
    void orri(u32 rd, u32 rn, uint32_t v) { a.mov_imm32(S16, v); a.orr_reg(rd, rn, S16); }
    void eori(u32 rd, u32 rn, uint32_t v) { a.mov_imm32(S16, v); a.eor_reg(rd, rn, S16); }

    struct Bk { uint32_t last_pc, cur_pc; uint16_t cur_op; uint32_t branch_pc; };
    void bookkeeping(const Bk& b) {
        stwi(j.o_last_pc_, b.last_pc);
        stwi(j.o_cur_pc_, b.cur_pc);
        stwi(j.o_branch_pc_, b.branch_pc);
        a.mov_imm32(W1, b.cur_op);
        sth(W1, j.o_cur_op_);
    }
    // Block exit with count_ and pc up to date: x0 = this exit's chaining cell, then BL to the shared chaining routine
    // (emit_chain_stub), which jumps straight into the next block when the cell (or the block map) has one that fits
    // the budget, and otherwise returns here: bookkeeping (if any), then back to run().  The BL is fixed up when the
    // block's final address is known (compile()).
    std::vector<size_t> bl_sites;
    void chain_exit(const Bk* bk) {
        flush();
        Sh3Jit::Cell* cell = j.new_cell();
        a.mov_imm64(X0, uint64_t(uintptr_t(cell)));
        bl_sites.push_back(a.here());
        a.emit(0x94000000u);                                             // BL chain_stub_ (patched)
        if (bk) bookkeeping(*bk);
        to_epilogue.push_back(a.b());
    }
    void exit_native(const Bk& bk, uint32_t next_pc) {
        add_count(pending);
        pending = 0;
        stwi(PC(), next_pc);
        chain_exit(&bk);
    }
    void call_helper(uint16_t op, uint32_t at, uint32_t remaining) {
        flush();
        drop();
        call_helper_raw(op, at, remaining);
    }
    void call_helper_raw(uint16_t op, uint32_t at, uint32_t remaining) {
        a.mov_x(X0, CPU);
        a.mov_imm32(W1, op);
        a.mov_imm32(W2, at);
        a.mov_imm32(W3, remaining);
        a.mov_imm64_x17(uint64_t(uintptr_t(reinterpret_cast<void*>(&Sh3Jit::exec_one))));
        a.blr_x17();
    }

    // ---- memory -----------------------------------------------------------------------------------------------
    // EA in w2.  Falls through with x1 = host address when the bus's fast path applies, else branches to the stub.
    void ea_check(unsigned size, bool write, Stub& st) {
        if (size > 1) { a.tst_imm(W2, size - 1); st.from.push_back(a.b_cond(NE)); }       // unaligned: address error
        if (md) { a.mov_imm32(S16, 0xE0000000u); a.cmp_reg(W2, S16); st.from.push_back(a.b_cond(HS)); }   // P4
        else st.from.push_back(a.tbnz(W2, 31));                                            // user mode: P1-P4 fault
        a.and_imm(W0, W2, 0x1FFFFFFFu);
        a.lsr_imm(W0, W0, 12);
        a.ldr_x_uxtw3(X1, write ? WRT : RDT, W0);
        st.from.push_back(a.cbz_x(X1));                                                    // device / unresolved / watched
        a.and_imm(W0, W2, 0xFFFu);
        a.add_x(X1, X1, X0);
    }
    void load(unsigned size, Stub& st) {                // -> w0 (sign-extended like every SH load)
        ea_check(size, false, st);
        if (size == 1) { a.ldrb(W0, X1); a.sxtb(W0, W0); }
        else if (size == 2) { a.ldrh(W0, X1); a.rev16(W0, W0); a.sxth(W0, W0); }
        else { a.ldr_w(W0, X1); a.rev32(W0, W0); }
    }
    void store(unsigned size, int value, Stub& st) {
        ea_check(size, true, st);
        ldw(W0, value);
        if (size == 1) a.strb(W0, X1);
        else if (size == 2) { a.rev16(W0, W0); a.strh(W0, X1); }
        else { a.rev32(W0, W0); a.str_w(W0, X1); }
    }
    void ea_reg(unsigned m, int32_t disp = 0) { ldw(W2, R(m)); addc(W2, W2, disp); }
    void ea_r0(unsigned m) { ldw(W2, R(m)); ldw(W3, R(0)); a.add_reg(W2, W2, W3); }
    void ea_gbr(uint32_t disp) { ldw(W2, GBR()); addc(W2, W2, int32_t(disp)); }

    // Emits instruction `op` natively.  Returns false (nothing emitted) if it has to run in the interpreter.
    bool native(uint16_t op, uint32_t pc, Stub& st) {
        const unsigned n = (op >> 8) & 0xF, m = (op >> 4) & 0xF, d4 = op & 0xF, d8 = op & 0xFF;
        auto sz = [](unsigned k) { return 1u << (k & 3); };
        switch (op >> 12) {
        case 0x0:
            switch (d4) {
            case 0x2:                                                                                      // STC x,Rn
                if (m == 1) { ldw(W0, GBR()); stw(W0, R(n)); return true; }
                if (!md) return false;                                                 // the rest are privileged
                if (m & 8) { ldw(W0, j.o_rother_ + int(4 * (m & 7))); stw(W0, R(n)); return true; }       // STC Rm_BANK,Rn
                if (m == 0) { ldw(W0, SR()); stw(W0, R(n)); return true; }                                 // STC SR,Rn
                if (m == 2) { ldw(W0, j.o_vbr_); stw(W0, R(n)); return true; }
                if (m == 3) { ldw(W0, j.o_ssr_); stw(W0, R(n)); return true; }
                if (m == 4) { ldw(W0, j.o_spc_); stw(W0, R(n)); return true; }
                return false;
            case 0x4: case 0x5: case 0x6: ea_r0(n); store(sz(d4 - 4), R(m), st); return true;               // MOV.x Rm,@(R0,Rn)
            case 0x7: ldw(W0, R(n)); ldw(W1, R(m)); a.mul(W0, W0, W1); stw(W0, MACL()); return true;         // MUL.L
            case 0x8:
                if (op == 0x0008) { ldw(W3, SR()); a.and_imm(W3, W3, ~SR_T); stw(W3, SR()); return true; }  // CLRT
                if (op == 0x0018) { ldw(W3, SR()); a.or_imm(W3, W3, SR_T); stw(W3, SR()); return true; }    // SETT
                return false;
            case 0x9:
                if (op == 0x0009) return true;                                                             // NOP
                if (op == 0x0019) { ldw(W3, SR()); andi(W3, W3, ~(SR_M | SR_Q | SR_T)); stw(W3, SR()); return true; }   // DIV0U
                if (m == 2) { ldw(W0, SR()); a.and_imm(W0, W0, 1); stw(W0, R(n)); return true; }            // MOVT
                return false;
            case 0xA:
                if (m > 2) return false;
                ldw(W0, m == 0 ? MACH() : m == 1 ? MACL() : PR()); stw(W0, R(n)); return true;               // STS
            case 0xC: case 0xD: case 0xE:                                                                  // MOV.x @(R0,Rm),Rn
                ea_r0(m); load(sz(d4 - 0xC), st); stw(W0, R(n)); return true;
            }
            return false;
        case 0x1: ea_reg(n, int32_t(d4 * 4)); store(4, R(m), st); return true;                              // MOV.L Rm,@(d,Rn)
        case 0x2:
            switch (d4) {
            case 0x0: case 0x1: case 0x2: ea_reg(n); store(sz(d4), R(m), st); return true;                  // MOV.x Rm,@Rn
            case 0x4: case 0x5: case 0x6: {                                                                // MOV.x Rm,@-Rn
                const unsigned s = sz(d4 - 4);
                ea_reg(n, -int32_t(s)); store(s, R(m), st); stw(W2, R(n)); return true;                    // value read before the decrement
            }
            case 0x8: ldw(W0, R(n)); ldw(W1, R(m)); a.tst_reg(W0, W1); set_t(EQ); return true;               // TST
            case 0x9: ldw(W0, R(n)); ldw(W1, R(m)); a.and_reg(W0, W0, W1); stw(W0, R(n)); return true;
            case 0xA: ldw(W0, R(n)); ldw(W1, R(m)); a.eor_reg(W0, W0, W1); stw(W0, R(n)); return true;
            case 0xB: ldw(W0, R(n)); ldw(W1, R(m)); a.orr_reg(W0, W0, W1); stw(W0, R(n)); return true;
            case 0xD: ldw(W0, R(m)); a.lsl_imm(W0, W0, 16); ldw(W1, R(n)); a.lsr_imm(W1, W1, 16); a.orr_reg(W0, W0, W1); stw(W0, R(n)); return true;   // XTRCT
            case 0xE: ldw(W0, R(n)); a.uxth(W0, W0); ldw(W1, R(m)); a.uxth(W1, W1); a.mul(W0, W0, W1); stw(W0, MACL()); return true;   // MULU.W
            case 0xF: ldw(W0, R(n)); a.sxth(W0, W0); ldw(W1, R(m)); a.sxth(W1, W1); a.mul(W0, W0, W1); stw(W0, MACL()); return true;   // MULS.W
            }
            return false;
        case 0x3: {
            u32 cc = 0;
            switch (d4) {
            case 0x0: cc = EQ; break;      // CMP/EQ
            case 0x2: cc = HS; break;      // CMP/HS
            case 0x3: cc = GE; break;      // CMP/GE
            case 0x6: cc = HI; break;      // CMP/HI
            case 0x7: cc = GT; break;      // CMP/GT
            case 0x4: div1(n, m); return true;                                                             // DIV1
            case 0x8: ldw(W0, R(n)); ldw(W1, R(m)); a.sub_reg(W0, W0, W1); stw(W0, R(n)); return true;       // SUB
            case 0xC: ldw(W0, R(n)); ldw(W1, R(m)); a.add_reg(W0, W0, W1); stw(W0, R(n)); return true;       // ADD
            default: return false;
            }
            ldw(W0, R(n)); ldw(W1, R(m)); a.cmp_reg(W0, W1); set_t(cc); return true;
        }
        case 0x4:
            if ((op & 0x80) && ((op & 0xF) == 0x7 || (op & 0xF) == 0x3 || (op & 0xF) == 0xE)) {          // banked LDC/STC
                if (!md) return false;                                                 // privileged
                const int bk = j.o_rother_ + int(4 * (m & 7));
                if ((op & 0xF) == 0x3) { ea_reg(n, -4); store(4, bk, st); stw(W2, R(n)); return true; }   // STC.L Rm_BANK,@-Rn
                if ((op & 0xF) == 0xE) { ldw(W0, R(n)); stw(W0, bk); return true; }                       // LDC Rn,Rm_BANK
                ea_reg(n); load(4, st); ldw(W1, R(n)); a.add_imm(W1, W1, 4); stw(W1, R(n)); stw(W0, bk); return true;   // LDC.L @Rn+,Rm_BANK
            }
            switch (d8) {
            case 0x00: case 0x20: ldw(W0, R(n)); a.lsr_imm(W1, W0, 31); a.lsl_imm(W0, W0, 1); stw(W0, R(n)); set_t_reg(W1); return true;   // SHLL / SHAL
            case 0x01: ldw(W0, R(n)); a.and_imm(W1, W0, 1); a.lsr_imm(W0, W0, 1); stw(W0, R(n)); set_t_reg(W1); return true;            // SHLR
            case 0x21: ldw(W0, R(n)); a.and_imm(W1, W0, 1); a.sar_imm(W0, W0, 1); stw(W0, R(n)); set_t_reg(W1); return true;            // SHAR
            case 0x04: ldw(W0, R(n)); a.lsr_imm(W1, W0, 31); a.ror_imm(W0, W0, 31); stw(W0, R(n)); set_t_reg(W1); return true;          // ROTL
            case 0x05: ldw(W0, R(n)); a.and_imm(W1, W0, 1); a.ror_imm(W0, W0, 1); stw(W0, R(n)); set_t_reg(W1); return true;            // ROTR
            case 0x24: ldw(W0, R(n)); ldw(W2, SR()); a.and_imm(W2, W2, 1); a.lsr_imm(W1, W0, 31); a.lsl_imm(W0, W0, 1); a.orr_reg(W0, W0, W2); stw(W0, R(n)); set_t_reg(W1); return true;   // ROTCL
            case 0x25: ldw(W0, R(n)); ldw(W2, SR()); a.lsl_imm(W2, W2, 31); a.and_imm(W1, W0, 1); a.lsr_imm(W0, W0, 1); a.orr_reg(W0, W0, W2); stw(W0, R(n)); set_t_reg(W1); return true;   // ROTCR
            case 0x08: ldw(W0, R(n)); a.lsl_imm(W0, W0, 2); stw(W0, R(n)); return true;
            case 0x18: ldw(W0, R(n)); a.lsl_imm(W0, W0, 8); stw(W0, R(n)); return true;
            case 0x28: ldw(W0, R(n)); a.lsl_imm(W0, W0, 16); stw(W0, R(n)); return true;
            case 0x09: ldw(W0, R(n)); a.lsr_imm(W0, W0, 2); stw(W0, R(n)); return true;
            case 0x19: ldw(W0, R(n)); a.lsr_imm(W0, W0, 8); stw(W0, R(n)); return true;
            case 0x29: ldw(W0, R(n)); a.lsr_imm(W0, W0, 16); stw(W0, R(n)); return true;
            case 0x10: ldw(W0, R(n)); a.subs_imm(W0, W0, 1); stw(W0, R(n)); set_t(EQ); return true;         // DT
            case 0x11: ldw(W0, R(n)); a.cmp_imm(W0, 0); set_t(GE); return true;                              // CMP/PZ
            case 0x15: ldw(W0, R(n)); a.cmp_imm(W0, 0); set_t(GT); return true;                              // CMP/PL
            case 0x0A: ldw(W0, R(n)); stw(W0, MACH()); return true;                                         // LDS Rm,MACH
            case 0x1A: ldw(W0, R(n)); stw(W0, MACL()); return true;
            case 0x2A: ldw(W0, R(n)); stw(W0, PR()); return true;
            case 0x1E: ldw(W0, R(n)); stw(W0, GBR()); return true;                                          // LDC Rm,GBR
            case 0x03: case 0x23: case 0x33: case 0x43: {                                                  // STC.L SR/VBR/SSR/SPC,@-Rn (privileged)
                if (!md) return false;
                const int src = d8 == 0x03 ? SR() : d8 == 0x23 ? j.o_vbr_ : d8 == 0x33 ? j.o_ssr_ : j.o_spc_;
                ea_reg(n, -4); store(4, src, st); stw(W2, R(n)); return true;
            }
            case 0x27: case 0x37: case 0x47: {                                                             // LDC.L @Rn+,VBR/SSR/SPC (privileged)
                if (!md) return false;
                const int dst = d8 == 0x27 ? j.o_vbr_ : d8 == 0x37 ? j.o_ssr_ : j.o_spc_;
                ea_reg(n); load(4, st); ldw(W1, R(n)); a.add_imm(W1, W1, 4); stw(W1, R(n)); stw(W0, dst); return true;
            }
            case 0x2E: case 0x3E: case 0x4E: {                                                             // LDC Rn,VBR/SSR/SPC (privileged)
                if (!md) return false;
                ldw(W0, R(n)); stw(W0, d8 == 0x2E ? j.o_vbr_ : d8 == 0x3E ? j.o_ssr_ : j.o_spc_); return true;
            }
            case 0x02: case 0x12: case 0x22: case 0x13: {                                                  // STS.L / STC.L GBR  x,@-Rn
                const int src = d8 == 0x02 ? MACH() : d8 == 0x12 ? MACL() : d8 == 0x22 ? PR() : GBR();
                ea_reg(n, -4); store(4, src, st); stw(W2, R(n)); return true;
            }
            case 0x06: case 0x16: case 0x26: case 0x17: {                                                  // LDS.L / LDC.L GBR  @Rm+,x
                const int dst = d8 == 0x06 ? MACH() : d8 == 0x16 ? MACL() : d8 == 0x26 ? PR() : GBR();
                ea_reg(n); load(4, st); ldw(W1, R(n)); a.add_imm(W1, W1, 4); stw(W1, R(n)); stw(W0, dst); return true;
            }
            }
            return false;
        case 0x5: ea_reg(m, int32_t(d4 * 4)); load(4, st); stw(W0, R(n)); return true;                      // MOV.L @(d,Rm),Rn
        case 0x6:
            switch (d4) {
            case 0x0: case 0x1: case 0x2: ea_reg(m); load(sz(d4), st); stw(W0, R(n)); return true;          // MOV.x @Rm,Rn
            case 0x3: if (n != m) mov_rr(n, m); return true;                                               // MOV Rm,Rn
            case 0x4: case 0x5: case 0x6: {                                                                // MOV.x @Rm+,Rn
                const unsigned s = sz(d4 - 4);
                ea_reg(m); load(s, st);
                if (n != m) { ldw(W1, R(m)); a.add_imm(W1, W1, s); stw(W1, R(m)); }
                stw(W0, R(n));
                return true;
            }
            case 0x7: ldw(W0, R(m)); a.mvn_reg(W0, W0); stw(W0, R(n)); return true;                         // NOT
            case 0x8: ldw(W0, R(m)); a.rev16(W1, W0); a.and_imm(W1, W1, 0xFFFFu); a.and_imm(W0, W0, 0xFFFF0000u); a.orr_reg(W0, W0, W1); stw(W0, R(n)); return true;   // SWAP.B
            case 0x9: ldw(W0, R(m)); a.ror_imm(W0, W0, 16); stw(W0, R(n)); return true;                      // SWAP.W
            case 0xB: ldw(W0, R(m)); a.neg_reg(W0, W0); stw(W0, R(n)); return true;                         // NEG
            case 0xC: ldw(W0, R(m)); a.uxtb(W0, W0); stw(W0, R(n)); return true;                            // EXTU.B
            case 0xD: ldw(W0, R(m)); a.uxth(W0, W0); stw(W0, R(n)); return true;                            // EXTU.W
            case 0xE: ldw(W0, R(m)); a.sxtb(W0, W0); stw(W0, R(n)); return true;                            // EXTS.B
            case 0xF: ldw(W0, R(m)); a.sxth(W0, W0); stw(W0, R(n)); return true;                            // EXTS.W
            }
            return false;
        case 0x7: ldw(W0, R(n)); addc(W0, W0, sx8(d8)); stw(W0, R(n)); return true;                         // ADD #imm,Rn
        case 0x8:
            switch (n) {
            case 0x0: ea_reg(m, int32_t(d4)); store(1, R(0), st); return true;                              // MOV.B R0,@(d,Rn)
            case 0x1: ea_reg(m, int32_t(d4 * 2)); store(2, R(0), st); return true;
            case 0x4: ea_reg(m, int32_t(d4)); load(1, st); stw(W0, R(0)); return true;                      // MOV.B @(d,Rm),R0
            case 0x5: ea_reg(m, int32_t(d4 * 2)); load(2, st); stw(W0, R(0)); return true;
            case 0x8: ldw(W0, R(0)); a.mov_imm32(W1, uint32_t(sx8(d8))); a.cmp_reg(W0, W1); set_t(EQ); return true;   // CMP/EQ #imm,R0
            }
            return false;
        case 0x9: a.mov_imm32(W2, pc + 4 + d8 * 2); load(2, st); stw(W0, R(n)); return true;               // MOV.W @(d,PC),Rn
        case 0xC:
            switch (n) {
            case 0x0: ea_gbr(d8); store(1, R(0), st); return true;
            case 0x1: ea_gbr(d8 * 2); store(2, R(0), st); return true;
            case 0x2: ea_gbr(d8 * 4); store(4, R(0), st); return true;
            case 0x4: ea_gbr(d8); load(1, st); stw(W0, R(0)); return true;
            case 0x5: ea_gbr(d8 * 2); load(2, st); stw(W0, R(0)); return true;
            case 0x6: ea_gbr(d8 * 4); load(4, st); stw(W0, R(0)); return true;
            case 0x7: stwi(R(0), ((pc + 4) & ~3u) + d8 * 4); return true;                                    // MOVA
            case 0x8: ldw(W0, R(0)); a.mov_imm32(W1, d8); a.tst_reg(W0, W1); set_t(EQ); return true;         // TST #imm,R0
            case 0x9: ldw(W0, R(0)); andi(W0, W0, d8); stw(W0, R(0)); return true;
            case 0xA: ldw(W0, R(0)); eori(W0, W0, d8); stw(W0, R(0)); return true;
            case 0xB: ldw(W0, R(0)); orri(W0, W0, d8); stw(W0, R(0)); return true;
            }
            return false;
        case 0xD: a.mov_imm32(W2, ((pc + 4) & ~3u) + d8 * 4); load(4, st); stw(W0, R(n)); return true;     // MOV.L @(d,PC),Rn
        case 0xE: stwi(R(n), uint32_t(sx8(d8))); return true;                                               // MOV #imm,Rn
        }
        return false;
    }

    // DIV1 Rm,Rn.  q = old Rn bit 31; Rn = Rn << 1 | T; subtract Rm when old Q == M, else add; tmp1 = the borrow /
    // carry; new Q = q ^ tmp1 ^ M; T = (new Q == M) = !(q ^ tmp1).  (Sh3Cpu::exec spells out the four cases.)
    void div1(unsigned n, unsigned m) {
        ldw(W3, SR()); ldw(W0, R(n)); ldw(W1, R(m));
        a.lsr_imm(W2, W0, 31);                                           // q
        a.and_imm(27, W3, 1);
        a.lsl_imm(W0, W0, 1); a.orr_reg(W0, W0, 27);
        if (n == m) a.mov_reg(W1, W0);                                   // Rm is the shifted Rn (as in the interpreter)
        a.lsr_imm(28, W3, 8); a.and_imm(28, 28, 1);                      // old Q
        a.lsr_imm(17, W3, 9); a.and_imm(17, 17, 1);                      // M
        a.cmp_reg(28, 17);
        const size_t to_add = a.b_cond(NE);
        a.subs_reg(W0, W0, W1); a.cset(16, LO);                          // borrow
        const size_t join = a.b();
        a.patch(to_add);
        a.adds_reg(W0, W0, W1); a.cset(16, HS);                          // carry
        a.patch(join);
        a.eor_reg(16, 16, W2);                                           // q ^ tmp1
        a.eor_reg(W2, 16, 17);                                           // new Q
        a.eor_imm(16, 16, 1);                                            // T
        a.mov_imm32(17, ~(SR_Q | SR_T));
        a.and_reg(W3, W3, 17);
        a.lsl_imm(W2, W2, 8); a.orr_reg(W3, W3, W2); a.orr_reg(W3, W3, 16);
        stw(W3, SR()); stw(W0, R(n));
    }

    // BT/S / BF/S with a native slot.  T is read before the slot (which may change it).  Taken: the slot runs as a
    // delay slot and the block chains to the target.  Not taken: the slot is simply the next instruction (that is
    // what the interpreter does), so the block continues to at + 4.  A slow memory access in the slot re-runs the
    // branch in the interpreter, as for the other branches.  Returns false (nothing emitted) if the slot is not native.
    bool cond_branch_delayed(uint16_t op, uint32_t at, uint16_t slot) {
        const size_t mark = a.code.size();
        const bool bts = ((op >> 8) & 0xF) == 0xD;
        ldw(TMP, SR());
        Stub st;
        st.pending = pending; st.op = op; st.at = at; st.remaining = kBranch; st.exit_after = true; st.dirty_before = dirty;
        if (!native(slot, at + 2, st)) { a.code.resize(mark); return false; }
        if (!st.from.empty()) stubs.push_back(std::move(st));
        add_count(pending + 2);
        pending = 0;
        flush();
        const size_t not_taken = bts ? a.tbz(TMP, 0) : a.tbnz(TMP, 0);
        stwi(PC(), at + 4 + uint32_t(sx8(op & 0xFF)) * 2);
        const Bk taken{at, at + 2, slot, at};
        chain_exit(&taken);
        a.patch(not_taken);
        stwi(PC(), at + 4);
        const Bk fell{at + 2, at + 2, slot, at + 2};
        chain_exit(&fell);
        return true;
    }

    // BT / BF: native, ends the block (both outcomes chain).
    void cond_branch(uint16_t op, uint32_t at) {
        const bool bt = ((op >> 8) & 0xF) == 0x9;
        add_count(pending + 1);
        pending = 0;
        const Bk bk{at, at, op, at};
        flush();
        ldw(W0, SR());
        const size_t other = bt ? a.tbz(W0, 0) : a.tbnz(W0, 0);      // BT: T clear -> fall through; BF: T set
        stwi(PC(), at + 4 + uint32_t(sx8(op & 0xFF)) * 2);
        chain_exit(&bk);
        a.patch_to(other, a.here());
        stwi(PC(), at + 2);
        chain_exit(&bk);
    }

    // BRA, BSR, BRAF, BSRF, JMP, JSR, RTS with a native delay slot (see the x86-64 version for the ordering rules).
    bool branch(uint16_t op, uint32_t at, uint16_t slot) {
        const size_t mark = a.code.size();
        const unsigned n = (op >> 8) & 0xF;
        bool dynamic = true, link = false;
        uint32_t target = 0;
        switch (op >> 12) {
        case 0xA: dynamic = false; target = at + 4 + uint32_t(sx12(op & 0xFFF)) * 2; break;               // BRA
        case 0xB: dynamic = false; link = true; target = at + 4 + uint32_t(sx12(op & 0xFFF)) * 2; break;  // BSR
        case 0x0:
            if (op == 0x000B) { ldw(TMP, PR()); break; }                                                  // RTS
            ldw(TMP, R(n)); a.mov_imm32(S16, at + 4); a.add_reg(TMP, TMP, S16); link = (op & 0xFF) == 0x03; break;   // BSRF / BRAF
        case 0x4: ldw(TMP, R(n)); link = (op & 0xFF) == 0x0B; break;                                       // JSR / JMP
        default: return false;
        }
        if (link) stwi(PR(), at + 4);
        Stub st;
        st.pending = pending; st.op = op; st.at = at; st.remaining = kBranch; st.exit_after = true; st.dirty_before = dirty;
        if (!native(slot, at + 2, st)) { a.code.resize(mark); return false; }
        if (!st.from.empty()) stubs.push_back(std::move(st));
        add_count(pending + 2);                                          // the branch and its slot
        pending = 0;
        if (dynamic) stw(TMP, PC());
        else stwi(PC(), target);
        const Bk bk{at, at + 2, slot, at};
        chain_exit(&bk);
        return true;
    }
};

// The shared block-exit routine.  In: x0 = chaining cell, x30 = the exit's return address.  Jumps into the next block
// (same frame, so its epilogue serves) if the cell is current, names this pc and fits the budget, or if chain_lookup
// finds one; otherwise returns to the exit.
static void* emit_chain_stub(Sh3Jit& j, uint8_t* dst, uint64_t* chain_gen, uint64_t* end, int o_pc, int o_count, size_t* bytes) {
    emitter a;
    a.mov_imm64(X1, uint64_t(uintptr_t(chain_gen)));
    a.ldr_x(X1, X1, 0);
    a.ldr_x(X2, X0, 8);                                                  // cell.gen
    a.cmp_x(X1, X2);
    const size_t m1 = a.b_cond(NE);
    if (o_pc % 4 == 0 && o_pc < 16384) a.ldr_w(W1, X19, u32(o_pc)); else { a.add_off(X16, X19, u32(o_pc)); a.ldr_w(W1, X16, 0); }
    a.ldr_w(W2, X0, 16);                                                 // cell.pc
    a.cmp_reg(W1, W2);
    const size_t m2 = a.b_cond(NE);
    a.ldr_w(W1, X0, 20);                                                 // cell.n
    if (o_count % 8 == 0 && o_count < 32768) a.ldr_x(X2, X19, u32(o_count)); else { a.add_off(X16, X19, u32(o_count)); a.ldr_x(X2, X16, 0); }
    a.add_x(X1, X1, X2);
    a.mov_imm64(X3, uint64_t(uintptr_t(end)));
    a.ldr_x(X3, X3, 0);
    a.cmp_x(X1, X3);
    const size_t o1 = a.b_cond(HI);                                      // count_ + n > end_: back to the exit
    a.ldr_x(X17, X0, 0);                                                 // cell.body
    a.br(X17);
    a.patch(m1); a.patch(m2);
    a.stp_x(X30, X30, 31, -16, true);                                    // keep the return address over the call
    a.mov_x(X1, X0);
    a.mov_x(X0, X19);
    a.mov_imm64_x17(uint64_t(uintptr_t(reinterpret_cast<void*>(&Sh3Jit::chain_lookup))));
    a.blr_x17();
    a.ldp_x(X30, X1, 31, 16, true);
    const size_t o2 = a.cbz_x(X0);
    a.br(X0);
    a.patch(o1); a.patch(o2);
    a.ret();
    (void)j;
    *bytes = a.code.size() * 4;
    exec_mem::copy_code(dst, a.code.data(), *bytes);
    return dst;
}

void* Sh3Jit::compile(uint32_t pc, bool md, uint32_t* n_insns, void** body) {
    *n_insns = 0;
    *body = nullptr;
    if (!buf_ || pc >= 0xE0000000u || (!md && pc >= 0x80000000u)) return nullptr;
    if (!chain_stub_) {
        size_t bytes = 0;
        chain_stub_ = emit_chain_stub(*this, buf_ + used_, &chain_gen_, &end_, o_pc_, o_count_, &bytes);
        used_ += (bytes + 15) & ~size_t(15);
    }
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
        if (at != pc && c_.native_at(at)) break;
        const uint16_t op = fetch(at);
        ops.push_back(op);
        if (ends_block(op)) break;
    }
    const uint32_t n = uint32_t(ops.size());
    const size_t cells_mark = cells_used_;

    JitEmitter e(*this, md);
    emitter& a = e.a;
    // prologue: save x29/x30 and x19-x28 (96 bytes)
    a.stp_x(X29, X30, 31, -96, true);
    a.stp_x(X19, X20, 31, 16, false);
    a.stp_x(X21, X22, 31, 32, false);
    a.stp_x(X23, X24, 31, 48, false);
    a.stp_x(X25, X26, 31, 64, false);
    a.stp_x(X27, X28, 31, 80, false);
    a.mov_x(X19, X0); a.mov_x(X20, X1); a.mov_x(X21, X2);
    const size_t body_off = a.here();                                // chained blocks jump here

    bool exited = false, last_native = false;
    uint32_t n_native = 0;
    for (uint32_t i = 0; i < n && !exited; ++i) {
        const uint16_t op = ops[i];
        const uint32_t at = pc + 2 * i, remaining = n - 1 - i;
        const unsigned top = op >> 12, sub = (op >> 8) & 0xF;
        if (top == 0x8 && (sub == 0x9 || sub == 0xB)) {
            e.cond_branch(op, at);
            ++n_native;
            exited = true;
            break;
        }
        if (top == 0x8 && (sub == 0xD || sub == 0xF) && ((at + 2) & 0xFFF) != 0) {   // BT/S / BF/S, slot in this page
            const uint16_t slot = fetch(at + 2);
            if (!Sh3Cpu::slot_illegal(slot) && e.cond_branch_delayed(op, at, slot)) { n_native += 2; exited = true; break; }
        }
        if (ends_block(op) && op != 0x002B && op != 0x001B && top != 0xC && ((at + 2) & 0xFFF) != 0) {
            const uint16_t slot = fetch(at + 2);
            if (!Sh3Cpu::slot_illegal(slot) && e.branch(op, at, slot)) { n_native += 2; exited = true; break; }
        }
        JitEmitter::Stub st;
        st.pending = e.pending; st.op = op; st.at = at; st.remaining = remaining; st.dirty_before = e.dirty;
        const size_t mark = a.code.size();
        const uint32_t valid0 = e.valid, dirty0 = e.dirty;
        if (e.native(op, at, st)) {
            if (!st.from.empty()) { st.join = a.here(); st.valid_join = e.valid; e.stubs.push_back(std::move(st)); }
            ++e.pending;
            ++n_native;
            last_native = true;
            continue;
        }
        a.code.resize(mark);
        e.valid = valid0; e.dirty = dirty0;                          // (native() may have touched the cache before declining)
        e.add_count(e.pending);
        e.pending = 0;
        last_native = false;
        if (ends_block(op)) {
            e.call_helper(op, at, JitEmitter::kBranch);
            e.to_epilogue.push_back(a.cbnz_w(W0));
            e.chain_exit(nullptr);
            exited = true;
            break;
        }
        e.call_helper(op, at, remaining);
        e.to_epilogue.push_back(a.cbnz_w(W0));
    }
    if (!exited) {
        const uint32_t last = pc + 2 * (n - 1);
        if (last_native) e.exit_native(JitEmitter::Bk{last, last, ops[n - 1], last}, last + 2);
        else e.chain_exit(nullptr);
    }
    const size_t epilogue = a.here();
    auto ldp_off = [&](u32 r1, u32 r2, u32 off) { a.emit(0xA9400000u | (off / 8) << 15 | r2 << 10 | 31u << 5 | r1); };
    ldp_off(X27, X28, 80); ldp_off(X25, X26, 64); ldp_off(X23, X24, 48); ldp_off(X21, X22, 32); ldp_off(X19, X20, 16);
    a.ldp_x(X29, X30, 31, 96, true);                                       // ldp x29,x30,[sp],#96
    a.ret();
    for (auto& st : e.stubs) {
        const size_t here = a.here();
        for (size_t f : st.from) a.patch_to(f, here);
        e.flush_mask(st.dirty_before);                               // memory as of the instruction's start
        e.add_count(st.pending);
        e.call_helper_raw(st.op, st.at, st.remaining);
        if (st.exit_after) { e.to_epilogue.push_back(a.b()); continue; }
        e.to_epilogue.push_back(a.cbnz_w(W0));
        e.reload_mask(st.valid_join);                                // the cache the fast path has at the join
        e.sub_count(st.pending + 1);
        a.patch_to(a.b(), st.join);
    }
    for (size_t f : e.to_epilogue) a.patch_to(f, epilogue);

    const size_t bytes = a.code.size() * 4;
    const size_t size = (bytes + 15) & ~size_t(15);
    if (used_ + size > kBufSize) { cells_used_ = cells_mark; *n_insns = ~0u; return nullptr; }
    uint8_t* dst = buf_ + used_;
    for (size_t site : e.bl_sites) {
        const int64_t off = (int64_t(uintptr_t(chain_stub_)) - int64_t(uintptr_t(dst + site * 4))) / 4;
        a.code[site] = 0x94000000u | (uint32_t(off) & 0x03FFFFFFu);
    }
    exec_mem::copy_code(dst, a.code.data(), bytes);
    used_ += size;
    stats_.code_bytes += bytes;
    stats_.insns_native += n_native;
    stats_.insns_helper += n - std::min(n, n_native);
    *n_insns = n;
    *body = dst + body_off * 4;
    return dst;
}
