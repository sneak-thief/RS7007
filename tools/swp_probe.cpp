// Runs one routine of the real firmware (the SWP30 sample-RAM probe at flash 0x193C5C) on the
// SH-3 core against the SWP30 model, once per installed-SIMM total (the unit has 4 MB soldered), and prints what the firmware
// concluded.  This is how the sample DRAM base/size assumptions are checked against the OS.
//
//   swp_probe flash.bin [--routine HEX] [--simm MB,MB,...] [--trace N]
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/sh3_cpu.hpp"
#include "rs7000swp/swp30_port.hpp"

using namespace rs7000lcd;

namespace {
struct Latch : BusDevice {   // CS6 side devices: read back what was written
    std::vector<uint8_t> m = std::vector<uint8_t>(0x10000, 0);
    uint32_t read(uint32_t off, unsigned) override { return m[off & 0xFFFF]; }
    void write(uint32_t off, unsigned, uint32_t v) override { m[off & 0xFFFF] = uint8_t(v); }
};
uint32_t rd32(Sh3Bus& b, uint32_t a) { return b.read32(a); }
}

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s flash.bin [--routine HEX] [--simm MB,...] [--trace N]\n", argv[0]); return 2; }
    uint32_t routine = 0x193C5C;
    std::vector<int> sizes = {0, 8, 16, 32, 64};
    int trace = 0;
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--routine" && i + 1 < argc) routine = uint32_t(std::stoul(argv[++i], nullptr, 16));
        else if (a == "--trace" && i + 1 < argc) trace = std::atoi(argv[++i]);
        else if (a == "--simm" && i + 1 < argc) {
            sizes.clear(); std::stringstream ss(argv[++i]); std::string t;
            while (std::getline(ss, t, ',')) sizes.push_back(std::atoi(t.c_str()));
        }
    }
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> flash((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (flash.size() != 0x400000) { std::fprintf(stderr, "need the 4 MB flash image\n"); return 1; }

    for (int mb : sizes) {
        Sh3Bus bus;
        bus.map_rom("flash", 0, 0x400000, flash, 0x03C00000);
        bus.map_ram("sdram", 0x0C000000, 0x800000);
        auto* ram = bus.memory("sdram");
        std::copy(flash.begin() + 0x20000, flash.begin() + 0x200000, ram->begin() + 0x10000);
        rs7000swp::Swp30Port swp;
        swp.use_standin_sintab();
        swp.set_sample_memory(4, unsigned(mb));
        attach_swp30(bus, swp);
        rs7000swp::SmiPort smi(swp);
        attach_smi(bus, smi);                    // before the CS6 catch-all: first mapped wins
        Latch cs5, cs6;
        bus.map_device("cs5", 0x14000000, 0x04000000, 2, cs5);
        bus.map_device("cs6", 0x18000000, 0x04000000, 1, cs6);
        int left = trace;
        if (trace) swp.set_trace([&left](bool w, uint32_t idx, uint16_t v) {
            if (left-- > 0) std::printf("   %c reg[%03X] %s %04X\n", w ? 'W' : 'R', idx, w ? "<-" : "->", v);
        });

        Sh3Cpu cpu(bus);
        cpu.set_exception_mode(ExceptionMode::Stop);
        cpu.reset();
        const uint32_t sentinel = 0x8C000200;
        cpu.add_breakpoint(sentinel);
        auto& s = cpu.state();
        s.sr = 0x400000F0;
        s.pc = 0x8C000000 + routine - 0x10000;
        s.pr = sentinel;
        s.r[15] = 0x8C7FF000;
        s.r[4] = 0x1234; s.r[0] = 0x5678; s.r[2] = 0x9ABC;
        uint64_t total = 0; StopReason why = StopReason::None;
        while (total < 20000000) {
            why = cpu.run(2000); total += 2000;
            swp.advance_ns(2000 * 25);
            if (why != StopReason::None && why != StopReason::MaxInstructions) break;
        }
        const uint32_t base = 0x8C5B9348;
        const uint8_t flags = bus.read8(base);
        const unsigned total_mb = mb >= 64 ? 64u : 4u + unsigned(mb);
        const int want = total_mb == 4 ? 0x00 : total_mb == 12 ? 0x04 : total_mb == 20 ? 0x08 : total_mb == 36 ? 0x10 : total_mb == 64 ? 0x20 : -1;
        std::printf("SIMM %2d MB: stop=%d insn=%llu  flags=%02X  [934C]=%08X [9350]=%08X  swp reads=%llu writes=%llu  smi writes=%llu cfg=%d%s\n",
                    mb, int(why), (unsigned long long)cpu.instructions(), flags,
                    rd32(bus, base + 4), rd32(bus, base + 8),
                    (unsigned long long)swp.stats().reg_reads, (unsigned long long)swp.stats().reg_writes,
                    (unsigned long long)smi.writes(), swp.dram_cfg(),
                    want < 0 ? "" : (flags == want ? "  [matches the installed RAM]" : "  [MISMATCH]"));
    }
}
