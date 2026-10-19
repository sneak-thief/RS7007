// Checks the native routines of src/fast_io.cpp against the OS's own code (real dump, V1.22) run in the interpreter.
//
//   fast_io_probe real.bin [--cases N]
//
// For each routine and many random inputs it runs the OS's code from the routine's entry to its return (or loop
// exit), then the native routine from the same state, and compares all general registers, the T bit, the whole RAM
// and the sequence of device accesses (card data port, IC57 wave port, SWP30 counter).  The two timing routines
// (card ready wait, SCSI wait) wait on a timer the rig does not have, so they are checked against what they must do
// (count, callbacks) rather than run.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <tuple>
#include <vector>

#include "rs7000lcd/fast_io.hpp"
#include "rs7000lcd/flash.hpp"
#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/sh3_cpu.hpp"

using namespace rs7000lcd;

namespace {
int g_fail = 0, g_checks = 0;
void check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) { std::printf("  [FAIL] %s\n", what.c_str()); ++g_fail; }
}

// A device that logs every access.  Reads return the next value of a reproducible sequence, except where `fixed`
// gives a value for an offset (status registers).
struct LogDev : BusDevice {
    struct Acc { char rw; uint32_t off; unsigned size; uint32_t v; bool operator==(const Acc& o) const { return rw == o.rw && off == o.off && size == o.size && v == o.v; } };
    std::vector<Acc> log;
    uint32_t seed = 1;
    std::function<bool(uint32_t off, uint32_t* v)> fixed;
    uint32_t read(uint32_t off, unsigned size) override {
        uint32_t v;
        if (!fixed || !fixed(off, &v)) { seed = seed * 1103515245u + 12345u; v = (seed >> 8) & (size == 1 ? 0xFF : size == 2 ? 0xFFFF : 0xFFFFFFFF); }
        log.push_back({'R', off, size, v});
        return v;
    }
    void write(uint32_t off, unsigned size, uint32_t v) override { log.push_back({'W', off, size, v}); }
    void reset(uint32_t s) { log.clear(); seed = s; }
};

struct Rig {
    Flash ic37, ic79;
    Sh3Bus bus;
    Sh3Cpu cpu;
    LogDev card, ssi, swp;
    FastIo fio;
    std::vector<uint8_t> ram0;
    explicit Rig(const std::vector<uint8_t>& flash) : cpu(bus) {
        ic37.load(std::vector<uint8_t>(flash.begin(), flash.begin() + 0x200000));
        ic79.load(std::vector<uint8_t>(flash.begin() + 0x200000, flash.end()));
        bus.map_device("ic37", 0x00000000, 0x200000, 2, ic37, 0x03C00000);
        bus.map_device("ic79", 0x00200000, 0x200000, 2, ic79, 0x03C00000);
        bus.map_ram("sdram", 0x0C000000, 0x800000);
        bus.map_device("card", 0x18080000, 0x1000, 1, card);
        bus.map_device("ssi", 0x14040000, 0x1000, 2, ssi);
        bus.map_device("swp", 0x14000000, 0x1000, 2, swp);
        auto* ram = bus.memory("sdram");
        std::copy(flash.begin() + 0x20000, flash.begin() + 0x200000, ram->begin() + 0x10000);   // the OS as it sits in RAM
        cpu.set_exception_mode(ExceptionMode::Stop);
        cpu.reset();
        fio.bus = &bus;
    }
    std::vector<uint8_t>& mem() { return *bus.memory("sdram"); }
    struct Result { Sh3State st; std::vector<uint8_t> ram; std::vector<LogDev::Acc> card, ssi, swp; StopReason why; };
    // Run from the state `s0` (pc = entry) until `stop_at`, with the OS's code (native = false) or the native routine.
    Result run(const Sh3State& s0, const std::vector<uint8_t>& ram, uint32_t stop_at, bool native, uint32_t entry,
               bool (FastIo::*fn)(Sh3Cpu&), uint32_t seed) {
        mem() = ram;
        card.reset(seed); ssi.reset(seed + 1); swp.reset(seed + 2);
        cpu.clear_natives();
        if (native) cpu.add_native(entry, [this, fn](Sh3Cpu& c) { return (fio.*fn)(c); });
        cpu.state() = s0;
        cpu.add_breakpoint(stop_at);
        Result r;
        r.why = cpu.run(50000000);
        r.st = cpu.state();
        r.ram = mem();
        r.card = card.log; r.ssi = ssi.log; r.swp = swp.log;
        return r;
    }
};

