// SH-3 JIT tests: the JIT must be indistinguishable from the interpreter.
//
//   * differential fuzzing: random SH-3 code (biased to what the JIT emits natively, with branches, delay slots, every
//     memory form, device accesses, unaligned / privileged / P4 accesses, SR changes, bank switches, TRAPA, illegal
//     opcodes, stores into the code itself) runs on two CPUs, one with the JIT and one without, in random time slices;
//     after every slice the complete CPU state, the memory and the device access log (with the instruction count
//     seen at each access) must be identical.  A device register raises / lowers IRL (an interrupt request in the
//     middle of a block) and another stalls the CPU (Sh3Cpu::stall during an access).
//   * targeted cases: self-modifying code in the running block, a block cut by the budget, a fault inside a block,
//     an interrupt raised by a store in the middle of a block, code changed through Sh3Bus::memory(), and JIT stats.
//
// JIT_FUZZ_PROGRAMS=N runs N random programs instead of the default (a longer soak).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "rs7000lcd/sh3_cpu.hpp"
#include "rs7000lcd/sh3_jit.hpp"

using namespace rs7000lcd;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; auto va = (a); auto vb = (b); if (!(va == vb)) { ++g_fail; \
    std::printf("  FAIL %s:%d: %s == %s (0x%llx vs 0x%llx)\n", __FILE__, __LINE__, #a, #b, (unsigned long long)va, (unsigned long long)vb); } } while (0)

namespace {

constexpr uint32_t kRam = 0x0C000000, kRamSize = 0x10000;
constexpr uint32_t kDev = 0x14000000;
constexpr uint32_t kCode = 0x0C001E00;          // programs cross the page boundary at 0x0C002000
constexpr uint32_t kData = 0x0C008000;

// Logs every access with the CPU's instruction count; reads return a function of (count, offset), so a wrong count
// at the time of an access shows up in the registers too.  Offset 0: write sets IRL; offset 4: write stalls the CPU.
struct TestDevice : BusDevice {
    Sh3Cpu* cpu = nullptr;
    struct Rec { uint64_t count; uint32_t off; unsigned size; bool write; uint32_t value; bool operator==(const Rec& o) const {
        return count == o.count && off == o.off && size == o.size && write == o.write && value == o.value; } };
    std::vector<Rec> log;
    uint32_t read(uint32_t off, unsigned size) override {
        const uint64_t c = cpu->instructions();
        const uint32_t v = uint32_t(c * 2654435761u) ^ (off * 40503u);
        log.push_back({c, off, size, false, v});
        return v;
    }
    void write(uint32_t off, unsigned size, uint32_t v) override {
        log.push_back({cpu->instructions(), off, size, true, v});
        if (off == 0) cpu->intc().set_irl(v & 15);
        else if (off == 4) cpu->stall(v & 63);
    }
};

struct Rig {
    Sh3Bus bus;
    TestDevice dev;
    std::unique_ptr<Sh3Cpu> cpu;
    explicit Rig(bool jit) {
        bus.map_ram("ram", kRam, kRamSize);
        bus.map_device("dev", kDev, 0x1000, 4, dev);
        cpu.reset(new Sh3Cpu(bus));
        cpu->set_jit(jit);
        dev.cpu = cpu.get();
        cpu->reset(true);
        cpu->state().vbr = kRam;
        cpu->state().sr = 0x400000F0;              // MD=1, RB=0, BL=0, IMASK=15
    }
    void w16(uint32_t a, uint16_t v) { bus.write16(a, v); }
    void put(uint32_t at, const std::vector<uint16_t>& code) { for (size_t i = 0; i < code.size(); ++i) w16(at + uint32_t(2 * i), code[i]); }
};

// Exception handlers at VBR (= start of RAM): general +0x100 (return past the faulting instruction), TLB miss +0x400
// (MMU off, then the same), interrupt +0x600 (lower IRL through the device, return).
void install_handlers(Rig& g) {
    g.put(kRam + 0x100, {0x0042, 0x7002, 0x404E, 0x002B, 0x0009});                  // stc spc,r0; add #2,r0; ldc r0,spc; rte; nop
    g.put(kRam + 0x400, {0xE1E0, 0xE200, 0x2122, 0x0042, 0x7002, 0x404E, 0x002B, 0x0009});   // mov #-32,r1; mov #0,r2; mov.l r2,@r1 (MMUCR=0); ...
    g.put(kRam + 0x600, {0xE214, 0x4228, 0x4218, 0xE100, 0x2212, 0x002B, 0x0009});   // r2=0x14000000; mov.l r1(=0),@r2 (IRL 0); rte
}

bool same_state(Rig& a, Rig& b, std::string* why) {
    const Sh3State& x = a.cpu->state();
    const Sh3State& y = b.cpu->state();
    char buf[200];
    for (int i = 0; i < 16; ++i) if (x.r[i] != y.r[i]) { std::snprintf(buf, sizeof buf, "r%d %08X vs %08X", i, x.r[i], y.r[i]); *why = buf; return false; }
    for (int i = 0; i < 8; ++i) if (x.rother[i] != y.rother[i]) { std::snprintf(buf, sizeof buf, "rbank%d %08X vs %08X", i, x.rother[i], y.rother[i]); *why = buf; return false; }
#define F(f) if (x.f != y.f) { std::snprintf(buf, sizeof buf, #f " %08X vs %08X", x.f, y.f); *why = buf; return false; }
    F(pc) F(pr) F(gbr) F(vbr) F(ssr) F(spc) F(mach) F(macl) F(sr) F(tra) F(expevt) F(intevt) F(intevt2) F(mmucr) F(ccr) F(pteh) F(ptel) F(ttb) F(tea)
#undef F
    if (a.cpu->instructions() != b.cpu->instructions()) { std::snprintf(buf, sizeof buf, "count %llu vs %llu", (unsigned long long)a.cpu->instructions(), (unsigned long long)b.cpu->instructions()); *why = buf; return false; }
    if (a.cpu->last_pc() != b.cpu->last_pc()) { std::snprintf(buf, sizeof buf, "last_pc %08X vs %08X", a.cpu->last_pc(), b.cpu->last_pc()); *why = buf; return false; }
    if (a.cpu->sleeping() != b.cpu->sleeping()) { *why = "sleeping"; return false; }
    if (a.cpu->stop_message() != b.cpu->stop_message()) { *why = "stop message: " + a.cpu->stop_message() + " / " + b.cpu->stop_message(); return false; }
    if (*a.bus.memory_view("ram") != *b.bus.memory_view("ram")) {
        const auto& ma = *a.bus.memory_view("ram"); const auto& mb = *b.bus.memory_view("ram");
        size_t i = 0; while (ma[i] == mb[i]) ++i;
        std::snprintf(buf, sizeof buf, "ram differs at %08X", unsigned(kRam + i)); *why = buf; return false;
    }
    if (!(a.dev.log == b.dev.log)) {
        size_t i = 0; while (i < a.dev.log.size() && i < b.dev.log.size() && a.dev.log[i] == b.dev.log[i]) ++i;
        std::snprintf(buf, sizeof buf, "device log differs at entry %zu (sizes %zu/%zu)", i, a.dev.log.size(), b.dev.log.size()); *why = buf; return false;
    }
    for (unsigned w = 0; w < 4; ++w) for (unsigned i = 0; i < 32; ++i) {
        const TlbEntry& p = a.cpu->tlb(w, i); const TlbEntry& q = b.cpu->tlb(w, i);
        if (p.vpn != q.vpn || p.ppn != q.ppn || p.v != q.v || p.asid != q.asid) { *why = "tlb"; return false; }
    }
    if (a.bus.stats().unaligned != b.bus.stats().unaligned || a.bus.stats().unmapped_reads != b.bus.stats().unmapped_reads ||
        a.bus.stats().unmapped_writes != b.bus.stats().unmapped_writes || a.bus.stats().p4_accesses != b.bus.stats().p4_accesses) { *why = "bus stats"; return false; }
    return true;
}

// ---- random code ---------------------------------------------------------------------------------------------------
struct Gen {
    std::mt19937 rng;
    explicit Gen(uint32_t seed) : rng(seed) {}
    unsigned r(unsigned n) { return unsigned(rng() % n); }
    unsigned reg() { return r(16); }
    bool p(unsigned percent) { return r(100) < percent; }
    uint16_t op() {
        const unsigned n = reg(), m = reg(), d4 = r(16), d8 = r(256);
        const unsigned k = r(1000);
        // ~55 % plain ALU / moves, ~30 % memory, ~10 % branches, ~5 % system / odd
        if (k < 80) return uint16_t(0x6003 | n << 8 | m << 4);                                  // MOV Rm,Rn
        if (k < 140) return uint16_t(0xE000 | n << 8 | d8);                                     // MOV #imm
        if (k < 180) return uint16_t(0x7000 | n << 8 | d8);                                     // ADD #imm
        if (k < 300) {                                                                           // reg-reg ALU / compare
            static const uint16_t f[] = {0x300C, 0x3008, 0x2009, 0x200A, 0x200B, 0x2008, 0x3000, 0x3002, 0x3003, 0x3006, 0x3007,
                                         0x6007, 0x600B, 0x600C, 0x600D, 0x600E, 0x600F, 0x6008, 0x6009, 0x200D, 0x0007, 0x200E, 0x200F,
                                         0x300E, 0x300A, 0x300F, 0x300B, 0x3004, 0x2007, 0x200C, 0x300D, 0x3005, 0x600A, 0x400C, 0x400D};
            return uint16_t(f[r(sizeof f / 2)] | n << 8 | m << 4);
        }
        if (k < 360) {                                                                           // single-register ops
            static const uint16_t f[] = {0x4000, 0x4020, 0x4001, 0x4021, 0x4004, 0x4005, 0x4024, 0x4025, 0x4008, 0x4018, 0x4028,
                                         0x4009, 0x4019, 0x4029, 0x4010, 0x4011, 0x4015, 0x0029, 0x000A, 0x001A, 0x002A, 0x400A,
                                         0x401A, 0x402A, 0x0012, 0x401E};
            return uint16_t(f[r(sizeof f / 2)] | n << 8);
        }
        if (k < 400) {                                                                           // #imm,R0 / no-operand
            static const uint16_t f[] = {0xC800, 0xC900, 0xCA00, 0xCB00, 0x8800};
            if (p(70)) return uint16_t(f[r(5)] | d8);
            static const uint16_t z[] = {0x0008, 0x0018, 0x0009, 0x0019, 0x0028, 0x0048, 0x0058};
            return z[r(7)];
        }
        if (k < 700) {                                                                           // memory
            switch (r(14)) {
            case 0: return uint16_t(0x6000 | n << 8 | m << 4 | r(3));                           // MOV.x @Rm,Rn
            case 1: return uint16_t(0x6004 | n << 8 | m << 4 | r(3));                           // @Rm+
            case 2: return uint16_t(0x2000 | n << 8 | m << 4 | r(3));                           // Rm,@Rn
            case 3: return uint16_t(0x2004 | n << 8 | m << 4 | r(3));                           // Rm,@-Rn
            case 4: return uint16_t(0x5000 | n << 8 | m << 4 | d4);                             // MOV.L @(d,Rm)
            case 5: return uint16_t(0x1000 | n << 8 | m << 4 | d4);                             // MOV.L Rm,@(d,Rn)
            case 6: { static const uint16_t f[] = {0x8000, 0x8100, 0x8400, 0x8500}; return uint16_t(f[r(4)] | m << 4 | d4); }
            case 7: return uint16_t(0x000C | n << 8 | m << 4 | r(3));                           // @(R0,Rm)
            case 8: return uint16_t(0x0004 | n << 8 | m << 4 | r(3));                           // Rm,@(R0,Rn)
            case 9: { static const uint16_t f[] = {0xC000, 0xC100, 0xC200, 0xC400, 0xC500, 0xC600, 0xCC00, 0xCD00, 0xCE00, 0xCF00}; return uint16_t(f[r(10)] | d8); }
            case 10: return uint16_t((p(50) ? 0x9000 : 0xD000) | n << 8 | r(8));               // PC-relative (near: in the program)
            case 11: return uint16_t(0xC700 | r(8));                                             // MOVA
            case 12: { static const uint16_t f[] = {0x4002, 0x4012, 0x4022, 0x4013, 0x4006, 0x4016, 0x4026, 0x4017, 0x401B}; return uint16_t(f[r(9)] | n << 8); }
            default: return uint16_t(0x000F | n << 8 | m << 4);                                  // MAC.L (or MAC.W below)
            }
        }
        if (k < 900) {                                                                           // branches
            const unsigned disp8 = uint8_t(int8_t(int(r(17)) - 8));
            const unsigned disp12 = unsigned(int(r(33)) - 16) & 0xFFF;
            switch (r(11)) {
            case 0: case 1: return uint16_t(0x8900 | disp8);                                    // BT
            case 2: case 3: return uint16_t(0x8B00 | disp8);                                    // BF
            case 4: return uint16_t(0x8D00 | disp8);                                            // BT/S
            case 5: return uint16_t(0x8F00 | disp8);                                            // BF/S
            case 6: return uint16_t(0xA000 | disp12);                                           // BRA
            case 7: return uint16_t(0xB000 | disp12);                                           // BSR
            case 8: return 0x000B;                                                              // RTS
            case 9: return uint16_t((p(50) ? 0x400B : 0x402B) | n << 8);                        // JSR / JMP @Rn
            default: return uint16_t((p(50) ? 0x0003 : 0x0023) | n << 8);                       // BSRF / BRAF
            }
        }
        // system / odd
        if (p(40)) {                                                                             // control registers (interrupt entry / exit code)
            static const uint16_t f[] = {0x0032, 0x0042, 0x403E, 0x404E, 0x4033, 0x4043, 0x4037, 0x4047, 0x4003, 0x4087,
                                         0x0002, 0x0082, 0x408E, 0x4083};
            const uint16_t b = f[r(sizeof f / 2)];
            return uint16_t((b & 0x0080) ? (b | n << 8 | r(8) << 4) : (b | n << 8));
        }
        switch (r(12)) {
        case 0: return uint16_t(0x400E | n << 8);                                               // LDC Rm,SR
        case 1: return uint16_t(0x0002 | n << 8);                                               // STC SR,Rn
        case 2: return uint16_t(0xC300 | r(4));                                                 // TRAPA
        case 3: return uint16_t(0x0082 | n << 8 | r(8) << 4);                                   // STC Rm_BANK,Rn
        case 4: return uint16_t(0x408E | n << 8 | r(8) << 4);                                   // LDC Rm,Rn_BANK
        case 5: return uint16_t(0x4083 | n << 8 | r(8) << 4);                                   // STC.L Rm_BANK,@-Rn
        case 6: return uint16_t(0xF000 | r(4096));                                              // FPU: illegal
        case 7: return uint16_t(0x4007 | n << 8);                                               // LDC.L @Rm+,SR
        case 8: return uint16_t(0x0022 | n << 8);                                               // STC VBR,Rn
        case 9: return uint16_t(0x400F | n << 8 | m << 4);                                      // MAC.W
        case 10: return 0x001B;                                                                 // SLEEP
        default: return uint16_t(0x002B);                                                       // RTE
        }
    }
    // register values: pointers into the data area, the code, the device, aliases, P4, odd values
    uint32_t value() {
        switch (r(12)) {
        case 0: case 1: case 2: return kData + r(0x400) * 4;
        case 3: return kData + r(0x1000);                                                       // any alignment
        case 4: return kCode + r(0x300) * 2;                                                    // into the program
        case 5: return kDev + r(4) * 4;                                                         // device (0 = IRL, 4 = stall)
        case 6: return 0x80000000u | (kData + r(0x100) * 4);                                    // P1
        case 7: return 0xA0000000u | (kData + r(0x100) * 4);                                    // P2
        case 8: return 0xFFFFFF00u | r(256);                                                    // P4 (core registers)
        case 9: return r(16);
        default: return uint32_t(rng());
        }
    }
};

struct Fuzz { uint64_t slices = 0, insns = 0, irqs = 0, sleeps = 0, stops = 0; };

bool fuzz_program(uint32_t seed, Fuzz& fz) {
    Rig a(false), b(true);
    Gen g(seed);
    install_handlers(a); install_handlers(b);
    const unsigned len = 64 + g.r(700);
    for (unsigned i = 0; i < len; ++i) { const uint16_t op = g.op(); a.w16(kCode + 2 * i, op); b.w16(kCode + 2 * i, op); }
    a.w16(kCode + 2 * len, 0xAFFE); b.w16(kCode + 2 * len, 0xAFFE);   // bra to itself (with its slot): keeps running
    for (unsigned i = 0; i < 0x400; ++i) { const uint32_t v = uint32_t(g.rng()); a.bus.write32(kData + 4 * i, v); b.bus.write32(kData + 4 * i, v); }
    Sh3State init = a.cpu->state();
    for (int i = 0; i < 16; ++i) init.r[i] = g.value();
    for (int i = 0; i < 8; ++i) init.rother[i] = g.value();
    init.gbr = g.value(); init.pr = kCode + 2 * g.r(len); init.pc = kCode;
    a.cpu->state() = init; b.cpu->state() = init;
    std::string why;
    const unsigned slices = 300 + g.r(300);
    for (unsigned sl = 0; sl < slices; ++sl) {
        const uint64_t n = g.p(20) ? 1 + g.r(4) : g.p(50) ? 1 + g.r(64) : 1 + g.r(2000);
        const StopReason ra = a.cpu->run(n), rb = b.cpu->run(n);
        ++fz.slices;
        if (ra != rb) { std::printf("  seed %u slice %u: stop %d vs %d\n", seed, sl, int(ra), int(rb)); return false; }
        if (!same_state(a, b, &why)) {
            std::printf("  seed %u slice %u (budget %llu, pc %08X / %08X, last %08X): %s\n", seed, sl, (unsigned long long)n,
                        a.cpu->state().pc, b.cpu->state().pc, a.cpu->last_pc(), why.c_str());
            return false;
        }
        // between slices: the outside world acts on both units alike
        if (ra == StopReason::Sleep) { ++fz.sleeps; a.cpu->wake(); b.cpu->wake(); }
        if (ra == StopReason::Halt || ra == StopReason::Exception || ra == StopReason::Illegal) {
            ++fz.stops;
            for (Rig* x : {&a, &b}) { x->cpu->state().sr = 0x400000F0; x->cpu->state().pc = kCode + 2 * (sl % len); x->cpu->state().mmucr = 0; }
        }
        if (g.p(8)) { const unsigned lv = g.r(16); a.cpu->intc().set_irl(lv); b.cpu->intc().set_irl(lv); ++fz.irqs; }
        if (g.p(3)) { const uint32_t at = kCode + 2 * g.r(len); const uint16_t op = g.op(); a.w16(at, op); b.w16(at, op); }   // code patched from outside
        if (g.p(1)) { a.bus.memory("ram"); b.bus.memory("ram"); }                                // direct access: everything retranslated
        if (g.p(2)) { const uint32_t pc = kCode + 2 * g.r(len); a.cpu->state().pc = pc; b.cpu->state().pc = pc; }
    }
    fz.insns += a.cpu->instructions();
    return true;
}

void t_fuzz() {
    const char* env = std::getenv("JIT_FUZZ_PROGRAMS");
    const unsigned programs = env ? unsigned(std::atoi(env)) : 60;
    Fuzz fz;
    unsigned bad = 0;
    for (unsigned s = 1; s <= programs && bad < 5; ++s)
        if (!fuzz_program(s, fz)) ++bad;
    CHECK_EQ(bad, 0u);
    std::printf("  %u programs, %llu slices, %llu instructions, %llu IRL changes, %llu sleeps, %llu stops: %s\n", programs,
                (unsigned long long)fz.slices, (unsigned long long)fz.insns, (unsigned long long)fz.irqs, (unsigned long long)fz.sleeps,
                (unsigned long long)fz.stops, bad ? "DIFFERENCES" : "identical");
}

// ---- targeted cases -------------------------------------------------------------------------------------------------
// Runs the same code on both kinds of CPU; returns the JIT rig after checking it matches.
struct Pair {
    Rig a{false}, b{true};
    Pair() { install_handlers(a); install_handlers(b); }
    void put(uint32_t at, const std::vector<uint16_t>& code) { a.put(at, code); b.put(at, code); }
    void pc(uint32_t v) { a.cpu->state().pc = v; b.cpu->state().pc = v; }
    void reg(int i, uint32_t v) { a.cpu->state().r[i] = v; b.cpu->state().r[i] = v; }
    bool run(uint64_t n, StopReason* r = nullptr) {
        const StopReason ra = a.cpu->run(n), rb = b.cpu->run(n);
        if (r) *r = rb;
        std::string why;
        if (ra != rb) { std::printf("  stop %d vs %d\n", int(ra), int(rb)); return false; }
        if (!same_state(a, b, &why)) { std::printf("  %s\n", why.c_str()); return false; }
        return true;
    }
};

void t_self_modifying() {
    Pair p;
    // A loop that rewrites an instruction further down in its own block on every pass: "add #1,r1" becomes
    // "add #2,r1" after the first store.  r3 = address of the patched instruction, r4 = new opcode.
    const uint32_t at = kCode;
    p.put(at, {
        0xE000,             // mov #0,r0
        0xE100,             // mov #0,r1
        0xE50A,             // mov #10,r5
        // loop:
        0x2341,             //   mov.w r4,@r3        (store into this block)
        0x7101,             //   add #1,r1           <- patched to add #2,r1
        0x4510,             //   dt r5
        0x8BFB,             //   bf loop  (pc+4-10)
        0x001B,             // sleep
    });
    p.reg(3, at + 8); p.reg(4, 0x7102);
    p.pc(at);
    StopReason r;
    CHECK(p.run(10000, &r));
    CHECK_EQ(r, StopReason::Sleep);
    CHECK_EQ(p.b.cpu->state().r[1], 20u);           // every pass ran the patched instruction
    CHECK(p.b.cpu->jit_stats().invalidations >= 1);
}

// The instructions compiled natively for the division loop and the interrupt code, on random operands and flag bits.
void t_alu_natives() {
    std::mt19937 rng(7);
    static const uint16_t ops[] = {0x3214, 0x2217, 0x4224, 0x4225, 0x421C, 0x421D, 0x321E, 0x321A, 0x621A, 0x321F, 0x321B,
                                   0x3215, 0x321D, 0x221C, 0x0019, 0x3114, 0x2117, 0x311E, 0x311A};   // (and Rn,Rn forms)
    unsigned bad = 0;
    for (uint16_t op : ops)
        for (int k = 0; k < 300 && bad < 5; ++k) {
            Pair p;
            std::vector<uint16_t> code;
            for (int i = 0; i < 8; ++i) code.push_back(op);              // eight in a row, as in a division loop
            code.push_back(0x001B);
            p.put(kCode, code);
            p.pc(kCode);
            const uint32_t pick[] = {0u, 1u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu, uint32_t(rng()), uint32_t(rng()) & 0x3F, uint32_t(-int32_t(rng() & 0x3F))};
            p.reg(1, pick[rng() % 8]); p.reg(2, pick[rng() % 8]);
            const uint32_t flags = (rng() & 1) | (rng() & 2) | (rng() & 0x100) | (rng() & 0x200);
            for (Rig* x : {&p.a, &p.b}) x->cpu->state().sr = (x->cpu->state().sr & ~0x303u) | flags;
            if (!p.run(9)) { std::printf("  op %04X\n", op); ++bad; }
        }
    CHECK_EQ(bad, 0u);
}

void t_budget_cut() {
    // A 20-instruction straight block; budgets that end inside it must stop at exactly the same instruction.
    for (uint64_t budget = 1; budget <= 25; ++budget) {
        Pair p;
        std::vector<uint16_t> code;
        for (int i = 0; i < 20; ++i) code.push_back(uint16_t(0x7001 | ((i & 7) << 8)));   // add #1,r(i&7)
        code.push_back(0xAFEA);                                                           // bra back to the start
        code.push_back(0x0009);
        p.put(kCode, code);
        p.pc(kCode);
        for (int k = 0; k < 6; ++k) CHECK(p.run(budget));
    }
}

void t_fault_in_block() {
    Pair p;
    // The third instruction reads an unaligned address: address error -> handler at VBR+0x100 returns past it.
    p.put(kCode, {0xE105, 0x7201, 0x6312, 0x7401, 0x001B});   // mov #5,r1; add #1,r2; mov.l @r1,r3; add #1,r4; sleep
    p.pc(kCode);
    StopReason r;
    CHECK(p.run(1000, &r));
    CHECK_EQ(r, StopReason::Sleep);
    CHECK_EQ(p.b.cpu->state().expevt, sh3exc::AddrErrRead);
    CHECK_EQ(p.b.cpu->state().tea, 5u);
}

void t_interrupt_mid_block() {
    Pair p;
    // IMASK = 0; a store to the device raises IRL 9 in the middle of a block: the interrupt must be taken right after
    // that store, before the next instruction (the handler lowers IRL again).
    p.a.cpu->state().sr = 0x40000000; p.b.cpu->state().sr = 0x40000000;
    p.put(kCode, {0xE109, 0x2212, 0x7301, 0x7301, 0x7301, 0x001B});   // mov #9,r1; mov.l r1,@r2 (IRL 9); add #1,r3 x3; sleep
    p.reg(2, kDev);
    p.pc(kCode);
    StopReason r;
    CHECK(p.run(1000, &r));
    CHECK_EQ(r, StopReason::Sleep);
    CHECK_EQ(p.b.cpu->state().r[3], 3u);
    CHECK_EQ(p.b.cpu->state().intevt, 0x200u + 0x20u * (15 - 9));   // IRL level 9
    CHECK_EQ(p.b.cpu->state().spc, kCode + 4);                        // accepted after the store, before the first add
}

void t_memory_view_and_flush() {
    Pair p;
    p.put(kCode, {0xE101, 0x001B});                                    // mov #1,r1; sleep
    p.pc(kCode);
    CHECK(p.run(100));
    CHECK_EQ(p.b.cpu->state().r[1], 1u);
    // change the code behind the bus's back (memory()) on both: the JIT must see the new code
    for (Rig* x : {&p.a, &p.b}) { auto& m = *x->bus.memory("ram"); m[kCode - kRam + 1] = 0x07; x->cpu->wake(); x->cpu->state().pc = kCode; }
    CHECK(p.run(100));
    CHECK_EQ(p.b.cpu->state().r[1], 7u);
    CHECK(p.b.cpu->jit_stats().flushes >= 1);
    // memory_view() is read-only and keeps the translations
    const uint64_t fl = p.b.cpu->jit_stats().flushes;
    (void)p.b.bus.memory_view("ram");
    p.pc(kCode); p.a.cpu->wake(); p.b.cpu->wake();
    CHECK(p.run(100));
    CHECK_EQ(p.b.cpu->jit_stats().flushes, fl);
}

void t_chain_into_changed_page() {
    // A block in one page chains (BRA) into a block in the next page; that page's code is then changed from outside.
    // The chain must not keep jumping into the old translation.
    Pair p;
    const uint32_t q = 0x0C001F00, t = 0x0C002000;
    p.put(q, {0xA07E, 0x0009});                         // bra t; nop
    p.put(t, {0xE101, 0x001B});                         // mov #1,r1; sleep
    for (int i = 0; i < 4; ++i) {                       // translate both, then let the exit's chaining cell fill
        p.pc(q); p.a.cpu->wake(); p.b.cpu->wake();
        CHECK(p.run(100));
    }
    CHECK_EQ(p.b.cpu->state().r[1], 1u);
    CHECK(p.b.cpu->jit_stats().chained >= 1);
    p.put(t, {0xE102});                                 // now mov #2,r1
    p.pc(q); p.a.cpu->wake(); p.b.cpu->wake();
    CHECK(p.run(100));
    CHECK_EQ(p.b.cpu->state().r[1], 2u);
}

void t_p4_not_memory() {
    // With RAM mapped at the physical address behind the P4 core registers (0x1FFFFxxx), a P4 access must still reach
    // the core register (MMUCR here), not that RAM.
    Pair p;
    for (Rig* x : {&p.a, &p.b}) { x->bus.map_ram("hi", 0x1FFFF000, 0x1000); x->bus.write32(0x1FFFFFE0, 0x12345678); }
    p.put(kCode, {0xE1E0, 0x6212, 0x001B});             // mov #-32,r1 (0xFFFFFFE0); mov.l @r1,r2; sleep
    p.pc(kCode);
    CHECK(p.run(100));
    CHECK_EQ(p.b.cpu->state().r[2], 0u);                // MMUCR, not the RAM word
}

void t_stats_and_switch() {
    Pair p;
    std::vector<uint16_t> code = {0xE064, 0x7101, 0x4010, 0x8BFC, 0x001B};   // mov #100,r0; loop: add #1,r1; dt r0; bf loop; sleep
    p.put(kCode, code);
    p.pc(kCode);
    CHECK(p.run(100000));
    CHECK_EQ(p.b.cpu->state().r[1], 100u);
    const auto s = p.b.cpu->jit_stats();
    CHECK(s.blocks >= 2);
    CHECK(s.insns_native >= 4);
    CHECK_EQ(p.a.cpu->jit_stats().blocks, 0u);
    CHECK(p.b.cpu->jit_on() == Sh3Jit::supported());
    p.b.cpu->set_jit(false);
    CHECK(!p.b.cpu->jit_on());
    p.pc(kCode); p.a.cpu->wake(); p.b.cpu->wake();
    CHECK(p.run(100000));
}

// A native routine (Sh3Cpu::add_native) in the middle of a loop body: the JIT must end its blocks before it and
// never run through it, so the routine runs on every pass exactly as with the interpreter; when it declines, the
// instruction at its pc runs as usual.
void t_native_routine() {
    for (int jit = 0; jit < 2; ++jit) {
        Rig g(jit != 0);
        // mov #100,r0; loop: add #1,r1; add #1,r2 (native here); add #1,r3; dt r0; bf loop; sleep
        g.put(kCode, {0xE064, 0x7101, 0x7201, 0x7301, 0x4010, 0x8BFA, 0x001B});
        int calls = 0;
        g.cpu->state().pc = kCode;
        g.cpu->run(50);                                        // translate the loop before the native is added
        g.cpu->add_native(kCode + 4, [&](Sh3Cpu& c) {
            if (++calls % 2) return false;                      // odd calls: decline, "add #1,r2" runs
            c.state().r[2] += 10;
            c.state().pc += 2;
            return true;
        });
        g.cpu->state().pc = kCode;
        for (int i = 0; i < 16; ++i) g.cpu->state().r[i] = 0;
        g.cpu->wake();
        const uint64_t n0 = g.cpu->instructions();
        g.cpu->run(100000);
        CHECK_EQ(calls, 100);
        CHECK_EQ(g.cpu->state().r[1], 100u);
        CHECK_EQ(g.cpu->state().r[2], 50u * 1 + 50u * 10);
        CHECK_EQ(g.cpu->state().r[3], 100u);
        CHECK_EQ(g.cpu->instructions() - n0, 1u + 100 * 5 - 50 + 1);   // mov, the loops (a native pass costs nothing), sleep
    }
}

}  // namespace

int main() {
    std::printf("JIT %s on this host\n", Sh3Jit::supported() ? "available" : "NOT available (tests compare the interpreter with itself)");
    struct T { const char* n; std::function<void()> f; } tests[] = {
        {"self-modifying code in the running block", t_self_modifying},
        {"time slices that end inside a block", t_budget_cut},
        {"address error inside a block", t_fault_in_block},
        {"interrupt raised by a store inside a block", t_interrupt_mid_block},
        {"memory() vs memory_view()", t_memory_view_and_flush},
        {"chaining into a page whose code changed", t_chain_into_changed_page},
        {"P4 accesses never use the memory fast path", t_p4_not_memory},
        {"stats / switching off", t_stats_and_switch},
        {"native routines inside a translated loop", t_native_routine},
        {"native ALU / division instructions against the interpreter", t_alu_natives},
        {"differential fuzzing against the interpreter", t_fuzz},
    };
    for (auto& t : tests) {
        const int before = g_fail;
        t.f();
        std::printf("[%s] %s\n", g_fail == before ? " ok " : "FAIL", t.n);
    }
    std::printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
