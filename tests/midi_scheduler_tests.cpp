// MidiScheduler / EmuWallMap (include/rs7000lcd/midi_scheduler.hpp) and the SCIF's clock (sh3_scif.hpp).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <vector>

#include "rs7000lcd/midi_scheduler.hpp"
#include "rs7000lcd/sh3_scif.hpp"

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using clk = std::chrono::steady_clock;
static double ms(clk::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }

int main() {
    {   // order, never early, and close to the due time
        rs7000lcd::MidiScheduler s;
        std::mutex m;
        std::vector<std::pair<uint8_t, clk::time_point>> got;
        s.send = [&](unsigned, uint8_t b) { std::lock_guard<std::mutex> l(m); got.push_back({b, clk::now()}); };
        s.start();
        const auto t0 = clk::now() + std::chrono::milliseconds(20);
        std::vector<clk::time_point> due;
        for (int i = 0; i < 100; ++i) {
            due.push_back(t0 + std::chrono::microseconds(i * 3000 + (i % 7) * 100));
            s.push(0, uint8_t(i), due.back(), 0);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20 + 100 * 3 + 50));
        s.stop();
        CHECK(got.size() == 100);
        bool order = true, early = false;
        std::vector<double> late;
        for (size_t i = 0; i < got.size(); ++i) {
            if (got[i].first != uint8_t(i)) order = false;
            if (got[i].second < due[i]) early = true;
            late.push_back(ms(got[i].second - due[i]));
        }
        CHECK(order);
        CHECK(!early);
        std::sort(late.begin(), late.end());
        if (!late.empty()) {
            const double med = late[late.size() / 2], p90 = late[late.size() * 9 / 10];
            std::printf("  scheduler: late by median %.3f ms, p90 %.3f ms, max %.3f ms\n", med, p90, late.back());
            CHECK(med < 0.5);                          // (lenient: shared CI machines)
            CHECK(p90 < 3.0);
        }
    }
    {   // a byte due earlier than the last one of its port waits for it (order per port is kept)
        rs7000lcd::MidiScheduler s;
        std::vector<uint8_t> got;
        s.send = [&](unsigned, uint8_t b) { got.push_back(b); };
        s.start();
        const auto t0 = clk::now() + std::chrono::milliseconds(5);
        s.push(1, 1, t0 + std::chrono::milliseconds(4), 0);
        s.push(1, 2, t0, 0);
        s.push(0, 3, t0 + std::chrono::milliseconds(1), 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        s.stop();
        CHECK(got.size() == 3 && got[0] == 3 && got[1] == 1 && got[2] == 2);
    }
    {   // EmuWallMap: an audio queue that drains in 10 ms blocks (a sawtooth) gives a steady offset; a real move jumps
        rs7000lcd::EmuWallMap map(0.002, 0.04);
        const auto base = clk::now();
        double max_dev = 0;
        for (int i = 0; i < 40000; ++i) {              // 250 us of emulated time per sample, 10 s
            const double emu = i * 250e-6;
            const double saw = std::fmod(emu, 0.010);  // the queue: 100 ms minus what the device has not yet taken
            const auto wall = base + std::chrono::duration_cast<clk::duration>(std::chrono::duration<double>(emu + 0.100 - saw + 0.005));
            map.sample(emu, wall);
            if (i > 8000) max_dev = std::max(max_dev, std::abs(ms(map.wall_of(emu) - (base + std::chrono::duration_cast<clk::duration>(std::chrono::duration<double>(emu + 0.100))))));
        }
        std::printf("  map: steady within %.3f ms of the sawtooth's centre\n", max_dev);
        CHECK(max_dev < 0.5);
        const uint64_t j = map.jumps();
        map.sample(10.0, base + std::chrono::duration_cast<clk::duration>(std::chrono::duration<double>(10.0 + 0.300)));
        CHECK(map.jumps() == j + 1);
        CHECK(std::abs(ms(map.wall_of(10.0) - base) - 10300.0) < 0.01);
    }
    {   // SCIF clock: time_ns() during on_tx is the end of the stop bit, also across idle gaps and absolute advances
        rs7000lcd::Scif sc;
        sc.write(0x0, 1, 0); sc.write(0x2, 1, 19); sc.write(0xC, 1, 0x30); sc.write(0x4, 1, 0x20);   // 31250 baud, TE
        std::vector<double> t;
        sc.on_tx = [&](uint8_t) { t.push_back(sc.time_ns()); };
        sc.advance_to_ns(1000000);                      // 1 ms idle
        sc.write(0x6, 1, 0xF8);
        sc.advance_to_ns(1000000 + 400000);
        sc.advance_to_ns(5000000);                      // idle
        sc.write(0x6, 1, 0xF8);
        sc.advance_to_ns(6000000);
        CHECK(t.size() == 2);
        if (t.size() == 2) {
            CHECK(std::abs(t[0] - 1320000) < 1);        // 10 bits at 32 us
            CHECK(std::abs(t[1] - 5320000) < 1);
        }
        CHECK(sc.clock_ns() == 6000000);
        sc.write(0x6, 1, 0x90);
        CHECK(std::abs(sc.next_event_ns() - 320000) < 1);
    }
    std::printf("midi_scheduler_tests: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
