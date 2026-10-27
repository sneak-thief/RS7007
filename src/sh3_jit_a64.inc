// SH-3 block JIT, arm64 back end: included by sh3_jit.cpp in place of the x86-64 JitEmitter and compile().
// Same design as the x86-64 one (see the top of sh3_jit.cpp): blocks, slow-path stubs, chaining cells, the exec_one
// helper and the bookkeeping are the same.  What differs is that guest state is cached in host registers within a
// block.  Pinned (callee-saved): x19 = Sh3Cpu*, x20 = bus read page table, x21 = bus write page table, w22 = a dynamic
// branch target across its delay slot.  Cache: R0-R15 in w4-w15 / w23-w26, SR in w27.  Scratch: w0-w3, x16, x17, w28.
//
// Register cache: a guest register (or SR) is loaded on first use and written back ("flushed") before anything outside
// the block's own code can look at Sh3Cpu::s_ -- a helper call (then the cache is dropped: the helper may change any
// of it), a block exit or chain, and the slow path of a memory access (which flushes what was dirty when the
// instruction started, runs it in the interpreter, then reloads what the fast path had cached at the join).  Native
// instructions use the cached registers directly as operands; a fast path writes no cached register before its last
// check, so a stub always starts from the instruction's own starting state.

using namespace a64;

struct JitEmitter {
    Sh3Jit& j;
    bool md;
    emitter a;
    const uint8_t* page = nullptr;                   // the block's code page (big-endian bytes) and its address
    uint32_t page_base = 0;
    struct Stub { std::vector<size_t> from; size_t join = 0; unsigned pending = 0; uint16_t op = 0; uint32_t at = 0, remaining = 0; bool exit_after = false;
                  uint32_t dirty_before = 0, valid_join = 0; };
    std::vector<Stub> stubs;
    std::vector<size_t> to_epilogue;                 // branches to patch to the epilogue
    unsigned pending = 0;                            // native instructions not yet added to count_
    static constexpr uint32_t kBranch = 0x80000000u; // exec_one: the instruction ends the block
    static constexpr u32 CPU = X19, RDT = X20, WRT = X21, TMP = W22, S16 = 16, S17 = 17, S28 = 28;
    static constexpr unsigned kSR = 16;              // cache index of SR

    JitEmitter(Sh3Jit& jit, bool md_) : j(jit), md(md_) {}

    int R(unsigned n) const { return j.o_r_ + int(4 * (n & 15)); }
    int SR() const { return j.o_sr_; }
    int PC() const { return j.o_pc_; }
    int PR() const { return j.o_pr_; }
    int GBR() const { return j.o_gbr_; }
    int MACH() const { return j.o_mach_; }
    int MACL() const { return j.o_macl_; }

    // ---- Sh3Cpu field access: the scaled imm12 forms when they reach, else through x16 ----
    void raw_ldw(u32 rt, int off) { if (off >= 0 && off % 4 == 0 && off < 16384) a.ldr_w(rt, CPU, u32(off)); else { a.add_off(X16, CPU, u32(off)); a.ldr_w(rt, X16, 0); } }
    void raw_stw(u32 rt, int off) { if (off >= 0 && off % 4 == 0 && off < 16384) a.str_w(rt, CPU, u32(off)); else { a.add_off(X16, CPU, u32(off)); a.str_w(rt, X16, 0); } }
    void ldx(u32 rt, int off) { if (off >= 0 && off % 8 == 0 && off < 32768) a.ldr_x(rt, CPU, u32(off)); else { a.add_off(X16, CPU, u32(off)); a.ldr_x(rt, X16, 0); } }
    void stx(u32 rt, int off) { if (off >= 0 && off % 8 == 0 && off < 32768) a.str_x(rt, CPU, u32(off)); else { a.add_off(X16, CPU, u32(off)); a.str_x(rt, X16, 0); } }
    void sth(u32 rt, int off) { if (off >= 0 && off % 2 == 0 && off < 8192) a.strh(rt, CPU, u32(off)); else { a.add_off(X16, CPU, u32(off)); a.strh(rt, X16, 0); } }

