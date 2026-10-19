// LedBeatSync (include/rs7000lcd/led_beat_sync.hpp) against a model of the OS's clock-pulse handler.
#include <cstdio>
#include <map>

#include "rs7000lcd/led_beat_sync.hpp"

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

struct Os {                                        // the handler's countdowns, one pulse at a time (as the OS does)
    std::map<uint32_t, uint8_t> ram;
    int pulse = 0;
    int get(uint32_t a) { const int v = (ram[a] << 8) | ram[a + 1]; return v >= 0x8000 ? v - 0x10000 : v; }
    void set(uint32_t a, int v) { ram[a] = uint8_t((v >> 8) & 0xFF); ram[a + 1] = uint8_t(v & 0xFF); }
    bool beat_fired = false, led_fired = false;
    void tick() {
        ++pulse; beat_fired = led_fired = false;
        int b = get(0x8C524DAC) - 1, s = get(0x8C524DB0) - 1;
        if (b < 0) { b += get(0x8C524DE0); beat_fired = true; }
        if (s < 0) { s += 6; led_fired = true; }
        set(0x8C524DAC, b); set(0x8C524DB0, s);
    }
};

int main() {
    for (int phase = 0; phase < 6; ++phase) {
        Os os;
        rs7000lcd::LedBeatSync sync;
        sync.rd8 = [&](uint32_t a) { return os.ram[a]; };
        sync.wr8 = [&](uint32_t a, uint8_t v) { os.ram[a] = v; };
        os.set(0x8C524DE0, 24);                    // x/4: 24 pulses per beat
        os.set(0x8C524DAC, 0);                     // PLAY: the beat countdown starts at the beat
        os.set(0x8C524DB0, phase);                 // the free-running sixteenth countdown, anywhere
        int beats = 0, late = 0;
        for (int i = 0; i < 24 * 8; ++i) {
            if (i % 7 == 0) sync.step();           // (polled now and then, as the emulator does)
            os.tick();
            if (os.beat_fired) { ++beats; if (!os.led_fired) ++late; }
        }
        CHECK(beats == 8);
        CHECK(late <= 1);                          // at most the first beat, before the first poll
        if (late > 1) std::printf("  phase %d: %d of %d beats without an LED update\n", phase, late, beats);
    }
    {   // not whole sixteenths (a 3-pulse beat): left alone
        Os os;
        rs7000lcd::LedBeatSync sync;
        sync.rd8 = [&](uint32_t a) { return os.ram[a]; };
        sync.wr8 = [&](uint32_t a, uint8_t v) { os.ram[a] = v; };
        os.set(0x8C524DE0, 3); os.set(0x8C524DAC, 1); os.set(0x8C524DB0, 4);
        CHECK(!sync.step() && os.get(0x8C524DB0) == 4);
    }
    std::printf("led_beat_sync_tests: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
