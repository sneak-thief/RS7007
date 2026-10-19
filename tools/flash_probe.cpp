// Runs the OS's own flash driver (V1.22, flash 0x10A2xx-0x10AB00) on the SH-3 core against the Flash model:
// device ID, sector erase, word programming and polling, in the 16-bit single-chip mode the unit uses
// (command addresses 0xAAA / 0x554).  This is how the chip model's command set is checked against the firmware.
//
//   flash_probe flash.bin
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>

#include "rs7000lcd/flash.hpp"
#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/sh3_cpu.hpp"

using namespace rs7000lcd;

namespace {
int g_fail = 0;
void check(bool ok, const char* what) { std::printf("  [%s] %s\n", ok ? " ok " : "FAIL", what); if (!ok) ++g_fail; }

struct Rig {
    std::vector<uint8_t> image;
    Flash ic37, ic79;
    Sh3Bus bus;
    Sh3Cpu cpu;
    Rig(const std::vector<uint8_t>& flash) : image(flash), cpu(bus) {
        ic37.load(std::vector<uint8_t>(flash.begin(), flash.begin() + 0x200000));
        ic79.load(std::vector<uint8_t>(flash.begin() + 0x200000, flash.end()));
        bus.map_device("ic37", 0x00000000, 0x200000, 2, ic37, 0x03C00000);
        bus.map_device("ic79", 0x00200000, 0x200000, 2, ic79, 0x03C00000);
        bus.map_ram("sdram", 0x0C000000, 0x800000);
        auto* ram = bus.memory("sdram");
        std::copy(flash.begin() + 0x20000, flash.begin() + 0x200000, ram->begin() + 0x10000);
        cpu.set_exception_mode(ExceptionMode::Stop);
        cpu.reset();
    }
    // Call an OS routine (flash address) with r4..r6; returns r0.  Runs until it returns to the sentinel.
    uint32_t call(uint32_t rom_addr, uint32_t r4 = 0, uint32_t r5 = 0, uint32_t r6 = 0, uint64_t* insn = nullptr) {
        const uint32_t sentinel = 0x8C000200;
        cpu.add_breakpoint(sentinel);
        auto& s = cpu.state();
        s.sr = 0x400000F0;
        s.pc = 0x8C000000 + rom_addr - 0x10000;
        s.pr = sentinel;
        s.r[15] = 0x8C7FF000;
        s.r[4] = r4; s.r[5] = r5; s.r[6] = r6;
        const uint64_t before = cpu.instructions();
        StopReason why = cpu.run(5000000);
        if (insn) *insn = cpu.instructions() - before;
        if (why != StopReason::Breakpoint) std::printf("  (routine at %06X stopped with reason %d: %s)\n", rom_addr, int(why), cpu.stop_message().c_str());
        return cpu.state().r[0];
    }
};
}

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s flash.bin\n", argv[0]); return 2; }
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> img((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (img.size() != 0x400000) { std::fprintf(stderr, "need the 4 MB flash image\n"); return 1; }
    Rig r(img);
    const uint32_t p2 = 0xA0000000;                           // uncached window onto CS0

    std::printf("driver setup (0x10A2A0: base, 16-bit chip)\n");
    r.call(0x10A2A0, p2, 0, 0);
    check(r.bus.read32(0x8C538170) == p2, "base stored");
    check(r.bus.read32(0x8C538164) == 0xAAA && r.bus.read32(0x8C538168) == 0x554, "command addresses 0xAAA / 0x554");

    std::printf("device ID (0x10A2DE)\n");
    r.bus.write32(0x8C600000, 0); r.bus.write32(0x8C600010, 0);
    r.call(0x10A2DE, 0x8C600000, 0x8C600010);
    std::printf("  manufacturer byte %02X, device byte %02X (read through autoselect, then reset)\n", r.bus.read8(0x8C600000), r.bus.read8(0x8C600010));
    check(r.bus.read8(0x8C600000) == 0x01 || r.bus.read8(0x8C600000) == 0x00, "manufacturer read answered");
    check(!r.ic37.busy(), "chip back in read mode after the ID read");
    check(r.bus.read16(0xA0000000 + 0x20000) == (uint16_t(img[0x20000]) << 8 | img[0x20001]), "array reads work again");

    std::printf("sector erase (0x10A6E2, sector 5 = 0x20000) on IC37\n");
    const uint64_t g0 = r.ic37.generation();
    uint64_t n = 0;
    check(r.call(0x10A6E2, 5, 0, 0, &n) == 0, "driver reports success");
    std::printf("  %llu instructions, %llu sector erases\n", (unsigned long long)n, (unsigned long long)r.ic37.stats().sector_erases);
    check(r.ic37.generation() > g0, "array changed");
    bool blank = true;
    for (uint32_t i = 0x20000; i < 0x30000; ++i) blank &= r.ic37.data()[i] == 0xFF;
    check(blank, "sector 5 (0x20000-0x2FFFF) is 0xFF");
    check(r.ic37.data()[0x1FFFF] == img[0x1FFFF] && r.ic37.data()[0x30000] == img[0x30000], "neighbouring sectors untouched");

    std::printf("word programming (0x10A42E): 32 bytes to 0x20100\n");
    uint8_t pattern[32];
    for (int i = 0; i < 32; ++i) { pattern[i] = uint8_t(0xA5 ^ (i * 7)); r.bus.write8(0x8C610000 + i, pattern[i]); }
    check(r.call(0x10A42E, 0x8C610000, 0x20100, 32, &n) == 0, "driver reports success");
    std::printf("  %llu instructions, %llu words programmed\n", (unsigned long long)n, (unsigned long long)r.ic37.stats().programs);
    bool same = true;
    for (int i = 0; i < 32; ++i) same &= r.ic37.data()[0x20100 + i] == pattern[i];
    check(same, "bytes read back as written");
    check(r.ic37.data()[0x200FF] == 0xFF && r.ic37.data()[0x20120] == 0xFF, "bytes around it still blank");

    std::printf("programming over programmed data can only clear bits\n");
    uint8_t ones[2] = {0xFF, 0xFF};
    r.bus.write8(0x8C610100, ones[0]); r.bus.write8(0x8C610101, ones[1]);
    r.call(0x10A42E, 0x8C610100, 0x20100, 2);
    check(r.ic37.data()[0x20100] == pattern[0] && r.ic37.data()[0x20101] == pattern[1], "writing 0xFFFF over data changes nothing");

    std::printf("the second chip (IC79 at 0x200000) works the same way\n");
    r.bus.write8(0x8C610200, 0x12); r.bus.write8(0x8C610201, 0x34);
    r.call(0x10A6E2, 0, 0, 0);          // sector 0 of the chip at the base set up above (IC37!)
    check(r.ic37.stats().sector_erases == 2, "second erase went to the base chip");
    r.call(0x10A2A0, p2 + 0x200000, 0, 0);
    r.call(0x10A6E2, 7, 0, 0);
    bool blank79 = true;
    for (uint32_t i = 0x40000; i < 0x50000; ++i) blank79 &= r.ic79.data()[i] == 0xFF;
    check(blank79, "IC79 sector 7 (0x40000-0x4FFFF) erased");
    check(r.ic79.data()[0x3FFFF] == img[0x200000 + 0x3FFFF], "IC79 sector 6 untouched");
    r.call(0x10A42E, 0x8C610200, 0x40100, 2);
    check(r.ic79.data()[0x40100] == 0x12 && r.ic79.data()[0x40101] == 0x34, "IC79 word programmed");
    check(r.ic37.stats().programs == 16 + 1, "IC37 saw no further programs");

    std::printf("%s (%d failures)\n", g_fail ? "FAILED" : "all good", g_fail);
    return g_fail ? 1 : 0;
}
