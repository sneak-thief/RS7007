// Tests for the CPU-facing side: SH-3 bus + LCD port, driven by a fake CPU.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <sstream>
#include <vector>

#include "rs7000lcd/open_bus.hpp"
#include "rs7000lcd/rs7000_lcd_port.hpp"
#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/trace.hpp"

using namespace rs7000lcd;

static int g_fail = 0, g_checks = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        ++g_checks;                                                                 \
        if (!(cond)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)
#define CHECK_EQ(a, b)                                                              \
    do {                                                                            \
        ++g_checks;                                                                 \
        auto va = (a); auto vb = (b);                                               \
        if (!(va == vb)) { ++g_fail; std::printf("  FAIL %s:%d: %s == %s (%llx vs %llx)\n", __FILE__, __LINE__, #a, #b, (unsigned long long)va, (unsigned long long)vb); } \
    } while (0)

// A CPU that talks to the LCD exactly like the OS does: poll status bit 6 at
// 0xB4080000 (uncached mirror), then write data to +0 or a command to +2.
class FakeCpu : public TraceSink {
public:
    FakeCpu(Sh3Bus& b, Rs7000LcdPort& p) : bus(b), port(p) {}
    void command(uint8_t c) override { wait(); bus.write16(0xB4080002, c); }
    void data(uint8_t d) override { wait(); bus.write16(0xB4080000, d); }
    void status_read() override { (void)bus.read16(0xB4080000); }
    void advance_ms(uint64_t ms) override { port.advance_ns(ms * 1000000ull); }
    void wait() {
        for (int i = 0; i < 100000; ++i) {
            ++polls;
            port.advance_cycles(10);                    // one poll iteration = 10 cycles
            if (!(bus.read16(0xB4080000) & 0x40)) return;
        }
        ++timeouts;
    }
    Sh3Bus& bus;
    Rs7000LcdPort& port;
    uint64_t polls = 0, timeouts = 0;
};

static std::string read_file(const std::string& p) {
    std::ifstream f(p);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static int on_count(const VirtualLcd& p) {
    int n = 0;
    for (uint8_t v : p.on_bitmap()) n += v;
    return n;
}

// Tiny scene appended after the OS init: glyph + text cell + graphics byte.
static const char* kScene =
    "C 46\nD 08 72\nC 42\nD 70 88 88 F8 88 88 88 00\n"     // CG for code 0x41 at 0x7208: 'A'
    "C 46\nD 00 0A\nC 42\nD 41\n"                          // text cell 0 = 'A'
    "C 46\nD 00 00\nC 42\nD FC 00 00 00\n";                // graphics byte 0 = all six pixels (XOR with the glyph)

struct Mock : BusDevice {
    struct Op { bool w; uint32_t off; unsigned size; uint32_t val; };
    std::vector<Op> ops;
    uint32_t next = 0;
    uint32_t read(uint32_t off, unsigned size) override { ops.push_back({false, off, size, 0}); return next++ & 0xFFFF; }
    void write(uint32_t off, unsigned size, uint32_t v) override { ops.push_back({true, off, size, v}); }
};

static void t_translation_and_memory() {
    Sh3Bus bus;
    bus.map_ram("sdram", 0x0C000000, 0x800000);
    std::vector<uint8_t> img = {0xDE, 0xAD, 0xBE, 0xEF};
    bus.map_rom("flash", 0x00000000, 0x200000, img, 0x03E00000);   // mirrors every 2 MB (toy)
    CHECK_EQ(Sh3Bus::to_physical(0xB4080000), 0x14080000u);
    CHECK_EQ(Sh3Bus::to_physical(0x94080000), 0x14080000u);
    CHECK_EQ(Sh3Bus::to_physical(0x14080000), 0x14080000u);
    CHECK(Sh3Bus::is_cacheable_window(0x8C000000) && !Sh3Bus::is_cacheable_window(0xAC000000));

    bus.write32(0x8C000010, 0x11223344);                       // via P1
    CHECK_EQ(bus.read8(0xAC000010), 0x11); CHECK_EQ(bus.read8(0xAC000013), 0x44);   // via P2
    CHECK_EQ(bus.read16(0xAC000012), 0x3344);
    CHECK_EQ(bus.read32(0x0C000010), 0x11223344u);              // via P0
    bus.write8(0x8C000011, 0xAA);
    CHECK_EQ(bus.read32(0x8C000010), 0x11AA3344u);
    bus.write16(0x8C000012, 0xBEEF);
    CHECK_EQ(bus.read32(0x8C000010), 0x11AABEEFu);
    auto* m = bus.memory("sdram");
    CHECK(m && (*m)[0x10] == 0x11 && (*m)[0x13] == 0xEF);        // stored big-endian

    CHECK_EQ(bus.read32(0xA0000000), 0xDEADBEEFu);
    CHECK_EQ(bus.read32(0xA0200000), 0xDEADBEEFu);              // mirror: ignored address bits
    CHECK_EQ(bus.read32(0xA1C00000), 0xDEADBEEFu);
    CHECK_EQ(bus.read8(0xA0000004), 0xFF);                        // unprogrammed
    bus.write32(0xA0000000, 0);
    CHECK_EQ(bus.read32(0xA0000000), 0xDEADBEEFu);
    CHECK_EQ(bus.stats().rom_writes, 1u);

    CHECK_EQ(bus.read16(0xA8000000), 0xFFFF);                     // nothing there
    CHECK_EQ(bus.read8(0xE0000000), 0xFF);
    CHECK_EQ(bus.stats().unmapped_reads, 2u);
    bus.write8(0xA8000000, 1);
    CHECK_EQ(bus.stats().unmapped_writes, 1u);
    CHECK_EQ(bus.read32(0x8C000013), 0x11AABEEFu);                // aligned down to 0x8C000010
    CHECK_EQ(bus.stats().unaligned, 1u);                          // aligned down, counted

    struct P4 : BusDevice {
        uint32_t last = 0;
        uint32_t read(uint32_t o, unsigned) override { return o & 0xFF; }
        void write(uint32_t o, unsigned, uint32_t) override { last = o; }
    } p4;
    bus.set_p4_handler(&p4);
    CHECK_EQ(bus.read8(0xFFFFFE85), 0x85);
    bus.write8(0xFFFFFE80, 1);
    CHECK_EQ(p4.last, 0xFFFFFE80u);
    CHECK_EQ(bus.stats().p4_accesses, 3u);   // two above + the earlier unmapped one
}

static void t_width_splitting() {
    Sh3Bus bus;
    Mock w16, w8;
    bus.map_device("w16", 0x14000000, 0x100, 2, w16);
    bus.map_device("w8", 0x18000000, 0x100, 1, w8);
    bus.write32(0xB4000004, 0xAABBCCDD);
    CHECK_EQ(w16.ops.size(), 2u);
    CHECK(w16.ops[0].w && w16.ops[0].off == 4 && w16.ops[0].size == 2 && w16.ops[0].val == 0xAABB);
    CHECK(w16.ops[1].off == 6 && w16.ops[1].val == 0xCCDD);
    w16.ops.clear();
    w16.next = 0x1234;
    CHECK_EQ(bus.read32(0xB4000000), 0x12341235u);                // high half is the first cycle
    CHECK_EQ(w16.ops[0].off, 0u); CHECK_EQ(w16.ops[1].off, 2u);
    w16.ops.clear();
    bus.write8(0xB4000003, 0x55);                                 // byte lane preserved
    CHECK(w16.ops.size() == 1 && w16.ops[0].size == 1 && w16.ops[0].off == 3);
    bus.write16(0xB8000000, 0x1234);                              // P2 alias of 0x18000000, 8-bit area
    CHECK_EQ(w8.ops.size(), 2u);
    CHECK(w8.ops[0].off == 0 && w8.ops[0].val == 0x12 && w8.ops[1].off == 1 && w8.ops[1].val == 0x34);
    // cached-window accesses to a device are flagged
    uint64_t before = bus.stats().cached_device_accesses;
    bus.read8(0x94000000);
    CHECK_EQ(bus.stats().cached_device_accesses, before + 1);
    bus.read8(0xB4000000);
    CHECK_EQ(bus.stats().cached_device_accesses, before + 1);
}

static void t_init_through_bus() {
    // reference: trace straight into a controller
    Rs7000Lcd ref;
    const std::string init = read_file(std::string(DATA_DIR) + "/rs7000_init.trace");
    CHECK(!init.empty());
    CHECK(replay_trace_text(ref, init + kScene).empty());

    // same bytes, but sent by the CPU through the bus with status polling
    Rs7000Lcd lcd;
    Rs7000LcdPort port(lcd, 100e6);
    Sh3Bus bus;
    attach_lcd(bus, port);
    FakeCpu cpu(bus, port);
    CHECK(replay_trace(init + kScene, cpu).empty());
    CHECK_EQ(cpu.timeouts, 0u);
    CHECK(lcd.controller().vram() == ref.controller().vram());
    CHECK(lcd.controller().state().sad1 == 0x0A00 && lcd.controller().state().display_on);
    const VirtualLcd& a = lcd.refresh();
    const VirtualLcd& b = ref.refresh();
    CHECK(a.on_bitmap() == b.on_bitmap());
    CHECK(on_count(a) > 0);
    // 'A' XOR a six-pixel bar on line 0: glyph row 0 is .###. -> pixels 0 and 4 end up on? check against the model
    CHECK_EQ(int(a.on(0, 0)), 1);     // bar on, glyph off
    CHECK_EQ(int(a.on(1, 0)), 0);     // bar on, glyph on  -> XOR hole
    CHECK_EQ(int(a.on(2, 0)), 0);
    CHECK_EQ(int(a.on(3, 0)), 0);
    CHECK_EQ(int(a.on(4, 0)), 1);
    CHECK_EQ(int(a.on(5, 0)), 1);
    CHECK_EQ(bus.stats().cached_device_accesses, 0u);
    CHECK_EQ(bus.stats().unmapped_reads + bus.stats().unmapped_writes, 0u);
}

static void t_busy_polling_and_timebase() {
    Sed1335Config cfg; cfg.busy_ns = 500;
    Rs7000Lcd lcd(cfg);
    Rs7000LcdPort port(lcd, 100e6);                 // 10 ns per cycle
    Sh3Bus bus;
    attach_lcd(bus, port);
    FakeCpu cpu(bus, port);
    const std::string init = read_file(std::string(DATA_DIR) + "/rs7000_init.trace");
    CHECK(replay_trace(init, cpu).empty());
    CHECK_EQ(cpu.timeouts, 0u);
    // every byte after the first waits ~500 ns = 5 polls of 100 ns
    CHECK(cpu.polls > 40000);
    Rs7000Lcd quick;
    CHECK(replay_trace_text(quick, init).empty());
    CHECK(lcd.controller().vram() == quick.controller().vram());

    // timebase: one frame is 14.4 ms = 1,440,000 cycles at 100 MHz
    Rs7000Lcd t;
    Rs7000LcdPort tp(t, 100e6);
    replay_trace_text(t, "C 40\nD 31 85 07 28 63 3F 28 00\n");
    CHECK_EQ(t.controller().frame_count(), 0u);
    tp.advance_cycles(1440000 + 100);
    CHECK_EQ(t.controller().frame_count(), 1u);
    for (int i = 0; i < 1000; ++i) tp.advance_cycles(3);            // fractional ns must not be lost
    tp.set_cpu_hz(3e9 / 1);                                          // 3 cycles = 1 ns exactly
    tp.advance_cycles(3 * 14400000ull * 2 + 3 * 1000);
    CHECK_EQ(t.controller().frame_count(), 3u);
}

static void t_byte_and_longword_access() {
    Rs7000Lcd lcd;
    Rs7000LcdPort port(lcd);
    Sh3Bus bus;
    attach_lcd(bus, port);
    std::ostringstream tr;
    port.record_trace(&tr);
    bus.write8(0xB4080000, 0x40);          // even byte address: wrong lane, never reaches the part
    bus.write8(0xB4080001, 0x77);          // data (odd byte)
    bus.write8(0xB4080003, CMD_CSRW);      // command via the odd byte of the +2 halfword
    bus.write32(0xB4080000, 0x00120046);   // halfword 1 -> data 0x12 at +0, halfword 2 -> command 0x46 at +2
    port.record_trace(nullptr);
    CHECK(tr.str() == "D 77\nC 46\nD 12\nC 46\n");
    // mirrors inside the slot: A0 is MA[1] only
    bus.write16(0xB4080002, CMD_CSRW);
    bus.write16(0xB4080000, 0x34); bus.write16(0xB4080000, 0x12);
    bus.write16(0xB4080102, CMD_CSRR);                            // mirrored command port
    CHECK_EQ(bus.read16(0xB4080102), 0x34);                       // mirrored data port
    CHECK_EQ(bus.read16(0xB4080002), 0x12);
}

// Overlapping regions: the earlier mapping wins, however the accesses are interleaved.
static void t_overlapping_regions() {
    struct Latch : BusDevice {
        uint32_t v; explicit Latch(uint32_t x) : v(x) {}
        uint32_t read(uint32_t, unsigned) override { return v; }
        void write(uint32_t, unsigned, uint32_t) override {}
    } narrow(0xAA), broad(0xBB);
    Sh3Bus bus;
    bus.map_device("narrow", 0x14080000, 0x40000, 1, narrow);
    bus.map_device("broad", 0x14000000, 0x04000000, 1, broad);
    for (int i = 0; i < 4; ++i) {
        CHECK_EQ(bus.read8(0xB4100000), 0xBBu);          // outside the narrow window
        CHECK_EQ(bus.read8(0xB4080000), 0xAAu);          // inside: must not be shadowed by the cached broad region
        CHECK_EQ(bus.read8(0x14080004), 0xAAu);
    }
}

static void t_open_bus() {
    OpenBus ob;
    Sh3Bus bus;
    bus.map_device("slave", 0x14040000, 0x40000, 2, ob);
    CHECK_EQ(bus.read16(0xB404033C), 0xFFFFu);
    CHECK_EQ(bus.read32(0xB404037C), 0xFFFFFFFFu);        // two halfword cycles
    CHECK_EQ(bus.read8(0xB40403E1), 0xFFu);
    bus.write16(0xB4040204, 0x1234);
    CHECK_EQ(bus.read16(0xB4040204), 0xFFFFu);            // nothing latches
    CHECK_EQ(ob.writes, 1u);
    CHECK_EQ(ob.reads, 5u);
}

static void t_trace_recording_roundtrip() {
    Rs7000Lcd lcd;
    Rs7000LcdPort port(lcd, 1e9);          // 1 GHz keeps the init under 1 ms so the clear stays one F run
    Sh3Bus bus;
    attach_lcd(bus, port);
    FakeCpu cpu(bus, port);
    std::ostringstream rec;
    port.record_trace(&rec);
    const std::string init = read_file(std::string(DATA_DIR) + "/rs7000_init.trace");
    CHECK(replay_trace(init + kScene + "T 40\n", cpu).empty());
    port.record_trace(nullptr);
    const std::string text = rec.str();
    CHECK(text.find("F 00 32768") != std::string::npos);            // the clear loop is compressed
    CHECK(text.find("\nS") == std::string::npos);                   // polls are not recorded
    CHECK(text.find("T 40") != std::string::npos);

    Rs7000Lcd again;
    CHECK(replay_trace_text(again, text).empty());
    CHECK(again.controller().vram() == lcd.controller().vram());
    CHECK(again.refresh().on_bitmap() == lcd.refresh().on_bitmap());
    CHECK_EQ(again.controller().frame_count(), lcd.controller().frame_count());
}

int main() {
    struct T { const char* n; std::function<void()> f; } tests[] = {
        {"translation & memory", t_translation_and_memory}, {"width splitting", t_width_splitting},
        {"init through bus", t_init_through_bus}, {"busy polling & timebase", t_busy_polling_and_timebase},
        {"byte & longword access", t_byte_and_longword_access}, {"trace round trip", t_trace_recording_roundtrip},
        {"overlapping regions", t_overlapping_regions}, {"open bus", t_open_bus},
    };
    for (auto& t : tests) {
        int before = g_fail;
        t.f();
        std::printf("[%s] %s\n", g_fail == before ? " ok " : "FAIL", t.n);
    }
    std::printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
