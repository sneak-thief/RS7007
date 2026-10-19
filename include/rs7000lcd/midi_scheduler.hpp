// MidiScheduler: sends what the OS puts on MIDI OUT A / B to the host's MIDI ports at a steady delay after the
// emulated moment it left the RS7000, instead of whenever the emulator happened to produce it (docs/TIMING.md).
//
// The emulator runs in bursts (a chunk of instructions, then it waits for the audio device or the wall clock), so a
// byte written to the port the moment the emulation produced it reached the host 0-12 ms off its time (RMS ~2 ms,
// measured with --timing-log; the owner's RS7000 measures RMS ~0.25 ms).  Here every byte gets a due time,
//     due = emulated time of its stop bit + offset,
// where the offset maps emulated time to the host's clock (EmuWallMap below: the audio device's queue, so MIDI
// lines up with the sound, or the wall-clock pacer, plus a margin), and a thread of its own sends it then.
#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <sched.h>
#endif

namespace rs7000lcd {

// Emulated time -> host time (steady_clock), from samples taken as the emulator runs: each sample is "emulated time
// `emu_s` will be heard / due at host time `wall`".  The estimate follows the samples with a slow filter (the audio
// queue drains in device blocks, a sawtooth of several ms that must not reach the MIDI times) and jumps when the
// mapping really moves (the emulator fell behind and the pacer restarted: a step of more than `jump_s`).
class EmuWallMap {
public:
    using clk = std::chrono::steady_clock;
    explicit EmuWallMap(double gain = 0.01, double jump_s = 0.04) : gain_(gain), jump_(jump_s) {}
    void sample(double emu_s, clk::time_point wall) {
        const double off = std::chrono::duration<double>(wall.time_since_epoch()).count() - emu_s;
        if (!have_ || std::abs(off - off_) > jump_) { off_ = off; have_ = true; ++jumps_; return; }
        off_ += (off - off_) * gain_;
    }
    bool ready() const { return have_; }
    clk::time_point wall_of(double emu_s) const {
        return clk::time_point(std::chrono::duration_cast<clk::duration>(std::chrono::duration<double>(emu_s + off_)));
    }
    double offset_s() const { return off_; }
    uint64_t jumps() const { return jumps_; }
    void reset() { have_ = false; }
private:
    double gain_, jump_, off_ = 0;
    bool have_ = false;
    uint64_t jumps_ = 0;
};

class MidiScheduler {
public:
    using clk = std::chrono::steady_clock;
    struct Sent { double emu_ns; clk::time_point due, pushed, at; unsigned port; };
    // Called on the scheduler's thread, in order, for each byte when it is due.
    std::function<void(unsigned port, uint8_t byte)> send;

    ~MidiScheduler() { stop(); }
    void start() {
        if (th_.joinable()) return;
        quit_ = false;
        th_ = std::thread([this] { raise_priority(); loop(); });
    }
    void stop() {
        { std::lock_guard<std::mutex> l(m_); quit_ = true; }
        cv_.notify_all();
        if (th_.joinable()) th_.join();
    }
    bool running() const { return th_.joinable(); }
    // Emulation thread.  Bytes of one port keep their order (due times never go backwards per port).
    void push(unsigned port, uint8_t b, clk::time_point due, double emu_ns) {
        {
            std::lock_guard<std::mutex> l(m_);
            auto& last = last_due_[port & 1];
            if (due < last) due = last;
            last = due;
            q_.push_back({due, clk::now(), emu_ns, port & 1, b});
        }
        cv_.notify_one();
    }
    // Emulation thread: what was sent since the last call (for --timing-log).
    std::vector<Sent> take_sent() { std::lock_guard<std::mutex> l(m_); std::vector<Sent> v; v.swap(sent_); return v; }
    size_t queued() { std::lock_guard<std::mutex> l(m_); return q_.size(); }
    // Bytes that were already past due when the scheduler got them (the emulator was behind real time).
    uint64_t late() const { return late_; }
    bool keep_sent = false;                       // collect take_sent() records
    // How long before a due time the thread stops sleeping and waits on the CPU (yielding).  Longer = more robust on a
    // busy host, more CPU.  2 ms: ~10 % of a core at 120 BPM with clock and notes.
    void set_spin(std::chrono::microseconds us) { spin_ = us; }

private:
    // A timing thread: ask for a higher priority (Windows: time critical; elsewhere SCHED_FIFO if allowed, which it
    // usually is not without privileges, then it stays as it is).
    static void raise_priority() {
#if defined(_WIN32)
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
#elif defined(__unix__) || defined(__APPLE__)
        sched_param sp{};
        sp.sched_priority = 10;
        (void)pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
#endif
    }
    struct Item { clk::time_point due, pushed; double emu_ns; unsigned port; uint8_t b; };
    void loop() {
        std::unique_lock<std::mutex> l(m_);
        for (;;) {
            if (quit_) return;
            if (q_.empty()) { cv_.wait(l); continue; }
            // the earliest due item (two ports: the queue is in push order, which is nearly due order)
            auto it = std::min_element(q_.begin(), q_.end(), [](const Item& a, const Item& b) { return a.due < b.due; });
            const clk::time_point due = it->due;
            const auto now = clk::now();
            if (due - now > spin_) {                                    // sleep, but wake up for new items
                cv_.wait_until(l, due - spin_);
                continue;
            }
            if (due > now) {                                            // the last stretch: stay on the CPU (a sleep
                l.unlock();                                             // can last several ms on a busy host)
                while (clk::now() < due) std::this_thread::yield();
                l.lock();
                continue;                                               // (re-pick: something earlier may have come)
            }
            const Item item = *it;
            q_.erase(it);
            l.unlock();
            const auto at = clk::now();
            if (at - item.due > std::chrono::milliseconds(2)) ++late_;
            if (send) send(item.port, item.b);
            l.lock();
            if (keep_sent && sent_.size() < 1000000) sent_.push_back({item.emu_ns, item.due, item.pushed, at, item.port});
        }
    }
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<Item> q_;
    std::vector<Sent> sent_;
    clk::time_point last_due_[2] = {};
    std::thread th_;
    bool quit_ = false;
    uint64_t late_ = 0;
    std::chrono::microseconds spin_{2000};
};

}  // namespace rs7000lcd
