// machine_state_test: Machine::save_state / load_state against the real OS (needs the owner's ROM dumps; not part of
// ctest).  One machine boots (optionally with a card folder whose AUTOLD files it loads), plays a pattern, and is
// saved halfway; a second machine made from the same ROMs loads that state, and both run on for the same time with
// the same MIDI.  The restored run must be the same as the one that was never stopped: every sample, the instruction
// count, the SDRAM, the SRAM and the sample RAM's effect on the sound.  Then the state is saved again from the
// restored machine and must equal the first run's (so nothing was lost or added on the way).
//
//   machine_state_test flash.bin style.bin wave.bin [card_folder] [seconds_before=45] [seconds_after=10] [other_card_folder]
// With other_card_folder the second machine gets that card instead: the OS must see it taken out and put back in.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "rs7000lcd/machine.hpp"
#include "rs7000lcd/panel.hpp"
#include "rs7000lcd/sh3_bus.hpp"

using namespace rs7000lcd;

static std::vector<uint8_t> slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static uint64_t fnv(const void* d, size_t n) {
    const uint8_t* p = static_cast<const uint8_t*>(d);
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

static int fails = 0;
static void check(bool ok, const std::string& what) {
    std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++fails;
}

// a block-wise run with a note every 0.5 s on channel 1 (from frame `from`), and keys pressed at given seconds
struct Runner {
    Machine& m;
    std::vector<int16_t> pcm;
    void run(double seconds, uint64_t note_base) {
        const size_t block = 441;
        const uint64_t blocks = uint64_t(seconds * 100);
        std::vector<int16_t> buf(block * 2);
        for (uint64_t b = 0; b < blocks; ++b) {
            std::vector<MidiIn> midi;
            const uint64_t f0 = m.frames_rendered();
            if (((f0 - note_base) / block) % 50 == 0 && f0 >= note_base) {
                MidiIn on{}; on.frame = 100; on.len = 3; on.bytes[0] = 0x90; on.bytes[1] = uint8_t(48 + (f0 / 22050) % 24); on.bytes[2] = 100;
                midi.push_back(on);
            }
            if (((f0 - note_base) / block) % 50 == 25 && f0 >= note_base) {
                MidiIn off{}; off.frame = 50; off.len = 3; off.bytes[0] = 0x80; off.bytes[1] = uint8_t(48 + ((f0 - 11025) / 22050) % 24); off.bytes[2] = 0;
                midi.push_back(off);
            }
            m.render(buf.data(), block, midi.data(), midi.size());
            pcm.insert(pcm.end(), buf.begin(), buf.end());
        }
    }
};

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: %s flash.bin style.bin wave.bin [card_folder] [seconds_before] [seconds_after]\n", argv[0]); return 2; }
    MachineConfig cfg;
    cfg.flash = slurp(argv[1]);
    cfg.style = slurp(argv[2]);
    cfg.wave = slurp(argv[3]);
    if (argc > 4 && std::string(argv[4]) != "-") cfg.card_folder = argv[4];
    const double before = argc > 5 ? std::atof(argv[5]) : 45, after = argc > 6 ? std::atof(argv[6]) : 10;
    using clk = std::chrono::steady_clock;

    Machine a;
    std::string err;
    if (!a.init(cfg, &err)) { std::fprintf(stderr, "init: %s\n", err.c_str()); return 1; }
    Runner ra{a, {}};
    ra.run(before - 3, ~uint64_t(0) >> 1);
    // PLAY (0x44): the pattern runs across the save
    a.panel().set_switch(0x44, true);
    ra.run(0.2, ~uint64_t(0) >> 1);
    a.panel().set_switch(0x44, false);
    ra.run(2.8, ~uint64_t(0) >> 1);
    std::vector<uint8_t> st;
    auto t0 = clk::now();
    a.save_state(st);
    const double save_ms = std::chrono::duration<double, std::milli>(clk::now() - t0).count();
    std::printf("saved at %.1f s: %zu bytes in %.0f ms, %llu instructions\n", double(a.frames_rendered()) / 44100, st.size(), save_ms,
                (unsigned long long)a.instructions());
    const uint64_t at_frame = a.frames_rendered();
    ra.pcm.clear();
    ra.run(after, at_frame);

    Machine b;
    const bool other_card = argc > 7;                     // the second machine gets another card folder
    if (other_card) cfg.card_folder = argv[7];
    if (!b.init(cfg, &err)) { std::fprintf(stderr, "init b: %s\n", err.c_str()); return 1; }
    t0 = clk::now();
    const bool loaded = b.load_state(st.data(), st.size(), &err);
    const double load_ms = std::chrono::duration<double, std::milli>(clk::now() - t0).count();
    check(loaded, "load_state (" + std::to_string(int(load_ms)) + " ms)" + (loaded ? "" : ": " + err));
    if (!loaded) return 1;
    check(b.frames_rendered() == at_frame && b.instructions() != 0, "the restored machine is at the saved time");
    Runner rb{b, {}};
    if (other_card) {                                     // the OS is shown the card taken out and put back in
        check(!b.panel().card(), "another card: out after the restore");
        rb.run(after, at_frame);
        check(b.panel().card(), "and back in a second later");
        int peak = 0;
        for (int16_t v : rb.pcm) peak = std::max(peak, std::abs(int(v)));
        check(peak > 1000 && !b.stopped(), "the machine plays on (peak " + std::to_string(peak) + ")");
        std::printf("%s\n", fails ? "FAILED" : "all ok");
        return fails ? 1 : 0;
    }
    rb.run(after, at_frame);

    check(ra.pcm.size() == rb.pcm.size(), "same length");
    size_t first_diff = ra.pcm.size();
    for (size_t i = 0; i < ra.pcm.size() && i < rb.pcm.size(); ++i) if (ra.pcm[i] != rb.pcm[i]) { first_diff = i; break; }
    int peak = 0;
    for (int16_t v : ra.pcm) peak = std::max(peak, std::abs(int(v)));
    check(first_diff == ra.pcm.size(), "the restored run sounds the same as the unbroken run, sample for sample (" +
          std::to_string(ra.pcm.size() / 2) + " frames, peak " + std::to_string(peak) +
          (first_diff == ra.pcm.size() ? "" : ", first difference at frame " + std::to_string(first_diff / 2)) + ")");
    check(peak > 1000, "and it is not silence");
    check(a.instructions() == b.instructions(), "the same instruction count after both runs");
    check(fnv(a.bus().memory("sdram")->data(), 0x800000) == fnv(b.bus().memory("sdram")->data(), 0x800000), "the same SDRAM after both runs");
    check(a.sram() == b.sram(), "the same SRAM after both runs");
    std::vector<uint8_t> sa, sb;
    a.save_state(sa);
    b.save_state(sb);
    check(sa == sb, "the states saved after both runs are identical (" + std::to_string(sa.size()) + " bytes)");
    if (sa != sb) {                                       // where: the offset, and the last marker before it
        size_t d = 0;
        while (d < sa.size() && d < sb.size() && sa[d] == sb[d]) ++d;
        std::string tag = "?";
        static const char* tags[] = {"cpu", "intc", "onchip", "periph", "regbus", "tmu", "wdt", "rtc", "adc", "ports", "bsc", "dmac",
                                     "scif", "sci", "panel", "sed1335", "lcdport", "flash", "spc", "ssi", "smi", "latch", "nand",
                                     "swp30", "smpram", "sdram", "sram", "end"};
        size_t best = 0;
        for (const char* tg : tags) {
            char k[8] = {}; std::strncpy(k, tg, 8);
            for (size_t i = 0; i + 8 <= d; ++i) if (std::memcmp(sa.data() + i, k, 8) == 0 && i >= best) { best = i; tag = tg; }
        }
        std::printf("  first difference at byte %zu, %zu bytes after the marker \"%s\"\n", d, d - best, tag.c_str());
    }
    std::printf("%s\n", fails ? "FAILED" : "all ok");
    return fails ? 1 : 0;
}
