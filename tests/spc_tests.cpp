// SCSI controller stub (CS5 + 0xC0000) tests.  The register usage mirrors the OS's SCSI driver as read from the
// firmware dump (flash 0x1111A0..0x112400, ISR at 0x11142C): select = write target mask to +0x26, command 0x0A to
// +0x28, message/CDB bytes to the FIFO at +0x24; the ISR reads INTS (+0x00), writes it back, reads +0x02 when
// INTS bit 4 is set and writes that back as well.  With no target the driver expects INTS=0x10, +0x02=0x20.
#include <cstdio>

#include "rs7000lcd/spc_stub.hpp"

using namespace rs7000lcd;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; auto va = (a); auto vb = (b); if (!(va == vb)) { ++g_fail; \
    std::printf("  FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, (long long)va, (long long)vb); } } while (0)

struct Rig {
    SpcStub spc;
    uint64_t now = 1000;
    bool irq1 = false;
    int edges = 0;
    Rig() {
        spc.insn = [this] { return now; };
        spc.irq = [this](IntSrc s, bool level) { if (s == IntSrc::IRQ1) { irq1 = level; ++edges; } };
    }
    void select_target0() {
        spc.write(0x26, 2, 1);
        spc.write(0x28, 2, 0x0A);
        spc.write(0x24, 2, 0x80);          // IDENTIFY
        spc.write(0x24, 2, 0x00);          // CDB byte
    }
};

static void test_idle() {
    Rig r;
    CHECK_EQ(r.spc.read(0x00, 2), 0u);
    CHECK_EQ(r.spc.read(0x02, 2), 0u);
    CHECK_EQ(r.spc.read(0x16, 2), 0u);     // bus free: no REQ/SEL/BSY, phase 0
    CHECK_EQ(r.spc.read(0x22, 2) & 2, 0u); // FIFO not full
    r.now += 1000000;
    r.spc.advance();
    CHECK(!r.irq1);
    CHECK_EQ(r.edges, 0);
}

static void test_selection_timeout() {
    Rig r;
    r.select_target0();
    CHECK_EQ(r.spc.selections, 1u);
    CHECK_EQ(r.spc.read(0x00, 2), 0u);     // still selecting
    CHECK(!r.irq1);
    r.now += r.spc.timeout_delay - 1;
    r.spc.advance();
    CHECK(!r.irq1);
    r.now += 1;
    r.spc.advance();
    CHECK(r.irq1);                         // IRQ1 rises by itself, without a register access
    // ISR, as the firmware does it
    const uint32_t ints = r.spc.read(0x00, 2);
    CHECK_EQ(ints, 0x10u);
    r.spc.write(0x00, 2, ints);
    CHECK(!r.irq1);                        // INTS cleared: line drops
    CHECK_EQ(r.spc.read(0x02, 2), 0x20u);  // cause: selection time-out
    r.spc.write(0x02, 2, 0x20);
    CHECK_EQ(r.spc.read(0x02, 2), 0u);
    CHECK_EQ(r.spc.read(0x00, 2), 0u);
    CHECK_EQ(r.edges, 2);
}

static void test_register_reads_trigger_update() {
    Rig r;
    r.select_target0();
    r.now += r.spc.timeout_delay;
    CHECK_EQ(r.spc.read(0x00, 2), 0x10u);  // a poll sees the time-out even if nobody called advance()
    CHECK(r.irq1);
}

static void test_other_commands_do_not_select() {
    Rig r;
    for (uint32_t cmd : {0x01u, 0x04u, 0x0Cu, 0x11u, 0x14u, 0x1Au}) r.spc.write(0x28, 2, cmd);
    r.now += 10 * r.spc.timeout_delay;
    r.spc.advance();
    CHECK_EQ(r.spc.selections, 0u);
    CHECK(!r.irq1);
    CHECK_EQ(r.spc.read(0x00, 2), 0u);
}

static void test_w1c_partial() {
    Rig r;
    r.spc.timeout_ints = 0x18;
    r.select_target0();
    r.now += r.spc.timeout_delay;
    r.spc.advance();
    r.spc.write(0x00, 2, 0x10);            // clears only the bits written
    CHECK_EQ(r.spc.read(0x00, 2), 0x08u);
    CHECK(r.irq1);
    r.spc.write(0x00, 2, 0x08);
    CHECK(!r.irq1);
}

static void test_plain_registers_and_lanes() {
    Rig r;
    r.spc.write(0x38, 2, 0xAC);
    CHECK_EQ(r.spc.read(0x38, 2), 0xACu);  // the driver reads 0x38 back in the ISR
    CHECK_EQ(r.spc.read(0x39, 1), 0xACu);  // 16-bit bus, big-endian: the register is in the low (odd) byte
    CHECK_EQ(r.spc.read(0x38, 1), 0u);
}

static void test_open_bus() {
    Rig r;
    r.spc.open_bus = 0xFFFF;
    CHECK_EQ(r.spc.read(0x16, 2), 0xFFFFu);
    CHECK_EQ(r.spc.read(0x00, 2), 0xFFFFu);
    CHECK_EQ(r.spc.read(0x01, 1), 0xFFu);
}

int main() {
    test_idle();
    test_selection_timeout();
    test_register_reads_trigger_update();
    test_other_commands_do_not_select();
    test_w1c_partial();
    test_plain_registers_and_lanes();
    test_open_bus();
    std::printf("spc_tests: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
