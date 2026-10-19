// TruePeakLimiter: a brickwall limiter for the live output (docs/LIMITER.md).  Stereo, 16-bit, gain linked.
//
//   * Detection: the true peak (the waveform between samples, as a DAC reconstructs it), found by 16x oversampling
//     with a windowed-sinc interpolator, 64 taps per phase, cut off at the Nyquist frequency (flat to about 20.8 kHz:
//     a shorter filter under-read high tones, a 19 kHz tone 0.6 dB over got through).
//   * Gain: for each sample the gain that keeps it under the ceiling; a release (recovery) envelope; then a sliding
//     minimum and a moving average over the lookahead window.  The average of the windowed minima is never above the
//     required gain at the window's first sample, so with the signal delayed by the window the gain is fully down
//     before the peak arrives, and it moves smoothly (no clicks).
//   * Ceiling: -0.1 dBTP inside, which keeps the output at or under 0 dBTP measured with 32x oversampling (docs/LIMITER.md).
//   * Latency: 95 samples (2.2 ms), the same whether the limiter is on or off, so switching it is seamless.  Off: the
//     gain glides back to exactly 1 and the samples pass through unchanged.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace rs7000swp {

// (M_PI is not standard C++: MinGW in strict -std=c++17 mode does not define it)
inline constexpr double kPi = 3.14159265358979323846;

class TruePeakLimiter {
public:
    static constexpr int kPhases = 16, kTaps = 64, kLook = 64;
    static constexpr int kLatency = kTaps / 2 + kLook - 1;          // samples

    explicit TruePeakLimiter(double rate = 44100.0, double ceiling_dbtp = -0.1, double release_ms = 100.0) {
        ceiling_ = std::pow(10.0, ceiling_dbtp / 20.0) * 32768.0;
        release_ = 1.0 - std::exp(-1.0 / (release_ms * 0.001 * rate));
        // interpolator: phase j gives x(k + j / kPhases) from x[k - kTaps/2 + 1 .. k + kTaps/2]; cutoff 0.5 fs, Kaiser 7
        const double fc = 0.5, beta = 7.0, half = kTaps / 2.0;
        auto bessel0 = [](double x) { double s = 1, t = 1; for (int k = 1; k < 30; ++k) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; } return s; };
        for (int j = 0; j < kPhases; ++j) {
            double sum = 0, hd[kTaps];
            for (int i = 0; i < kTaps; ++i) {
                const double t = (i - (kTaps / 2 - 1)) - double(j) / kPhases;             // tap position relative to x(k + j/P)
                const double sinc = std::fabs(t) < 1e-12 ? 2 * fc : std::sin(2 * kPi * fc * t) / (kPi * t);
                const double w = t / half;
                const double win = std::fabs(w) >= 1 ? 0 : bessel0(beta * std::sqrt(1 - w * w)) / bessel0(beta);
                hd[i] = sinc * win; sum += hd[i];
            }
            for (int i = 0; i < kTaps; ++i) h_[j][i] = float(hd[i] / sum);                 // unity gain at DC
        }
        for (auto& h : hist_) h.assign(size_t(kTaps) * 2, 0.f);
        delay_.assign(size_t(kLatency + 1) * 2, 0);
        box_.assign(kLook, 1.0);
    }

    void set_enabled(bool on) { on_ = on; }
    bool enabled() const { return on_; }

    // In place, any length (interleaved L R).
    void process(int16_t* lr, size_t frames) {
        for (size_t f = 0; f < frames; ++f) {
            int16_t* s = lr + 2 * f;
            // 1) history for the interpolator: each sample is stored twice, so the last kTaps are always contiguous
            for (int c = 0; c < 2; ++c) { hist_[c][hpos_] = s[c]; hist_[c][hpos_ + kTaps] = s[c]; }
            hpos_ = (hpos_ + 1) % kTaps;
            // 2) true peak of the interval just behind the centre of the history (oldest sample at hpos_)
            float peak = 0;
            if (on_) for (int c = 0; c < 2; ++c) {                           // (off: no detection, the gain glides to 1)
                const float* x = hist_[c].data() + hpos_;
                for (int j = 0; j < kPhases; ++j) {
                    const float* h = h_[j];
                    float v = 0;
                    for (int i = 0; i < kTaps; ++i) v += h[i] * x[i];
                    peak = std::max(peak, std::fabs(v));
                }
            }
            const double here = std::max(double(peak), last_peak_);             // the intervals on both sides of the sample
            last_peak_ = peak;
            double need = on_ && here > ceiling_ ? ceiling_ / here : 1.0;
            // 3) release envelope, then sliding minimum and moving average over the lookahead
            env_ = std::min(need, env_ + (1.0 - env_) * release_);
            if (env_ > 1.0 - 1e-4) env_ = 1.0;                                 // within 0.001 dB: exactly 1 (about 1 s after the last peak)
            while (!mins_.empty() && mins_.back().second >= env_) mins_.pop_back();
            mins_.push_back({n_, env_});
            while (mins_.front().first + kLook <= n_) mins_.pop_front();
            const double m = mins_.front().second;
            sum_ += m - box_[bpos_]; box_[bpos_] = m; bpos_ = (bpos_ + 1) % kLook;
            if (++resum_ == 4096) { resum_ = 0; sum_ = 0; for (double b : box_) sum_ += b; }
            double g = std::min(1.0, sum_ / kLook);
            if (g > 1.0 - 1e-4) g = 1.0;
            ++n_;
            // 4) the delayed sample, times the gain
            const size_t w = dpos_, r = (dpos_ + 1) % (kLatency + 1);
            delay_[2 * w] = s[0]; delay_[2 * w + 1] = s[1];
            dpos_ = r;
            for (int c = 0; c < 2; ++c) {
                const int16_t x = delay_[2 * r + c];
                if (g == 1.0) { s[c] = x; continue; }
                const long y = std::lround(x * g);
                s[c] = int16_t(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
            }
            min_gain_ = std::min(min_gain_, g);
        }
    }

    double min_gain_seen() const { return min_gain_; }       // (tests / stats) lowest gain applied so far
    double ceiling() const { return ceiling_; }

private:
    float h_[kPhases][kTaps];
    std::vector<float> hist_[2];
    int hpos_ = 0;
    double last_peak_ = 0;
    std::vector<int16_t> delay_;
    size_t dpos_ = 0;
    double ceiling_, release_, env_ = 1.0;
    std::deque<std::pair<uint64_t, double>> mins_;
    std::vector<double> box_;
    int bpos_ = 0, resum_ = 0;
    double sum_ = kLook;
    uint64_t n_ = 0;
    bool on_ = false;
    double min_gain_ = 1.0;
};

}  // namespace rs7000swp