    // ---- the cache ----
    static constexpr u32 kHost[17] = {4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 23, 24, 25, 26, 27};
    uint32_t valid = 0, dirty = 0;                   // bit k: cached in kHost[k] / differs from memory
    int off_of(unsigned k) const { return k == kSR ? j.o_sr_ : j.o_r_ + int(4 * k); }
    u32 S(unsigned k) { if (!(valid >> k & 1)) { raw_ldw(kHost[k], off_of(k)); valid |= 1u << k; } return kHost[k]; }   // read
    u32 D(unsigned k) { valid |= 1u << k; dirty |= 1u << k; return kHost[k]; }                                          // write
    u32 SD(unsigned k) { S(k); return D(k); }                                                                            // read-modify-write
    void flush_mask(uint32_t m) { for (unsigned k = 0; k <= kSR; ++k) if (m >> k & 1) raw_stw(kHost[k], off_of(k)); }
    void reload_mask(uint32_t m) { for (unsigned k = 0; k <= kSR; ++k) if (m >> k & 1) raw_ldw(kHost[k], off_of(k)); }
    void flush() { flush_mask(dirty); dirty = 0; }
    void drop() { valid = 0; dirty = 0; }
    void ld_field(unsigned n, int off) { raw_ldw(kHost[n], off); D(n); }   // Rn = a Sh3Cpu field

