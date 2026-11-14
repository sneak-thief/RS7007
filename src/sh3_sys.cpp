// SH-3 system side: memory access path (alignment, privilege, MMU), exceptions,
// interrupts, on-chip CPU-core registers, TLB and cache arrays.
#include <cstdio>
#include <utility>

#include "rs7000lcd/sh3_cpu.hpp"

namespace rs7000lcd {

namespace {
constexpr uint32_t SR_MD = 1u << 30, SR_RB = 1u << 29, SR_BL = 1u << 28;
constexpr uint32_t SR_MASK = 0x700083F3u;
constexpr uint32_t PTEL_V = 1u << 8, PTEL_SZ = 1u << 4, PTEL_C = 1u << 3, PTEL_D = 1u << 2, PTEL_SH = 1u << 1;

// CPU-core registers in the P4 window
constexpr uint32_t K_TRA = 0xFFFFFFD0, K_EXPEVT = 0xFFFFFFD4, K_INTEVT = 0xFFFFFFD8, K_MMUCR = 0xFFFFFFE0,
                   K_CCR = 0xFFFFFFEC, K_PTEH = 0xFFFFFFF0, K_PTEL = 0xFFFFFFF4, K_TTB = 0xFFFFFFF8, K_TEA = 0xFFFFFFFC;
constexpr uint32_t K_INTEVT2 = 0xA4000000;
}  // namespace

// ---- reset ---------------------------------------------------------------

void Sh3Cpu::reset(bool power_on) {
    s_.expevt = power_on ? sh3exc::PowerOnReset : sh3exc::ManualReset;
    s_.sr = 0x700000F0;
    s_.vbr = 0;
    s_.pc = 0xA0000000;
    s_.mmucr = 0;
    s_.ccr = 0;
    for (auto& w : tlb_) for (auto& e : w) e = TlbEntry{};
    cache_addr_.clear();
    cache_data_.clear();
    sleeping_ = false;
    in_delay_ = false;
    if (power_on) intc_.reset();
}

// ---- memory access path ----------------------------------------------------

void Sh3Cpu::fault_addr(uint32_t va, Acc acc) {
    Sh3Fault f;
    f.code = acc == Acc::Write ? sh3exc::AddrErrWrite : sh3exc::AddrErrRead;
    f.addr = va;
    f.has_addr = true;
    throw f;
}

uint32_t Sh3Cpu::xlate(uint32_t va, unsigned size, Acc acc) {
    if (va & (size - 1)) fault_addr(va, acc);
    const uint32_t top = va >> 29;
    if (top >= 4) {
        if (!(s_.sr & SR_MD)) fault_addr(va, acc);       // P1/P2/P3/P4 are privileged-only
        if (top != 6) return va;                          // P1, P2, P4: no translation
    }
    if (!(s_.mmucr & MMUCR_AT)) return va;                // MMU off: the bus takes the low 29 bits
    return tlb_translate(va, acc, false, nullptr);
}

// With dry=true nothing is raised or modified; *ok tells whether it would have translated.
uint32_t Sh3Cpu::tlb_translate(uint32_t va, Acc acc, bool dry, bool* ok) {
    const uint8_t asid = uint8_t(s_.pteh);
    unsigned idx = (va >> 12) & 31;
    if (s_.mmucr & MMUCR_IX) idx ^= asid & 31;
    const bool write = acc == Acc::Write;
    const bool user = !(s_.sr & SR_MD);
    auto raise = [&](uint32_t code) -> uint32_t {
        if (dry) { *ok = false; return 0; }
        Sh3Fault f;
        f.code = code; f.addr = va; f.has_addr = true; f.tlb = true;
        throw f;
    };
    for (unsigned w = 0; w < 4; ++w) {
        const TlbEntry& e = tlb_[w][idx];
        if (!e.v) continue;
        const uint32_t mask = e.sz4k ? 0xFFFFF000u : 0xFFFFFC00u;
        if ((e.vpn & mask) != (va & mask)) continue;
        if (!e.sh && !(s_.mmucr & MMUCR_SV) && e.asid != asid) continue;
        const bool can_read = user ? e.pr >= 2 : true;
        const bool can_write = user ? e.pr == 3 : (e.pr & 1);
        if (write ? !can_write : !can_read) return raise(write ? sh3exc::TlbProtWrite : sh3exc::TlbProtRead);
        if (write && !e.d) return raise(sh3exc::InitialPageWrite);
        if (dry) *ok = true;
        return ((e.ppn & mask) & 0x1FFFFFFFu) | (va & ~mask);
    }
    return raise(write ? sh3exc::TlbMissWrite : sh3exc::TlbMissRead);
}

bool Sh3Cpu::translate_debug(uint32_t va, bool write, uint32_t* pa) {
    const uint32_t top = va >> 29;
    if (top >= 4 && top != 6) { *pa = va & 0x1FFFFFFF; return true; }
    if (!(s_.mmucr & MMUCR_AT)) { *pa = va & 0x1FFFFFFF; return true; }
    bool ok = false;
    const uint32_t r = tlb_translate(va, write ? Acc::Write : Acc::Read, true, &ok);
    if (ok) *pa = r;
    return ok;
}

// On-chip peripheral window shared with the harness: only the INTC registers and
// INTEVT2 are owned by the CPU; everything else there goes to the bus.
bool Sh3Cpu::onchip_access(uint32_t a, unsigned size, bool write, uint32_t* v) {
    const uint32_t pa = a & 0x1FFFFFFF;
    if (pa - 0x04000000u >= 0x20u) return false;
    const uint32_t key = 0xA4000000u | (pa & 0xFF);
    // INTEVT2 is read as a longword by the real kernel (HI7700's interrupt entry reads 0xA4000000 with mov.l and uses the
    // value, shifted right by 2, as an offset into its handler table), so a longword read returns the code in the low
    // bits [I]; a word read at 0xA4000000 returns it as well.
    if (key == K_INTEVT2 && (size == 2 || size == 4)) {
        if (!write) *v = s_.intevt2 & 0xFFFF;
        return true;                                       // read-only
    }
    if (!Sh3Intc::handles(key)) return false;
    if (write) intc_.write(key, size, *v); else *v = intc_.read(key, size);
    return true;
}

bool Sh3Cpu::core_access(uint32_t a, unsigned size, bool write, uint32_t* v) {
    if (a >= 0xFFFFFEE0 && a < 0xFFFFFEE6) {
        if (write) intc_.write(a, size, *v); else *v = intc_.read(a, size);
        return true;
    }
    if (size != 4) return false;
    if (a >= 0xFFFFFFD0) {
        uint32_t* reg = nullptr;
        uint32_t mask = 0xFFFFFFFF;
        switch (a) {
        case K_TRA: reg = &s_.tra; mask = 0x3FC; break;
        case K_EXPEVT: reg = &s_.expevt; mask = 0xFFF; break;
        case K_INTEVT: reg = &s_.intevt; mask = 0xFFF; break;
        case K_MMUCR:
            if (write) {
                if (*v & MMUCR_TF) for (auto& w : tlb_) for (auto& e : w) e.v = false;   // TLB flush, self-clearing
                s_.mmucr = *v & (MMUCR_AT | MMUCR_IX | MMUCR_SV);
            } else *v = s_.mmucr;
            return true;
        case K_CCR:
            if (write) {
                if (*v & 8) for (auto& kv : cache_addr_) kv.second &= ~1u;                // CI: invalidate all lines, self-clearing
                s_.ccr = *v & 0xA7;
            } else *v = s_.ccr;
            return true;
        case K_PTEH: reg = &s_.pteh; mask = 0xFFFFFCFF; break;
        case K_PTEL: reg = &s_.ptel; mask = 0x1FFFFD7E; break;
        case K_TTB: reg = &s_.ttb; break;
        case K_TEA: reg = &s_.tea; break;
        default: return false;
        }
        if (write) *reg = *v & mask; else *v = *reg & mask;
        return true;
    }
    const uint32_t region = a & 0xFF000000u;
    if (region == 0xF0000000u || region == 0xF1000000u) {                 // cache address / data array
        auto& m = region == 0xF0000000u ? cache_addr_ : cache_data_;
        const uint32_t k = a & 0x00FFFFFCu;
        if (write) m[k] = (region == 0xF0000000u) ? (*v & 0xFFFFFC03u) : *v;
        else { auto it = m.find(k); *v = it == m.end() ? 0 : it->second; }
        return true;
    }
    if (region == 0xF2000000u || region == 0xF3000000u) {                 // TLB address / data array
        const unsigned idx = (a >> 12) & 31, way = (a >> 8) & 3;
        if (region == 0xF2000000u) {
            if (write) {
                if (a & 0x80) {                                           // associative write: only invalidates a matching entry
                    for (unsigned w = 0; w < 4; ++w) {
                        TlbEntry& e = tlb_[w][idx];
                        const uint32_t mask = e.sz4k ? 0xFFFFF000u : 0xFFFFFC00u;
                        if (e.v && (e.vpn & mask) == (*v & mask) && (e.sh || e.asid == uint8_t(*v))) e.v = (*v & 0x100) != 0;
                    }
                } else {
                    TlbEntry& e = tlb_[way][idx];
                    e.vpn = *v & 0xFFFFFC00u; e.asid = uint8_t(*v); e.v = (*v & 0x100) != 0;
                }
            } else {
                const TlbEntry& e = tlb_[way][idx];
                *v = e.vpn | (e.v ? 0x100u : 0) | e.asid;
            }
        } else {
            TlbEntry& e = tlb_[way][idx];
            if (write) {
                e.ppn = *v & 0x1FFFFC00u; e.pr = (*v >> 5) & 3; e.sz4k = (*v & PTEL_SZ) != 0;
                e.c = (*v & PTEL_C) != 0; e.d = (*v & PTEL_D) != 0; e.sh = (*v & PTEL_SH) != 0;
            } else {
                *v = e.ppn | (e.pr << 5) | (e.sz4k ? PTEL_SZ : 0) | (e.c ? PTEL_C : 0) | (e.d ? PTEL_D : 0) | (e.sh ? PTEL_SH : 0);
            }
        }
        return true;
    }
    return false;
}

void Sh3Cpu::ldtlb() {
    unsigned idx = (s_.pteh >> 12) & 31;
    if (s_.mmucr & MMUCR_IX) idx ^= s_.pteh & 31;
    TlbEntry& e = tlb_[rc_++ & 3][idx];
    e.vpn = s_.pteh & 0xFFFFFC00u;
    e.asid = uint8_t(s_.pteh);
    e.ppn = s_.ptel & 0x1FFFFC00u;
    e.v = (s_.ptel & PTEL_V) != 0;
    e.pr = (s_.ptel >> 5) & 3;
    e.sz4k = (s_.ptel & PTEL_SZ) != 0;
    e.c = (s_.ptel & PTEL_C) != 0;
    e.d = (s_.ptel & PTEL_D) != 0;
    e.sh = (s_.ptel & PTEL_SH) != 0;
}

#define SH3_ACCESS_READ(NAME, TYPE, SIZE, BUSCALL)                                  \
    TYPE Sh3Cpu::NAME(uint32_t va) {                                                \
        const uint32_t a = xlate(va, SIZE, Acc::Read);                              \
        uint32_t v;                                                                 \
        if (a >= 0xE0000000u) { if (core_access(a, SIZE, false, &v)) return TYPE(v); } \
        else if (onchip_access(a, SIZE, false, &v)) return TYPE(v);                 \
        return bus_.BUSCALL(a);                                                     \
    }
#define SH3_ACCESS_WRITE(NAME, TYPE, SIZE, BUSCALL)                                 \
    void Sh3Cpu::NAME(uint32_t va, TYPE val) {                                      \
        const uint32_t a = xlate(va, SIZE, Acc::Write);                             \
        uint32_t v = val;                                                           \
        if (a >= 0xE0000000u) { if (core_access(a, SIZE, true, &v)) return; }       \
        else if (onchip_access(a, SIZE, true, &v)) return;                          \
        bus_.BUSCALL(a, val);                                                       \
    }
SH3_ACCESS_READ(ld8, uint8_t, 1, read8)
SH3_ACCESS_READ(ld16, uint16_t, 2, read16)
SH3_ACCESS_READ(ld32, uint32_t, 4, read32)
SH3_ACCESS_WRITE(st8, uint8_t, 1, write8)
SH3_ACCESS_WRITE(st16, uint16_t, 2, write16)
SH3_ACCESS_WRITE(st32, uint32_t, 4, write32)
#undef SH3_ACCESS_READ
#undef SH3_ACCESS_WRITE

uint16_t Sh3Cpu::fetch16_slow(uint32_t va) {
    const uint32_t a = xlate(va, 2, Acc::Fetch);
    const uint16_t v = bus_.read16(a);
    if (!(s_.mmucr & MMUCR_AT) && !(va & 1)) {         // cache the page if the bus serves it from plain memory
        if (const uint8_t* base = bus_.page_for_fetch(a)) {
            fc_tag_ = va & ~0xFFFu; fc_ptr_ = base; fc_md_ = s_.sr & SR_MD; fc_epoch_ = bus_.epoch();
        } else fc_tag_ = 0xFFFFFFFFu;
    }
    return v;
}

// ---- exceptions ----------------------------------------------------------

bool Sh3Cpu::slot_illegal(uint16_t op) {
    switch (op >> 12) {
    case 0x9: case 0xA: case 0xB: case 0xD: return true;                    // MOV.W @(d,PC), BRA, BSR, MOV.L @(d,PC)
    case 0x8: { const unsigned n = (op >> 8) & 0xF; return n == 9 || n == 0xB || n == 0xD || n == 0xF; }   // BT BF BT/S BF/S
    case 0xC: { const unsigned n = (op >> 8) & 0xF; return n == 3 || n == 7; }                             // TRAPA, MOVA
    case 0x0: return (op & 0xF0FF) == 0x0003 || (op & 0xF0FF) == 0x0023 || op == 0x000B || op == 0x002B;   // BSRF BRAF RTS RTE
    case 0x4: { const unsigned lo = op & 0xFF; return lo == 0x0B || lo == 0x2B || lo == 0x0E || lo == 0x07; }  // JSR JMP LDC SR / LDC.L SR
    default: return false;
    }
}

void Sh3Cpu::enter_vector(uint32_t spc, uint32_t offset) {
    s_.spc = spc;
    s_.ssr = s_.sr;
    set_sr(s_.sr | SR_MD | SR_RB | SR_BL);
    s_.pc = s_.vbr + offset;
}

void Sh3Cpu::take_exception(const Sh3Fault& f) {
    const bool slot = in_delay_;
    in_delay_ = false;
    const bool is_trapa = f.code == sh3exc::Trapa;

    if (mode_ == ExceptionMode::Stop) {
        char b[160];
        if (is_trapa) {
            std::snprintf(b, sizeof b, "TRAPA #%u at %08X (kernel call; the kernel is not in the update file)", f.imm, cur_pc_);
            stop(StopReason::Trapa, b);
        } else if (f.code == sh3exc::Illegal || f.code == sh3exc::SlotIllegal) {
            std::snprintf(b, sizeof b, "illegal/unimplemented opcode %04X at %08X%s", cur_op_, cur_pc_, f.code == sh3exc::SlotIllegal ? " (in delay slot)" : "");
            stop(StopReason::Illegal, b);
        } else {
            std::snprintf(b, sizeof b, "exception %03X at %08X (address %08X)", f.code, cur_pc_, f.addr);
            stop(StopReason::Exception, b);
        }
        return;
    }
    if (s_.sr & SR_BL) {
        char b[160];
        std::snprintf(b, sizeof b, "exception %03X at %08X while SR.BL=1 (the hardware would do a manual reset)", f.code, cur_pc_);
        stop(StopReason::Halt, b);
        return;
    }
    s_.expevt = f.code;
    if (f.has_addr) s_.tea = f.addr;
    if (f.tlb) s_.pteh = (f.addr & 0xFFFFFC00u) | (s_.pteh & 0xFF);
    if (is_trapa) s_.tra = f.imm << 2;
    const uint32_t spc = is_trapa ? cur_pc_ + 2 : (slot ? branch_pc_ : cur_pc_);
    const bool tlb_miss = f.code == sh3exc::TlbMissRead || f.code == sh3exc::TlbMissWrite;
    enter_vector(spc, tlb_miss ? 0x400 : 0x100);
}

bool Sh3Cpu::accept_interrupt() {
    if (s_.sr & SR_BL) return false;
    uint32_t code;
    bool nmi = false;
    if (!intc_.poll((s_.sr >> 4) & 15, &code, &nmi)) return false;
    intc_.acknowledge(code);
    s_.intevt = s_.intevt2 = code;
    sleeping_ = false;
    ++interrupts_;
    enter_vector(s_.pc, 0x600);
    return true;
}

}  // namespace rs7000lcd
