// MidiPickup against a fake RAM image laid out like the RS7000 OS's (include/rs7000lcd/midi_pickup.hpp).
#include <cstdio>
#include <map>
#include <vector>

#include "rs7000lcd/midi_pickup.hpp"

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; auto va = (a); auto vb = (b); if (!(va == vb)) { ++g_fail; \
    std::printf("  FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, (long long)va, (long long)vb); } } while (0)

using Bytes = std::vector<uint8_t>;
constexpr uint32_t T1 = 0x8C520C00, T2 = 0x8C520C52;

struct Rig {
    std::map<uint32_t, uint8_t> ram;
    rs7000lcd::MidiPickup p{[this](uint32_t a) { return ram.count(a) ? ram[a] : uint8_t(0); }};
    uint64_t t = 1'000'000'000;
    Rig() { ram[T1 + 0x49] = 64; ram[T2 + 0x49] = 100; ram[T1 + 0x10] = 127; ram[T1 + 0x13] = 126; p.set_enabled(true); }
    // send, then let the "OS" store any CC 74 that came through (track = channel)
    Bytes send(const Bytes& b) {
        t += 1'000'000;
        Bytes o = p.filter(b, t);
        for (size_t i = 0; i + 2 < o.size(); ++i)
            if ((o[i] & 0xF0) == 0xB0 && o[i + 1] == 74) ram[0x8C520C00 + 0x52 * (o[i] & 15) + 0x49] = o[i + 2];
        return o;
    }
};

int main() {
    {   // off: everything passes as it came (running status kept)
        Rig r; r.p.set_enabled(false);
        CHECK(r.send({0xB0, 74, 0, 10}) == (Bytes{0xB0, 74, 0, 10}));
    }
    {   // the controller starts below the cutoff (64): held until it reaches it, then follows
        Rig r;
        CHECK(r.send({0xB0, 74, 10}).empty());
        CHECK(r.send({0xB0, 74, 40}).empty());
        CHECK_EQ(r.ram[T1 + 0x49], 64);
        CHECK(r.send({0xB0, 74, 63}) == (Bytes{0xB0, 74, 63}));          // within 1: picked up
        CHECK(r.send({0xB0, 74, 20}) == (Bytes{0xB0, 74, 20}));          // now follows, also downwards
        CHECK_EQ(r.ram[T1 + 0x49], 20);
        CHECK_EQ(r.p.stats().held, 2u); CHECK_EQ(r.p.stats().pickups, 1u);
    }
    {   // a fast turn jumps over the value: crossing it picks up
        Rig r;
        CHECK(r.send({0xB0, 74, 30}).empty());
        CHECK(r.send({0xB0, 74, 90}) == (Bytes{0xB0, 74, 90}));
    }
    {   // the parameter changes by other means (knob on the page): pick up again from the new value
        Rig r;
        r.send({0xB0, 74, 64});
        CHECK_EQ(r.p.stats().pickups, 1u);
        r.ram[T1 + 0x49] = 120;                                           // turned on the page
        r.t += 10'000'000;
        CHECK(r.send({0xB0, 74, 65}).empty());
        CHECK(r.send({0xB0, 74, 121}) == (Bytes{0xB0, 74, 121}));
    }
    {   // the OS has not stored the last value yet: no false "changed by other means"
        Rig r;
        r.send({0xB0, 74, 64});
        r.t += 1; Bytes o = r.p.filter({0xB0, 74, 70}, r.t);              // not stored
        CHECK(o == (Bytes{0xB0, 74, 70}));
        CHECK(r.send({0xB0, 74, 72}) == (Bytes{0xB0, 74, 72}));
    }
    {   // channel 2 = track 2 (cutoff 100); running status is written out; notes and other CCs pass
        Rig r;
        Bytes o = r.send({0xB1, 74, 99, 74, 50, 0x90, 60, 100, 0xB0, 1, 5});
        CHECK(o == (Bytes{0xB1, 74, 99, 0xB1, 74, 50, 0x90, 60, 100, 0xB0, 1, 5}));
        CHECK_EQ(r.ram[T2 + 0x49], 50);
    }
    {   // real-time bytes inside a message, SysEx, pitch bend pass untouched
        Rig r;
        Bytes o = r.send({0xB0, 0xF8, 74, 0xFE, 10, 0xF0, 0x43, 0x10, 0xF7, 0xE0, 0, 10});
        CHECK(o == (Bytes{0xF8, 0xFE, 0xF0, 0x43, 0x10, 0xF7, 0xE0, 0, 10}));
    }
    {   // DRY/VARI (CC 94): knob value from vari / dry; and turning pickup on again forgets the pickups
        Rig r;
        CHECK_EQ(r.p.current(0, 94), 64);
        r.ram[T1 + 0x13] = 54; CHECK_EQ(r.p.current(0, 94), 100);
        r.ram[T1 + 0x10] = 20; r.ram[T1 + 0x13] = 127; CHECK_EQ(r.p.current(0, 94), 10);
        CHECK_EQ(r.p.current(0, 1), -1); CHECK_EQ(r.p.current(0, 10), -1);
        r.send({0xB0, 74, 64}); r.p.set_enabled(true);
        CHECK(r.send({0xB0, 74, 0}).empty());
    }
    std::printf("midi_pickup_tests: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
