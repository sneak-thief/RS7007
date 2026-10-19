// MfxRestore (include/rs7000lcd/mfx_restore.hpp) against a fake potentiometer bank.
#include <cstdio>
#include <vector>

#include "rs7000lcd/mfx_restore.hpp"

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; auto va = (a); auto vb = (b); if (!(va == vb)) { ++g_fail; \
    std::printf("  FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, (long long)va, (long long)vb); } } while (0)

struct Rig {
    uint8_t pots[24] = {};
    std::vector<std::pair<unsigned, uint8_t>> writes;
    rs7000lcd::MfxRestore r{[this](unsigned s) { return pots[s]; }, [this](unsigned s, uint8_t v) { pots[s] = v; writes.push_back({s, v}); }};
    uint64_t t = 0;
    void run_to(uint64_t end) { for (; t <= end; t += 1'000'000) r.step(t); }
};

int main() {
    {   // a request at start-up waits for the OS's knob scan, then nudges and lands on the target
        Rig g;
        g.r.request(6, 200, 0); g.r.request(14, 40, 0);
        g.run_to(59'000'000);
        CHECK(g.writes.empty());
        g.run_to(90'000'000);
        CHECK_EQ(g.pots[6], 200); CHECK_EQ(g.pots[14], 40);
        CHECK_EQ(g.writes.size(), 4u);
        CHECK_EQ(g.writes[0].second, 168);                      // 200 - 32 first ...
        CHECK_EQ(g.writes[1].second, 72);                       // ... 40 + 32
        CHECK_EQ(g.r.restored(), 2u); CHECK(!g.r.busy());
    }
    {   // the target equals the potentiometer: still nudged, so the OS sees a turn and the parameter follows
        Rig g;
        g.r.request(22, 0, 0);
        g.run_to(90'000'000);
        CHECK_EQ(g.writes.size(), 2u); CHECK_EQ(g.writes[0].second, 32); CHECK_EQ(g.pots[22], 0);
    }
    {   // a page reconnecting with the same value later: nothing moves; a different value is restored
        Rig g;
        g.r.request(7, 100, 0); g.run_to(90'000'000);
        const size_t n = g.writes.size();
        g.r.request(7, 100, g.t); g.run_to(g.t + 20'000'000);
        CHECK_EQ(g.writes.size(), n);
        g.r.request(7, 50, g.t); g.run_to(g.t + 20'000'000);
        CHECK_EQ(g.pots[7], 50); CHECK_EQ(g.writes.size(), n + 2);
    }
    {   // the user turns the knob while a restore is pending, or during the nudge: the user wins
        Rig g;
        g.r.request(6, 200, 0);
        g.run_to(10'000'000); g.pots[6] = 90; g.run_to(90'000'000);
        CHECK_EQ(g.pots[6], 90); CHECK(g.writes.empty());
        g.r.request(14, 10, g.t);
        g.run_to(g.t + 6'000'000); CHECK_EQ(g.pots[14], 42);   // nudged
        g.pots[14] = 120; g.run_to(g.t + 10'000'000);
        CHECK_EQ(g.pots[14], 120);
    }
    {   // only the four MASTER EFFECT slots are taken; turned() drops a pending one
        Rig g;
        g.r.request(5, 200, 0); g.r.request(6, 200, 0); g.r.turned(6);
        g.run_to(90'000'000);
        CHECK(g.writes.empty());
        CHECK(rs7000lcd::MfxRestore::is_mfx_slot(14) && !rs7000lcd::MfxRestore::is_mfx_slot(15));
    }
    std::printf("mfx_restore_tests: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
