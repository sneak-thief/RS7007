// Live audio output: ring buffer, gain, the null device's real-time clock, the command pipe, the pacer and the
// browser block format.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <thread>
#include <vector>

#include "rs7000lcd/panel_bridge.hpp"
#include "rs7000swp/audio_out.hpp"
#include "rs7000swp/audio_in.hpp"
#include "rs7000swp/limiter.hpp"

using namespace rs7000swp;
namespace fs = std::filesystem;
using clk = std::chrono::steady_clock;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; auto va = (a); auto vb = (b); if (!(va == vb)) { ++g_fail; \
    std::printf("  FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, (long long)va, (long long)vb); } } while (0)

static std::vector<int16_t> ramp(size_t frames, int start) {
    std::vector<int16_t> v(frames * 2);
    for (size_t i = 0; i < frames; ++i) { v[2 * i] = int16_t(start + int(i)); v[2 * i + 1] = int16_t(-(start + int(i))); }
    return v;
}

static void t_ring() {
    AudioRing r(100);
    CHECK_EQ(r.size(), size_t(0));
    auto a = ramp(60, 1);
    CHECK_EQ(r.push(a.data(), 60), size_t(60));
    CHECK_EQ(r.push(a.data(), 60), size_t(40));           // only 40 fit
    CHECK_EQ(r.size(), size_t(100));
    std::vector<int16_t> out(200);
    CHECK_EQ(r.pop(out.data(), 70), size_t(70));
    bool ok = true;
    for (size_t i = 0; i < 60; ++i) ok = ok && out[2 * i] == a[2 * i] && out[2 * i + 1] == a[2 * i + 1];
    for (size_t i = 0; i < 10; ++i) ok = ok && out[2 * (60 + i)] == a[2 * i];
    CHECK(ok);
    auto b = ramp(50, 1000);                              // wraps around the end of the buffer
    CHECK_EQ(r.push(b.data(), 50), size_t(50));
    CHECK_EQ(r.pop(out.data(), 200), size_t(80));
    ok = true;
    for (size_t i = 0; i < 30; ++i) ok = ok && out[2 * i] == a[2 * (10 + i)];
    for (size_t i = 0; i < 50; ++i) ok = ok && out[2 * (30 + i)] == b[2 * i] && out[2 * (30 + i) + 1] == b[2 * i + 1];
    CHECK(ok);
    CHECK_EQ(r.size(), size_t(0));

    // one producer thread, one consumer thread, nothing lost or reordered
    AudioRing big(1000);
    const size_t total = 200000;
    std::thread prod([&] {
        size_t sent = 0;
        while (sent < total) {
            const size_t n = std::min<size_t>(37, total - sent);
            std::vector<int16_t> v(n * 2);
            for (size_t i = 0; i < n; ++i) { v[2 * i] = int16_t((sent + i) % 30000); v[2 * i + 1] = int16_t(-v[2 * i]); }
            sent += big.push(v.data(), n);
        }
    });
    size_t got = 0; bool order = true;
    std::vector<int16_t> buf(2 * 64);
    while (got < total) {
        const size_t n = big.pop(buf.data(), 64);
        for (size_t i = 0; i < n; ++i) order = order && buf[2 * i] == int16_t((got + i) % 30000) && buf[2 * i + 1] == -buf[2 * i];
        got += n;
    }
    prod.join();
    CHECK(order);
}

static void t_gain() {
    std::vector<int16_t> v = {1000, -1000, 32767, -32768};
    apply_gain(v.data(), v.size(), 1.0f);
    CHECK_EQ(v[2], int16_t(32767));
    apply_gain(v.data(), v.size(), 0.5f);
    CHECK_EQ(v[0], int16_t(500)); CHECK_EQ(v[1], int16_t(-500)); CHECK_EQ(v[2], int16_t(16384)); CHECK_EQ(v[3], int16_t(-16384));
    apply_gain(v.data(), v.size(), 0.0f);
    CHECK(v[0] == 0 && v[3] == 0);
    CHECK(volume_to_gain(0) == 0.f && volume_to_gain(1) == 1.f && std::fabs(volume_to_gain(0.5) - 0.25f) < 1e-6);
    CHECK(volume_to_gain(-1) == 0.f && volume_to_gain(2) == 1.f);
}

static void t_null_clock() {
    std::string err;
    auto o = AudioOutput::open("null", 100, &err);
    CHECK(o != nullptr);
    if (!o) return;
    CHECK(o->alive());
    // Push 0.5 s while pacing on the queue exactly like rs7000_boot does; it must take ~0.5 s of wall time.
    const auto t0 = clk::now();
    auto block = ramp(441, 0);
    for (int i = 0; i < 50; ++i) {
        o->push(block.data(), 441);
        while (o->queued_frames() > o->target_frames()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    while (o->queued_frames() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const double s = std::chrono::duration<double>(clk::now() - t0).count();
    CHECK(s > 0.40 && s < 0.75);
    o->close(true);
    const auto st = o->stats();
    CHECK_EQ(st.frames_in, uint64_t(22050));
    CHECK_EQ(st.frames_dropped, uint64_t(0));
    CHECK(st.frames_played >= 22050);
    std::printf("  null device: 0.5 s of audio took %.3f s, underruns %llu\n", s, (unsigned long long)st.underruns);
    CHECK(AudioOutput::open("bogus", 100, &err) == nullptr && !err.empty());
}

static void t_command_pipe() {
#if defined(_WIN32)
    {
        std::string e;                                    // no cmd: device on Windows (WASAPI instead)
        CHECK(AudioOutput::open("cmd:cat", 100, &e) == nullptr && !e.empty());
        std::printf("  command pipe: not on Windows (%s)\n", e.c_str());
        return;
    }
#endif
    const fs::path d = fs::current_path() / "audio_test_tmp";
    fs::remove_all(d); fs::create_directories(d);
    const fs::path cap = d / "cap.raw";
    std::string err;
    auto o = AudioOutput::open("cmd:cat > '" + cap.string() + "'", 100, &err);
    CHECK(o != nullptr);
    if (!o) { std::printf("  %s\n", err.c_str()); return; }
    std::vector<int16_t> sent;
    for (int i = 0; i < 20; ++i) {                        // 20 blocks of 10 ms with a recognisable pattern
        auto v = ramp(441, 100 + i * 441);
        sent.insert(sent.end(), v.begin(), v.end());
        o->push(v.data(), 441);
        while (o->queued_frames() > o->target_frames()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    o->close(true);
    o.reset();                                            // pclose: the file is complete
    std::ifstream f(cap, std::ios::binary);
    std::vector<unsigned char> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    CHECK(b.size() % 4 == 0);
    std::vector<int16_t> got(b.size() / 2);
    for (size_t i = 0; i < got.size(); ++i) got[i] = int16_t(uint16_t(b[2 * i] | (b[2 * i + 1] << 8)));   // little-endian on the wire
    // The device plays silence until the first push, so the pattern appears after a run of zeros, whole and in order.
    size_t at = 0;
    while (at < got.size() && got[at] == 0) ++at;
    CHECK(got.size() - at >= sent.size());
    bool same = got.size() - at >= sent.size();
    for (size_t i = 0; same && i < sent.size(); ++i) {
        same = got[at + i] == sent[i];
        if (!same) std::printf("  first difference at sample %zu: got %d, sent %d (prev got %d)\n", i, got[at + i], sent[i], i ? got[at + i - 1] : 0);
    }
    CHECK(same);
    std::printf("  command pipe: %zu frames captured, pattern found intact after %zu frames of leading silence\n", got.size() / 2, at / 2);
    fs::remove_all(d);
    CHECK(AudioOutput::open("cmd:", 100, &err) == nullptr);
}

static void t_pacer() {
    RealtimePacer p(0.01, 0.1);
    const auto t0 = clk::now();
    double emu = 0;
    p.wait(emu);
    while (emu < 0.3) { emu += 0.00025; p.wait(emu); }    // an emulator that is infinitely fast
    const double s = std::chrono::duration<double>(clk::now() - t0).count();
    CHECK(s > 0.27 && s < 0.40);
    CHECK_EQ(p.slips(), uint64_t(0));
    // a stall longer than max_behind moves the reference instead of racing afterwards
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    emu += 0.00025; p.wait(emu);
    CHECK_EQ(p.slips(), uint64_t(1));
    const auto t1 = clk::now();
    const double e1 = emu;
    while (emu < e1 + 0.1) { emu += 0.00025; p.wait(emu); }
    const double s2 = std::chrono::duration<double>(clk::now() - t1).count();
    CHECK(s2 > 0.07);                                     // still paced after the slip
}

static void t_browser_block() {
    std::vector<int16_t> v = {1, -1, 0x1234, -0x1234};
    const std::string b = rs7000lcd::PanelBridge::pack_audio_block(v.data(), 2, 44100, 7);
    CHECK_EQ(b.size(), size_t(16 + 8));
    CHECK(b.compare(0, 4, "RSA1") == 0);
    auto u8 = [&](size_t i) { return unsigned(uint8_t(b[i])); };
    CHECK_EQ(u8(4) | (u8(5) << 8) | (u8(6) << 16) | (u8(7) << 24), 44100u);
    CHECK_EQ(u8(8), 2u);
    CHECK_EQ(u8(12), 7u);
    CHECK_EQ(u8(16), 1u); CHECK_EQ(u8(17), 0u); CHECK_EQ(u8(18), 0xFFu); CHECK_EQ(u8(19), 0xFFu);
    CHECK_EQ(u8(20), 0x34u); CHECK_EQ(u8(21), 0x12u);
}

// Reference true-peak meter for the limiter test, independent of the limiter's own: 32x oversampling with a 256-tap
// windowed sinc per phase (cut off at Nyquist), max over both channels, edges (the first / last 2000 frames) left out.
static double ref_true_peak_db(const std::vector<int16_t>& v) {
    const int P = 32, N = 256;
    static std::vector<double> h;
    if (h.empty()) {
        h.resize(size_t(P) * N);
        for (int j = 0; j < P; ++j) {
            double sum = 0;
            for (int i = 0; i < N; ++i) {
                const double t = (i - (N / 2 - 1)) - double(j) / P, w = t / (N / 2.0);
                const double sinc = std::fabs(t) < 1e-12 ? 1.0 : std::sin(kPi * t) / (kPi * t);
                const double win = std::fabs(w) >= 1 ? 0 : 0.42 + 0.5 * std::cos(kPi * w) + 0.08 * std::cos(2 * kPi * w);   // Blackman
                h[size_t(j) * N + i] = sinc * win; sum += sinc * win;
            }
            for (int i = 0; i < N; ++i) h[size_t(j) * N + i] /= sum;
        }
    }
    const size_t frames = v.size() / 2;
    double peak = 0;
    for (size_t k = 2000; k + 2000 < frames; ++k)
        for (int c = 0; c < 2; ++c)
            for (int j = 0; j < P; ++j) {
                double x = 0;
                for (int i = 0; i < N; ++i) x += h[size_t(j) * N + i] * v[2 * (k - (N / 2 - 1) + i) + c];
                peak = std::max(peak, std::fabs(x));
            }
    return 20 * std::log10(peak / 32768.0 + 1e-12);
}

static void t_limiter() {
    const size_t F = 12000;
    auto run = [](std::vector<int16_t> x, bool on) {
        TruePeakLimiter L(44100.0);
        L.set_enabled(on);
        x.resize(x.size() + 2 * TruePeakLimiter::kLatency, 0);
        L.process(x.data(), x.size() / 2);
        return std::vector<int16_t>(x.begin() + 2 * TruePeakLimiter::kLatency, x.end());
    };
    // +,+,-,- at full scale (fs/4 at 45 degrees): +3 dB between the samples
    std::vector<int16_t> pat(F * 2);
    for (size_t i = 0; i < F; ++i) pat[2 * i] = pat[2 * i + 1] = int16_t((i & 2) ? -32767 : 32767);
    const double in_db = ref_true_peak_db(pat), out_db = ref_true_peak_db(run(pat, true));
    std::printf("    +,+,-,- full scale: in %+.2f dBTP, out %+.2f dBTP\n", in_db, out_db);
    CHECK(in_db > 2.9);
    CHECK(out_db <= 0.0 && out_db > -0.3);
    // clipped saw and a full-scale 19 kHz tone
    std::vector<int16_t> saw(F * 2), hf(F * 2);
    for (size_t i = 0; i < F; ++i) {
        const double ph = std::fmod(i * 100.0 / 44100.0, 1.0) * 2 - 1;
        saw[2 * i] = saw[2 * i + 1] = int16_t(std::lround(std::clamp(ph * 4, -1.0, 1.0) * 32767));
        hf[2 * i] = hf[2 * i + 1] = int16_t(std::lround(std::sin(2 * kPi * 19000.0 * i / 44100.0 + 0.3) * 32766));
    }
    for (auto* x : {&saw, &hf}) {
        const double o = ref_true_peak_db(run(*x, true));
        std::printf("    %s: in %+.2f dBTP, out %+.2f dBTP\n", x == &saw ? "clipped saw" : "19 kHz full scale", ref_true_peak_db(*x), o);
        CHECK(o <= 0.0);
    }
    // under the ceiling, or switched off: delayed by kLatency and otherwise unchanged
    std::vector<int16_t> quiet(F * 2);
    for (size_t i = 0; i < F; ++i) quiet[2 * i] = quiet[2 * i + 1] = int16_t(std::lround(std::sin(2 * kPi * 440.0 * i / 44100.0) * 16000));
    CHECK(run(quiet, true) == quiet);
    CHECK(run(pat, false) == pat);
    // switching on and off mid-stream: the gain glides (no jump), and once it has recovered (about 1 s after the
    // limiter is switched off) the samples are exact again
    {
        TruePeakLimiter L(44100.0);
        const size_t q = 11025, blocks = 8;                                 // 0.25 s blocks; on for blocks 1 and 2
        std::vector<int16_t> x(blocks * q * 2);
        for (size_t i = 0; i < blocks * q; ++i) x[2 * i] = x[2 * i + 1] = int16_t((i & 2) ? -32767 : 32767);
        std::vector<int16_t> out = x;
        for (size_t b = 0; b < blocks; ++b) { L.set_enabled(b == 1 || b == 2); L.process(out.data() + 2 * b * q, q); }
        double maxstep = 0;
        for (size_t i = 200; i < out.size() / 2; ++i)
            maxstep = std::max(maxstep, std::fabs(std::fabs(double(out[2 * i])) - std::fabs(double(out[2 * (i - 1)]))) / 32767.0);
        CHECK(maxstep < 0.01);                                              // the gain moves less than 1 % per sample
        CHECK(std::abs(out[2 * (2 * q)]) < 23500);                          // limited while on (+3 dB pattern: about -3.1 dB)
        bool tail_exact = true;
        for (size_t i = 7 * q; i < 8 * q; ++i) if (out[2 * i] != x[2 * (i - TruePeakLimiter::kLatency)]) tail_exact = false;
        CHECK(tail_exact);
    }
}

static void t_output_pairs() {
    unsigned m = 0;
    std::string e;
    CHECK(AudioOutput::parse_outs("1-2", &m, &e) && m == 1u);
    CHECK(AudioOutput::parse_outs("1-2,3-4", &m, &e) && m == 3u);
    CHECK(AudioOutput::parse_outs("3-4", &m, &e) && m == 2u);
    CHECK(AudioOutput::parse_outs("7-8", &m, &e) && m == 8u);
    CHECK(!AudioOutput::parse_outs("2-3", &m, &e) && !e.empty());
    CHECK(!AudioOutput::parse_outs("1-2,", &m, &e));
    CHECK(!AudioOutput::parse_outs("3", &m, &e));
    CHECK(!AudioOutput::parse_outs("9-10", &m, &e));
    CHECK(AudioOutput::channels_for(1) == 2 && AudioOutput::channels_for(3) == 4 && AudioOutput::channels_for(2) == 4 && AudioOutput::channels_for(8) == 8);
#if !defined(_WIN32)
    // a 4-channel stream (e.g. line out 1-2 and headphones 3-4) through cmd:, both pairs and 3-4 alone
    for (unsigned pairs : {3u, 2u}) {
        const fs::path d = fs::current_path() / "audio_test_tmp4";
        fs::remove_all(d); fs::create_directories(d);
        const fs::path cap = d / "cap.raw";
        auto o = AudioOutput::open("cmd:cat > '" + cap.string() + "'", 100, &e, pairs);
        CHECK(o != nullptr);
        if (!o) return;
        auto v = ramp(441 * 5, 1000);
        for (size_t i = 0; i < 5; ++i) {
            o->push(v.data() + i * 882, 441);
            while (o->queued_frames() > o->target_frames()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        o->close(true);
        o.reset();
        std::ifstream f(cap, std::ios::binary);
        std::vector<unsigned char> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(b.size() % 8 == 0);
        std::vector<int16_t> got(b.size() / 2);
        for (size_t i = 0; i < got.size(); ++i) got[i] = int16_t(uint16_t(b[2 * i] | (b[2 * i + 1] << 8)));
        size_t at = 0;                                    // first frame with sound in channel 3
        while (at + 4 <= got.size() && got[at + 2] == 0) at += 4;
        bool ok = at + v.size() * 2 <= got.size();
        for (size_t fr = 0; ok && fr < v.size() / 2; ++fr) {
            const int16_t* g = &got[at + 4 * fr];
            ok = g[2] == v[2 * fr] && g[3] == v[2 * fr + 1] &&
                 (pairs == 3 ? (g[0] == v[2 * fr] && g[1] == v[2 * fr + 1]) : (g[0] == 0 && g[1] == 0));
        }
        CHECK(ok);
        std::printf("  output pairs %s: %zu frames of 4 channels, the mix in %s\n", pairs == 3 ? "1-2,3-4" : "3-4",
                    got.size() / 4, pairs == 3 ? "both pairs" : "3-4 only, 1-2 silent");
        fs::remove_all(d);
    }
#endif
}

// ---- the sampling input (--audio-in) ------------------------------------------------------------------------------
static void put16(std::ofstream& f, unsigned v) { f.put(char(v & 0xFF)); f.put(char(v >> 8 & 0xFF)); }
static void put32(std::ofstream& f, uint32_t v) { put16(f, v & 0xFFFF); put16(f, v >> 16); }
// A WAV file with `ch` channels of `bits`-bit PCM (or 32-bit float with fmt 3) from 16-bit values.
static void write_test_wav(const fs::path& p, unsigned rate, unsigned ch, unsigned bits, const std::vector<int16_t>& v, unsigned fmt = 1) {
    std::ofstream f(p, std::ios::binary);
    const uint32_t bytes = uint32_t(v.size() * (bits / 8));
    f.write("RIFF", 4); put32(f, 36 + bytes); f.write("WAVE", 4);
    f.write("fmt ", 4); put32(f, 16); put16(f, fmt); put16(f, ch); put32(f, rate); put32(f, rate * ch * bits / 8); put16(f, ch * bits / 8); put16(f, bits);
    f.write("data", 4); put32(f, bytes);
    for (int16_t s : v) {
        if (fmt == 3) { const float x = s / 32768.f; uint32_t u; std::memcpy(&u, &x, 4); put32(f, u); }
        else if (bits == 16) put16(f, uint16_t(s));
        else if (bits == 24) { f.put(0); put16(f, uint16_t(s)); }
        else if (bits == 8) f.put(char((s >> 8) + 128));
    }
}

static void t_input_wav() {
    const fs::path d = fs::current_path() / "audio_in_tmp";
    fs::remove_all(d); fs::create_directories(d);
    std::string err;
    std::vector<int16_t> st = {100, -100, 200, -200, 300, -300};       // 3 stereo frames
    write_test_wav(d / "s16.wav", 44100, 2, 16, st);
    std::vector<int16_t> lr;
    CHECK(read_wav_stereo((d / "s16.wav").string(), &lr, &err));
    CHECK(lr == st);
    write_test_wav(d / "m24.wav", 44100, 1, 24, {1000, -2000});        // mono 24-bit: both channels
    CHECK(read_wav_stereo((d / "m24.wav").string(), &lr, &err) && lr == std::vector<int16_t>({1000, 1000, -2000, -2000}));
    write_test_wav(d / "f32.wav", 44100, 2, 32, {16384, -8192}, 3);    // float
    CHECK(read_wav_stereo((d / "f32.wav").string(), &lr, &err) && lr == std::vector<int16_t>({16384, -8192}));
    std::vector<int16_t> ramp48;                                       // 48 kHz -> 44.1 kHz, linear: the ramp keeps its slope
    for (int i = 0; i < 4800; ++i) { ramp48.push_back(int16_t(i)); ramp48.push_back(int16_t(-i)); }
    write_test_wav(d / "r48.wav", 48000, 2, 16, ramp48);
    unsigned rate = 0;
    CHECK(read_wav_stereo((d / "r48.wav").string(), &lr, &err, &rate) && rate == 48000);
    CHECK(lr.size() / 2 == 4410 && std::abs(lr[2 * 441] - 480) <= 1 && std::abs(lr[2 * 4409 + 1] + 4799) <= 1);
    CHECK(!read_wav_stereo((d / "missing.wav").string(), &lr, &err) && !err.empty());

    // played once from the start, then silence; restart() rewinds
    auto in = AudioInput::open("wav:" + (d / "s16.wav").string(), 100, &err);
    CHECK(in != nullptr && !in->live());
    if (in) {
        int16_t l, r;
        std::vector<int16_t> got;
        for (int i = 0; i < 5; ++i) { in->next(&l, &r); got.push_back(l); got.push_back(r); }
        CHECK(got == std::vector<int16_t>({100, -100, 200, -200, 300, -300, 0, 0, 0, 0}));
        in->restart(); in->next(&l, &r);
        CHECK(l == 100 && r == -100);
    }
    auto lp = AudioInput::open("wav:" + (d / "s16.wav").string() + ",loop", 100, &err);
    CHECK(lp != nullptr);
    if (lp) {
        int16_t l = 0, r = 0;
        for (int i = 0; i < 4; ++i) lp->next(&l, &r);
        CHECK(l == 100 && r == -100);                                  // the 4th frame is the first again
    }
    CHECK(AudioInput::open("wav:" + (d / "missing.wav").string(), 100, &err) == nullptr);
    fs::remove_all(d);
}

static void t_input_sine() {
    std::string err;
    auto in = AudioInput::open("sine:441,-6,L", 100, &err);
    CHECK(in != nullptr);
    if (!in) return;
    int16_t l, r, peak = 0;
    bool right_silent = true;
    for (int i = 0; i < 100; ++i) { in->next(&l, &r); peak = std::max<int16_t>(peak, int16_t(std::abs(l))); right_silent = right_silent && r == 0; }
    CHECK(right_silent);
    CHECK(std::abs(peak - 16423) < 40);                                 // -6 dBFS: 32767 * 0.501
    CHECK(AudioInput::open("sine:30000", 100, &err) == nullptr);       // above Nyquist
    CHECK(AudioInput::open("bogus", 100, &err) == nullptr && !err.empty());
    auto n = AudioInput::open("null", 100, &err);
    CHECK(n != nullptr);
    if (n) { n->next(&l, &r); CHECK(l == 0 && r == 0); }
}

static void t_input_command() {
#if defined(_WIN32)
    std::printf("  command input: not on Windows\n");
    return;
#else
    const fs::path d = fs::current_path() / "audio_in_tmp2";
    fs::remove_all(d); fs::create_directories(d);
    const size_t frames = 44100;                                       // 1 s of a ramp, raw S16LE stereo
    {
        std::ofstream f(d / "in.raw", std::ios::binary);
        for (size_t i = 0; i < frames; ++i) { put16(f, uint16_t(int16_t(i & 0x3FFF))); put16(f, uint16_t(int16_t(-(int(i) & 0x3FFF)))); }
    }
    std::string err;
    auto in = AudioInput::open("cmd:cat '" + (d / "in.raw").string() + "'", 100, &err);
    CHECK(in != nullptr && in->live());
    if (!in) { std::printf("  %s\n", err.c_str()); return; }
    // wait until the whole file is in (it all fits in the ring), then read: after the priming silence, the ramp in order
    for (int i = 0; i < 200 && in->stats().frames_captured < frames; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK_EQ(in->stats().frames_captured, uint64_t(frames));
    in->restart();                                                     // drops everything queued
    int16_t l = 1, r = 1;
    in->next(&l, &r);
    CHECK(l == 0 && r == 0);
    CHECK(in->stats().frames_skipped >= frames);
    in.reset();
    // read while it arrives: the frames that come out are consecutive ramp values
    in = AudioInput::open("cmd:cat '" + (d / "in.raw").string() + "'", 50, &err);
    CHECK(in != nullptr);
    if (in) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        int16_t prev = -1;
        size_t good = 0, n = 0;
        for (int i = 0; i < 2000; ++i) {
            in->next(&l, &r);
            if (l == 0 && r == 0 && prev < 0) continue;                // priming
            ++n;
            if (prev >= 0 && l == int16_t((prev + 1) & 0x3FFF) && r == int16_t(-l)) ++good;
            prev = l;
        }
        if (!(n > 1000 && good + 1 >= n)) std::printf("  n %zu good %zu captured %llu missing %llu\n", n, good, (unsigned long long)in->stats().frames_captured, (unsigned long long)in->stats().frames_missing);
        CHECK(n > 1000 && good + 1 >= n);
        std::printf("  command input: %zu frames in order after priming; %llu skipped to keep the latency\n", good, (unsigned long long)in->stats().frames_skipped);
    }
    in.reset();
    auto e = AudioInput::open("cmd:true", 50, &err);                   // a program that ends: the input goes silent
    CHECK(e != nullptr);
    if (e) {
        for (int i = 0; i < 100 && e->last_error().empty(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        CHECK(!e->last_error().empty());
        e->next(&l, &r);
        CHECK(l == 0 && r == 0);
    }
    fs::remove_all(d);
#endif
}

int main() {
    struct T { const char* n; std::function<void()> f; } tests[] = {
        {"ring buffer", t_ring}, {"gain / volume", t_gain}, {"null device clock", t_null_clock},
        {"command pipe", t_command_pipe}, {"real-time pacer", t_pacer}, {"browser block format", t_browser_block},
        {"true-peak limiter", t_limiter}, {"output channel pairs", t_output_pairs},
        {"input: WAV files", t_input_wav}, {"input: test tone / null", t_input_sine}, {"input: command", t_input_command},
    };
    for (auto& t : tests) {
        const int before = g_fail;
        t.f();
        std::printf("[%s] %s\n", g_fail == before ? " ok " : "FAIL", t.n);
    }
    std::printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
