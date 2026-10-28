// Replays a recording of everything the SWP30 got during a run (RS7000_SWP_RECORD=FILE rs7000_boot ...) on the chip
// alone: a benchmark and a byte-exact regression check for the tone generator, without the CPU.
//
//   swp30_replay REC wave_words_lo_hi.bin [--simm MB] [--wav OUT.wav] [--repeat N]
//
// Prints the host time spent rendering, the speed in x real time and an FNV-1a hash of the 16-bit output (the same
// frames rs7000_boot would queue: before on_frame, so without AIEB2 / resampling changes).
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "rs7000swp/swp30_port.hpp"

namespace {
struct Ev { uint64_t frame; uint32_t type, a, b, pad; };

void write_wav(const std::string& path, const std::vector<int16_t>& pcm) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    const uint32_t data = uint32_t(pcm.size() * 2), rate = 44100;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + data); std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(1); u16(2); u32(rate); u32(rate * 4); u16(4); u16(16);
    std::fwrite("data", 1, 4, f); u32(data); std::fwrite(pcm.data(), 2, pcm.size(), f);
    std::fclose(f);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: swp30_replay REC wave_words_lo_hi.bin [--simm MB] [--wav OUT.wav] [--repeat N]\n");
        return 2;
    }
    std::string wav;
    unsigned simm = 64;
    int repeat = 1;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--wav" && i + 1 < argc) wav = argv[++i];
        else if (a == "--simm" && i + 1 < argc) simm = unsigned(std::atoi(argv[++i]));
        else if (a == "--repeat" && i + 1 < argc) repeat = std::max(1, std::atoi(argv[++i]));
    }
    std::vector<Ev> evs;
    {
        std::ifstream f(argv[1], std::ios::binary);
        if (!f) { std::fprintf(stderr, "cannot open %s\n", argv[1]); return 1; }
        Ev e;
        while (f.read(reinterpret_cast<char*>(&e), sizeof e)) evs.push_back(e);
    }
    std::vector<uint8_t> wave;
    {
        std::ifstream f(argv[2], std::ios::binary);
        if (!f) { std::fprintf(stderr, "cannot open %s\n", argv[2]); return 1; }
        wave.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    double best = 1e30;
    uint64_t hash = 0, frames = 0;
    std::vector<int16_t> pcm;
    for (int r = 0; r < repeat; ++r) {
        rs7000swp::Swp30Port swp;
        swp.set_wave_image_be(wave);
        swp.use_standin_sintab();
        swp.set_sample_memory(4, simm);
        pcm.clear();
        hash = 1469598103934665603ull;
        frames = 0;
        double t = 0;
        auto drain = [&] {
            int16_t buf[1024];
            while (size_t got = swp.take(buf, 512)) {
                for (size_t i = 0; i < got * 2; ++i) { hash ^= uint16_t(buf[i]); hash *= 1099511628211ull; }
                if (!wav.empty()) pcm.insert(pcm.end(), buf, buf + got * 2);
            }
        };
        for (const Ev& e : evs) {
            if (e.frame > frames) {
                const auto t0 = std::chrono::steady_clock::now();
                swp.run_samples(size_t(e.frame - frames));
                t += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                frames = e.frame;
                drain();
            }
            switch (char(e.type)) {
            case 'W': swp.write(e.a * 2, 2, e.b); break;
            case 'R': swp.read(e.a * 2, 2); break;
            case 'D': swp.wave_write16(e.a, uint16_t(e.b)); break;
            case 'S': swp.set_reset_line(e.a != 0); break;
            case 'C': swp.set_dram_cfg(int(e.a)); break;
            case 'X': swp.reset(); break;
            default: break;
            }
        }
        drain();
        best = std::min(best, t);
    }
    std::printf("swp30_replay: %llu frames (%.2f s), %zu events, render %.3f s = %.2fx real time, hash %016llx\n",
                (unsigned long long)frames, double(frames) / 44100.0, evs.size(), best, double(frames) / 44100.0 / best,
                (unsigned long long)hash);
    if (!wav.empty()) write_wav(wav, pcm);
    return 0;
}
