// Renders a session through rs7000lcd::Machine, block by block, as a plug-in host would: the test bed for the
// block-size invariance of Machine::render() and for timing a block.
//
//   machine_render flash.bin style.bin wave.bin seconds block out.wav [--midi-file F] [--swp-thread] [--no-jit]
//
// --midi-file F reads rs7000_boot's "--midi HEXBYTES@INSN" arguments (whitespace separated) and plays each message at
// the sample frame of that instruction count (25 ns per instruction).  Prints the time per block (mean, worst) and
// how far below the block's own duration the worst one stayed; out.wav "-" writes nothing.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "rs7000lcd/machine.hpp"

using namespace rs7000lcd;

static std::vector<uint8_t> slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static bool write_wav(const std::string& path, const std::vector<int16_t>& pcm) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) f.put(char(v >> (8 * i))); };
    auto u16 = [&](uint16_t v) { f.put(char(v)); f.put(char(v >> 8)); };
    const uint32_t bytes = uint32_t(pcm.size() * 2);
    f.write("RIFF", 4); u32(36 + bytes); f.write("WAVEfmt ", 8); u32(16); u16(1); u16(2);
    u32(44100); u32(44100 * 4); u16(4); u16(16); f.write("data", 4); u32(bytes);
    for (int16_t v : pcm) u16(uint16_t(v));
    return bool(f);
}

int main(int argc, char** argv) {
    if (argc < 7) {
        std::fprintf(stderr, "usage: %s flash.bin style.bin wave.bin seconds block out.wav [--midi-file F] [--swp-thread] [--no-jit] [--card DIR]\n", argv[0]);
        return 2;
    }
    MachineConfig cfg;
    cfg.flash = slurp(argv[1]);
    cfg.style = slurp(argv[2]);
    cfg.wave = slurp(argv[3]);
    const double seconds = std::atof(argv[4]);
    const size_t block = size_t(std::atoi(argv[5]));
    const std::string out = argv[6];
    std::vector<std::pair<uint64_t, std::vector<uint8_t>>> events;   // (absolute frame, bytes)
    for (int i = 7; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--swp-thread") cfg.swp_thread = true;
        else if (a == "--no-jit") cfg.jit = false;
        else if (a == "--no-fast-io") cfg.fast_io = false;
        else if (a == "--card" && i + 1 < argc) cfg.card_folder = argv[++i];
        else if (a == "--midi-file" && i + 1 < argc) {
            std::ifstream f(argv[++i]);
            std::string tok;
            while (f >> tok) {
                const auto at = tok.find('@');                    // "--midi" markers are skipped; "HEX@INSN" parsed
                if (tok == "--midi" || at == std::string::npos) continue;
                const std::string hex = tok.substr(0, at);
                const uint64_t insn = std::stoull(tok.substr(at + 1));
                std::vector<uint8_t> bytes;
                for (size_t k = 0; k + 1 < hex.size(); k += 2) bytes.push_back(uint8_t(std::stoul(hex.substr(k, 2), nullptr, 16)));
                events.push_back({insn * Machine::kNsPerInsn * 441 / 10000000, bytes});   // floor(ns * 44100 / 1e9)
            }
        }
    }
    std::stable_sort(events.begin(), events.end(), [](const auto& x, const auto& y) { return x.first < y.first; });

    Machine m;
    std::string err;
    if (!m.init(cfg, &err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    if (m.has_card()) std::printf("card: %s\n", m.card_report().c_str());

    const uint64_t total = uint64_t(seconds * Machine::kSampleRate);
    std::vector<int16_t> pcm(total * 2);
    std::vector<MidiIn> blk;
    size_t e = 0;
    double sum_ms = 0, worst_ms = 0, worst_late_ms = 0;     // late: after the first 5 s (boot, JIT warm-up)
    uint64_t blocks = 0, over = 0, over_late = 0;
    std::vector<float> late_ms;
    const double budget_ms = 1000.0 * double(block) / Machine::kSampleRate;
    for (uint64_t pos = 0; pos < total; pos += block) {
        const size_t n = size_t(std::min<uint64_t>(block, total - pos));
        blk.clear();
        for (; e < events.size() && events[e].first < pos + n; ++e) {   // split each message into 3-byte pieces
            const auto& b = events[e].second;
            for (size_t k = 0; k < b.size(); k += 3) {
                MidiIn mi;
                mi.frame = uint32_t(std::max(events[e].first, pos) - pos);
                mi.len = uint8_t(std::min<size_t>(3, b.size() - k));
                for (unsigned j = 0; j < mi.len; ++j) mi.bytes[j] = b[k + j];
                blk.push_back(mi);
            }
        }
        const auto t0 = std::chrono::steady_clock::now();
        m.render(pcm.data() + pos * 2, n, blk.data(), blk.size());
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        sum_ms += ms; worst_ms = std::max(worst_ms, ms); ++blocks;
        if (ms > budget_ms) ++over;
        if (pos >= 5 * Machine::kSampleRate) {
            worst_late_ms = std::max(worst_late_ms, ms);
            if (ms > budget_ms) ++over_late;
            late_ms.push_back(float(ms));
        }
    }
    if (!late_ms.empty()) {
        std::sort(late_ms.begin(), late_ms.end());
        const auto pct = [&](double p) { return double(late_ms[std::min(late_ms.size() - 1, size_t(p * double(late_ms.size())))]); };
        std::printf("after 5 s: median %.3f ms, p99 %.3f ms, p99.9 %.3f ms, worst %.3f ms, %llu over budget\n", pct(0.5), pct(0.99),
                    pct(0.999), worst_late_ms, (unsigned long long)over_late);
    }
    if (out != "-" && !write_wav(out, pcm)) { std::fprintf(stderr, "cannot write %s\n", out.c_str()); return 1; }
    std::printf("%llu frames in blocks of %zu: mean %.3f ms, worst %.3f ms per block (budget %.3f ms), %llu over budget; %.2fx real time; %s\n",
                (unsigned long long)total, block, sum_ms / double(blocks), worst_ms, budget_ms, (unsigned long long)over,
                (double(total) / Machine::kSampleRate) / (sum_ms / 1000.0), m.stopped() ? m.stop_message().c_str() : "cpu running");
    return 0;
}