    void stwi(int off, uint32_t v) { a.mov_imm32(W1, v); raw_stw(W1, off); }   // (never a cached register)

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
    // T = bit 0 of r (r holds 0 or 1; r must not be w27)
    void set_t_reg(u32 r) { const u32 sr = SD(kSR); a.emit(0x33000000u | r << 5 | sr); }   // BFI sr, r, #0, #1
    // T = condition of the flags just set (cset first: the SR load S() may emit does not change the flags)
    void set_t(u32 cond) { a.cset(W1, cond); set_t_reg(W1); }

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
    // EA in w2.  Falls through with x1 = the host page and x0 = the offset in it when the bus's fast path applies,
    // else branches to the stub.
    void ea_check(unsigned size, bool write, Stub& st) {
        if (size > 1) { a.tst_imm(W2, size - 1); st.from.push_back(a.b_cond(NE)); }       // unaligned: address error
        if (md) { a.sar_imm(W0, W2, 29); a.adds_imm(WZR, W0, 1); st.from.push_back(a.b_cond(EQ)); }   // P4 (top 3 bits set)
        else st.from.push_back(a.tbnz(W2, 31));                                            // user mode: P1-P4 fault
        a.emit(0x53000000u | 12u << 16 | 28u << 10 | W2 << 5 | W0);                        // UBFX w0, w2, #12, #17: page
        a.ldr_x_uxtw3(X1, write ? WRT : RDT, W0);
        st.from.push_back(a.cbz_x(X1));                                                    // device / unresolved / watched
        a.and_imm(W0, W2, 0xFFFu);
    }
    // -> dst (sign-extended like every SH load).  dst is written only after the last check.
    void load(unsigned size, Stub& st, u32 dst) {
        ea_check(size, false, st);
        if (size == 1) { a.ldrb_r(W0, X1, X0); a.sxtb(dst, W0); }
        else if (size == 2) { a.ldrh_r(W0, X1, X0); a.rev16(W0, W0); a.sxth(dst, W0); }
        else { a.ldr_w_r(W0, X1, X0); a.rev32(dst, W0); }
    }
    // src: any register but w0-w2 (w3 is fine)
    void store(unsigned size, u32 src, Stub& st) {
        ea_check(size, true, st);
        if (size == 1) a.strb_r(src, X1, X0);
        else if (size == 2) { a.rev16(W3, src); a.strh_r(W3, X1, X0); }
        else { a.rev32(W3, src); a.str_w_r(W3, X1, X0); }
    }
    void ea_reg(unsigned m, int32_t disp = 0) { addc(W2, S(m), disp); }
    void ea_r0(unsigned m) { a.add_reg(W2, S(m), S(0)); }
    void ea_gbr(uint32_t disp) { raw_ldw(W2, GBR()); addc(W2, W2, int32_t(disp)); }
    // A PC-relative literal in the block's own page: its value is known now.  The page is write-watched like every
    // page a block was translated from, so a write to it drops this block before it could run with a stale value.
    bool literal(uint32_t addr, unsigned size, uint32_t* v) const {
        if (!page || (addr & ~0xFFFu) != page_base || (addr & (size - 1))) return false;
        const uint8_t* p = page + (addr & 0xFFF);
        *v = size == 2 ? uint32_t(int32_t(int16_t(uint16_t((p[0] << 8) | p[1]))))
                       : (uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]);
        return true;
    }

    // Emits instruction `op` natively.  Returns false (nothing emitted, the cache untouched -- compile() restores it)
    // if it has to run in the interpreter.
    bool native(uint16_t op, uint32_t pc, Stub& st) {
        const unsigned n = (op >> 8) & 0xF, m = (op >> 4) & 0xF, d4 = op & 0xF, d8 = op & 0xFF;
        auto sz = [](unsigned k) { return 1u << (k & 3); };
        switch (op >> 12) {
        case 0x0:
            switch (d4) {
            case 0x2:                                                                                      // STC x,Rn
                if (m == 1) { ld_field(n, GBR()); return true; }
                if (!md) return false;                                                                     // the rest are privileged
                if (m & 8) { ld_field(n, j.o_rother_ + int(4 * (m & 7))); return true; }                  // STC Rm_BANK,Rn
                if (m == 0) { const u32 sr = S(kSR); a.mov_reg(D(n), sr); return true; }                                      // STC SR,Rn
                if (m == 2) { ld_field(n, j.o_vbr_); return true; }
                if (m == 3) { ld_field(n, j.o_ssr_); return true; }
                if (m == 4) { ld_field(n, j.o_spc_); return true; }
                return false;
            case 0x4: case 0x5: case 0x6: ea_r0(n); store(sz(d4 - 4), S(m), st); return true;             // MOV.x Rm,@(R0,Rn)
            case 0x7: a.mul(W0, S(n), S(m)); raw_stw(W0, MACL()); return true;                             // MUL.L
            case 0x8:
                if (op == 0x0008) { const u32 sr = SD(kSR); a.and_imm(sr, sr, ~SR_T); return true; }       // CLRT
                if (op == 0x0018) { const u32 sr = SD(kSR); a.or_imm(sr, sr, SR_T); return true; }         // SETT
                return false;
            case 0x9:
                if (op == 0x0009) return true;                                                             // NOP
                if (op == 0x0019) { const u32 sr = SD(kSR); andi(sr, sr, ~(SR_M | SR_Q | SR_T)); return true; }   // DIV0U
                if (m == 2) { const u32 sr = S(kSR); a.and_imm(D(n), sr, 1); return true; }               // MOVT
                return false;
            case 0xA:
                if (m > 2) return false;
                ld_field(n, m == 0 ? MACH() : m == 1 ? MACL() : PR()); return true;                        // STS
            case 0xC: case 0xD: case 0xE: ea_r0(m); load(sz(d4 - 0xC), st, W0); a.mov_reg(D(n), W0); return true;   // MOV.x @(R0,Rm),Rn
            }
            return false;
        case 0x1: ea_reg(n, int32_t(d4 * 4)); store(4, S(m), st); return true;                             // MOV.L Rm,@(d,Rn)
        case 0x2:
            switch (d4) {
            case 0x0: case 0x1: case 0x2: ea_reg(n); store(sz(d4), S(m), st); return true;                 // MOV.x Rm,@Rn
            case 0x4: case 0x5: case 0x6: {                                                                // MOV.x Rm,@-Rn
                const unsigned s = sz(d4 - 4);
                ea_reg(n, -int32_t(s)); store(s, S(m), st); a.mov_reg(D(n), W2); return true;              // value read before the decrement
            }
            case 0x8: a.tst_reg(S(n), S(m)); set_t(EQ); return true;                                       // TST
            case 0x9: { const u32 r = S(m); a.and_reg(SD(n), S(n), r); return true; }
            case 0xA: { const u32 r = S(m); a.eor_reg(SD(n), S(n), r); return true; }
            case 0xB: { const u32 r = S(m); a.orr_reg(SD(n), S(n), r); return true; }
            case 0xD: a.lsl_imm(W0, S(m), 16); a.lsr_imm(W1, S(n), 16); a.orr_reg(D(n), W0, W1); return true;   // XTRCT
            case 0xE: a.uxth(W0, S(n)); a.uxth(W1, S(m)); a.mul(W0, W0, W1); raw_stw(W0, MACL()); return true;  // MULU.W
            case 0xF: a.sxth(W0, S(n)); a.sxth(W1, S(m)); a.mul(W0, W0, W1); raw_stw(W0, MACL()); return true;  // MULS.W
            }
            return false;
        case 0x3: {
            u32 cc = 0;
            switch (d4) {
            case 0x0: cc = EQ; break;      // CMP/EQ
            case 0x2: cc = HS; break;      // CMP/HS
            case 0x3: cc = GE; break;      // CMP/GE
            case 0x4: div1(n, m); return true;                                                             // DIV1
            case 0x6: cc = HI; break;      // CMP/HI
            case 0x7: cc = GT; break;      // CMP/GT
            case 0x8: { const u32 r = S(m); a.sub_reg(SD(n), S(n), r); return true; }                      // SUB
            case 0xC: { const u32 r = S(m); a.add_reg(SD(n), S(n), r); return true; }                      // ADD
            default: return false;
            }
            a.cmp_reg(S(n), S(m)); set_t(cc); return true;
        }
        case 0x4:
            if ((op & 0x80) && ((op & 0xF) == 0x7 || (op & 0xF) == 0x3 || (op & 0xF) == 0xE)) {          // banked LDC/STC
                if (!md) return false;                                                                     // privileged
                const int bk = j.o_rother_ + int(4 * (m & 7));
                if ((op & 0xF) == 0x3) { ea_reg(n, -4); raw_ldw(W3, bk); store(4, W3, st); a.mov_reg(D(n), W2); return true; }   // STC.L Rm_BANK,@-Rn
                if ((op & 0xF) == 0xE) { raw_stw(S(n), bk); return true; }                                 // LDC Rn,Rm_BANK
                ea_reg(n); load(4, st, W0); { const u32 r = SD(n); a.add_imm(r, r, 4); } raw_stw(W0, bk); return true;   // LDC.L @Rn+,Rm_BANK
            }
            switch (d8) {
            case 0x00: case 0x20: { const u32 r = SD(n); a.lsr_imm(W1, r, 31); a.lsl_imm(r, r, 1); set_t_reg(W1); return true; }   // SHLL / SHAL
            case 0x01: { const u32 r = SD(n); a.and_imm(W1, r, 1); a.lsr_imm(r, r, 1); set_t_reg(W1); return true; }              // SHLR
            case 0x21: { const u32 r = SD(n); a.and_imm(W1, r, 1); a.sar_imm(r, r, 1); set_t_reg(W1); return true; }              // SHAR
            case 0x04: { const u32 r = SD(n); a.lsr_imm(W1, r, 31); a.ror_imm(r, r, 31); set_t_reg(W1); return true; }            // ROTL
            case 0x05: { const u32 r = SD(n); a.and_imm(W1, r, 1); a.ror_imm(r, r, 1); set_t_reg(W1); return true; }              // ROTR
            case 0x24: { const u32 sr = S(kSR); const u32 r = SD(n); a.and_imm(W2, sr, 1); a.lsr_imm(W1, r, 31);                  // ROTCL
                         a.lsl_imm(r, r, 1); a.orr_reg(r, r, W2); set_t_reg(W1); return true; }
            case 0x25: { const u32 sr = S(kSR); const u32 r = SD(n); a.lsl_imm(W2, sr, 31); a.and_imm(W1, r, 1);                  // ROTCR
                         a.lsr_imm(r, r, 1); a.orr_reg(r, r, W2); set_t_reg(W1); return true; }
            case 0x08: { const u32 r = SD(n); a.lsl_imm(r, r, 2); return true; }
            case 0x18: { const u32 r = SD(n); a.lsl_imm(r, r, 8); return true; }
            case 0x28: { const u32 r = SD(n); a.lsl_imm(r, r, 16); return true; }
            case 0x09: { const u32 r = SD(n); a.lsr_imm(r, r, 2); return true; }
            case 0x19: { const u32 r = SD(n); a.lsr_imm(r, r, 8); return true; }
            case 0x29: { const u32 r = SD(n); a.lsr_imm(r, r, 16); return true; }
            case 0x10: { const u32 r = SD(n); a.subs_imm(r, r, 1); set_t(EQ); return true; }               // DT
            case 0x11: a.cmp_imm(S(n), 0); set_t(GE); return true;                                         // CMP/PZ
            case 0x15: a.cmp_imm(S(n), 0); set_t(GT); return true;                                         // CMP/PL
            case 0x0A: raw_stw(S(n), MACH()); return true;                                                 // LDS Rm,MACH
            case 0x1A: raw_stw(S(n), MACL()); return true;
            case 0x2A: raw_stw(S(n), PR()); return true;
            case 0x1E: raw_stw(S(n), GBR()); return true;                                                  // LDC Rm,GBR
            case 0x03: case 0x23: case 0x33: case 0x43: {                                                  // STC.L SR/VBR/SSR/SPC,@-Rn (privileged)
                if (!md) return false;
                ea_reg(n, -4);
                if (d8 == 0x03) store(4, S(kSR), st);
                else { raw_ldw(W3, d8 == 0x23 ? j.o_vbr_ : d8 == 0x33 ? j.o_ssr_ : j.o_spc_); store(4, W3, st); }
                a.mov_reg(D(n), W2); return true;
            }
            case 0x27: case 0x37: case 0x47: {                                                             // LDC.L @Rn+,VBR/SSR/SPC (privileged)
                if (!md) return false;
                ea_reg(n); load(4, st, W0); { const u32 r = SD(n); a.add_imm(r, r, 4); }
                raw_stw(W0, d8 == 0x27 ? j.o_vbr_ : d8 == 0x37 ? j.o_ssr_ : j.o_spc_); return true;
            }
            case 0x2E: case 0x3E: case 0x4E:                                                               // LDC Rn,VBR/SSR/SPC (privileged)
                if (!md) return false;
                raw_stw(S(n), d8 == 0x2E ? j.o_vbr_ : d8 == 0x3E ? j.o_ssr_ : j.o_spc_); return true;
            case 0x02: case 0x12: case 0x22: case 0x13: {                                                  // STS.L / STC.L GBR  x,@-Rn
                raw_ldw(W3, d8 == 0x02 ? MACH() : d8 == 0x12 ? MACL() : d8 == 0x22 ? PR() : GBR());
                ea_reg(n, -4); store(4, W3, st); a.mov_reg(D(n), W2); return true;
            }
            case 0x06: case 0x16: case 0x26: case 0x17: {                                                  // LDS.L / LDC.L GBR  @Rm+,x
                ea_reg(n); load(4, st, W0); { const u32 r = SD(n); a.add_imm(r, r, 4); }
                raw_stw(W0, d8 == 0x06 ? MACH() : d8 == 0x16 ? MACL() : d8 == 0x26 ? PR() : GBR()); return true;
            }
            }
            return false;
        case 0x5: ea_reg(m, int32_t(d4 * 4)); load(4, st, W0); a.mov_reg(D(n), W0); return true;            // MOV.L @(d,Rm),Rn
        case 0x6:
            switch (d4) {
            case 0x0: case 0x1: case 0x2: ea_reg(m); load(sz(d4), st, W0); a.mov_reg(D(n), W0); return true;   // MOV.x @Rm,Rn
            case 0x3: if (n != m) { const u32 r = S(m); a.mov_reg(D(n), r); } return true;                                     // MOV Rm,Rn
            case 0x4: case 0x5: case 0x6: {                                                                // MOV.x @Rm+,Rn
                const unsigned s = sz(d4 - 4);
                ea_reg(m); load(s, st, W0);
                if (n != m) { const u32 r = SD(m); a.add_imm(r, r, s); }
                a.mov_reg(D(n), W0);
                return true;
            }
            case 0x7: { const u32 r = S(m); a.mvn_reg(D(n), r); return true; }                                                  // NOT
            case 0x8: { const u32 r = S(m); a.rev16(W1, r); a.and_imm(W1, W1, 0xFFFFu); a.and_imm(W0, r, 0xFFFF0000u); a.orr_reg(D(n), W0, W1); return true; }   // SWAP.B
            case 0x9: { const u32 r = S(m); a.ror_imm(D(n), r, 16); return true; }                                              // SWAP.W
            case 0xB: { const u32 r = S(m); a.neg_reg(D(n), r); return true; }                                                  // NEG
            case 0xC: { const u32 r = S(m); a.uxtb(D(n), r); return true; }                                                     // EXTU.B
            case 0xD: { const u32 r = S(m); a.uxth(D(n), r); return true; }                                                     // EXTU.W
            case 0xE: { const u32 r = S(m); a.sxtb(D(n), r); return true; }                                                     // EXTS.B
            case 0xF: { const u32 r = S(m); a.sxth(D(n), r); return true; }                                                     // EXTS.W
            }
            return false;
        case 0x7: { const u32 r = SD(n); addc(r, r, sx8(d8)); return true; }                               // ADD #imm,Rn
        case 0x8:
            switch (n) {
            case 0x0: ea_reg(m, int32_t(d4)); store(1, S(0), st); return true;                             // MOV.B R0,@(d,Rn)
            case 0x1: ea_reg(m, int32_t(d4 * 2)); store(2, S(0), st); return true;
            case 0x4: ea_reg(m, int32_t(d4)); load(1, st, W0); a.mov_reg(D(0), W0); return true;           // MOV.B @(d,Rm),R0
            case 0x5: ea_reg(m, int32_t(d4 * 2)); load(2, st, W0); a.mov_reg(D(0), W0); return true;
            case 0x8: {                                                                                    // CMP/EQ #imm,R0
                const int32_t v = sx8(d8);
                if (v >= 0) a.cmp_imm(S(0), u32(v)); else a.adds_imm(WZR, S(0), u32(-v));                 // (CMN for a negative imm)
                set_t(EQ); return true;
            }
            }
            return false;
        case 0x9: {                                                                                        // MOV.W @(d,PC),Rn
            uint32_t v;
            const uint32_t addr = pc + 4 + d8 * 2;
            if (literal(addr, 2, &v)) { a.mov_imm32(D(n), v); return true; }
            a.mov_imm32(W2, addr); load(2, st, W0); a.mov_reg(D(n), W0); return true;
        }
        case 0xC:
            switch (n) {
            case 0x0: ea_gbr(d8); store(1, S(0), st); return true;
            case 0x1: ea_gbr(d8 * 2); store(2, S(0), st); return true;
            case 0x2: ea_gbr(d8 * 4); store(4, S(0), st); return true;
            case 0x4: ea_gbr(d8); load(1, st, W0); a.mov_reg(D(0), W0); return true;
            case 0x5: ea_gbr(d8 * 2); load(2, st, W0); a.mov_reg(D(0), W0); return true;
            case 0x6: ea_gbr(d8 * 4); load(4, st, W0); a.mov_reg(D(0), W0); return true;
            case 0x7: a.mov_imm32(D(0), ((pc + 4) & ~3u) + d8 * 4); return true;                            // MOVA
            case 0x8: a.mov_imm32(W1, d8); a.tst_reg(S(0), W1); set_t(EQ); return true;                     // TST #imm,R0
            case 0x9: { const u32 r = SD(0); andi(r, r, d8); return true; }
            case 0xA: { const u32 r = SD(0); eori(r, r, d8); return true; }
            case 0xB: { const u32 r = SD(0); orri(r, r, d8); return true; }
            }
            return false;
        case 0xD: {                                                                                        // MOV.L @(d,PC),Rn
            uint32_t v;
            const uint32_t addr = ((pc + 4) & ~3u) + d8 * 4;
            if (literal(addr, 4, &v)) { a.mov_imm32(D(n), v); return true; }
            a.mov_imm32(W2, addr); load(4, st, W0); a.mov_reg(D(n), W0); return true;
        }
        case 0xE: a.mov_imm32(D(n), uint32_t(sx8(d8))); return true;                                       // MOV #imm,Rn
        }
        return false;
    }

    // DIV1 Rm,Rn.  q = old Rn bit 31; Rn = Rn << 1 | T; subtract Rm when old Q == M, else add; tmp1 = the borrow /
    // carry; new Q = q ^ tmp1 ^ M; T = (new Q == M) = !(q ^ tmp1).  (Sh3Cpu::exec spells out the four cases.)
    void div1(unsigned n, unsigned m) {
        const u32 sr = SD(kSR);
        a.mov_reg(W0, S(n));
        a.lsr_imm(W2, W0, 31);                                           // q
        a.and_imm(S28, sr, 1);
        a.lsl_imm(W0, W0, 1); a.orr_reg(W0, W0, S28);
        if (n == m) a.mov_reg(W1, W0);                                   // Rm is the shifted Rn (as in the interpreter)
        else a.mov_reg(W1, S(m));
        a.lsr_imm(S28, sr, 8); a.and_imm(S28, S28, 1);                   // old Q
        a.lsr_imm(S17, sr, 9); a.and_imm(S17, S17, 1);                   // M
        a.cmp_reg(S28, S17);
        const size_t to_add = a.b_cond(NE);
        a.subs_reg(W0, W0, W1); a.cset(S16, LO);                         // borrow
        const size_t join = a.b();
        a.patch(to_add);
        a.adds_reg(W0, W0, W1); a.cset(S16, HS);                         // carry
        a.patch(join);
        a.eor_reg(S16, S16, W2);                                         // q ^ tmp1
        a.eor_reg(W2, S16, S17);                                         // new Q
        a.eor_imm(S16, S16, 1);                                          // T
        a.mov_imm32(S17, ~(SR_Q | SR_T));
        a.and_reg(sr, sr, S17);
        a.lsl_imm(W2, W2, 8); a.orr_reg(sr, sr, W2); a.orr_reg(sr, sr, S16);
        a.mov_reg(D(n), W0);
    }

    // BT/S / BF/S with a native slot.  T is read before the slot (which may change it).  Taken: the slot runs as a
    // delay slot and the block chains to the target.  Not taken: the slot is simply the next instruction (that is
    // what the interpreter does), so the block continues to at + 4.  A slow memory access in the slot re-runs the
    // branch in the interpreter, as for the other branches.  Returns false (nothing emitted) if the slot is not native.
    bool cond_branch_delayed(uint16_t op, uint32_t at, uint16_t slot) {
        const size_t mark = a.code.size();
        const uint32_t valid0 = valid, dirty0 = dirty;
        const bool bts = ((op >> 8) & 0xF) == 0xD;
        a.mov_reg(TMP, S(kSR));
        Stub st;
        st.pending = pending; st.op = op; st.at = at; st.remaining = kBranch; st.exit_after = true; st.dirty_before = dirty;
        if (!native(slot, at + 2, st)) { a.code.resize(mark); valid = valid0; dirty = dirty0; return false; }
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
        const u32 sr = S(kSR);
        flush();
        const size_t other = bt ? a.tbz(sr, 0) : a.tbnz(sr, 0);      // BT: T clear -> fall through; BF: T set
        stwi(PC(), at + 4 + uint32_t(sx8(op & 0xFF)) * 2);
        chain_exit(&bk);
        a.patch_to(other, a.here());
        stwi(PC(), at + 2);
        chain_exit(&bk);
    }

    // BRA, BSR, BRAF, BSRF, JMP, JSR, RTS with a native delay slot (see the x86-64 version for the ordering rules).
    bool branch(uint16_t op, uint32_t at, uint16_t slot) {
        const size_t mark = a.code.size();
        const uint32_t valid0 = valid, dirty0 = dirty;
        const unsigned n = (op >> 8) & 0xF;
        bool dynamic = true, link = false;
        uint32_t target = 0;
        switch (op >> 12) {
        case 0xA: dynamic = false; target = at + 4 + uint32_t(sx12(op & 0xFFF)) * 2; break;               // BRA
        case 0xB: dynamic = false; link = true; target = at + 4 + uint32_t(sx12(op & 0xFFF)) * 2; break;  // BSR
        case 0x0:
            if (op == 0x000B) { raw_ldw(TMP, PR()); break; }                                              // RTS
            a.mov_imm32(S16, at + 4); a.add_reg(TMP, S(n), S16); link = (op & 0xFF) == 0x03; break;      // BSRF / BRAF
        case 0x4: a.mov_reg(TMP, S(n)); link = (op & 0xFF) == 0x0B; break;                                 // JSR / JMP
        default: return false;
        }
        if (link) stwi(PR(), at + 4);
        Stub st;
        st.pending = pending; st.op = op; st.at = at; st.remaining = kBranch; st.exit_after = true; st.dirty_before = dirty;
        if (!native(slot, at + 2, st)) { a.code.resize(mark); valid = valid0; dirty = dirty0; return false; }
        if (!st.from.empty()) stubs.push_back(std::move(st));
        add_count(pending + 2);                                          // the branch and its slot
        pending = 0;
        if (dynamic) raw_stw(TMP, PC());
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
    e.page = page;
    e.page_base = pc & ~0xFFFu;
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
