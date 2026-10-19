// Runs the OS's own SmartMedia ECC routine (real dump, flash 0x13F954) on the SH-3 core and compares its output with the
// card model's ecc256().  The routine is the one the card driver uses to check pages it reads and to make the ECC of
// pages it writes (the CIS check at flash 0x134044 rejects a card whose ECC bytes differ).
//
//   ecc_probe real.bin            (4 MB flash image, IC37 + IC79)
//   ecc_probe real.bin --dump N   (print N test vectors: 256 data bytes in hex, then the OS's three ECC bytes)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#include "rs7000lcd/flash.hpp"
#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/sh3_cpu.hpp"
#include "rs7000sm/ssfdc.hpp"

using namespace rs7000lcd;

namespace {
int g_fail = 0;
void check(bool ok, const char* what) { std::printf("  [%s] %s\n", ok ? " ok " : "FAIL", what); if (!ok) ++g_fail; }

struct Rig {
    Flash ic37, ic79;
    Sh3Bus bus;
    Sh3Cpu cpu;
    explicit Rig(const std::vector<uint8_t>& flash) : cpu(bus) {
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
    // flash address of the routine -> RAM address 0x8C000000 + addr - 0x10000
    // Computes the OS's ECC of 256 bytes at `data` (RAM address); the three bytes land in out[0..2].
    void ecc(const uint8_t* data, uint8_t out[3]) {
        const uint32_t sentinel = 0x8C000200, buf = 0x8C600000, o = 0x8C600200, sp = 0x8C7FF000;
        for (int i = 0; i < 256; ++i) bus.write8(buf + i, data[i]);
        cpu.add_breakpoint(sentinel);
        auto& s = cpu.state();
        s.sr = 0x400000F0;
        s.pc = 0x8C000000 + 0x13F954 - 0x10000;
        s.pr = sentinel;
        s.r[15] = sp;
        bus.write32(sp, o + 2);                               // 5th argument (on the stack): third output byte
        s.r[4] = 0x803941DC;                                  // the parity table the driver passes (flash 0x3941DC)
        s.r[5] = buf;
        s.r[6] = o;
        s.r[7] = o + 1;
        const StopReason why = cpu.run(200000);
        if (why != StopReason::Breakpoint) std::printf("  (ECC routine stopped: %d %s)\n", int(why), cpu.stop_message().c_str());
        for (int i = 0; i < 3; ++i) out[i] = bus.read8(o + i);
    }
    // The driver's compare routine (flash 0x13F9C8): r4 = data, r5 = pointer to the three stored ECC bytes, r6/r7/stack = computed A/B/C.
    uint32_t compare(const uint8_t stored[3], uint8_t a, uint8_t b, uint8_t c) {
        const uint32_t sentinel = 0x8C000200, buf = 0x8C600000, st = 0x8C600600, sp = 0x8C7FF000;
        for (int i = 0; i < 3; ++i) bus.write8(st + i, stored[i]);
        cpu.add_breakpoint(sentinel);
        auto& s = cpu.state();
        s.sr = 0x400000F0;
        s.pc = 0x8C000000 + 0x13F9C8 - 0x10000;
        s.pr = sentinel;
        s.r[15] = sp;
        bus.write32(sp, c);
        s.r[4] = buf; s.r[5] = st; s.r[6] = a; s.r[7] = b;
        cpu.run(100000);
        return cpu.state().r[0];
    }
    // The driver's page check (flash 0x13FAB4): data = 512 bytes, spare = 16 bytes.  Returns r0 (0 = clean, 1/2 = corrected, 3 = bad).
    uint32_t verify(const uint8_t* data, const uint8_t* spare) {
        const uint32_t sentinel = 0x8C000200, buf = 0x8C600000, sp_buf = 0x8C600400, sp = 0x8C7FF000;
        for (int i = 0; i < 512; ++i) bus.write8(buf + i, data[i]);
        for (int i = 0; i < 16; ++i) bus.write8(sp_buf + i, spare[i]);
        cpu.add_breakpoint(sentinel);
        auto& s = cpu.state();
        s.sr = 0x400000F0;
        s.pc = 0x8C000000 + 0x13FAB4 - 0x10000;
        s.pr = sentinel;
        s.r[15] = sp;
        s.r[4] = buf;
        s.r[5] = sp_buf;
        const StopReason why = cpu.run(400000);
        if (why != StopReason::Breakpoint) std::printf("  (verify routine stopped: %d %s)\n", int(why), cpu.stop_message().c_str());
        return cpu.state().r[0];
    }
};
}

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s real.bin [--dump N]\n", argv[0]); return 2; }
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> img((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (img.size() != 0x400000) { std::fprintf(stderr, "need the 4 MB flash image\n"); return 1; }
    Rig r(img);
    std::mt19937 rng(12345);
    int dump = (argc >= 4 && std::string(argv[2]) == "--dump") ? std::atoi(argv[3]) : 0;

    std::vector<std::vector<uint8_t>> vecs;
    vecs.push_back(std::vector<uint8_t>(256, 0xFF));
    vecs.push_back(std::vector<uint8_t>(256, 0x00));
    { std::vector<uint8_t> v(256, 0xFF); const uint8_t cis[] = {0x01, 0x03, 0xD9, 0x01, 0xFF}; std::memcpy(v.data(), cis, 5); vecs.push_back(v); }
    for (int k = 0; k < 8; ++k) { std::vector<uint8_t> v(256, 0); v[k * 31] = uint8_t(1u << k); vecs.push_back(v); }
    for (int k = 0; k < 20; ++k) { std::vector<uint8_t> v(256); for (auto& b : v) b = uint8_t(rng()); vecs.push_back(v); }

    int same = 0, n = 0;
    for (const auto& v : vecs) {
        uint8_t os[3], model[3];
        r.ecc(v.data(), os);
        rs7000sm::ecc256(v.data(), model);
        // The OS routine's first two outputs are (A, B); the stored order is (B, A, C), which is what ecc256() returns.
        const uint8_t osm[3] = {os[1], os[0], os[2]};
        ++n; if (!std::memcmp(osm, model, 3)) ++same;
        if (dump > 0) {
            --dump;
            for (uint8_t b : v) std::printf("%02X", b);
            std::printf(" %02X%02X%02X\n", os[0], os[1], os[2]);
        } else if (std::memcmp(osm, model, 3)) {
            std::printf("  differs: OS %02X %02X %02X, model %02X %02X %02X (data[0..4] = %02X %02X %02X %02X %02X)\n", os[0], os[1], os[2], model[0], model[1], model[2], v[0], v[1], v[2], v[3], v[4]);
        }
    }
    std::printf("%d of %d vectors agree between the OS routine and ecc256()\n", same, n);
    // The check the driver runs on the CIS page (and on every data page it reads): the model's own spare must pass it.
    {
        rs7000sm::Geometry g; rs7000sm::geometry_for_mb(16, &g);
        rs7000sm::NandImage nimg(g); rs7000sm::SsfdcCard card(nimg);
        card.build(std::vector<uint8_t>(size_t(g.logical_sectors()) * 512, 0xFF));
        std::vector<uint8_t> page(nimg.page_data(0), nimg.page_data(0) + 512);   // the model's real CIS page
        std::vector<uint8_t> spare(nimg.page_spare(0), nimg.page_spare(0) + 16);   // as stored on the card
        const uint32_t v = r.verify(page.data(), spare.data());
        std::printf("  OS page check of the model's CIS page + spare: r0 = %u (0 = clean)\n", v);
        check(v == 0, "the OS accepts the ECC bytes the model stores");
        {   // which stored order does the compare routine accept?
            uint8_t os[3]; r.ecc(page.data(), os);
            const int perm[6][3] = {{0,1,2},{1,0,2},{0,2,1},{2,0,1},{1,2,0},{2,1,0}};
            for (auto& pm : perm) {
                const uint8_t st[3] = {os[pm[0]], os[pm[1]], os[pm[2]]};
                std::printf("  stored = OS[%d],OS[%d],OS[%d] -> compare r0 = %u\n", pm[0], pm[1], pm[2], r.compare(st, os[0], os[1], os[2]));
            }
        }
        spare[13] ^= 0x01;
        std::printf("  with spare[13] flipped: r0 = %u\n", r.verify(page.data(), spare.data()));
        spare[13] ^= 0x01;
        std::vector<uint8_t> bad = page; bad[100] ^= 0x10;
        std::printf("  with one data bit flipped: r0 = %u (1 = corrected)\n", r.verify(bad.data(), spare.data()));
    }
    check(same == n, "the card model's ECC equals the OS's");
    std::printf(g_fail ? "FAILED\n" : "all good (0 failures)\n");
    return g_fail ? 1 : 0;
}
