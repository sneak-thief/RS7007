// SH-3 interpreter tests: hand-assembled snippets, each opcode annotated.
#include <cstdio>
#include <cstring>
#include <functional>
#include <vector>

#include "rs7000lcd/sh3_cpu.hpp"

using namespace rs7000lcd;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b)                                                              \
    do {                                                                            \
        ++g_checks;                                                                 \
        auto va = (a); auto vb = (b);                                               \
        if (!(va == vb)) { ++g_fail; std::printf("  FAIL %s:%d: %s == %s (0x%llx vs 0x%llx)\n", __FILE__, __LINE__, #a, #b, (unsigned long long)va, (unsigned long long)vb); } \
    } while (0)

struct Rig {
    Sh3Bus bus;
    Sh3Cpu cpu{bus};
    static constexpr uint32_t kBase = 0x0C001000;
    Rig() { bus.map_ram("ram", 0x0C000000, 0x10000); }
    void load(const std::vector<uint16_t>& code, uint32_t at = kBase) {
        for (size_t i = 0; i < code.size(); ++i) bus.write16(at + uint32_t(i * 2), code[i]);
        cpu.state().pc = at;
        cpu.wake();
    }
    StopReason run(uint64_t n = 100000) { return cpu.run(n); }
    uint32_t& r(int i) { return cpu.state().r[i]; }
};

// Terminates a snippet: SLEEP stops the interpreter.
static const uint16_t SLEEP = 0x001B;

static void t_delay_slots_and_calls() {
    Rig g;
    g.load({
        0xE001,        // mov #1,r0
        0xA001,        // bra +1 (target = pc+4+2 = skip next)
        0xE002,        //   delay slot: mov #2,r0   (executes)
        0xE003,        //   mov #3,r0               (skipped)
        0xE105,        // target: mov #5,r1
        0xB002,        // bsr sub  (target = pc+4+4)
        0xE207,        //   delay slot: mov #7,r2
        SLEEP,         // returns here; pr = address after the slot
        0x0009, 0x0009,
        0xE308,        // sub: mov #8,r3
        0x000B,        //   rts
        0x6423,        //   delay slot: mov r2,r4  (r2 was set in bsr's slot)
    });
    CHECK_EQ(g.run(), StopReason::Sleep);
    CHECK_EQ(g.r(0), 2u); CHECK_EQ(g.r(1), 5u); CHECK_EQ(g.r(2), 7u); CHECK_EQ(g.r(3), 8u); CHECK_EQ(g.r(4), 7u);
}

static void t_pc_relative_literals() {
    Rig g;
    // placed at a 2-byte-aligned (not 4-byte-aligned) address on purpose
    const uint32_t at = Rig::kBase + 2;
    g.load({
        0xD002,        // mov.l @(2*4 + ((pc+4)&~3)),r0         -> 0x0C00100C
        0x9104,        // mov.w @(4*2 + pc+4),r1 (sign-ext.)    -> 0x0C001010
        0xC701,        // mova  @(1*4 + ((pc+4)&~3)),r0         -> r0 = 0x0C00100C
        SLEEP,
    }, at);
    g.bus.write32(0x0C00100C, 0xCAFEBABE);
    g.bus.write16(0x0C001010, 0xFFFE);
    g.cpu.add_breakpoint(at + 4);                     // stop after the two loads, before MOVA
    CHECK_EQ(g.run(), StopReason::Breakpoint);
    CHECK_EQ(g.r(0), 0xCAFEBABEu);
    CHECK_EQ(g.r(1), 0xFFFFFFFEu);
    CHECK_EQ(g.run(), StopReason::Sleep);
    CHECK_EQ(g.r(0), 0x0C00100Cu);
}

static void t_carry_and_shifts() {
    // 64-bit add (r1:r0) += (r5:r4) with a carry out of the low word
    Rig g;
    g.r(0) = 0xFFFFFFFF; g.r(1) = 1; g.r(4) = 1; g.r(5) = 0;
    g.load({
        0x0008,        // clrt
        0x304E,        // addc r4,r0
        0x315E,        // addc r5,r1
        0x0629,        // movt r6
        SLEEP,
    });
    CHECK_EQ(g.run(), StopReason::Sleep);
    CHECK_EQ(g.r(0), 0u); CHECK_EQ(g.r(1), 2u); CHECK_EQ(g.r(6), 0u);

    Rig h;
    h.r(0) = 0x80000001; h.r(1) = 0xFFFFFFF8; h.r(2) = 4; h.r(3) = uint32_t(-4);
    h.load({
        0x402D,        // shld r2,r0   (left by 4)
        0x413C,        // shad r3,r1   (arithmetic right by 4)
        0x4001,        // shlr r0
        0x0729,        // movt r7
        SLEEP,
    });
    CHECK_EQ(h.run(), StopReason::Sleep);
    CHECK_EQ(h.r(1), 0xFFFFFFFFu);        // -8 >> 4, sign filled
    CHECK_EQ(h.r(0), 0x00000008u);        // (0x80000001 << 4) = 0x10, then >> 1
    CHECK_EQ(h.r(7), 0u);
}

static void t_div1_unsigned_16bit() {
    // R1 / R0 for 32-bit R1 and 16-bit R0 (SH manual sequence), result quotient in R1.
    struct C { uint32_t n, d; } cases[] = {{1000000, 1234}, {0xFFFFFFFF, 0xFFFF}, {12345, 7}, {0x7FFFFFFF, 3}, {100, 100}, {0, 5}};
    for (auto& c : cases) {
        if ((c.d << 16) <= c.n) continue;                     // would overflow the 16-bit quotient
        Rig g;
        g.r(1) = c.n; g.r(0) = c.d;
        std::vector<uint16_t> code = {0x4028 /*shll16 r0*/, 0x0019 /*div0u*/};
        for (int i = 0; i < 16; ++i) code.push_back(0x3104);  // div1 r0,r1
        code.push_back(0x4124);                               // rotcl r1
        code.push_back(0x611D);                               // extu.w r1,r1
        code.push_back(SLEEP);
        g.load(code);
        CHECK_EQ(g.run(), StopReason::Sleep);
        CHECK_EQ(g.r(1), uint32_t(c.n / c.d));
    }
}

static void t_mac_and_mul() {
    Rig g;
    // two int16 arrays at 0x0C002000 / 0x0C002100
    const int16_t a[3] = {100, -200, 300}, b[3] = {7, 8, -9};
    for (int i = 0; i < 3; ++i) { g.bus.write16(0x0C002000 + 2 * i, uint16_t(a[i])); g.bus.write16(0x0C002100 + 2 * i, uint16_t(b[i])); }
    g.r(1) = 0x0C002000; g.r(2) = 0x0C002100;
    // MAC.W @r2+,@r1+  = 0100 nnnn mmmm 1111 with n=1 (first operand), m=2 -> 0x412F
    g.load({0x0028 /*clrmac*/, 0x412F, 0x412F, 0x412F, SLEEP});
    CHECK_EQ(g.run(), StopReason::Sleep);
    CHECK_EQ(int32_t(g.cpu.state().macl), 100 * 7 + -200 * 8 + 300 * -9);
    CHECK_EQ(g.cpu.state().mach, 0xFFFFFFFFu);                // 64-bit accumulate, negative

    Rig h;
    h.r(0) = 0xFFFFFFFF; h.r(1) = 0xFFFFFFFF;
    // DMULU.L r1,r0 = 0011 0000 0001 0101 = 0x3015 ; STS MACH,r2 = 0x020A ; STS MACL,r3 = 0x031A
    h.load({0x3015, 0x020A, 0x031A, SLEEP});
    CHECK_EQ(h.run(), StopReason::Sleep);
    CHECK_EQ(h.r(2), 0xFFFFFFFEu); CHECK_EQ(h.r(3), 0x00000001u);
    Rig k;
    k.r(0) = 0xFFFFFFFF; k.r(1) = 2;
    k.load({0x310D | 0 /*dmuls.l r0,r1: 0011 0001 0000 1101*/, 0x020A, 0x031A, SLEEP});
    CHECK_EQ(k.run(), StopReason::Sleep);
    CHECK_EQ(k.r(2), 0xFFFFFFFFu); CHECK_EQ(k.r(3), 0xFFFFFFFEu);   // -1 * 2 = -2
}

static void t_banks_and_misc() {
    // set SR.RB: R0..R7 now name the other bank
    Rig h;
    h.r(0) = 0xAAAA; h.r(1) = 0x600000F0;                    // r1 = SR with MD=1, RB=1
    h.load({0x410E /*ldc r1,sr*/, 0x0202 /*stc sr,r2*/, SLEEP});
    CHECK_EQ(h.run(), StopReason::Sleep);
    CHECK_EQ(h.r(0), 0u);                                     // the other bank's R0 is live now
    CHECK_EQ(h.r(2), 0x600000F0u);
    CHECK_EQ(h.cpu.state().rother[0], 0xAAAAu);               // old bank parked

    // LDC Rm,R0_BANK writes the bank that is not selected
    Rig k;
    k.r(5) = 0x1234;
    k.load({0x458E /*ldc r5,r0_bank*/, SLEEP});
    CHECK_EQ(k.run(), StopReason::Sleep);
    CHECK_EQ(k.cpu.state().rother[0], 0x1234u);

    // TAS.B, MOVT, CMP/STR
    Rig t;
    t.bus.write8(0x0C002000, 0x00);
    t.r(1) = 0x0C002000; t.r(2) = 0x11223344; t.r(3) = 0xAA22BBCC;
    t.load({0x411B /*tas.b @r1*/, 0x0429 /*movt r4*/, 0x232C /*cmp/str r2,r3*/, 0x0529 /*movt r5*/, SLEEP});
    CHECK_EQ(t.run(), StopReason::Sleep);
    CHECK_EQ(t.bus.read8(0x0C002000), 0x80u);
    CHECK_EQ(t.r(4), 1u);                                      // TAS found zero
    CHECK_EQ(t.r(5), 1u);                                      // byte 0x22 matches
}

static void t_stops_and_hooks() {
    Rig g;
    g.cpu.set_exception_mode(ExceptionMode::Stop);
    g.load({0xC300 | 0x4F /*trapa #0x4f*/, SLEEP});
    CHECK_EQ(g.run(), StopReason::Trapa);
    Rig h;
    h.cpu.set_exception_mode(ExceptionMode::Stop);
    h.load({0xF000, SLEEP});
    CHECK_EQ(h.run(), StopReason::Illegal);
    Rig k;
    k.load({0xE001, 0xE002, SLEEP});
    k.cpu.add_hook(Rig::kBase + 2, [](Sh3Cpu& c) { c.state().r[0] = 0x99; c.state().pc += 2; return true; });
    CHECK_EQ(k.run(), StopReason::Sleep);
    CHECK_EQ(k.r(0), 0x99u);
    Rig b;
    b.load({0x0009, 0x0009, SLEEP});
    b.cpu.add_breakpoint(Rig::kBase + 2);
    CHECK_EQ(b.run(), StopReason::Breakpoint);
    CHECK_EQ(b.cpu.state().pc, Rig::kBase + 2);
    CHECK_EQ(b.run(), StopReason::Sleep);                      // one-shot: resumes
}


// ---- exceptions, interrupts, MMU, cache registers ----------------------------

static constexpr uint32_t VB = 0x0C000000;               // VBR used by these tests (RAM)
static constexpr uint32_t SR_MD_ = 1u << 30, SR_RB_ = 1u << 29, SR_BL_ = 1u << 28;

// Rig with VBR set and a SLEEP at each vector so the handler "stops" where we can look.
static void vectors(Rig& g) {
    g.cpu.state().vbr = VB;
    for (uint32_t off : {0x100u, 0x400u, 0x600u}) g.bus.write16(VB + off, SLEEP);
}

static void t_exceptions() {
    {   // TRAPA vectors to VBR+0x100 with EXPEVT=0x160, TRA = imm*4, SPC after the TRAPA
        Rig g; vectors(g);
        g.load({0xE005, 0xC312, 0xE109, SLEEP});
        const uint32_t sr0 = g.cpu.state().sr;
        CHECK_EQ(g.run(), StopReason::Sleep);
        auto& s = g.cpu.state();
        CHECK_EQ(s.pc, VB + 0x102);
        CHECK_EQ(s.expevt, 0x160u); CHECK_EQ(s.tra, 0x12u * 4);
        CHECK_EQ(s.spc, Rig::kBase + 4); CHECK_EQ(s.ssr, sr0);
        CHECK_EQ(s.sr & (SR_MD_ | SR_RB_ | SR_BL_), SR_MD_ | SR_RB_ | SR_BL_);
        CHECK_EQ(g.cpu.state().rother[0], 5u);                 // the user bank holds r0=5, the handler sees the other bank
    }
    {   // handler returns with RTE: SR and register bank come back, execution continues after the TRAPA
        Rig g; vectors(g);
        g.load({0xE207, 0x002B, 0x0009}, VB + 0x100);          // mov #7,r2 ; rte ; nop   (r2 is in bank 1)
        g.load({0xE005, 0xC312, 0xE109, SLEEP});
        CHECK_EQ(g.run(), StopReason::Sleep);
        auto& s = g.cpu.state();
        CHECK_EQ(s.r[0], 5u); CHECK_EQ(s.r[1], 9u); CHECK_EQ(s.r[2], 0u); CHECK_EQ(s.rother[2], 7u);
        CHECK_EQ(s.sr & (SR_RB_ | SR_BL_), 0u);
    }
    {   // illegal instruction, and the same in a delay slot (restart address is the branch)
        Rig g; vectors(g);
        g.load({0x0009, 0xF000, SLEEP});
        CHECK_EQ(g.run(), StopReason::Sleep);
        CHECK_EQ(g.cpu.state().expevt, 0x180u); CHECK_EQ(g.cpu.state().spc, Rig::kBase + 2);
        Rig h; vectors(h);
        h.load({0xA001, 0xA000, 0x0009, SLEEP});               // bra with a bra in its slot
        CHECK_EQ(h.run(), StopReason::Sleep);
        CHECK_EQ(h.cpu.state().expevt, 0x1A0u); CHECK_EQ(h.cpu.state().spc, Rig::kBase);
        Rig k; vectors(k);
        k.load({0x8B01 /*bf +1: T=0 so taken... */, 0x0009, 0x0009, SLEEP});
        k.cpu.state().sr |= 1;                                 // T=1: bf not taken
        CHECK_EQ(k.run(), StopReason::Sleep);
        CHECK_EQ(k.cpu.state().expevt, 0u);                    // no exception
        Rig m; vectors(m);
        m.load({0xA001, 0x9000 /*mov.w @(d,pc) in slot*/, 0x0009, SLEEP});
        CHECK_EQ(m.run(), StopReason::Sleep);
        CHECK_EQ(m.cpu.state().expevt, 0x1A0u);
    }
    {   // address errors: odd long read and write, TEA = address; fault in a slot restarts at the branch
        Rig g; vectors(g);
        g.r(1) = 0x0C002001;
        g.load({0x6012, SLEEP});                               // mov.l @r1,r0
        CHECK_EQ(g.run(), StopReason::Sleep);
        CHECK_EQ(g.cpu.state().expevt, 0x0E0u); CHECK_EQ(g.cpu.state().tea, 0x0C002001u);
        Rig h; vectors(h);
        h.cpu.state().r[1] = 0x0C002002;
        h.load({0x2112, SLEEP});                               // mov.l r1,@r1  (2-aligned only)
        CHECK_EQ(h.run(), StopReason::Sleep);
        CHECK_EQ(h.cpu.state().expevt, 0x100u);
        Rig k; vectors(k);
        k.r(1) = 0x0C002001;
        k.load({0xA001, 0x6011 /*mov.w @r1,r0 in slot*/, 0x0009, SLEEP});
        CHECK_EQ(k.run(), StopReason::Sleep);
        CHECK_EQ(k.cpu.state().expevt, 0x0E0u); CHECK_EQ(k.cpu.state().spc, Rig::kBase);
        Rig f; vectors(f);                                     // unaligned instruction fetch
        f.load({SLEEP}, Rig::kBase);
        f.cpu.state().pc = Rig::kBase + 1;
        CHECK_EQ(f.run(), StopReason::Sleep);
        CHECK_EQ(f.cpu.state().expevt, 0x0E0u);
    }
    {   // user mode: privileged instructions are illegal, P1/P2/P4 accesses are address errors
        Rig g; vectors(g);
        g.cpu.state().sr = 0x000000F0;                         // MD=0
        g.r(0) = 0;
        g.load({0x400E /*ldc r0,sr*/, SLEEP});
        CHECK_EQ(g.run(), StopReason::Sleep);
        CHECK_EQ(g.cpu.state().expevt, 0x180u);
        Rig h; vectors(h);
        h.cpu.state().sr = 0x000000F0;
        h.r(1) = 0x8C000000;
        h.load({0x6012, SLEEP});
        CHECK_EQ(h.run(), StopReason::Sleep);
        CHECK_EQ(h.cpu.state().expevt, 0x0E0u);
    }
    {   // exception while BL=1 cannot be taken
        Rig g; vectors(g);
        g.cpu.state().sr |= SR_BL_;
        g.load({0xF000});
        CHECK_EQ(g.run(), StopReason::Halt);
    }
    {   // reset state
        Rig g;
        g.cpu.reset();
        CHECK_EQ(g.cpu.state().pc, 0xA0000000u); CHECK_EQ(g.cpu.state().sr, 0x700000F0u);
        CHECK_EQ(g.cpu.state().expevt, 0u);
    }
}

// The real kernel's interrupt entry reads INTEVT2 (0xA4000000) with mov.l; the boot loader polls IRR1 (0xA4000006).
static void t_onchip_intc_reads() {
    auto read_at = [](Rig& g, uint16_t load_insn, uint32_t addr) {
        // [0] mov.l @(2,pc),r1   [2] load  @r1 -> r2   [4] sleep   [12] literal address
        g.load({0xD102, load_insn, SLEEP, 0x0009, 0x0009, 0x0009, uint16_t(addr >> 16), uint16_t(addr)});
        g.run();
        return g.r(2);
    };
    {
        Rig g; g.cpu.state().intevt2 = 0x2C0;
        CHECK_EQ(read_at(g, 0x6212, 0xA4000000), 0x2C0u);       // mov.l @r1,r2
        Rig h; h.cpu.state().intevt2 = 0x2C0;
        CHECK_EQ(read_at(h, 0x6211, 0xA4000000), 0x2C0u);       // mov.w @r1,r2
    }
    {   // IRR1 bits 3..0 mirror the DMAC request lines
        Rig g;
        CHECK_EQ(read_at(g, 0x6210, 0xA4000006), 0u);           // mov.b @r1,r2
        Rig h; h.cpu.intc().set_line(IntSrc::DEI0, true);
        CHECK_EQ(read_at(h, 0x6210, 0xA4000006), 1u);
        Rig k; k.cpu.intc().set_line(IntSrc::DEI1, true); k.cpu.intc().set_line(IntSrc::DEI3, true);
        CHECK_EQ(read_at(k, 0x6210, 0xA4000006), 0xAu);
        k.cpu.intc().set_line(IntSrc::DEI1, false);
        CHECK_EQ(read_at(k, 0x6210, 0xA4000006), 0x8u);
    }
}

static void t_interrupts() {
    auto prime = [](Rig& g, unsigned imask) {
        vectors(g);
        g.cpu.state().sr = SR_MD_ | (imask << 4);
        g.cpu.intc().write(0xFFFFFEE2, 2, 0x5700);            // IPRA: TMU0=5 TMU1=7
        g.load({0x0009, 0x0009, 0x0009, SLEEP});
    };
    {   // masked by IMASK, then accepted once IMASK drops
        Rig g; prime(g, 5);
        g.cpu.intc().set_line(IntSrc::TUNI0, true);            // level 5 is not > 5
        CHECK_EQ(g.run(), StopReason::Sleep);
        CHECK_EQ(g.cpu.state().pc, Rig::kBase + 8);            // ran straight through to SLEEP
        Rig h; prime(h, 4);
        h.cpu.intc().set_line(IntSrc::TUNI0, true);
        CHECK_EQ(h.run(), StopReason::Sleep);
        CHECK_EQ(h.cpu.state().intevt, 0x400u); CHECK_EQ(h.cpu.state().spc, Rig::kBase);
        CHECK_EQ(h.cpu.state().pc, VB + 0x602);
        CHECK_EQ(h.cpu.state().sr & (SR_MD_ | SR_RB_ | SR_BL_), SR_MD_ | SR_RB_ | SR_BL_);
    }
    {   // higher level wins; level 0 never fires; BL blocks
        Rig g; prime(g, 0);
        g.cpu.intc().set_line(IntSrc::TUNI0, true);
        g.cpu.intc().set_line(IntSrc::TUNI1, true);
        g.cpu.intc().set_line(IntSrc::TUNI2, true);            // priority 0 in IPRA[7:4]
        CHECK_EQ(g.run(), StopReason::Sleep);
        CHECK_EQ(g.cpu.state().intevt, 0x420u);
        Rig h; prime(h, 0);
        h.cpu.state().sr |= SR_BL_;
        h.cpu.intc().set_line(IntSrc::TUNI1, true);
        CHECK_EQ(h.run(), StopReason::Sleep);
        CHECK_EQ(h.cpu.state().pc, Rig::kBase + 8);
    }
    {   // IRL: level 9 -> 0x200 + (15-9)*0x20 = 0x2C0; NMI ignores IMASK
        Rig g; prime(g, 3);
        g.cpu.intc().set_irl(9);
        CHECK_EQ(g.run(), StopReason::Sleep);
        CHECK_EQ(g.cpu.state().intevt, 0x2C0u); CHECK_EQ(g.cpu.state().intevt2, 0x2C0u);
        Rig h; prime(h, 15);
        h.cpu.intc().set_irl(9);
        CHECK_EQ(h.run(), StopReason::Sleep);
        CHECK_EQ(h.cpu.state().pc, Rig::kBase + 8);            // masked
        Rig k; prime(k, 15);
        k.cpu.intc().nmi();
        CHECK_EQ(k.run(), StopReason::Sleep);
        CHECK_EQ(k.cpu.state().intevt, 0x1C0u);
    }
    {   // SLEEP waits for an interrupt
        Rig g; vectors(g);
        g.cpu.state().sr = SR_MD_;                             // IMASK 0
        g.cpu.intc().write(0xFFFFFEE2, 2, 0x5000);
        g.load({SLEEP, 0xE111, SLEEP});
        CHECK_EQ(g.run(), StopReason::Sleep);
        CHECK(g.cpu.sleeping());
        const uint64_t n = g.cpu.instructions();
        CHECK_EQ(g.run(), StopReason::Sleep);                  // still asleep, nothing executed
        CHECK_EQ(g.cpu.instructions(), n);
        g.cpu.intc().set_line(IntSrc::TUNI0, true);
        g.bus.write16(VB + 0x600, 0xE303);                     // handler: mov #3,r3 ; sleep
        g.bus.write16(VB + 0x602, SLEEP);
        CHECK_EQ(g.run(), StopReason::Sleep);
        CHECK_EQ(g.cpu.state().intevt, 0x400u); CHECK_EQ(g.cpu.state().r[3], 3u);
        CHECK_EQ(g.cpu.state().spc, Rig::kBase + 2);           // resumes after the SLEEP
    }
    {   // register interface: IPR read-back and the register window the CPU owns
        Rig g;
        g.cpu.intc().write(0xA4000016, 2, 0x1234);
        CHECK_EQ(g.cpu.intc().read(0xA4000016, 2), 0x1234u);
        CHECK_EQ(g.cpu.intc().priority(IntSrc::IRQ3), 1u); CHECK_EQ(g.cpu.intc().priority(IntSrc::IRQ0), 4u);
        // through the CPU's own bus path (privileged, uncached on-chip window)
        g.r(2) = 0xA4000018; g.r(1) = 0x00A5;
        g.load({0x2211 /*mov.w r1,@r2*/, 0x6321 /*mov.w @r2,r3*/, SLEEP});
        CHECK_EQ(g.run(), StopReason::Sleep);
        CHECK_EQ(g.r(3), 0xA5u);
        CHECK_EQ(g.cpu.intc().priority(IntSrc::IRQ4), 5u); CHECK_EQ(g.cpu.intc().priority(IntSrc::IRQ5), 10u);
    }
}

// Program that stores r1 to the core register address in r2 (executes at P1 so the MMU never sees it).
static constexpr uint32_t P1 = 0x8C001000;
static void poke(Rig& g, uint32_t addr, uint32_t val) {
    g.r(1) = val; g.r(2) = addr;
    g.load({0x2212, SLEEP}, P1);
    g.cpu.state().sr = (g.cpu.state().sr & ~(SR_BL_ | SR_RB_));
    g.run();
}
static uint32_t peek(Rig& g, uint32_t addr) {
    g.r(2) = addr;
    g.load({0x6022, SLEEP}, P1);
    g.run();
    return g.r(0);
}

static void t_mmu() {
    Rig g; g.cpu.state().vbr = 0x8C000000;
    for (uint32_t off : {0x100u, 0x400u}) g.bus.write16(0x0C000000 + off, SLEEP);
    g.bus.write32(0x0C002010, 0xDEADBEEF);
    // core registers
    poke(g, 0xFFFFFFF0, 0x00400001);                           // PTEH: VPN 0x00400000, ASID 1
    CHECK_EQ(peek(g, 0xFFFFFFF0), 0x00400001u);
    // 4K page, PR=3, D=1, V=1, C=1  -> physical 0x0C002000
    poke(g, 0xFFFFFFF4, 0x0C002000 | 0x100 | 0x60 | 0x10 | 0x8 | 0x4);
    g.load({0x0038, SLEEP}, P1);                               // LDTLB
    g.run();
    poke(g, 0xFFFFFFE0, Sh3Cpu::MMUCR_AT);                     // MMU on
    CHECK_EQ(g.cpu.state().mmucr, 1u);
    uint32_t pa = 0;
    CHECK(g.cpu.translate_debug(0x00400010, false, &pa)); CHECK_EQ(pa, 0x0C002010u);
    CHECK(g.cpu.translate_debug(0x80001234, true, &pa)); CHECK_EQ(pa, 0x00001234u);      // P1 is never translated
    CHECK(!g.cpu.translate_debug(0x00800000, false, &pa));

    g.r(1) = 0x00400010;
    g.load({0x6012, SLEEP}, P1);                               // mov.l @r1,r0 through the TLB
    CHECK_EQ(g.run(), StopReason::Sleep);
    CHECK_EQ(g.r(0), 0xDEADBEEFu);

    // miss: EXPEVT 0x40, TEA = address, PTEH.VPN updated, vector +0x400
    g.r(1) = 0x00800004;
    g.load({0x6012, SLEEP}, P1);
    g.cpu.state().sr &= ~(SR_BL_ | SR_RB_);
    CHECK_EQ(g.run(), StopReason::Sleep);
    CHECK_EQ(g.cpu.state().expevt, 0x040u); CHECK_EQ(g.cpu.state().tea, 0x00800004u);
    CHECK_EQ(g.cpu.state().pteh, 0x00800001u); CHECK_EQ(g.cpu.state().pc, 0x8C000402u);
    CHECK_EQ(g.cpu.state().spc, P1);

    // write miss code
    g.r(1) = 0x00800004;
    g.load({0x2112, SLEEP}, P1);
    g.cpu.state().sr &= ~(SR_BL_ | SR_RB_);
    g.run();
    CHECK_EQ(g.cpu.state().expevt, 0x060u);

    // ASID mismatch -> miss; shared (SH) entries ignore the ASID
    g.cpu.state().pteh = 0x00400002;
    g.r(1) = 0x00400010;
    g.load({0x6012, SLEEP}, P1);
    g.cpu.state().sr &= ~(SR_BL_ | SR_RB_);
    g.run();
    CHECK_EQ(g.cpu.state().expevt, 0x040u);
    g.cpu.state().pteh = 0x00400001;

    // dirty bit clear -> initial page write; read-only page -> protection violation
    g.cpu.state().ptel = 0x0C003000 | 0x100 | 0x60 | 0x10;                      // D=0
    g.cpu.state().pteh = 0x00401001;
    g.load({0x0038, SLEEP}, P1); g.cpu.state().sr &= ~(SR_BL_ | SR_RB_); g.run();
    g.r(1) = 0x00401000;
    g.load({0x2112, SLEEP}, P1); g.cpu.state().sr &= ~(SR_BL_ | SR_RB_); g.run();
    CHECK_EQ(g.cpu.state().expevt, 0x080u);
    g.cpu.state().ptel = 0x0C004000 | 0x100 | 0x00 | 0x10 | 0x4;                 // PR=0: privileged read-only
    g.cpu.state().pteh = 0x00402001;
    g.load({0x0038, SLEEP}, P1); g.cpu.state().sr &= ~(SR_BL_ | SR_RB_); g.run();
    g.r(1) = 0x00402000;
    g.load({0x2112, SLEEP}, P1); g.cpu.state().sr &= ~(SR_BL_ | SR_RB_); g.run();
    CHECK_EQ(g.cpu.state().expevt, 0x0C0u);
    g.load({0x6012, SLEEP}, P1); g.cpu.state().sr &= ~(SR_BL_ | SR_RB_); g.cpu.state().expevt = 0; g.run();
    CHECK_EQ(g.cpu.state().expevt, 0u);                                          // read is fine

    // user mode needs PR >= 2 to read
    g.cpu.state().sr = (g.cpu.state().sr & ~(SR_BL_ | SR_RB_ | SR_MD_));
    g.cpu.state().vbr = 0x8C000000;
    g.r(1) = 0x00400010;
    g.cpu.state().pc = 0x00400000;                                               // U0 code: not mapped as executable here

    // flush with MMUCR.TF
    g.cpu.state().sr |= SR_MD_;
    poke(g, 0xFFFFFFE0, Sh3Cpu::MMUCR_AT | Sh3Cpu::MMUCR_TF);
    CHECK_EQ(g.cpu.state().mmucr, 1u);                                           // TF self-clears
    CHECK(!g.cpu.translate_debug(0x00400010, false, &pa));

    // TLB arrays: install an entry through the address and data arrays
    poke(g, 0xF2000000 | (0x00600000 & 0x1F000), 0x00600000 | 0x100 | 1);       // way 0, index 0
    poke(g, 0xF3000000 | (0x00600000 & 0x1F000), 0x0C005000 | 0x100 | 0x60 | 0x10 | 0x4);
    CHECK(g.cpu.translate_debug(0x00600abc, true, &pa)); CHECK_EQ(pa, 0x0C005ABCu);
    CHECK_EQ(peek(g, 0xF2000000) & 0x1FF, 0x101u);
    // associative write with V=0 invalidates it
    poke(g, 0xF2000000 | 0x80, 0x00600000 | 1);
    CHECK(!g.cpu.translate_debug(0x00600abc, true, &pa));

    // 1K pages
    g.cpu.state().ptel = 0x0C006000 | 0x100 | 0x60 | 0x4;                        // SZ=0
    g.cpu.state().pteh = 0x00700001;
    g.load({0x0038, SLEEP}, P1); g.cpu.state().sr &= ~(SR_BL_ | SR_RB_); g.run();
    CHECK(g.cpu.translate_debug(0x007003FF, false, &pa)); CHECK_EQ(pa, 0x0C0063FFu);
    CHECK(!g.cpu.translate_debug(0x00700400, false, &pa));
}

static void t_cache_regs() {
    Rig g;
    poke(g, 0xFFFFFFEC, 0x09);                                                   // CE | CI
    CHECK_EQ(peek(g, 0xFFFFFFEC), 0x01u);                                        // CI self-clears
    poke(g, 0xF0000040, 0x12345403 | 1);                                         // address array: tag, U, V
    CHECK_EQ(peek(g, 0xF0000040), 0x12345403u);
    poke(g, 0xF1000040, 0xCAFEF00D);
    CHECK_EQ(peek(g, 0xF1000040), 0xCAFEF00Du);
    poke(g, 0xFFFFFFEC, 0x09);
    CHECK_EQ(peek(g, 0xF0000040), 0x12345402u);                                  // CI cleared V only
    poke(g, 0xFFFFFFD0, 0xFFFFFFFF);                                             // TRA keeps bits 9:2
    CHECK_EQ(peek(g, 0xFFFFFFD0), 0x3FCu);
}

int main() {
    struct T { const char* n; std::function<void()> f; } tests[] = {
        {"delay slots & calls", t_delay_slots_and_calls}, {"pc-relative literals", t_pc_relative_literals},
        {"carry & shifts", t_carry_and_shifts}, {"div1 unsigned divide", t_div1_unsigned_16bit},
        {"mac & mul", t_mac_and_mul}, {"banks & misc", t_banks_and_misc}, {"stops & hooks", t_stops_and_hooks},
        {"exceptions", t_exceptions}, {"interrupts", t_interrupts}, {"on-chip intc reads", t_onchip_intc_reads}, {"mmu & tlb", t_mmu}, {"cache regs", t_cache_regs},
    };
    for (auto& t : tests) {
        int before = g_fail;
        t.f();
        std::printf("[%s] %s\n", g_fail == before ? " ok " : "FAIL", t.n);
    }
    std::printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
