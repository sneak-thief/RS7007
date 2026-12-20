// Checks the sampling input through rs7000lcd::Machine, block by block as the plug-in drives it (needs ROM dumps; run by hand):
//
//   machine_audio_in flash.bin style.bin wave.bin [--swp-thread] [--block N]
//
// Boots for 14 s, then opens the A/D input the way the OS does on the record page (IC57 0x004 = 0x006E, which a test can write
// because the OS leaves it alone in normal play), queues a 1 kHz sine at -12 dBFS for 2 s and reports the 1 kHz level of the
// outputs before and during it.  Then it closes the A/D input again and checks the tone is gone.  Exit code 1 on a failure.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "rs7000lcd/machine.hpp"
#include "rs7000lcd/sh3_bus.hpp"

using namespace rs7000lcd;

static std::vector<uint8_t> slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// level of `hz` in a stretch of interleaved frames, per channel (the amplitude of the matching sine/cosine pair)
static double tone(const std::vector<int16_t>& pcm, size_t from, size_t n, int ch, double hz) {
    double s = 0, c = 0;
    for (size_t i = 0; i < n; i++) {
        const double v = pcm[2 * (from + i) + size_t(ch)], w = 2 * M_PI * hz * double(i) / 44100.0;
        s += v * std::sin(w); c += v * std::cos(w);
    }
    return 2 * std::hypot(s, c) / double(n);
}

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: %s flash.bin style.bin wave.bin [--swp-thread] [--block N]\n", argv[0]); return 2; }
    MachineConfig cfg;
    cfg.flash = slurp(argv[1]); cfg.style = slurp(argv[2]); cfg.wave = slurp(argv[3]);
    size_t block = 480;
    for (int i = 4; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--swp-thread") cfg.swp_thread = true;
        else if (a == "--block" && i + 1 < argc) block = size_t(std::atoi(argv[++i]));
    }
    Machine m;
    std::string err;
    if (!m.init(cfg, &err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    std::vector<int16_t> pcm(2 * block), all;
    auto run = [&](double seconds, bool feed, double hz) {
        const size_t frames = size_t(seconds * 44100);
        static uint64_t t = 0;
        for (size_t done = 0; done < frames; done += block) {
            if (feed) {                                       // what the host delivered for this block, at 44.1 kHz
                std::vector<int16_t> in(2 * block);
                for (size_t i = 0; i < block; i++, t++) in[2 * i] = in[2 * i + 1] = int16_t(std::lround(8192 * std::sin(2 * M_PI * hz * double(t) / 44100.0)));
                m.audio_input(in.data(), block);
            }
            m.render(pcm.data(), block);
            all.insert(all.end(), pcm.begin(), pcm.end());
        }
    };
    run(14, false, 0);
    const size_t a0 = all.size() / 2;
    run(1, false, 0);                                         // nothing queued, A/D closed
    const double quiet = tone(all, a0 + 4410, 22050, 0, 1000);
    m.bus().write16(0x14040004, 0x006E);                      // A/D input open
    const size_t b0 = all.size() / 2;
    run(2, true, 1000);
    const double open = tone(all, b0 + 22050, 22050, 0, 1000);
    m.bus().write16(0x14040004, 0x0000);                      // closed again
    run(0.3, true, 1000);
    const size_t c0 = all.size() / 2;
    run(1, true, 1000);
    const double closed = tone(all, c0 + 4410, 22050, 0, 1000);
    std::printf("1 kHz level (16-bit units): A/D closed %.1f, A/D open with input %.1f, closed again %.1f; %s\n", quiet, open, closed,
                m.stopped() ? m.stop_message().c_str() : "cpu running");
    const bool ok = open > 100 && open > 10 * std::max(quiet, 1.0) && closed < open / 10;
    std::printf("%s\n", ok ? "OK" : "FAILED");
    return ok ? 0 : 1;
}
