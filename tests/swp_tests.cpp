// SWP30B wrapper tests: register window, timing, a synthetic voice through the
// vendored AWM2 core, wave ROM interleave, and the bus mapping.
#include <cmath>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include <cstdio>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include "rs7000swp/aieb2.hpp"
#include "rs7000swp/ssi.hpp"
#include "rs7000swp/swp30_port.hpp"

using namespace rs7000swp;
namespace fs = std::filesystem;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; auto va = (a); auto vb = (b); if (!(va == vb)) { ++g_fail; \
    std::printf("  FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, (long long)va, (long long)vb); } } while (0)

static void W(Swp30Port& p, unsigned chan, unsigned slot, unsigned v) { p.write(((chan << 6) | slot) * 2, 2, v); }
static unsigned R(Swp30Port& p, unsigned chan, unsigned slot) { return p.read(((chan << 6) | slot) * 2, 2); }
static void G(Swp30Port& p, unsigned idx, unsigned v) { p.write(idx * 2, 2, v); }

// 64-sample sine at +-20000 as 16-bit little-endian samples at the start of a 16 MB wave ROM.
static std::vector<uint8_t> sine_rom() {
    std::vector<uint8_t> rom(0x1000000, 0);
    for (int i = 0; i < 4096; ++i) {
        const int16_t s = int16_t(std::lround(std::sin(i * 2 * M_PI / 64) * 20000));
        rom[size_t(i) * 2] = uint8_t(s); rom[size_t(i) * 2 + 1] = uint8_t(uint16_t(s) >> 8);
    }
    return rom;
}

// Voice `chan`: filters bypassed, EQ section pass-through (b0 = 1.0 in 3.13; 0x2A is unused), fast attack, looping
// 16-bit sample at word address 0 with `loop` samples, played at the original rate and sent
// to MELO output 0 with no attenuation.
static void setup_voice(Swp30Port& p, unsigned chan, unsigned loop) {
    for (unsigned s : {0x00u, 0x01u, 0x02u, 0x03u, 0x04u, 0x05u, 0x0au, 0x20u, 0x22u, 0x26u, 0x28u}) W(p, chan, s, 0);
    W(p, chan, 0x24, 0x2000); W(p, chan, 0x2a, 0x2000);
    W(p, chan, 0x06, 0x7801); W(p, chan, 0x07, 0); W(p, chan, 0x08, 0); W(p, chan, 0x09, 0);
    W(p, chan, 0x11, 0);
    W(p, chan, 0x12, 0); W(p, chan, 0x13, 0);                 // no samples before the loop point, looping on
    W(p, chan, 0x14, 0); W(p, chan, 0x15, loop);              // loop length
    W(p, chan, 0x16, 0); W(p, chan, 0x17, 0);                 // 16-bit format, address 0
    W(p, chan, 0x37, 1);                                      // mixer: input -> output 0, both channels
}
static void key_on(Swp30Port& p, uint64_t mask) {
    G(p, 0x1cf, unsigned(mask & 0xffff)); G(p, 0x1ce, unsigned((mask >> 16) & 0xffff));
    G(p, 0x18f, unsigned((mask >> 32) & 0xffff)); G(p, 0x18e, unsigned((mask >> 48) & 0xffff));
    G(p, 0x20e, 0);
}

static void t_registers() {
    Swp30Port p;
    for (unsigned slot : {0x00u, 0x01u, 0x02u, 0x03u, 0x04u, 0x06u, 0x07u, 0x08u, 0x09u, 0x11u, 0x12u, 0x13u, 0x32u, 0x35u}) {
        W(p, 5, slot, 0xA5A5);
        CHECK_EQ(R(p, 5, slot), 0xA5A5u);
        CHECK_EQ(R(p, 6, slot), 0u);                           // other channels untouched
    }
    CHECK_EQ(p.stats().reg_writes, 14u);
    // byte access is read-modify-write on the halfword, big-endian lanes
    W(p, 7, 0x06, 0x1234);
    p.write(((7u << 6) | 0x06) * 2 + 1, 1, 0xAB);              // odd address = low byte
    CHECK_EQ(R(p, 7, 0x06), 0x12ABu);
    p.write(((7u << 6) | 0x06) * 2, 1, 0xCD);                  // even address = high byte
    CHECK_EQ(R(p, 7, 0x06), 0xCDABu);
    CHECK_EQ(p.read(((7u << 6) | 0x06) * 2, 1), 0xCDu);
    CHECK_EQ(p.read(((7u << 6) | 0x06) * 2 + 1, 1), 0xABu);
    CHECK(p.stats().byte_accesses >= 4);
    // trace hook and key-on counter
    int writes = 0, reads = 0;
    p.set_trace([&](bool w, uint32_t, uint16_t) { (w ? writes : reads)++; });
    G(p, 0x20e, 0); R(p, 1, 1);
    CHECK_EQ(writes, 1); CHECK_EQ(reads, 1); CHECK_EQ(p.stats().keyons, 1u);
    // beyond the 8 KB register window nothing happens
    p.write(0x2000, 2, 0xFFFF);
    CHECK_EQ(p.read(0x2000, 2), 0u);
}

static void t_time_and_silence() {
    Swp30Port p;
    p.advance_ns(1000000000ull);
    CHECK(p.stats().samples >= 44099 && p.stats().samples <= 44100);
    CHECK_EQ(p.stats().peak, 0u);                              // nothing keyed on: silence
    for (int i = 0; i < 16; ++i) CHECK_EQ(p.melo(i), 0);
    CHECK_EQ(p.sounding_voices(), 0);
    std::vector<int16_t> buf(44100 * 2);
    const size_t n = p.take(buf.data(), 44100);
    CHECK_EQ(n, p.stats().samples);
    CHECK_EQ(p.frames_available(), 0u);
    // pieces add up (fractional sample periods are carried)
    Swp30Port q;
    for (int i = 0; i < 1000; ++i) q.advance_ns(1000000);
    CHECK(q.stats().samples >= 44099 && q.stats().samples <= 44100);
    // nobody draining: the queue is bounded
    Swp30Port r;
    r.advance_ns(3000000000ull);
    CHECK(r.frames_available() <= 44100);
    CHECK(r.stats().dropped_frames > 0);
}

static void t_voice() {
    Swp30Port p;
    p.set_wave_rom(sine_rom());
    CHECK(p.has_wave_rom());
    setup_voice(p, 0, 64);
    key_on(p, 1);
    CHECK_EQ(p.stats().keyons, 1u);
    std::vector<int32_t> out;
    int32_t peak = 0;
    for (int i = 0; i < 4000; ++i) {
        p.run_samples(1);
        out.push_back(p.melo(0));
        CHECK_EQ(p.melo(0), p.melo(1));                        // both channels, no attenuation
        peak = std::max(peak, std::abs(p.melo(0)));
    }
    CHECK_EQ(p.sounding_voices(), 1);
    CHECK_EQ(peak, 20000 * 64);                                // 16.6 fixed point: unity gain end to end
    // 64-sample period: count upward zero crossings after the attack settles
    int cross = 0;
    for (size_t i = 1000; i + 1 < out.size(); ++i) if (out[i] <= 0 && out[i + 1] > 0) ++cross;
    CHECK(cross == 46 || cross == 47);                       // 2999 samples / 64 per cycle
    // and the waveform repeats exactly
    for (size_t i = 1000; i + 64 < out.size(); ++i) if (out[i] != out[i + 64]) { CHECK(false); break; }

    // determinism: a second chip gives the same samples
    Swp30Port q;
    q.set_wave_rom(sine_rom());
    setup_voice(q, 0, 64); key_on(q, 1);
    bool same = true;
    for (int i = 0; i < 4000; ++i) { q.run_samples(1); same = same && q.melo(0) == out[size_t(i)]; }
    CHECK(same);

    // release: the voice dies
    W(p, 0, 0x09, 0xFFFF);
    p.run_samples(200000);
    CHECK_EQ(p.sounding_voices(), 0);
    CHECK_EQ(p.melo(0), 0);

    // reset silences everything
    Swp30Port r;
    r.set_wave_rom(sine_rom());
    setup_voice(r, 3, 64); key_on(r, 1u << 3);
    r.run_samples(100);
    CHECK_EQ(r.sounding_voices(), 1);
    r.reset();
    CHECK_EQ(r.sounding_voices(), 0);
}

static void t_wave_rom_loading() {
    const fs::path d = fs::current_path() / "swp_test_tmp";
    fs::remove_all(d);
    fs::create_directories(d);
    auto write_rom = [&](const char* name, int16_t value, size_t bytes) {
        std::ofstream f(d / name, std::ios::binary);
        std::vector<uint8_t> b(bytes);
        for (size_t i = 0; i + 1 < bytes; i += 2) { b[i] = uint8_t(value); b[i + 1] = uint8_t(uint16_t(value) >> 8); }
        f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
    };
    write_rom("ic65.bin", 10000, 0x800000);                    // WAVE-L: low halfword of every word
    write_rom("ic68.bin", -10000, 0x800000);                   // WAVE-H: high halfword
    write_rom("short.bin", 1, 0x1000);
    std::string err;
    Swp30Port p;
    CHECK(!p.load_wave_rom((d / "nope").string(), (d / "ic68.bin").string(), &err));
    CHECK(!p.load_wave_rom((d / "short.bin").string(), (d / "ic68.bin").string(), &err));
    CHECK(!p.has_wave_rom());
    CHECK(p.load_wave_rom((d / "ic65.bin").string(), (d / "ic68.bin").string(), &err));
    CHECK(p.has_wave_rom());
    // The voice reads 16-bit samples as low half, high half, low half ...: +10000, -10000, ...
    setup_voice(p, 0, 64); key_on(p, 1);
    std::vector<int32_t> out;
    for (int i = 0; i < 600; ++i) { p.run_samples(1); out.push_back(p.melo(0)); }
    bool alt = true;
    for (size_t i = 300; i + 1 < out.size(); ++i) alt = alt && ((out[i] > 0) != (out[i + 1] > 0)) && std::abs(out[i]) == 10000 * 64;
    CHECK(alt);
    fs::remove_all(d);
}

// Sample-accurate register timing.  Reference = S-MU2000's lock-step loop: before rendering sample k, apply every
// register write made during sample period k.  With a clock and sync on access, the port must give exactly that,
// whatever the CPU's time slices are; with sync off (old behaviour) a slice's writes land at the slice's start.
static void t_sync_on_access() {
    const double P = 1e9 / 44100.0;                            // ns per sample
    struct Ev { uint64_t t_ns; unsigned slot; unsigned v; };
    // key on voice 0 at an odd time, change the pitch twice, key off: times chosen inside sample periods
    std::vector<Ev> evs;
    auto at = [&](double samples) { return uint64_t(samples * P + 0.5); };
    const uint64_t t_on = at(100.37), t_p1 = at(310.9), t_p2 = at(311.2), t_off = at(700.5);
    const uint64_t end_ns = at(1200.0);
    auto setup = [](Swp30Port& p) { p.set_wave_rom(sine_rom()); setup_voice(p, 0, 64); };
    auto events = [&](auto&& fn) {                            // fn(t_ns, action)
        fn(t_on, [](Swp30Port& p) { key_on(p, 1); });
        fn(t_p1, [](Swp30Port& p) { W(p, 0, 0x11, 0x0200); });  // pitch up
        fn(t_p2, [](Swp30Port& p) { W(p, 0, 0x11, 0x3E00); });  // pitch down
        fn(t_off, [](Swp30Port& p) { W(p, 0, 0x09, 0xFFFF); });
    };
    std::vector<int32_t> ref, got, old;                        // MELO output 0 (where setup_voice routes the voice), per sample
    auto tap = [](Swp30Port& p, std::vector<int32_t>& out) { p.on_sample = [&p, &out] { out.push_back(p.melo(0)); }; };
    {   // lock-step reference
        Swp30Port p; setup(p); tap(p, ref);
        std::vector<std::pair<uint64_t, std::function<void(Swp30Port&)>>> list;
        events([&](uint64_t t, std::function<void(Swp30Port&)> f) { list.push_back({t, f}); });
        const uint64_t n = uint64_t(end_ns * 44100 / 1000000000ull);
        size_t e = 0;
        for (uint64_t k = 0; k < n; ++k) {
            while (e < list.size() && uint64_t(list[e].first * 44100 / 1000000000ull) == k) { list[e].second(p); ++e; }
            p.run_samples(1);
        }
    }
    for (int sync = 1; sync >= 0; --sync) {                    // a CPU in coarse slices (10000 insns = 250 us)
        uint64_t now = 0;
        Swp30Port p; setup(p); tap(p, sync ? got : old);
        p.set_clock_ns([&] { return now; });
        p.set_sync_on_access(sync != 0);
        std::vector<std::pair<uint64_t, std::function<void(Swp30Port&)>>> list;
        events([&](uint64_t t, std::function<void(Swp30Port&)> f) { list.push_back({t, f}); });
        size_t e = 0;
        for (uint64_t slice = 250000; ; slice += 250000) {    // slice end times
            const uint64_t stop = std::min(slice, end_ns);
            while (e < list.size() && list[e].first < stop) { now = list[e].first; list[e].second(p); ++e; }
            now = stop;
            p.advance_to_ns(stop);
            if (stop == end_ns) break;
        }
    }
    CHECK_EQ(got.size(), ref.size());
    CHECK(got == ref);                                         // bit-identical to lock-step
    CHECK(old != ref);                                         // the old per-slice timing is not
    // in the old mode the key-on lands early: the first non-zero sample comes before the reference's
    auto first_nz = [](const std::vector<int32_t>& v) { size_t i = 0; while (i < v.size() && v[i] == 0) ++i; return i; };
    std::printf("  first output sample: lock-step %zu, sync on access %zu, per slice %zu\n", first_nz(ref), first_nz(got), first_nz(old));
    CHECK(first_nz(ref) >= 100 && first_nz(ref) < 110);       // key-on in period 100
    CHECK(first_nz(old) < first_nz(ref));                      // per slice: the key-on lands early
}

static void t_write_wait() {
    CHECK(Swp30Port::write_waits(0x011));                      // voice slot: waits
    CHECK(!Swp30Port::write_waits(0x20E));                     // key-on trigger (control slot 0x0E, channel 8)
    CHECK(!Swp30Port::write_waits(0x00F));
    CHECK(Swp30Port::write_waits((0x11 << 6) | 0x0E));        // MEG program data: waits
    CHECK(Swp30Port::write_waits((0x26 << 6) | 0x0F));        // reverb RAM data: waits
    Swp30Port p;
    uint64_t charged = 0; unsigned calls = 0;
    p.on_write_wait = [&](uint32_t ns) { charged += ns; ++calls; };
    W(p, 0, 0x11, 1);                                          // off by default: nothing charged
    CHECK_EQ(calls, 0u);
    p.set_write_wait_ns(15714);
    W(p, 0, 0x11, 1); W(p, 0, 0x12, 2); G(p, 0x20E, 0);        // two waiting writes and one control write
    CHECK_EQ(calls, 2u);
    CHECK_EQ(charged, uint64_t(2 * 15714));
    CHECK_EQ(p.stats().wait_ns, uint64_t(2 * 15714));
}

static void t_time_grid() {
    Swp30Port p;
    p.advance_to_ns(1000000000ull);                            // exactly one second
    CHECK_EQ(p.stats().samples, uint64_t(44100));
    p.advance_to_ns(999);                                      // time never runs backwards
    CHECK_EQ(p.stats().samples, uint64_t(44100));
    for (int i = 0; i < 1000; ++i) p.advance_ns(1000000);      // 1000 x 1 ms: no drift
    CHECK_EQ(p.stats().samples, uint64_t(88200));
    p.reset();                                                 // a chip reset does not restart the grid
    p.advance_ns(500000000);
    CHECK_EQ(p.stats().samples, uint64_t(88200 + 22050));
}

// rs7kdump's wave_words_lo_hi.bin stores each 32-bit word big-endian.  set_wave_image_be must give the
// chip exactly the words of the little-endian image, and feeding the same bytes unswapped must not.
static void t_wave_image_be() {
    const std::vector<uint8_t> le = sine_rom();
    std::vector<uint8_t> be(le.size());
    for (size_t i = 0; i < le.size(); i += 4) { be[i] = le[i + 3]; be[i + 1] = le[i + 2]; be[i + 2] = le[i + 1]; be[i + 3] = le[i]; }
    auto render = [](Swp30Port& p) {
        setup_voice(p, 0, 64); key_on(p, 1);
        std::vector<int32_t> o;
        for (int i = 0; i < 2000; ++i) { p.run_samples(1); o.push_back(p.melo(0)); }
        return o;
    };
    Swp30Port a, b, c;
    a.set_wave_rom(le);
    b.set_wave_image_be(be);
    c.set_wave_rom(be);                                         // the old harness behaviour
    const auto oa = render(a), ob = render(b), oc = render(c);
    CHECK(oa == ob);
    CHECK(oa != oc);
    int32_t peak = 0;
    for (auto v : ob) peak = std::max(peak, std::abs(v));
    CHECK_EQ(peak, 20000 * 64);
}

// Wave memory through the register protocol the firmware uses (0x11C/0x19C/0x21C/0x29C...).
static void wave_write(Swp30Port& p, uint32_t adr, uint32_t v) {
    G(p, 0x8e, adr >> 16); G(p, 0x8f, adr & 0xffff); G(p, 0xce, 0); G(p, 0xcf, 1);
    G(p, 0x10e, 0x5000); G(p, 0x14e, v >> 16); G(p, 0x14f, v & 0xffff);   // high half first: the low half commits
}
static uint32_t wave_read(Swp30Port& p, uint32_t adr) {
    G(p, 0x8e, adr >> 16); G(p, 0x8f, adr & 0xffff); G(p, 0xce, 0); G(p, 0xcf, 1);
    G(p, 0x10e, 0x9000);
    const uint32_t hi = p.read(0x14e * 2, 2), lo = p.read(0x14f * 2, 2);   // high half first: reading the low half advances
    return (hi << 16) | lo;
}

static void t_sample_memory() {
    {   // the unit: 4 MB soldered + 2 x 32 MB SIMM -> 64 MB, the soldered RAM is ignored
        Swp30Port p;
        CHECK_EQ(p.sample_ram_bytes(), size_t(64) << 20);
        CHECK_EQ(p.sample_ram_word_base(), 0x1000000u);
        wave_write(p, 0x1000000, 0x11223344); wave_write(p, 0x1FFFFFF, 0xCAFEF00D); wave_write(p, 0x1800400, 0x55667788);
        CHECK_EQ(wave_read(p, 0x1000000), 0x11223344u);
        CHECK_EQ(wave_read(p, 0x1FFFFFF), 0xCAFEF00Du);
        CHECK_EQ(wave_read(p, 0x1800400), 0x55667788u);
        CHECK_EQ(wave_read(p, 0x1000001), 0u);
    }
    {   // no SIMMs: only the soldered 4 MB, at the top of the window
        Swp30Port p;
        p.set_sample_memory(4, 0);
        CHECK_EQ(p.sample_ram_bytes(), size_t(4) << 20);
        CHECK_EQ(p.sample_ram_word_base(), 0x1F00000u);
        wave_write(p, 0x1F00000, 0xA1B2C3D4);
        CHECK_EQ(wave_read(p, 0x1F00000), 0xA1B2C3D4u);
        wave_write(p, 0x1000000, 0x12345678);                    // below the RAM: nothing there
        CHECK_EQ(wave_read(p, 0x1000000), 0u);
    }
    {   // smaller SIMM sets add to the soldered RAM
        Swp30Port p;
        p.set_sample_memory(4, 32);
        CHECK_EQ(p.sample_ram_bytes(), size_t(36) << 20);
        CHECK_EQ(p.sample_ram_word_base(), 0x1700000u);
    }
}

// The OS's sample-RAM probe (flash 0x193C48; tools/ram_probe_model.py) replayed through the wave-memory
// protocol and the SMI registers, once per installed RAM.
static int run_probe(Swp30Port& p, rs7000swp::SmiPort& smi) {
    static const uint8_t reg1[] = {0x10, 0x11, 0x12, 0x14, 0x18};   // geometry codes 0, 4, 8, 16, 32
    auto cfg = [&](int code) { smi.write(1, 1, reg1[code == 0 ? 0 : code == 4 ? 1 : code == 8 ? 2 : code == 16 ? 3 : 4]); };
    auto t1 = [&](int code, uint32_t p0, uint32_t p1) {
        cfg(code);
        wave_write(p, p1, 0xAA5555AA);                          // pattern B at P1
        wave_write(p, p0, 0);                                   // zeros 4 MB below
        return wave_read(p, p1) == 0xAA5555AAu;
    };
    auto t2 = [&](uint32_t p1) { return wave_read(p, p1 + 0x400) == 0xAA5555AAu; };
    int flag;
    if (t1(32, 0x00F00000, 0x01000000)) flag = t2(0x01000000) ? 0x08 : 0x20;
    else if (t1(16, 0x01700000, 0x01800000)) flag = t2(0x01800000) ? 0x04 : 0x10;
    else flag = 0x00;
    const int final_cfg = flag == 0x00 ? 0 : flag == 0x04 ? 4 : flag == 0x08 ? 8 : flag == 0x10 ? 16 : 32;
    cfg(final_cfg);
    return flag;
}

static void t_smi_probe() {
    CHECK_EQ(Swp30Port::dram_cfg_from_smi(0x10), 0);  CHECK_EQ(Swp30Port::dram_cfg_from_smi(0x11), 4);
    CHECK_EQ(Swp30Port::dram_cfg_from_smi(0x12), 8);  CHECK_EQ(Swp30Port::dram_cfg_from_smi(0x14), 16);
    CHECK_EQ(Swp30Port::dram_cfg_from_smi(0x18), 32); CHECK_EQ(Swp30Port::dram_cfg_from_smi(0x00), -1);
    CHECK_EQ(Swp30Port::dram_cfg_from_smi(0x13), -1);
    CHECK_EQ(Swp30Port::dram_cfg_for_total_mb(12), 4); CHECK_EQ(Swp30Port::dram_cfg_for_total_mb(20), 8);
    CHECK_EQ(Swp30Port::dram_cfg_for_total_mb(7), -1);

    struct Case { unsigned simm, flag; uint32_t start; } cases[] = {
        {0, 0x00, 0x1F00000}, {8, 0x04, 0x1D00000}, {16, 0x08, 0x1B00000}, {32, 0x10, 0x1700000}, {64, 0x20, 0x1000000}};
    for (auto& c : cases) {
        Swp30Port p; rs7000swp::SmiPort smi(p);
        p.set_sample_memory(4, c.simm);
        CHECK_EQ(p.dram_cfg(), -2);                              // nothing programmed yet: flat
        CHECK(p.dram_view() == Swp30Port::DramView::Flat);
        CHECK_EQ(run_probe(p, smi), int(c.flag));
        CHECK_EQ(p.sample_ram_word_base(), c.start);
        CHECK(p.dram_view() == Swp30Port::DramView::Flat);      // the final geometry matches: the whole RAM, flat
        CHECK_EQ(p.dram_cfg(), Swp30Port::dram_cfg_for_total_mb(unsigned(p.sample_ram_bytes() >> 20)));
        // after the probe the RAM is ordinary RAM: no aliasing at +0x400, top and bottom of the window work
        wave_write(p, c.start, 0x01020304); wave_write(p, 0x1FFFFFF, 0x0A0B0C0D);
        CHECK_EQ(wave_read(p, c.start), 0x01020304u); CHECK_EQ(wave_read(p, 0x1FFFFFF), 0x0A0B0C0Du);
        CHECK(wave_read(p, c.start + 0x400) != 0x01020304u);
    }
    {   // the mismatched views directly
        Swp30Port p; rs7000swp::SmiPort smi(p);
        p.set_sample_memory(4, 16);                              // 20 MB
        smi.write(1, 1, 0x18);                                   // geometry 32
        CHECK(p.dram_view() == Swp30Port::DramView::Alias);
        wave_write(p, 0x1000000, 0xDEADBEEF);
        CHECK_EQ(wave_read(p, 0x1000400), 0xDEADBEEFu);          // bit 10 not decoded
        CHECK_EQ(wave_read(p, 0x1000001), 0u);
        smi.write(1, 1, 0x14);                                   // geometry 16: nothing
        CHECK(p.dram_view() == Swp30Port::DramView::Hidden);
        CHECK(wave_read(p, 0x1000000) != 0xDEADBEEFu);
        smi.write(1, 1, 0x12);                                   // geometry 8 = the installed RAM: flat
        CHECK(p.dram_view() == Swp30Port::DramView::Flat);
        smi.write(1, 1, 0x00);                                   // not a valid code: nothing visible
        CHECK(p.dram_view() == Swp30Port::DramView::Hidden);
        CHECK_EQ(p.dram_cfg(), -1);
        // the RAM contents survive a trip through the other views
        smi.write(1, 1, 0x12);
        wave_write(p, 0x1B00000, 0x55AA55AA);
        smi.write(1, 1, 0x18); smi.write(1, 1, 0x12);
        CHECK_EQ(wave_read(p, 0x1B00000), 0x55AA55AAu);
        // other SMI registers do not change the view; reads give back what was written
        smi.write(0, 1, 0x17); smi.write(4, 1, 0x0F);
        CHECK(p.dram_view() == Swp30Port::DramView::Flat);
        CHECK_EQ(smi.read(0, 1), 0x17u); CHECK_EQ(smi.reg(4), 0x0Fu); CHECK_EQ(smi.writes(), uint64_t(9));
    }
    {   // a custom RAM size is not gated by the SMI
        Swp30Port p; rs7000swp::SmiPort smi(p);
        p.set_sample_ram(size_t(2) << 20);
        smi.write(1, 1, 0x18);
        CHECK(p.dram_view() == Swp30Port::DramView::Flat);
    }
}

static void t_reset_line() {
    Swp30Port p;
    CHECK(!p.in_reset());
    W(p, 5, 0x00, 0x1234);
    CHECK_EQ(R(p, 5, 0x00), 0x1234u);
    p.set_reset_line(true);                                    // SWP-RES asserted (PE6 high in the firmware's polarity)
    CHECK(p.in_reset());
    CHECK_EQ(p.stats().resets, uint64_t(1));
    CHECK_EQ(R(p, 5, 0x00), 0u);                               // reads float to 0
    W(p, 5, 0x01, 0x4321);                                     // ignored
    CHECK_EQ(p.stats().writes_in_reset, uint64_t(1));
    p.run_samples(10);
    CHECK_EQ(p.stats().peak, uint64_t(0));
    p.set_reset_line(false);                                   // released
    CHECK(!p.in_reset());
    CHECK_EQ(R(p, 5, 0x00), 0u);                               // the assertion cleared the registers
    CHECK_EQ(R(p, 5, 0x01), 0u);
    W(p, 5, 0x01, 0x4321);
    CHECK_EQ(R(p, 5, 0x01), 0x4321u);
    p.set_reset_line(false);                                   // no edge, no reset
    CHECK_EQ(p.stats().resets, uint64_t(1));
}

// Register 0x30F: the recording position while recording, otherwise the free-running sample-period counter the
// OS's delay routine (flash 0x193A66) polls.
static void t_period_counter() {
    Swp30Port p;
    uint64_t now = 0;
    p.set_clock_ns([&] { return now; });
    const double period = 1e9 / 44100.0;
    auto rd = [&] { return p.read(0x30F * 2, 2); };
    const uint32_t a = rd();
    now += uint64_t(period * 10 + 1);
    CHECK_EQ(rd(), (a + 10) & 0xFFFFu);
    now += uint64_t(period * 70000);                       // wraps at 16 bits
    CHECK_EQ(rd(), uint32_t(uint64_t(double(now) / period) & 0xFFFF));
    // during a recording (wave access 0x7000) the chip's own position is returned instead: it does not follow the clock
    G(p, 0x10E, 0x7000);
    const uint32_t r0 = rd();
    now += uint64_t(period * 1000);
    CHECK_EQ(rd(), r0);
    G(p, 0x10E, 0);
    now += uint64_t(period * 10);
    CHECK_EQ(rd(), uint32_t(uint64_t(double(now) / period) & 0xFFFF));
    // without a clock it counts the sample periods that have been run
    Swp30Port q;
    const uint32_t c0 = q.read(0x30F * 2, 2);
    q.run_samples(5);
    CHECK_EQ(q.read(0x30F * 2, 2), (c0 + 5) & 0xFFFFu);
}

static void t_sintab() {
    Swp30Port p;
    std::string err;
    CHECK(!p.load_sintab("/nonexistent/sin.bin", &err));
    const fs::path f = fs::current_path() / "swp_test_sin.bin";
    { std::ofstream o(f, std::ios::binary); std::vector<char> b(1000, 0); o.write(b.data(), 1000); }
    CHECK(!p.load_sintab(f.string(), &err));                   // wrong size
    { std::ofstream o(f, std::ios::binary); std::vector<char> b(0x10000, 0); o.write(b.data(), 0x10000); }
    CHECK(p.load_sintab(f.string(), &err));
    fs::remove(f);
    p.use_standin_sintab();                                    // back to the stand-in
}

static void t_bus() {
    rs7000lcd::Sh3Bus bus;
    Swp30Port p;
    attach_swp30(bus, p);
    // physical window and the uncached P2 alias
    bus.write16(0xB4000000 + ((2u << 6) | 0x06) * 2, 0x4321);
    CHECK_EQ(R(p, 2, 0x06), 0x4321u);
    CHECK_EQ(bus.read16(0x14000000 + ((2u << 6) | 0x06) * 2), 0x4321u);
    // a longword write is two halfword cycles on the 16-bit area (high half first, big-endian)
    bus.write32(0xB4000000 + ((2u << 6) | 0x08) * 2, 0xAAAA5555);
    CHECK_EQ(R(p, 2, 0x08), 0xAAAAu);
    CHECK_EQ(R(p, 2, 0x09), 0x5555u);
    CHECK_EQ(bus.read32(0xB4000000 + ((2u << 6) | 0x08) * 2), 0xAAAA5555u);
    // byte access through the bus
    bus.write8(0xB4000000 + ((2u << 6) | 0x06) * 2 + 1, 0x99);
    CHECK_EQ(R(p, 2, 0x06), 0x4399u);
    CHECK_EQ(bus.stats().unmapped_reads + bus.stats().unmapped_writes, 0u);
}


// AIEB2 expansion board: presence loopback, serial control decode, MELO -> outputs, 8-channel WAV.
// IC57's wave-memory port, driven the way the OS's routines (RAM 0x8C1859D0 write, 0x8C185780 read) drive it.
static void t_ssi() {
    rs7000swp::Swp30Port p;                           // 4 + 64 MB: the DRAM window starts at chip word 0x1000000
    rs7000swp::Ssi s(p);
    auto w = [&](uint32_t off, uint16_t v) { s.write(off, 2, v); };
    auto pair = [&](uint32_t off, uint32_t v) { w(off, uint16_t(v >> 16)); w(off + 2, uint16_t(v)); };
    // idle: reads all ones (the boot-time position wait needs that), status too
    CHECK(s.read(0x33C, 2) == 0xFFFF);
    CHECK(s.read(0x7FE, 2) == 0xFFFF);
    // mode 3 write: A = 4 samples at sample address 0x100, B = the next block at 0x100 + 4; data alternates A, B
    w(0x204, 0x0300);
    pair(0x23C, 0x100); pair(0x25C, 2);
    pair(0x27C, 0x104); pair(0x29C, 2);
    w(0x206, 0x0100);
    CHECK((s.status() & 0x2200) == 0);                // neither FIFO full
    CHECK((s.status() & 0x1100) == 0x1100);           // both finished once written
    const uint16_t a[4] = {0x1111, 0x2222, 0x3333, 0x4444}, b[4] = {0x5555, 0x6666, 0x7777, 0x8888};
    for (int i = 0; i < 4; ++i) { w(0x61C, a[i]); w(0x61E, b[i]); }
    w(0x206, 0);
    CHECK(s.stats().words_written == 8);
    // sample address 0x100 = chip word 0x1000080, even sample in the low half (what a 16-bit voice reads first)
    CHECK(p.wave_read16(rs7000swp::Ssi::kDramHalf + 0x100) == 0x1111);
    CHECK(p.wave_read16(rs7000swp::Ssi::kDramHalf + 0x103) == 0x4444);
    CHECK(p.wave_read16(rs7000swp::Ssi::kDramHalf + 0x104) == 0x5555);
    CHECK(p.wave_read16(rs7000swp::Ssi::kDramHalf + 0x107) == 0x8888);
    // data outside a session goes nowhere
    w(0x61C, 0xDEAD);
    CHECK(p.wave_read16(rs7000swp::Ssi::kDramHalf + 0x108) == 0);
    // read session: A from 0x101, B from 0x104
    pair(0x2BC, 0x101); pair(0x2DC, 1);
    pair(0x2FC, 0x104); pair(0x31C, 1);
    w(0x206, 0x1000);
    CHECK((s.status() & 0x0011) == 0);                // data waiting on both streams
    CHECK(s.read(0x63C, 2) == 0x2222);
    CHECK(s.read(0x63C, 2) == 0x3333);
    CHECK(s.read(0x63E, 2) == 0x5555);
    w(0x206, 0);
    CHECK(s.read(0x7FE, 2) == 0xFFFF);
    CHECK(s.read(0x63C, 2) == 0xFFFF);
    CHECK(s.stats().write_sessions == 1 && s.stats().read_sessions == 1);
}

// The voice EQ (slots 0x20-0x2A) is one second-order section; the coefficient sets below are what the OS's own
// routine (RAM 0x8C17D9BC) writes: a 2-band EQ at 0 dB, and the preset "Saw 1 A" (which used to blow up).
static void t_voice_eq() {
    struct Set { const char* name; int16_t r20, r22, r24, r26, r28, r2a; };
    const Set sets[] = {{"2-band EQ at 0 dB", -6247, 2242, 4106, 12464, -4474, 0},
                        {"Saw 1 A", -7603, 3505, 4106, 15170, -6994, 31224},
                        {"Thru", 0, 0, 0x1000, 0, 0, 0x7FFF},
                        {"Boost 6", 0, 0, 0x2000, 0, 0, 0}};
    for (const Set& c : sets) {
        Swp30Port p;
        p.set_wave_rom(sine_rom());
        setup_voice(p, 0, 64);
        W(p, 0, 0x20, uint16_t(c.r20)); W(p, 0, 0x22, uint16_t(c.r22)); W(p, 0, 0x24, uint16_t(c.r24));
        W(p, 0, 0x26, uint16_t(c.r26)); W(p, 0, 0x28, uint16_t(c.r28)); W(p, 0, 0x2a, uint16_t(c.r2a));
        key_on(p, 1);
        int32_t peak = 0;
        for (int i = 0; i < 20000; ++i) { p.run_samples(1); if (i > 4000) peak = std::max(peak, std::abs(p.melo(0))); }
        const double gain = double(peak) / (20000.0 * 64);
        const double want = c.r24 == 0x2000 ? 1.0 : 0.5;    // b0 0x1000 = 0.5 (Thru / flat EQ), 0x2000 = 1.0
        if (!(std::fabs(gain - want) < 0.03)) std::printf("  %s: gain %.3f, want %.3f\n", c.name, gain, want);
        CHECK(std::fabs(gain - want) < 0.03);
    }
}

// A resonant low-pass tuned onto the test sine (689 Hz, F = 2k^2 for a = 0x5C5) lifts it about 14 dB, above full
// scale.  The real chip keeps that (the owner's recording of "Saw 1 A" at cutoff 0 has no clipping products); the
// filter output used to be clamped at full scale, which filled the spectrum above the cutoff with distortion.
static void t_filter_headroom() {
    Swp30Port p;
    p.set_wave_rom(sine_rom());
    setup_voice(p, 0, 64);
    W(p, 0, 0x00, 0x15C5); W(p, 0, 0x01, 0x00FF);              // stage 1: resonant LPF, dry input off
    W(p, 0, 0x02, 0);      W(p, 0, 0x03, 0x0000);              // stage 2 off, filter output at 0 dB
    W(p, 0, 0x04, 0xB800);                                     // resonance: q = 26/128
    key_on(p, 1);
    int32_t peak = 0;
    for (int i = 0; i < 20000; ++i) { p.run_samples(1); if (i > 8000) peak = std::max(peak, std::abs(p.melo(0))); }
    const double gain = double(peak) / (20000.0 * 64);
    if (!(gain > 4.0 && gain < 6.0)) std::printf("  resonant gain %.2f\n", gain);
    CHECK(gain > 4.0 && gain < 6.0);                           // clamped at full scale it was 3.3
    // More resonance (q = 13/128): the band would rise ~20 dB, but the block saturates at 24 bits (+-2^23 in 16.6), as
    // the owner's resampling of BPF12D shows (flat-topped waves at resonance +20 and up)
    {
        Swp30Port q;
        q.set_wave_rom(sine_rom());
        setup_voice(q, 0, 64);
        W(q, 0, 0x00, 0x15C5); W(q, 0, 0x01, 0x00FF);
        W(q, 0, 0x02, 0);      W(q, 0, 0x03, 0x0000);
        W(q, 0, 0x04, 0xF800);
        key_on(q, 1);
        int32_t pk = 0;
        for (int i = 0; i < 20000; ++i) { q.run_samples(1); if (i > 8000) pk = std::max(pk, std::abs(q.melo(0))); }
        if (!(pk >= 0x7f0000 && pk <= 0x800000)) std::printf("  saturated peak %X\n", pk);
        CHECK(pk >= 0x7f0000 && pk <= 0x800000);
    }
}

// Filter modes 3/7/b/f (OS V1.22's HPF12 = 8 + b, BPF6 = 0 + 7): a resonant Chamberlin stage fed by the block's
// input, summed with filter 1 at the slot-01 level (ff = muted).  Owner's RS7000 recordings: HPF12 at cutoff -64
// (a = 0x35D, ~26 Hz) passes a C3 saw unchanged, at +32 (a = 0x70D) the fundamental is 47 dB down; BPF6 tuned onto
// a partial lifts it by about 1/q.  The order-2 IIR reading of these modes passed HPF12 27 dB down at any cutoff.
static void t_filter_parallel_modes() {
    auto gain = [](uint16_t f1, uint16_t l1, uint16_t f2, uint16_t b) {
        Swp30Port p;
        p.set_wave_rom(sine_rom());
        setup_voice(p, 0, 64);
        W(p, 0, 0x00, f1); W(p, 0, 0x01, l1); W(p, 0, 0x02, f2); W(p, 0, 0x03, 0x0000); W(p, 0, 0x04, b);
        key_on(p, 1);
        int32_t peak = 0;
        for (int i = 0; i < 20000; ++i) { p.run_samples(1); if (i > 8000) peak = std::max(peak, std::abs(p.melo(0))); }
        return 20 * std::log10(std::max(double(peak), 1.0) / (20000.0 * 64));
    };
    const double hp_low = gain(0x8B5D, 0x00FF, 0xBB5D, 0x7900);   // HPF12, cutoff -64: the 689 Hz sine passes
    const double hp_high = gain(0x8F0D, 0x00FF, 0xBF0D, 0x7900);  // HPF12, cutoff +32 (~3.9 kHz): ~ -30 dB
    const double bp = gain(0x05C5, 0x00FF, 0x75C5, 0x7900);       // BPF6 on the sine, q = 52/128: ~ +8 dB
    // two equal low-passes in parallel (q = 1.5): 6 dB above filter 2 alone (filter 1 muted)
    const double dual = gain(0x15C5, 0x0000, 0x35C5, 0x0000) - gain(0x15C5, 0x00FF, 0x35C5, 0x0000);
    if (!(std::fabs(hp_low) < 1.0 && hp_high < -24 && hp_high > -36 && bp > 6 && bp < 9 && dual > 5 && dual < 7))
        std::printf("  HPF12 %.1f / %.1f dB, BPF6 %.1f dB, dual %.1f dB\n", hp_low, hp_high, bp, dual);
    CHECK(std::fabs(hp_low) < 1.0);
    CHECK(hp_high < -24 && hp_high > -36);
    CHECK(bp > 6 && bp < 9);
    CHECK(dual > 5 && dual < 7);
}

// Internal port 4 (select 0x4E = 0x400 | voice, read 0x4F): bit 14 = pitch EG reached its target, low 14 bits = the
// current pitch-EG value in offset binary.  The OS adds 0x2000 to it to start a portamento voice (RAM 0x8C1798A2);
// read as two's complement, an offset of 0 became -8 octaves and the gliding note turned into noise.
static void t_peg_readback() {
    Swp30Port p;
    p.set_wave_rom(sine_rom());
    setup_voice(p, 0, 64);
    W(p, 0, 0x0b, 0xFF00); W(p, 0, 0x10, 0x0000);
    key_on(p, 1);
    p.run_samples(64);
    G(p, 0x4E, 0x400);
    CHECK_EQ(p.read(0x4F * 2, 2), 0x6000u);                   // reached, no offset
    W(p, 0, 0x10, 0x3F00);                                     // target -0x100 (a quarter octave down)
    p.run_samples(20000);
    G(p, 0x4E, 0x400);
    CHECK_EQ(p.read(0x4F * 2, 2), 0x5F00u);
    CHECK_EQ(((p.read(0x4F * 2, 2) + 0x2000) & 0x3FFF), 0x3F00u);   // what the OS writes back to slot 0x10
}

// The voice LFO: slot 0x0A bit 13 makes the step count in eights (OS speed table at flash 0x30FDBC: 00..1F, 24..3F),
// and slot 0x0B bits 6-0 are the LFO -> filter depth ("Analog Bubble": 0x6870 / 0x..75 -> a 10.8 Hz filter wobble).
// A sine through a resonant low-pass tuned onto it, LFO triangle step 0x28: with depth 0 the level stays put; with
// depth 0x75 it rises and falls 10.8 times a second as the cutoff swings away from the sine and back.
static void t_filter_lfo() {
    auto run = [](unsigned depth, std::vector<double>* env) {
        Swp30Port p;
        p.set_wave_rom(sine_rom());
        setup_voice(p, 0, 64);
        W(p, 0, 0x00, 0x15C5); W(p, 0, 0x01, 0x00FF);          // resonant LPF at the sine (689 Hz), dry off
        W(p, 0, 0x02, 0); W(p, 0, 0x03, 0); W(p, 0, 0x04, 0xB800);
        W(p, 0, 0x0a, 0x6800);                                 // triangle, rate code 0x28, no pitch depth
        W(p, 0, 0x0b, depth);                                  // pitch-EG rate 0, filter depth
        key_on(p, 1);
        double acc = 0; int n = 0;
        for (int i = 0; i < 44100; ++i) {
            p.run_samples(1);
            const double v = p.melo(0) / 64.0; acc += v * v;
            if (++n == 441) { env->push_back(std::sqrt(acc / n)); acc = 0; n = 0; }
        }
    };
    std::vector<double> flat, wob;
    run(0, &flat); run(0x75, &wob);
    auto spread = [](const std::vector<double>& e) {         // max / min level over the last 0.8 s, in dB
        double lo = 1e30, hi = 0;
        for (size_t i = 20; i < e.size(); ++i) { lo = std::min(lo, e[i]); hi = std::max(hi, e[i]); }
        return 20 * std::log10(hi / std::max(lo, 1e-9));
    };
    // count the level dips (minima) over the last 0.8 s: 10.8 Hz -> about 8-9
    int dips = 0;
    for (size_t i = 21; i + 1 < wob.size(); ++i) if (wob[i] < wob[i - 1] && wob[i] <= wob[i + 1]) ++dips;
    if (!(spread(flat) < 1.0 && spread(wob) > 10.0 && dips >= 7 && dips <= 10))
        std::printf("  flat %.1f dB, wobble %.1f dB, %d dips\n", spread(flat), spread(wob), dips);
    CHECK(spread(flat) < 1.0);
    CHECK(spread(wob) > 10.0);
    CHECK(dips >= 7 && dips <= 10);
}

// IC57 recording (A/D input and resampling) with the OS's register sequence (RAM 0x8C185D34): 0x204 bit 1 = stereo, streams
// A = 0x33C / 0x35C, B = 0x37C / 0x39C, 0x206 bit 0 = run, bit 1 = loop.  Without these the record addresses read
// 0xFFFF and the peaks 0xFFFF (a level of 1): the OS waited for its level / measure trigger forever.
static void t_ssi_record() {
    rs7000swp::Swp30Port p;
    p.set_sample_memory(4, 64);
    rs7000swp::Ssi s(p);
    auto w = [&](uint32_t off, uint16_t v) { s.write(off, 2, v); };
    auto pair = [&](uint32_t off, uint32_t v) { w(off, uint16_t(v >> 16)); w(off + 2, uint16_t(v)); };
    auto rd32 = [&](uint32_t off) { const uint32_t h = s.read(off, 2); return (h << 16) | s.read(off + 2, 2); };
    // one-shot stereo: 3 words = 6 frames into A at 0x200 and B at 0x400; then it stops at the end
    w(0x204, 0x2292);
    pair(0x33C, 0x200); pair(0x35C, 3);
    pair(0x37C, 0x400); pair(0x39C, 3);
    w(0x206, 0x0001);
    for (int i = 0; i < 10; ++i) s.record_frame(int16_t(100 + i), int16_t(-200 - i));
    CHECK_EQ(rd32(0x33C), 0x206u);                       // start + 2 x count: the end the OS waits for
    CHECK_EQ(rd32(0x37C), 0x406u);
    CHECK_EQ(int16_t(p.wave_read16(rs7000swp::Ssi::kDramHalf + 0x200)), 100);
    CHECK_EQ(int16_t(p.wave_read16(rs7000swp::Ssi::kDramHalf + 0x205)), 105);
    CHECK_EQ(int16_t(p.wave_read16(rs7000swp::Ssi::kDramHalf + 0x405)), -205);
    CHECK_EQ(p.wave_read16(rs7000swp::Ssi::kDramHalf + 0x206), 0u);   // nothing past the end
    // peaks since the last read: left, right, mono; cleared by reading
    CHECK_EQ(int16_t(s.read(0x3E0, 2)), 109);
    CHECK_EQ(int16_t(s.read(0x3E2, 2)), -209);
    CHECK_EQ(int16_t(s.read(0x3E4, 2)), -50);
    CHECK_EQ(s.read(0x3E0, 2), 0u);
    // loop (ring): restart with run + loop; 2 words = 4 frames, 6 frames wrap to position 2
    w(0x206, 0x0000);
    pair(0x35C, 2); pair(0x39C, 2);
    w(0x206, 0x0003);
    for (int i = 0; i < 6; ++i) s.record_frame(int16_t(1000 + i), 0);
    CHECK_EQ(rd32(0x33C), 0x202u);
    CHECK_EQ(int16_t(p.wave_read16(rs7000swp::Ssi::kDramHalf + 0x200)), 1004);
    // A alone (0x204 bits 1-0 = 0: the OS's Mono L and Mono L+R): A records MELO 0, B untouched
    w(0x206, 0x0000); w(0x204, 0x2290);
    pair(0x33C, 0x800); pair(0x35C, 1);
    w(0x206, 0x0001);
    (void)s.read(0x3E0, 2); (void)s.read(0x3E2, 2);
    s.record_frame(300, 100);
    CHECK_EQ(int16_t(p.wave_read16(rs7000swp::Ssi::kDramHalf + 0x800)), 300);
    CHECK_EQ(rd32(0x37C), 0x400u);                       // B address stays where it was latched
    CHECK(s.rec_stats().sessions == 3);
    CHECK_EQ(int16_t(s.read(0x3E0, 2)), 300);            // the OS's meter / LEVEL trigger for every mono type: 0x3E0
    // B alone (bits 1-0 = 1: Mono R): B records MELO 1, and 0x3E0 is its peak
    w(0x206, 0x0000); w(0x204, 0x2291);
    pair(0x37C, 0xA00); pair(0x39C, 1);
    w(0x206, 0x0001);
    (void)s.read(0x3E0, 2); (void)s.read(0x3E2, 2);
    s.record_frame(0, -777);
    CHECK_EQ(int16_t(p.wave_read16(rs7000swp::Ssi::kDramHalf + 0xA00)), -777);
    CHECK_EQ(int16_t(s.read(0x3E0, 2)), -777);
    CHECK_EQ(int16_t(s.read(0x3E2, 2)), -777);
    // stereo: A = MELO 0 (left, 0x3E0), B = MELO 1 (right, 0x3E2)
    w(0x206, 0x0000); w(0x204, 0x2292);
    pair(0x33C, 0xD00); pair(0x35C, 1); pair(0x37C, 0xE00); pair(0x39C, 1);
    w(0x206, 0x0001);
    (void)s.read(0x3E0, 2); (void)s.read(0x3E2, 2);
    s.record_frame(11, 22);
    CHECK_EQ(int16_t(p.wave_read16(rs7000swp::Ssi::kDramHalf + 0xD00)), 11);
    CHECK_EQ(int16_t(p.wave_read16(rs7000swp::Ssi::kDramHalf + 0xE00)), 22);
    CHECK_EQ(int16_t(s.read(0x3E0, 2)), 11);
    CHECK_EQ(int16_t(s.read(0x3E2, 2)), 22);
    w(0x206, 0x0000); w(0x004, 0x002E);
    // resampling source select (0x004): the OS's three values
    CHECK(!s.resampling());          // normal play
    w(0x004, 0x006E); CHECK(!s.resampling());          // record page, A/D INPUT
    w(0x004, 0x0A6E); CHECK(s.resampling());           // record page, STEREO OUT RESAMPLING
    CHECK(!s.ad_input());
    w(0x004, 0x006E); CHECK(s.ad_input());             // record page, A/D INPUT
    w(0x004, 0x002E); CHECK(!s.ad_input());
}

static void t_aieb2() {
    rs7000swp::Aieb2 b;
    // presence: CN2 pin 29 (PG2) is the inverse of control bit 5 (firmware 0x8C114D98 wants 0 then 1)
    b.write(0, 1, 0x20); CHECK(b.pg_pins() == 0x00);
    b.write(0, 1, 0x00); CHECK(b.pg_pins() == 0x04);
    CHECK(b.read(0, 1) == 0xFF);
    // serial: 3 bits 1,0,1 clocked on rising bit 0 with data on bit 4, ended by a chip select going high
    b.write(0, 1, 0x00);
    for (int bit : {1, 0, 1}) { const uint8_t d = uint8_t(bit ? 0x10 : 0); b.write(0, 1, d); b.write(0, 1, uint8_t(d | 1)); b.write(0, 1, d); }
    b.write(0, 1, 0x02);
    CHECK(b.stats().serial_words == 1 && b.words().back().bits == 3 && b.words().back().value == 5);
    // audio: AS1..AS6 = MELO 8..13, DIGITAL = MELO 14/15, 16-bit = MELO >> 5 (clamped)
    int32_t m[16] = {};
    for (int i = 0; i < 16; ++i) m[i] = (i + 1) << 12;
    m[14] = 1 << 26; m[15] = -(1 << 26);
    int16_t o[8];
    b.sample(m, o);
    bool ok = true;
    for (int i = 0; i < 6; ++i) ok = ok && o[i] == int16_t(((9 + i) << 12) >> 5);
    CHECK(ok && o[6] == 32767 && o[7] == -32768);
    // WAV: 8 channels, frames as given
    const std::string path = "aieb2_test.wav";
    std::string err;
    CHECK(b.open_wav(path, &err));
    for (int f = 0; f < 5000; ++f) { m[8] = f << 5; b.sample(m, o); }
    b.close_wav();
    std::vector<unsigned char> w;
    {   // closed again before the remove below (Windows cannot delete an open file)
        std::ifstream in(path, std::ios::binary);
        w.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    auto u16 = [&](size_t i) { return unsigned(w[i] | (w[i + 1] << 8)); };
    auto u32 = [&](size_t i) { return u16(i) | (u16(i + 2) << 16); };
    CHECK(w.size() == 68 + 5000u * 16 && u16(22) == 8 && u32(24) == 44100 && u32(64) == 5000u * 16 && u16(20) == 0xFFFE);
    CHECK(int16_t(u16(68 + 4999 * 16)) == 4999);                 // AS1 of the last frame
    std::filesystem::remove(path);
}

// The render thread (set_threaded) must not change a single sample, register value or frame: the same random session
// (voices keyed on and changed at odd times, status reads, wave-memory writes the voices are playing, reset pulses, SMI
// geometry changes, time advancing in coarse and fine steps) on a threaded and an unthreaded port.
static void t_threaded() {
    for (int round = 0; round < 3; ++round) {
        Swp30Port a, b;
        uint64_t now = 0;
        for (Swp30Port* p : {&a, &b}) {
            p->set_wave_rom(sine_rom());
            p->set_clock_ns([&now] { return now; });
            setup_voice(*p, 0, 64);
            setup_voice(*p, 1, 64);
            W(*p, 1, 0x16, 0x0100); W(*p, 1, 0x17, 0x0000);   // voice 1 plays the sample RAM at word 0x1000000
            setup_voice(*p, 5, 64);
        }
        std::vector<int32_t> ma, mb;                          // MELO 0 per sample (on_sample runs on the render thread)
        a.on_sample = [&a, &ma] { ma.push_back(a.melo(0)); };
        b.on_sample = [&b, &mb] { mb.push_back(b.melo(0)); };
        b.set_threaded(true);
        CHECK(b.threaded());
        uint32_t seed = 12345u + uint32_t(round) * 777u;
        auto rnd = [&seed](uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; };
        std::vector<int16_t> fa, fb;
        auto take = [](Swp30Port& p, std::vector<int16_t>& out) { int16_t buf[1024]; while (size_t n = p.take(buf, 512)) out.insert(out.end(), buf, buf + n * 2); };
        bool reads_same = true;
        for (int step = 0; step < 20000; ++step) {
            now += rnd(4) == 0 ? rnd(400000) : rnd(30000);    // mostly short steps (a few samples), sometimes ~0.4 ms
            const unsigned what = rnd(100);
            if (what < 30) {                                  // a register write
                const unsigned chan = std::array<unsigned, 3>{0, 1, 5}[rnd(3)];
                const unsigned slot = std::array<unsigned, 4>{0x11, 0x09, 0x03, 0x01}[rnd(4)];
                const unsigned v = rnd(0x10000);
                W(a, chan, slot, v); W(b, chan, slot, v);
            } else if (what < 35) {                           // key on
                const uint64_t m = (rnd(2) ? 1u : 0u) | (rnd(2) ? 2u : 0u) | (rnd(2) ? 0x20u : 0u);
                key_on(a, m); key_on(b, m);
            } else if (what < 70) {                           // a status read (what the OS polls)
                const unsigned sel = std::array<unsigned, 3>{0, 1, 5}[rnd(3)] | (rnd(2) ? 0x400u : 0u);
                G(a, 0x04e, sel); G(b, 0x04e, sel);
                reads_same = reads_same && a.read(0x04f * 2, 2) == b.read(0x04f * 2, 2);
            } else if (what < 90) {                           // wave memory that voice 1 plays
                const uint32_t h = Ssi::kDramHalf + rnd(128);
                const uint16_t v = uint16_t(rnd(0x10000));
                a.wave_write16(h, v); b.wave_write16(h, v);
                reads_same = reads_same && a.wave_read16(h + 1) == b.wave_read16(h + 1);
            } else if (what < 94) {                           // a reset pulse
                a.set_reset_line(true); b.set_reset_line(true);
                now += rnd(20000);
                a.set_reset_line(false); b.set_reset_line(false);
                for (Swp30Port* p : {&a, &b}) { setup_voice(*p, 0, 64); setup_voice(*p, 1, 64); W(*p, 1, 0x16, 0x0100); W(*p, 1, 0x17, 0); setup_voice(*p, 5, 64); }
            } else if (what < 96) {                           // SMI geometry
                const int cfg = std::array<int, 3>{32, 16, 32}[rnd(3)];
                a.set_dram_cfg(cfg); b.set_dram_cfg(cfg);
            } else {                                          // the end of a CPU slice
                a.advance_to_ns(now); b.advance_to_ns(now);
            }
            if (rnd(8) == 0) { take(a, fa); take(b, fb); }    // the harness drains the queue now and then
        }
        a.advance_to_ns(now); b.advance_to_ns(now);
        b.sync();
        take(a, fa); take(b, fb);
        CHECK(reads_same);
        CHECK_EQ(fa.size(), fb.size());
        CHECK(fa == fb);
        CHECK(fa.size() > 100000);
        CHECK(ma == mb);
        int peak = 0; for (int32_t s : ma) peak = std::max(peak, std::abs(s));
        CHECK(peak > 100000);                                 // (the session did make sound: 16.6 scale)
        CHECK_EQ(a.stats().samples, b.stats().samples);
        CHECK_EQ(a.stats().reg_reads, b.stats().reg_reads);
        CHECK_EQ(a.stats().resets, b.stats().resets);
        b.set_threaded(false);
        CHECK(!b.threaded());
    }
}

// Output headroom (2026-11-02): on_frame sees the frame on the resampling scale (16-bit full scale = a resampled
// sample), unclamped; the outputs get half of it, so the chip's whole DAC range fits and a frame up to twice a
// resampled sample's full scale is not clipped (the unit's analog outputs: docs/OUTPUT_LEVEL.md).
static void t_output_headroom() {
    Swp30Port p;
    int32_t set = 0;
    p.on_frame = [&](int32_t& l, int32_t& r) { l = set; r = -set; };
    std::vector<int16_t> buf(2);
    for (int32_t v : {1000, 40000, 65534, 70000}) {
        set = v;
        p.run_samples(1);
        CHECK_EQ(p.take(buf.data(), 1), size_t(1));
        const int32_t want = std::min(v >> 1, 32767);
        CHECK_EQ(int(buf[0]), int(want));
        CHECK_EQ(int(buf[1]), int(std::max(-(v + 1) / 2, -32768)));
    }
}

// RS7000 patch 14 (docs/MULTI_COMP.md): the multiplier's conditional first input (m1 source 2) uses the sign that a
// flag-latching step (bit 0x20) produced at least three steps earlier, as MULTI COMP needs on the owner's RS7000.
// A positive latch at step 0x18, a negative one at 0x20; the four steps after it multiply r10 (0.5) by t1 (0.25) if
// they see the negative sign and by their constant (0.125) if they still see the positive one.
static void t_meg_conditional_source() {
    Swp30Port p;
    const auto B = [](unsigned pos, uint64_t v) { return v << pos; };
    const uint64_t NOD = B(0x0a, 1);                                         // no dither
    std::array<uint64_t, 0x180> prog{};
    std::array<uint16_t, 0x180> cst{};
    prog[0x10] = B(0x38, 1) | B(0x3b, 1);                       cst[0x10] = 0x2000;   // t1 = 0.25
    prog[0x11] = B(0x16, 1) | B(0x18, 3) | B(0x30, 0x10) | NOD; cst[0x11] = 0x4000;   // r10 = 0.5
    prog[0x18] = B(0x16, 1) | B(0x18, 3) | B(0x20, 1);          cst[0x18] = 0x4000;   // latch: positive
    prog[0x20] = B(0x16, 1) | B(0x18, 3) | B(0x20, 1);          cst[0x20] = 0x8000;   // latch: negative
    for (unsigned d = 1; d <= 4; ++d) {                                     // r(0x10 + d) = (n ? t1 : 0.125) * r10
        prog[0x20 + d] = B(0x16, 2) | B(0x14, 2) | B(0x18, 3) | B(0x0b, 0x10) | B(0x38, 1) | B(0x30, 0x10 + d) | NOD;
        cst[0x20 + d] = 0x1000;
    }
    G(p, 0x40f, 0);
    for (unsigned pc = 0; pc != 0x180; ++pc) {
        G(p, 0x44e, unsigned(prog[pc] >> 48)); G(p, 0x44f, unsigned(prog[pc] >> 32) & 0xffff);
        G(p, 0x48e, unsigned(prog[pc] >> 16) & 0xffff); G(p, 0x48f, unsigned(prog[pc]) & 0xffff);
        W(p, pc / 6, 0x21 + 2 * (pc % 6), cst[pc]);
    }
    p.run_samples(4000);                                                     // long enough for the JIT to take over too
    const fs::path f = fs::temp_directory_path() / "swp_tests_meg_dump.txt";
    p.dump_meg(f.string());
    std::ifstream in(f);
    std::array<long, 0x80> r{};
    for (std::string tag; in >> tag;) {
        if (tag == "r") { unsigned i = 0; long v = 0; in >> std::hex >> i >> std::dec >> v; if (i < r.size()) r[i] = v; }
        else in.ignore(1 << 20, '\n');
    }
    std::error_code ec; fs::remove(f, ec); fs::remove(fs::path(f.string() + ".ram"), ec);
    CHECK_EQ(r[0x10], 0x400000L);
    CHECK_EQ(r[0x11], 0x080000L);   // one step after the negative latch: still the positive sign
    CHECK_EQ(r[0x12], 0x080000L);   // two steps after
    CHECK_EQ(r[0x13], 0x100000L);   // three steps after: the negative sign
    CHECK_EQ(r[0x14], 0x100000L);
}

// RS7000 patch 16 (docs/PEG.md): slot 0x0B bit 15 runs the pitch EG four times faster. PEG ATTACK 20 on the RS7000
// (rate 0xA3) climbs from -170 (-199 cents) to 0 in about 89 ms, as on the owner's unit; without bit 15 (0x23) the
// same rate takes four times as long, as S-MU2000 tuned it on MU2000 voices.
static void t_peg_rate_range() {
    auto ramp = [](unsigned rate) {
        Swp30Port p;
        p.set_wave_rom(sine_rom());
        setup_voice(p, 0, 64);
        W(p, 0, 0x10, 0x3F56); W(p, 0, 0x0b, rate);           // the start level, written before the key-on
        key_on(p, 1);
        W(p, 0, 0x10, 0x0000);                                 // target 0
        for (int n = 1; n <= 44100 * 2; ++n) {
            p.run_samples(1);
            G(p, 0x4E, 0x400);
            if (p.read(0x4F * 2, 2) & 0x4000) return n;
        }
        return -1;
    };
    const int fast = ramp(0xA300), slow = ramp(0x2300);
    CHECK(fast > 3700 && fast < 4200);                         // 89 ms
    CHECK(slow > 4 * 3700 && slow < 4 * 4200);
}

int main() {
    struct T { const char* n; std::function<void()> f; } tests[] = {
        {"registers", t_registers}, {"time & silence", t_time_and_silence}, {"synthetic voice", t_voice},
        {"wave ROM loading", t_wave_rom_loading}, {"big-endian wave image", t_wave_image_be}, {"sample-accurate register timing", t_sync_on_access}, {"write wait states", t_write_wait}, {"time grid", t_time_grid}, {"sample memory", t_sample_memory}, {"SMI and the RAM-size probe", t_smi_probe}, {"reset line", t_reset_line}, {"period counter 0x30F", t_period_counter}, {"sine table", t_sintab}, {"bus window", t_bus}, {"AIEB2 expansion board", t_aieb2}, {"IC57 wave-memory port", t_ssi}, {"IC57 recording", t_ssi_record}, {"voice EQ section", t_voice_eq}, {"filter headroom", t_filter_headroom}, {"filter modes 3/7/b/f", t_filter_parallel_modes}, {"pitch EG readback", t_peg_readback}, {"pitch EG rate range bit", t_peg_rate_range}, {"LFO rate and filter depth", t_filter_lfo}, {"render thread: identical output", t_threaded}, {"output headroom", t_output_headroom}, {"MEG conditional multiplier source", t_meg_conditional_source},
    };
    for (auto& t : tests) {
        const int before = g_fail;
        t.f();
        std::printf("[%s] %s\n", g_fail == before ? " ok " : "FAIL", t.n);
    }
    std::printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