std::string diff(const Rig::Result& a, const Rig::Result& b) {
    std::string d;
    char t[160];
    if (a.why != StopReason::Breakpoint) d += " (OS code did not reach the end)";
    if (b.why != StopReason::Breakpoint) d += " (native did not reach the end)";
    for (int i = 0; i < 16; ++i)
        if (a.st.r[i] != b.st.r[i]) { std::snprintf(t, sizeof t, " r%d %08X/%08X", i, a.st.r[i], b.st.r[i]); d += t; }
    if ((a.st.sr & 1) != (b.st.sr & 1)) d += " T";
    if (a.st.pc != b.st.pc) { std::snprintf(t, sizeof t, " pc %08X/%08X", a.st.pc, b.st.pc); d += t; }
    if (a.ram != b.ram) {
        size_t n = 0, first = 0;
        for (size_t i = 0; i < a.ram.size(); ++i) if (a.ram[i] != b.ram[i]) { if (!n) first = i; ++n; }
        std::snprintf(t, sizeof t, " RAM: %zu bytes differ from 0x%08zX", n, 0x8C000000 + first); d += t;
    }
    if (!(a.card == b.card)) { std::snprintf(t, sizeof t, " card accesses %zu/%zu", a.card.size(), b.card.size()); d += t; }
    if (!(a.ssi == b.ssi)) { std::snprintf(t, sizeof t, " wave-port accesses %zu/%zu", a.ssi.size(), b.ssi.size()); d += t; }
    if (!(a.swp == b.swp)) { std::snprintf(t, sizeof t, " SWP30 accesses %zu/%zu", a.swp.size(), b.swp.size()); d += t; }
    return d;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s real.bin [--cases N]\n", argv[0]); return 2; }
    int cases = 200;
    for (int i = 2; i + 1 < argc; ++i) if (std::string(argv[i]) == "--cases") cases = std::atoi(argv[++i]);
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> img((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (img.size() != 0x400000) { std::fprintf(stderr, "expected a 4 MB flash image (IC37 + IC79)\n"); return 2; }
    Rig rig(img);
    std::mt19937 rng(12345);
    const std::vector<uint8_t> base = rig.mem();
    const uint32_t sentinel = 0x8C000200, sp = 0x8C7FF000;
    auto fresh = [&] {
        Sh3State s;
        s.sr = 0x400000F0;
        for (int i = 0; i < 15; ++i) s.r[i] = rng();
        s.r[15] = sp;
        s.pr = sentinel;
        return s;
    };
    auto compare = [&](const char* name, const Sh3State& s0, const std::vector<uint8_t>& ram, uint32_t entry, uint32_t stop_at,
                       bool (FastIo::*fn)(Sh3Cpu&), int k) {
        const uint32_t seed = uint32_t(rng());
        const auto a = rig.run(s0, ram, stop_at, false, entry, fn, seed);
        const auto b = rig.run(s0, ram, stop_at, true, entry, fn, seed);
        const std::string d = diff(a, b);
        check(d.empty(), std::string(name) + " case " + std::to_string(k) + ":" + d);
    };

    // ---- ECC of 256 bytes (0x8C12F954) -------------------------------------------------------------------------
    {
        const int f0 = g_fail;
        for (int k = 0; k < cases; ++k) {
            auto ram = base;
            Sh3State s = fresh();
            const uint32_t buf = 0x8C600000 + (rng() & 0xFFF), out = 0x8C601000 + (rng() & 0xFF);
            for (int i = 0; i < 256; ++i) ram[buf - 0x8C000000 + i] = k == 0 ? 0 : k == 1 ? 0xFF : uint8_t(rng());
            s.pc = FastIo::kEcc;
            s.r[4] = 0x803941DC; s.r[5] = buf; s.r[6] = out; s.r[7] = out + 1;
            const uint32_t third = out + 2;
            for (int i = 0; i < 4; ++i) ram[sp - 0x8C000000 + i] = uint8_t(third >> (24 - 8 * i));
            compare("ECC", s, ram, FastIo::kEcc, sentinel, &FastIo::ecc, k);
        }
        std::printf("ECC (0x8C12F954): %d cases, %s\n", cases, g_fail == f0 ? "identical" : "DIFFERENT");
    }
    // ---- page read / write (0x8C130AE0 / 0x8C130B30) ---------------------------------------------------------------
    for (int w = 0; w < 2; ++w) {
        const int f0 = g_fail;
        for (int k = 0; k < cases; ++k) {
            auto ram = base;
            Sh3State s = fresh();
            ram[0x581489] = uint8_t(k % 3 == 0 ? 0 : k % 3 == 1 ? 2 : rng());   // the geometry byte: 256- or 512-byte pages
            const uint32_t data = 0x8C600000 + (rng() & 0x3FF), spare = 0x8C601000 + (rng() & 0xFF);
            for (int i = 0; i < 0x400; ++i) ram[data - 0x8C000000 + i] = uint8_t(rng());
            s.r[4] = data; s.r[5] = spare;
            const uint32_t entry = w ? FastIo::kPageWrite : FastIo::kPageRead;
            s.pc = entry;
            compare(w ? "page write" : "page read", s, ram, entry, sentinel, w ? &FastIo::page_write : &FastIo::page_read, k);
        }
        std::printf("page %s (0x%08X): %d cases, %s\n", w ? "write" : "read", w ? FastIo::kPageWrite : FastIo::kPageRead, cases, g_fail == f0 ? "identical" : "DIFFERENT");
    }
    // ---- sample upload loop (0x8C185BAE .. 0x8C185BB2) ----------------------------------------------------------------
    {
        const int f0 = g_fail;
        for (int k = 0; k < cases; ++k) {
            auto ram = base;
            Sh3State s = fresh();
            const uint32_t mode = uint32_t(k % 4);
            uint32_t n = 1 + (rng() % 300);
            if (mode == 3 && (n & 1)) ++n;
            const uint32_t src = 0x8C600000 + 2 * (rng() & 0x7FF);
            for (uint32_t i = 0; i < 2 * n; ++i) ram[src - 0x8C000000 + i] = uint8_t(rng());
            s.r[4] = src; s.r[5] = n; s.r[13] = mode;
            s.r[6] = 0xB40407FE; s.r[7] = 0xB400021E; s.r[10] = 0xB404061C; s.r[14] = 0x8C5B9494;
            s.r[8] = 0x2000; s.r[9] = 0x100; s.r[11] = 0x2200; s.r[12] = 0x200;
            s.pc = FastIo::kWaveLoop;
            // status 0x7FE: FIFOs never full, except in every fifth case, where the full bits come and go at random
            const bool busy = k % 5 == 4;
            uint32_t sseed = uint32_t(rng());
            rig.ssi.fixed = [&, busy](uint32_t off, uint32_t* v) {
                if (off != 0x7FE) return false;
                sseed = sseed * 69069u + 1u;
                *v = busy && ((sseed >> 16) % 3 == 0) ? 0x2200 : 0;
                return true;
            };
            const uint32_t seed0 = sseed;
            // (the same status sequence for both runs)
            const uint32_t seed = uint32_t(rng());
            sseed = seed0;
            const auto a = rig.run(s, ram, FastIo::kWaveLoop + 4, false, FastIo::kWaveLoop, &FastIo::wave_loop, seed);
            sseed = seed0;
            const auto b = rig.run(s, ram, FastIo::kWaveLoop + 4, true, FastIo::kWaveLoop, &FastIo::wave_loop, seed);
            const std::string d = diff(a, b);
            check(d.empty(), "wave upload mode " + std::to_string(mode) + " n " + std::to_string(n) + (busy ? " (FIFO full at times)" : "") + ":" + d);
            rig.ssi.fixed = nullptr;
        }
        std::printf("sample upload loop (0x8C185BAE): %d cases, %s\n", cases, g_fail == f0 ? "identical" : "DIFFERENT");
    }
    // ---- the two waits: what they must do ---------------------------------------------------------------------------
    {
        const int f0 = g_fail;
        int readies = 0;
        uint64_t scsi_n = 0;
        rig.fio.card_ready = [&] { ++readies; };
        rig.fio.scsi_wait = [&](uint64_t n) { scsi_n = n; };
        auto& s = rig.cpu.state();
        rig.mem() = base;
        rig.bus.write16(0x8C581484, 3);
        s.pr = sentinel; s.pc = FastIo::kCardTick;
        check(rig.fio.card_tick(rig.cpu) && s.r[0] == 1 && rig.bus.read16(0x8C581484) == 2 && readies == 1 && s.pc == sentinel,
              "card wait with ticks left: returns 1, counts one down, makes the card ready");
        rig.bus.write16(0x8C581484, 0);
        check(rig.fio.card_tick(rig.cpu) && s.r[0] == 0 && rig.bus.read16(0x8C581484) == 0 && readies == 1, "card wait timed out: returns 0, nothing else");
        s.r[4] = 4; s.pc = FastIo::kScsiWait;
        check(rig.fio.scsi_wait_native(rig.cpu) && scsi_n == 4 * FastIo::kScsiUnit && s.pc == sentinel, "SCSI wait of 4 units: the controller is advanced by 4 units");
        rig.bus.write8(FastIo::kScsiWait + 2, 0x00);                 // other code: left to the OS
        s.pc = FastIo::kScsiWait;
        check(!rig.fio.scsi_wait_native(rig.cpu) && s.pc == FastIo::kScsiWait, "changed code in RAM: the native routine declines");
        std::printf("card / SCSI waits: %s\n", g_fail == f0 ? "as specified" : "WRONG");
    }
    std::printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
