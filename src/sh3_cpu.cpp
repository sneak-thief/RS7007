#include "rs7000lcd/sh3_cpu.hpp"
#include "rs7000lcd/sh3_jit.hpp"

#include <cstdio>
#include <utility>

namespace rs7000lcd {

namespace {
constexpr uint32_t SR_MD = 1u << 30;
constexpr uint32_t SR_T = 1u << 0, SR_S = 1u << 1, SR_Q = 1u << 8, SR_M = 1u << 9, SR_RB = 1u << 29;
constexpr uint32_t SR_MASK = 0x700083F3u;

inline int32_t sx8(uint32_t v) { return int32_t(int8_t(v)); }
inline int32_t sx16(uint32_t v) { return int32_t(int16_t(v)); }
inline int32_t sx12(uint32_t v) { return int32_t(v << 20) >> 20; }
}  // namespace

void Sh3Cpu::set_sr(uint32_t v) {
    v &= SR_MASK;
    if ((v ^ s_.sr) & SR_RB)
        for (int i = 0; i < 8; ++i) std::swap(s_.r[i], s_.rother[i]);
    s_.sr = v;
}

uint32_t& Sh3Cpu::bank(int n) { return s_.rother[n & 7]; }

StopReason Sh3Cpu::run(uint64_t max) {
    const uint64_t end = count_ + max;
    run_end_ = end;
    if (!hooks_.empty() || !breaks_.empty()) {          // hooks / breakpoints: the general per-step path
        while (count_ < end) {
            StopReason r = step();
            if (r != StopReason::None) return r;
        }
        return StopReason::MaxInstructions;
    }
    // Same work as step() in a loop, with one try block around many instructions instead of one per step
    // (accept_interrupt() cannot throw, so moving it inside the try changes nothing).
    while (count_ < end) {
        try {
            while (count_ < end) {
                reason_ = StopReason::None;
                if (intc_.any()) accept_interrupt();
                if (sleeping_) { stop(StopReason::Sleep, "sleeping until an interrupt"); return reason_; }
                if (native_filter_[(s_.pc >> 1) & 1023] && run_native(s_.pc)) {
                    if (reason_ != StopReason::None) return reason_;
                    continue;
                }
                if (jit_wanted_) {                       // a translated block, if there is one for this pc
                    if (!jit_) jit_.reset(new Sh3Jit(*this));
                    if (jit_->run_block(end)) {
                        if (reason_ != StopReason::None) return reason_;
                        continue;
                    }
                }
                const uint32_t pc = s_.pc;
                last_pc_ = pc;
                cur_pc_ = pc;
                const uint16_t op = fetch16(pc);
                cur_op_ = op;
                s_.pc = pc + 2;
                ++count_;
                exec(op, pc);
                if (reason_ != StopReason::None) return reason_;
            }
        } catch (const Sh3Fault& f) {
            take_exception(f);
            if (reason_ != StopReason::None) return reason_;
        }
    }
    return StopReason::MaxInstructions;
}

StopReason Sh3Cpu::step() {
    reason_ = StopReason::None;
    run_end_ = count_;
    if (intc_.any()) accept_interrupt();
    if (sleeping_) { stop(StopReason::Sleep, "sleeping until an interrupt"); return reason_; }
    const uint32_t pc = s_.pc;
    if (!hooks_.empty()) {
        auto it = hooks_.find(pc);
        if (it != hooks_.end() && it->second(*this)) return reason_;
    }
    if (native_filter_[(pc >> 1) & 1023] && run_native(pc)) return reason_;
    if (!breaks_.empty() && breaks_.count(pc)) {
        char b[48];
        std::snprintf(b, sizeof b, "breakpoint at %08X", pc);
        stop(StopReason::Breakpoint, b);
        breaks_.erase(pc);   // one-shot so the run can be resumed
        return reason_;
    }
    last_pc_ = pc;
    cur_pc_ = pc;
    try {
        const uint16_t op = fetch16(pc);
        cur_op_ = op;
        s_.pc = pc + 2;
        ++count_;
        exec(op, pc);
    } catch (const Sh3Fault& f) {
        take_exception(f);
    }
    return reason_;
}

bool Sh3Cpu::run_native(uint32_t pc) {
    auto it = natives_.find(pc);
    return it != natives_.end() && it->second(*this);
}

// Runs the delay-slot instruction of the branch at `branch_pc_`, then jumps.
void Sh3Cpu::branch_delay(uint32_t target) {
    const uint32_t slot_pc = branch_pc_ + 2;
    const bool was = in_delay_;
    in_delay_ = true;                       // faults from here on report the branch as the restart address
    cur_pc_ = slot_pc;
    const uint16_t sop = fetch16(slot_pc);
    cur_op_ = sop;
    ++count_;
    s_.pc = slot_pc + 2;
    exec(sop, slot_pc);
    in_delay_ = was;
    if (reason_ == StopReason::None) s_.pc = target;
}

bool Sh3Cpu::exec(uint16_t op, uint32_t pc) {
    uint32_t* r = s_.r;
    const unsigned n = (op >> 8) & 0xF, m = (op >> 4) & 0xF;
    const unsigned d4 = op & 0xF, d8 = op & 0xFF;
    if (!in_delay_) branch_pc_ = pc;
    cur_pc_ = pc;
    cur_op_ = op;

    auto illegal = [&]() -> bool {
        Sh3Fault f;
        f.code = in_delay_ ? sh3exc::SlotIllegal : sh3exc::Illegal;
        throw f;
    };
    // privileged instruction in user mode -> general illegal instruction exception
    auto priv = [&]() { if (!(s_.sr & SR_MD)) illegal(); };
    if (in_delay_ && slot_illegal(op)) return illegal();

    switch (op >> 12) {
    case 0x0:
        switch (op & 0xF) {
        case 0x2:
            if (m & 8) { priv(); r[n] = bank(m & 7); return true; }               // STC Rm_BANK,Rn
            switch (m) {
                case 0: priv(); r[n] = s_.sr; return true;
                case 1: r[n] = s_.gbr; return true;
                case 2: priv(); r[n] = s_.vbr; return true;
                case 3: priv(); r[n] = s_.ssr; return true;
                case 4: priv(); r[n] = s_.spc; return true;
            }
            return illegal();
        case 0x3:
            if (m == 0) { uint32_t t = pc + 4 + r[n]; s_.pr = pc + 4; branch_delay(t); return true; }   // BSRF
            if (m == 2) { branch_delay(pc + 4 + r[n]); return true; }                                   // BRAF
            if (m == 8) return true;                                                                    // PREF
            return illegal();
        case 0x4: st8(r[n] + r[0], uint8_t(r[m])); return true;                    // MOV.B Rm,@(R0,Rn)
        case 0x5: st16(r[n] + r[0], uint16_t(r[m])); return true;
        case 0x6: st32(r[n] + r[0], r[m]); return true;
        case 0x7: s_.macl = r[n] * r[m]; return true;                              // MUL.L
        case 0x8:
            switch (op) {
                case 0x0008: set_t(false); return true;                            // CLRT
                case 0x0018: set_t(true); return true;                             // SETT
                case 0x0028: s_.mach = s_.macl = 0; return true;                   // CLRMAC
                case 0x0038: priv(); ldtlb(); return true;                              // LDTLB
                case 0x0048: setbit(SR_S, false); return true;                     // CLRS
                case 0x0058: setbit(SR_S, true); return true;                      // SETS
            }
            return illegal();
        case 0x9:
            if (op == 0x0009) return true;                                         // NOP
            if (op == 0x0019) { setbit(SR_M, false); setbit(SR_Q, false); set_t(false); return true; }   // DIV0U
            if (m == 2) { r[n] = s_.sr & 1; return true; }                         // MOVT
            return illegal();
        case 0xA:
            if (m == 0) { r[n] = s_.mach; return true; }
            if (m == 1) { r[n] = s_.macl; return true; }
            if (m == 2) { r[n] = s_.pr; return true; }
            return illegal();
        case 0xB:
            if (op == 0x000B) { branch_delay(s_.pr); return true; }                // RTS
            if (op == 0x001B) { priv(); sleeping_ = true; stop(StopReason::Sleep, "SLEEP executed"); return false; }
            if (op == 0x002B) { priv(); const uint32_t t = s_.spc; const uint32_t ssr = s_.ssr; branch_delay(t); set_sr(ssr); return true; }  // RTE
            return illegal();
        case 0xC: r[n] = uint32_t(sx8(ld8(r[m] + r[0]))); return true;             // MOV.B @(R0,Rm),Rn
        case 0xD: r[n] = uint32_t(sx16(ld16(r[m] + r[0]))); return true;
        case 0xE: r[n] = ld32(r[m] + r[0]); return true;
        case 0xF: {                                                                // MAC.L @Rm+,@Rn+
            const int32_t a = int32_t(ld32(r[n])); r[n] += 4;
            const int32_t b = int32_t(ld32(r[m])); r[m] += 4;
            int64_t acc = int64_t((uint64_t(s_.mach) << 32) | s_.macl) + int64_t(a) * int64_t(b);
            if (s_.sr & SR_S) {
                const int64_t hi = (int64_t(1) << 47) - 1, lo = -(int64_t(1) << 47);
                if (acc > hi) acc = hi; else if (acc < lo) acc = lo;
            }
            s_.mach = uint32_t(uint64_t(acc) >> 32);
            s_.macl = uint32_t(acc);
            return true;
        }
        }
        return illegal();

    case 0x1: st32(r[n] + d4 * 4, r[m]); return true;                              // MOV.L Rm,@(disp,Rn)

    case 0x2:
        switch (d4) {
        case 0x0: st8(r[n], uint8_t(r[m])); return true;
        case 0x1: st16(r[n], uint16_t(r[m])); return true;
        case 0x2: st32(r[n], r[m]); return true;
        case 0x4: { const uint32_t v = r[m]; r[n] -= 1; st8(r[n], uint8_t(v)); return true; }
        case 0x5: { const uint32_t v = r[m]; r[n] -= 2; st16(r[n], uint16_t(v)); return true; }
        case 0x6: { const uint32_t v = r[m]; r[n] -= 4; st32(r[n], v); return true; }
        case 0x7:                                                                  // DIV0S
            setbit(SR_Q, (r[n] >> 31) & 1);
            setbit(SR_M, (r[m] >> 31) & 1);
            set_t(((r[n] ^ r[m]) >> 31) & 1);
            return true;
        case 0x8: set_t((r[n] & r[m]) == 0); return true;                          // TST
        case 0x9: r[n] &= r[m]; return true;
        case 0xA: r[n] ^= r[m]; return true;
        case 0xB: r[n] |= r[m]; return true;
        case 0xC: {                                                                // CMP/STR
            const uint32_t x = r[n] ^ r[m];
            set_t(!(x & 0xFF000000u) || !(x & 0x00FF0000u) || !(x & 0x0000FF00u) || !(x & 0x000000FFu));
            return true;
        }
        case 0xD: r[n] = (r[m] << 16) | (r[n] >> 16); return true;                 // XTRCT
        case 0xE: s_.macl = uint32_t(uint16_t(r[n])) * uint32_t(uint16_t(r[m])); return true;                    // MULU.W
        case 0xF: s_.macl = uint32_t(int32_t(int16_t(r[n])) * int32_t(int16_t(r[m]))); return true;               // MULS.W
        }
        return illegal();

    case 0x3:
        switch (d4) {
        case 0x0: set_t(r[n] == r[m]); return true;
        case 0x2: set_t(r[n] >= r[m]); return true;                                // CMP/HS
        case 0x3: set_t(int32_t(r[n]) >= int32_t(r[m])); return true;              // CMP/GE
        case 0x4: {                                                                // DIV1
            const bool old_q = getbit(SR_Q), mm = getbit(SR_M);
            bool q = (r[n] >> 31) & 1;
            r[n] = (r[n] << 1) | (s_.sr & 1);
            uint32_t tmp0 = r[n];
            bool tmp1;
            if (!old_q) {
                if (!mm) { r[n] -= r[m]; tmp1 = r[n] > tmp0; q = q ? !tmp1 : tmp1; }
                else     { r[n] += r[m]; tmp1 = r[n] < tmp0; q = q ? tmp1 : !tmp1; }
            } else {
                if (!mm) { r[n] += r[m]; tmp1 = r[n] < tmp0; q = q ? !tmp1 : tmp1; }
                else     { r[n] -= r[m]; tmp1 = r[n] > tmp0; q = q ? tmp1 : !tmp1; }
            }
            setbit(SR_Q, q);
            set_t(q == mm);
            return true;
        }
        case 0x5: { const uint64_t p = uint64_t(r[n]) * uint64_t(r[m]); s_.mach = uint32_t(p >> 32); s_.macl = uint32_t(p); return true; }   // DMULU.L
        case 0x6: set_t(r[n] > r[m]); return true;                                 // CMP/HI
        case 0x7: set_t(int32_t(r[n]) > int32_t(r[m])); return true;               // CMP/GT
        case 0x8: r[n] -= r[m]; return true;
        case 0xA: {                                                                // SUBC
            const uint32_t t1 = r[n] - r[m], t0 = r[n];
            r[n] = t1 - (s_.sr & 1);
            set_t((t0 < t1) || (t1 < r[n]));
            return true;
        }
        case 0xB: {                                                                // SUBV
            const int32_t a = int32_t(r[n]), b = int32_t(r[m]);
            const int32_t res = int32_t(uint32_t(a) - uint32_t(b));
            set_t(((a ^ b) & (a ^ res)) < 0);
            r[n] = uint32_t(res);
            return true;
        }
        case 0xC: r[n] += r[m]; return true;
        case 0xD: { const int64_t p = int64_t(int32_t(r[n])) * int64_t(int32_t(r[m])); s_.mach = uint32_t(uint64_t(p) >> 32); s_.macl = uint32_t(p); return true; }  // DMULS.L
        case 0xE: {                                                                // ADDC
            const uint32_t t1 = r[n] + r[m], t0 = r[n];
            r[n] = t1 + (s_.sr & 1);
            set_t((t0 > t1) || (t1 > r[n]));
            return true;
        }
        case 0xF: {                                                                // ADDV
            const int32_t a = int32_t(r[n]), b = int32_t(r[m]);
            const int32_t res = int32_t(uint32_t(a) + uint32_t(b));
            set_t((~(a ^ b) & (a ^ res)) < 0);
            r[n] = uint32_t(res);
            return true;
        }
        }
        return illegal();

    case 0x4: {
        // banked LDC/STC forms: 0100 mmmm 1nnn xxxx
        if ((op & 0x8F) == 0x87 || (op & 0x8F) == 0x83 || (op & 0x8F) == 0x8E) priv();
        if ((op & 0x8F) == 0x87) { bank(m & 7) = ld32(r[n]); r[n] += 4; return true; }          // LDC.L @Rm+,Rn_BANK
        if ((op & 0x8F) == 0x83) { r[n] -= 4; st32(r[n], bank(m & 7)); return true; }            // STC.L Rn_BANK,@-Rm
        if ((op & 0x8F) == 0x8E) { bank(m & 7) = r[n]; return true; }                            // LDC Rm,Rn_BANK
        switch (d8) {
        case 0x00: set_t(r[n] >> 31); r[n] <<= 1; return true;                                   // SHLL
        case 0x01: set_t(r[n] & 1); r[n] >>= 1; return true;                                     // SHLR
        case 0x02: r[n] -= 4; st32(r[n], s_.mach); return true;                                  // STS.L MACH,@-Rn
        case 0x03: priv(); r[n] -= 4; st32(r[n], s_.sr); return true;                                    // STC.L SR,@-Rn
        case 0x04: { const uint32_t c = r[n] >> 31; r[n] = (r[n] << 1) | c; set_t(c); return true; }   // ROTL
        case 0x05: { const uint32_t c = r[n] & 1; r[n] = (r[n] >> 1) | (c << 31); set_t(c); return true; }   // ROTR
        case 0x06: s_.mach = ld32(r[n]); r[n] += 4; return true;                                 // LDS.L @Rm+,MACH
        case 0x07: priv(); { const uint32_t v = ld32(r[n]); r[n] += 4; set_sr(v); return true; }         // LDC.L @Rm+,SR
        case 0x08: r[n] <<= 2; return true;
        case 0x09: r[n] >>= 2; return true;
        case 0x0A: s_.mach = r[n]; return true;
        case 0x0B: { const uint32_t t = r[n]; s_.pr = pc + 4; branch_delay(t); return true; }    // JSR
        case 0x0E: priv(); set_sr(r[n]); return true;                                                    // LDC Rm,SR
        case 0x10: r[n] -= 1; set_t(r[n] == 0); return true;                                     // DT
        case 0x11: set_t(int32_t(r[n]) >= 0); return true;                                       // CMP/PZ
        case 0x12: r[n] -= 4; st32(r[n], s_.macl); return true;
        case 0x13: r[n] -= 4; st32(r[n], s_.gbr); return true;
        case 0x15: set_t(int32_t(r[n]) > 0); return true;                                        // CMP/PL
        case 0x16: s_.macl = ld32(r[n]); r[n] += 4; return true;
        case 0x17: s_.gbr = ld32(r[n]); r[n] += 4; return true;
        case 0x18: r[n] <<= 8; return true;
        case 0x19: r[n] >>= 8; return true;
        case 0x1A: s_.macl = r[n]; return true;
        case 0x1B: { const uint8_t v = ld8(r[n]); set_t(v == 0); st8(r[n], v | 0x80); return true; }   // TAS.B
        case 0x1E: s_.gbr = r[n]; return true;
        case 0x20: set_t(r[n] >> 31); r[n] <<= 1; return true;                                   // SHAL
        case 0x21: set_t(r[n] & 1); r[n] = uint32_t(int32_t(r[n]) >> 1); return true;            // SHAR
        case 0x22: r[n] -= 4; st32(r[n], s_.pr); return true;
        case 0x23: priv(); r[n] -= 4; st32(r[n], s_.vbr); return true;
        case 0x24: { const uint32_t c = r[n] >> 31; r[n] = (r[n] << 1) | (s_.sr & 1); set_t(c); return true; }   // ROTCL
        case 0x25: { const uint32_t c = r[n] & 1; r[n] = (r[n] >> 1) | ((s_.sr & 1) << 31); set_t(c); return true; }   // ROTCR
        case 0x26: s_.pr = ld32(r[n]); r[n] += 4; return true;
        case 0x27: priv(); s_.vbr = ld32(r[n]); r[n] += 4; return true;
        case 0x28: r[n] <<= 16; return true;
        case 0x29: r[n] >>= 16; return true;
        case 0x2A: s_.pr = r[n]; return true;
        case 0x2B: branch_delay(r[n]); return true;                                              // JMP
        case 0x2E: priv(); s_.vbr = r[n]; return true;
        case 0x33: priv(); r[n] -= 4; st32(r[n], s_.ssr); return true;
        case 0x37: priv(); s_.ssr = ld32(r[n]); r[n] += 4; return true;
        case 0x3E: priv(); s_.ssr = r[n]; return true;
        case 0x43: priv(); r[n] -= 4; st32(r[n], s_.spc); return true;
        case 0x47: priv(); s_.spc = ld32(r[n]); r[n] += 4; return true;
        case 0x4E: priv(); s_.spc = r[n]; return true;
        }
        switch (d4) {
        case 0xC: {                                                                              // SHAD Rm,Rn
            const int32_t sh = int32_t(r[m]);
            if (sh >= 0) r[n] <<= (sh & 0x1F);
            else { const int c = (-sh) & 0x1F; r[n] = c ? uint32_t(int32_t(r[n]) >> c) : uint32_t(int32_t(r[n]) >> 31); }
            return true;
        }
        case 0xD: {                                                                              // SHLD Rm,Rn
            const int32_t sh = int32_t(r[m]);
            if (sh >= 0) r[n] <<= (sh & 0x1F);
            else { const int c = (-sh) & 0x1F; r[n] = c ? (r[n] >> c) : 0; }
            return true;
        }
        case 0xF: {                                                                              // MAC.W @Rm+,@Rn+
            const int32_t a = sx16(ld16(r[n])); r[n] += 2;
            const int32_t b = sx16(ld16(r[m])); r[m] += 2;
            const int64_t p = int64_t(a) * int64_t(b);
            if (s_.sr & SR_S) {
                int64_t sum = int64_t(int32_t(s_.macl)) + p;
                if (sum > INT32_MAX) { sum = INT32_MAX; s_.mach = 1; }
                else if (sum < INT32_MIN) { sum = INT32_MIN; s_.mach = 1; }
                s_.macl = uint32_t(int32_t(sum));
            } else {
                const int64_t acc = int64_t((uint64_t(s_.mach) << 32) | s_.macl) + p;
                s_.mach = uint32_t(uint64_t(acc) >> 32);
                s_.macl = uint32_t(acc);
            }
            return true;
        }
        }
        return illegal();
    }

    case 0x5: r[n] = ld32(r[m] + d4 * 4); return true;                              // MOV.L @(disp,Rm),Rn

    case 0x6:
        switch (d4) {
        case 0x0: r[n] = uint32_t(sx8(ld8(r[m]))); return true;
        case 0x1: r[n] = uint32_t(sx16(ld16(r[m]))); return true;
        case 0x2: r[n] = ld32(r[m]); return true;
        case 0x3: r[n] = r[m]; return true;
        case 0x4: { const uint32_t v = uint32_t(sx8(ld8(r[m]))); if (n != m) r[m] += 1; r[n] = v; return true; }
        case 0x5: { const uint32_t v = uint32_t(sx16(ld16(r[m]))); if (n != m) r[m] += 2; r[n] = v; return true; }
        case 0x6: { const uint32_t v = ld32(r[m]); if (n != m) r[m] += 4; r[n] = v; return true; }
        case 0x7: r[n] = ~r[m]; return true;
        case 0x8: r[n] = (r[m] & 0xFFFF0000u) | ((r[m] & 0xFF) << 8) | ((r[m] >> 8) & 0xFF); return true;   // SWAP.B
        case 0x9: r[n] = (r[m] << 16) | (r[m] >> 16); return true;                                       // SWAP.W
        case 0xA: { const uint32_t t = 0 - r[m]; const uint32_t res = t - (s_.sr & 1); set_t((0 < t) || (t < res)); r[n] = res; return true; }   // NEGC
        case 0xB: r[n] = 0 - r[m]; return true;
        case 0xC: r[n] = r[m] & 0xFF; return true;
        case 0xD: r[n] = r[m] & 0xFFFF; return true;
        case 0xE: r[n] = uint32_t(sx8(r[m])); return true;
        case 0xF: r[n] = uint32_t(sx16(r[m])); return true;
        }
        return illegal();

    case 0x7: r[n] += uint32_t(sx8(d8)); return true;

    case 0x8:
        switch (n) {
        case 0x0: st8(r[m] + d4, uint8_t(r[0])); return true;                       // MOV.B R0,@(disp,Rn)
        case 0x1: st16(r[m] + d4 * 2, uint16_t(r[0])); return true;
        case 0x4: r[0] = uint32_t(sx8(ld8(r[m] + d4))); return true;                // MOV.B @(disp,Rm),R0
        case 0x5: r[0] = uint32_t(sx16(ld16(r[m] + d4 * 2))); return true;
        case 0x8: set_t(r[0] == uint32_t(sx8(d8))); return true;                    // CMP/EQ #imm,R0
        case 0x9: if (s_.sr & 1) s_.pc = pc + 4 + uint32_t(sx8(d8)) * 2; return true;          // BT
        case 0xB: if (!(s_.sr & 1)) s_.pc = pc + 4 + uint32_t(sx8(d8)) * 2; return true;       // BF
        case 0xD: if (s_.sr & 1) branch_delay(pc + 4 + uint32_t(sx8(d8)) * 2); return true;     // BT/S
        case 0xF: if (!(s_.sr & 1)) branch_delay(pc + 4 + uint32_t(sx8(d8)) * 2); return true;  // BF/S
        }
        return illegal();

    case 0x9: r[n] = uint32_t(sx16(ld16(pc + 4 + d8 * 2))); return true;            // MOV.W @(disp,PC),Rn
    case 0xA: branch_delay(pc + 4 + uint32_t(sx12(op & 0xFFF)) * 2); return true;   // BRA
    case 0xB: s_.pr = pc + 4; branch_delay(pc + 4 + uint32_t(sx12(op & 0xFFF)) * 2); return true;   // BSR

    case 0xC:
        switch (n) {
        case 0x0: st8(s_.gbr + d8, uint8_t(r[0])); return true;
        case 0x1: st16(s_.gbr + d8 * 2, uint16_t(r[0])); return true;
        case 0x2: st32(s_.gbr + d8 * 4, r[0]); return true;
        case 0x3: {
            if (trap_ && trap_(*this, d8)) return true;
            Sh3Fault f;
            f.code = sh3exc::Trapa;
            f.imm = d8;
            // Taken here rather than thrown: the kernel calls TRAPA ~50 000 times per second of unit time and a C++
            // throw costs microseconds.  Same effect as the catch in run()/step() (TRAPA is never in a delay slot:
            // that is a slot-illegal instruction, raised above).
            take_exception(f);
            return true;
        }
        case 0x4: r[0] = uint32_t(sx8(ld8(s_.gbr + d8))); return true;
        case 0x5: r[0] = uint32_t(sx16(ld16(s_.gbr + d8 * 2))); return true;
        case 0x6: r[0] = ld32(s_.gbr + d8 * 4); return true;
        case 0x7: r[0] = ((pc + 4) & ~3u) + d8 * 4; return true;                    // MOVA
        case 0x8: set_t((r[0] & d8) == 0); return true;
        case 0x9: r[0] &= d8; return true;
        case 0xA: r[0] ^= d8; return true;
        case 0xB: r[0] |= d8; return true;
        case 0xC: set_t((ld8(s_.gbr + r[0]) & d8) == 0); return true;               // TST.B #imm,@(R0,GBR)
        case 0xD: st8(s_.gbr + r[0], ld8(s_.gbr + r[0]) & d8); return true;
        case 0xE: st8(s_.gbr + r[0], ld8(s_.gbr + r[0]) ^ d8); return true;
        case 0xF: st8(s_.gbr + r[0], ld8(s_.gbr + r[0]) | d8); return true;
        }
        return illegal();

    case 0xD: r[n] = ld32(((pc + 4) & ~3u) + d8 * 4); return true;                  // MOV.L @(disp,PC),Rn
    case 0xE: r[n] = uint32_t(sx8(d8)); return true;                                // MOV #imm,Rn
    default: return illegal();                                                      // 0xF: FPU, not present
    }
}

}  // namespace rs7000lcd
