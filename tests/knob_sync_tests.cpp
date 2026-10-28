// KnobSync against a fake RAM image laid out like the RS7000 OS's (include/rs7000lcd/knob_sync.hpp).
#include <cstdio>
#include <map>
#include <vector>

#include "rs7000lcd/knob_sync.hpp"

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; auto va = (a); auto vb = (b); if (!(va == vb)) { ++g_fail; \
    std::printf("  FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, (long long)va, (long long)vb); } } while (0)

struct Rig {
    std::map<uint32_t, uint8_t> ram;
    uint8_t pots[24] = {};
    rs7000lcd::KnobSync ks{[this](uint32_t a) { return ram.count(a) ? ram[a] : uint8_t(0); },
                           [this](unsigned s) { return pots[s]; }};
    uint64_t t = 100'000'000;
    Rig() {
        ram[0x8C52652A] = 0; ram[0x8C527B0E] = 0;            // pattern mode, track 1
        ram[0x8C507ED6] = 1; ram[0x8C507ED9] = 1;            // SELECT 1, AMP
        for (unsigned tr = 0; tr < 16; ++tr) {               // OS defaults: centred values
            const uint32_t T = 0x8C520C00 + 0x52 * tr;
            for (uint32_t o = 0; o < 0x52; ++o) ram[T + o] = 64;
            ram[T + 0x10] = 127; ram[T + 0x13] = 126;        // dry / vari at the centre
            ram[T + 0x38] = 0x20; ram[T + 0x39] = 0;         // pitch bend centre
            const uint32_t S = 0x8C527300 + 0x5C * tr;
            ram[S + 0x04] = 100; ram[S + 0x05] = 0; ram[S + 0x06] = 5; ram[S + 0x07] = 0; ram[S + 0x08] = 0; ram[S + 0x10] = 64;
        }
        for (auto& p : pots) p = 128;
    }
    std::vector<unsigned> step() { t += 1'000'000; return ks.step(t); }
};

int main() {
    {   // everything at the centre: nothing to do
        Rig r;
        CHECK(r.step().empty());
        CHECK_EQ(r.ks.stats().resyncs, 0u);
    }
    {   // track 2 has a different cutoff and volume: switching moves those knobs as drawn; the potentiometers and the
        // OS's scan are left alone, so the OS sees no turn
        Rig r;
        r.ram[0x8C520C00 + 0x52 + 0x49] = 10;                // track 2 cutoff
        r.ram[0x8C520C00 + 0x52 + 0x03] = 127;               // track 2 volume
        r.ram[0x8C527B0E] = 1;
        const size_t before = r.ram.size();
        auto m = r.step();
        CHECK_EQ(r.ks.shown(5), 20); CHECK_EQ(r.ks.shown(2), 255);
        CHECK_EQ(r.pots[5], 128); CHECK_EQ(r.pots[2], 128);  // potentiometers unmoved
        CHECK_EQ(r.ram.size(), before);                      // nothing written (the fake RAM only grows on writes)
        CHECK_EQ(r.ram[0x8C520C00 + 0x52 + 0x49], 10);       // the parameter itself untouched
        CHECK(m.size() == 2);
        CHECK(r.step().empty());                             // and stable
    }
    {   // a knob being turned is not pulled back while the OS catches up
        Rig r;
        r.step();                                            // the sync is running
        r.pots[5] = 250;                                     // user turns cutoff; the OS has not written it yet
        CHECK(r.step().empty());
        CHECK_EQ(r.ks.shown(5), 250);
        r.ram[0x8C520C00 + 0x49] = 125;                      // OS writes it
        for (int i = 0; i < 20; ++i) r.step();
        CHECK_EQ(r.ks.shown(5), 250);                        // consistent: left where the user put it
    }
    {   // knob modes: FILTER EG and SELECT 2 parameters
        Rig r;
        r.ram[0x8C520C00 + 0x3F] = 0;                        // filter EG attack (FILTER mode) = 0
        r.ram[0x8C527300 + 0x04] = 200;                      // gate time 200 % (SELECT 2)
        r.ram[0x8C527300 + 0x07] = uint8_t(-96);             // clock shift -96 (SELECT 1)
        r.step();
        CHECK_EQ(r.ks.shown(8), 0);                              // SELECT 1: clock shift -96 -> knob fully left
        CHECK_EQ(r.ks.shown(3), 128);                            // AMP attack still centred
        r.ram[0x8C507ED9] = 2; r.step();
        CHECK_EQ(r.ks.shown(3), 0);                              // FILTER: filter EG attack 0
        r.ram[0x8C507ED6] = 2; r.step();
        CHECK(r.ks.shown(0) >= 250);                             // SELECT 2: gate time 200 %
        CHECK_EQ(r.ks.shown(8), 128);                            // MIDI delay 64
    }
    {   // the master effect knobs and the internal slots are not touched; nothing before the OS sets its modes
        Rig r;
        r.ram[0x8C507ED6] = 0;
        r.ram[0x8C520C00 + 0x49] = 0;
        CHECK(r.step().empty());
        CHECK_EQ(r.ks.target_raw(6), -1); CHECK_EQ(r.ks.target_raw(15), -1); CHECK_EQ(r.ks.target_raw(23), -1);
    }
    {   // dry / vari and pitch bend decode
        Rig r;
        r.ram[0x8C520C00 + 0x10] = 40; r.ram[0x8C520C00 + 0x13] = 127;   // vari 40, dry full: knob at 20 / 127
        r.ram[0x8C520C00 + 0x38] = 0x3F; r.ram[0x8C520C00 + 0x39] = 0xFF; // pitch bend full up
        r.step();
        CHECK_EQ(r.ks.shown(1), 40); CHECK_EQ(r.ks.shown(12), 255);
    }
    {   // a controller sweep played into the current track (owner's BLACK_RA, track 9, CC 74): the drawn knob follows it
        // and the potentiometer never moves, so the OS never takes the sync for a turn; a turn afterwards wins
        Rig r;
        r.step();
        for (int v = 64; v < 90; ++v) { r.ram[0x8C520C00 + 0x49] = uint8_t(v); r.step(); CHECK_EQ(r.ks.shown(5), v * 2); }
        CHECK_EQ(r.pots[5], 128);
        r.pots[5] = 60; r.step();                            // the user turns it
        CHECK_EQ(r.ks.shown(5), 60);
    }
    {   // a knob mode change right after a turn (a control surface switching AMP -> FILTER for its next page): the knob
        // shows the FILTER parameter at once, not the AMP value it was just turned to
        Rig r;
        r.ram[0x8C520C00 + 0x3F] = 0;                        // filter EG attack = 0
        r.step();
        r.pots[3] = 200; r.step();                           // AMP attack turned
        CHECK_EQ(r.ks.shown(3), 200);
        r.ram[0x8C507ED9] = 2; r.step();                     // FILTER, still inside the turn's hold time
        CHECK_EQ(r.ks.shown(3), 0);
    }
    std::printf("knob_sync_tests: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
