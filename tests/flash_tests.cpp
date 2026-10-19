// Flash chip model and host-file persistence tests.  The command sequences are the ones the OS flash driver
// issues in the unit's 16-bit mode (flash 0x10A2xx..; also exercised on the SH-3 core by tools/flash_probe).
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "rs7000lcd/flash.hpp"
#include "rs7000lcd/persist.hpp"

using namespace rs7000lcd;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; auto va = (a); auto vb = (b); if (!(va == vb)) { ++g_fail; \
    std::printf("  FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, (long long)va, (long long)vb); } } while (0)

static constexpr uint32_t A1 = 0xAAA, A2 = 0x554;     // byte offsets of word 0x555 / 0x2AA

static void cmd(Flash& f, uint32_t a1, uint32_t d1, uint32_t a2, uint32_t d2, uint32_t a3, uint32_t d3) {
    f.write(a1, 2, d1); f.write(a2, 2, d2); f.write(a3, 2, d3);
}
static void unlock(Flash& f, uint32_t third) { cmd(f, A1, 0xAA, A2, 0x55, A1, third); }
static void erase_prefix(Flash& f) { unlock(f, 0x80); f.write(A1, 2, 0xAA); f.write(A2, 2, 0x55); }
static void sector_erase(Flash& f, uint32_t off) { erase_prefix(f); f.write(off, 2, 0x30); }
static void chip_erase(Flash& f) { erase_prefix(f); f.write(A1, 2, 0x10); }
static void program(Flash& f, uint32_t off, uint16_t w) { unlock(f, 0xA0); f.write(off, 2, w); }
// What the driver does after a command: poll DQ7 until it reads as the data written (program) or 1 (erase).
static unsigned poll_done(Flash& f, uint32_t off, uint16_t want_dq7, unsigned limit = 100000) {
    unsigned n = 0;
    while (n < limit) { ++n; if ((f.read(off, 2) & 0x80) == want_dq7) { return n; } }
    return n;
}

static std::vector<uint8_t> pattern(size_t n) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = uint8_t(i * 31 + (i >> 8) * 7 + 1);
    return v;
}

static void t_geometry() {
    std::printf("sector map\n");
    struct { uint32_t off, n, start, len; } t[] = {
        {0, 0, 0, 0x4000}, {0x3FFF, 0, 0, 0x4000}, {0x4000, 1, 0x4000, 0x2000}, {0x5FFF, 1, 0x4000, 0x2000},
        {0x6000, 2, 0x6000, 0x2000}, {0x7FFF, 2, 0x6000, 0x2000}, {0x8000, 3, 0x8000, 0x8000}, {0xFFFF, 3, 0x8000, 0x8000},
        {0x10000, 4, 0x10000, 0x10000}, {0x2FFFF, 5, 0x20000, 0x10000}, {0x1F0000, 34, 0x1F0000, 0x10000}, {0x1FFFFF, 34, 0x1F0000, 0x10000}};
    for (auto& e : t) {
        uint32_t s = 99, l = 99;
        CHECK_EQ(Flash::sector_of(e.off, &s, &l), e.n);
        CHECK_EQ(s, e.start); CHECK_EQ(l, e.len);
    }
    // the OS's own table (RAM 0x8C1B7E70): 0, 0x4000, 0x6000, 0x8000, 64K steps to 0x1F0000
    uint32_t prev_end = 0;
    for (unsigned n = 0; n < 35; ++n) {
        uint32_t s, l; Flash::sector_of(prev_end, &s, &l);
        CHECK_EQ(s, prev_end); prev_end += l;
    }
    CHECK_EQ(prev_end, 0x200000u);
}

static void t_read() {
    std::printf("array reads\n");
    Flash f; auto img = pattern(0x200000); f.load(img);
    CHECK_EQ(f.read(0x1234, 1), img[0x1234]);
    CHECK_EQ(f.read(0x1234, 2), uint32_t(img[0x1234] << 8 | img[0x1235]));      // big-endian word
    CHECK_EQ(f.read(0x1235, 1), img[0x1235]);
    CHECK_EQ(f.size(), size_t(0x200000));
    Flash g(0x1000); g.load(std::vector<uint8_t>(10, 0x11));
    CHECK_EQ(g.read(9, 1), 0x11u); CHECK_EQ(g.read(10, 1), 0xFFu);              // load() pads with 0xFF
    CHECK(f.cache_safe());
    CHECK_EQ(f.generation(), 0ull);
}

static void t_autoselect() {
    std::printf("autoselect and reset\n");
    Flash f; f.load(pattern(0x200000));
    unlock(f, 0x90);
    CHECK_EQ(f.read(0, 2), 0x0001u);                    // manufacturer
    CHECK_EQ(f.read(2, 2), 0x2249u);                    // device
    CHECK_EQ(f.read(0, 1), 0x00u); CHECK_EQ(f.read(1, 1), 0x01u);
    CHECK_EQ(f.read(3, 1), 0x49u);
    f.write(0x1000, 2, 0xF0);                           // reset
    CHECK_EQ(f.read(0, 2), uint32_t(f.data()[0] << 8 | f.data()[1]));
    f.set_ids(0x00C2, 0x22A8);
    unlock(f, 0x90);
    CHECK_EQ(f.read(0, 2), 0x00C2u); CHECK_EQ(f.read(2, 2), 0x22A8u);
    f.write(0, 2, 0xF0);
    CHECK_EQ(f.generation(), 0ull);
}

static void t_program() {
    std::printf("programming\n");
    Flash f;                                            // blank
    program(f, 0x100, 0x1234);
    CHECK(f.busy());
    CHECK_EQ(f.stats().programs, 1ull);
    unsigned n = poll_done(f, 0x100, 0x1234 & 0x80);    // DQ7 comes back as the data bit (0 here)
    CHECK_EQ(n, f.busy_reads_program + 1);      // the read that ends the busy time still returns status; the next one is data
    CHECK(!f.busy());
    CHECK_EQ(f.read(0x100, 2), 0x1234u);
    CHECK_EQ(f.generation(), 1ull);
    // AND-only
    program(f, 0x100, 0xFF0F); poll_done(f, 0x100, 0);
    CHECK_EQ(f.read(0x100, 2), 0x1204u);
    program(f, 0x100, 0xFFFF); poll_done(f, 0x100, 0x80);                       // the driver polls for DQ7 of the data it wrote (0xFFFF)
    CHECK_EQ(f.read(0x100, 2), 0x1204u);                // 1s cannot be written back
    // data with DQ7 = 1: poll reads the complement (0) while busy, then the true value
    program(f, 0x200, 0x80FF);
    CHECK_EQ(f.read(0x200, 2) & 0x80, 0u);              // DQ7 = ~D7 = ~0 ... bit 7 of the word is 1, complement 0
    program(f, 0x300, 0x00FF);                          // ignored: still busy (writes while busy)
    CHECK_EQ(f.stats().writes_while_busy, 4ull);        // three unlock cycles and the data word of the second program
    poll_done(f, 0x200, 0x80 & 0x80FF);
    CHECK_EQ(f.read(0x300, 2), 0xFFFFu);
    // DQ6 toggles between two consecutive status reads
    Flash g; program(g, 0, 0);
    unsigned a = g.read(0, 2) & 0x40, b = g.read(0, 2) & 0x40;
    CHECK(a != b);
    // no change in contents: generation does not move
    const uint64_t gen = f.generation();
    program(f, 0x100, 0x1204); poll_done(f, 0x100, 0);
    CHECK_EQ(f.generation(), gen);
    // byte programming: one lane at a time
    Flash h;
    unlock(h, 0xA0); h.write(0x401, 1, 0x5A); poll_done(h, 0x400, 0);
    CHECK_EQ(h.data()[0x400], 0xFFu); CHECK_EQ(h.data()[0x401], 0x5Au);
    unlock(h, 0xA0); h.write(0x400, 1, 0xA5); poll_done(h, 0x400, 0);
    CHECK_EQ(h.data()[0x400], 0xA5u); CHECK_EQ(h.data()[0x401], 0x5Au);
    // busy_reads_program is honoured
    Flash k; k.busy_reads_program = 7; program(k, 0, 0xFFFE);
    CHECK_EQ(poll_done(k, 0, 0x80), 8u);
}

static void t_erase() {
    std::printf("erase\n");
    Flash f; f.load(pattern(0x200000));
    const auto before = f.data();
    sector_erase(f, 0x20000 + 0x1234);                  // any address inside the sector
    CHECK(f.busy());
    CHECK_EQ(f.read(0x20000, 2) & 0x80, 0u);           // DQ7 = 0 while erasing
    unsigned n = poll_done(f, 0x20000, 0x80);
    CHECK_EQ(n, f.busy_reads_erase);                    // one busy read was already taken above, plus the one that returns 1
    CHECK(!f.busy());
    CHECK_EQ(f.stats().sector_erases, 1ull);
    bool ok = true;
    for (uint32_t i = 0; i < 0x200000; ++i) {
        const bool inside = i >= 0x20000 && i < 0x30000;
        ok &= f.data()[i] == (inside ? 0xFF : before[i]);
    }
    CHECK(ok);
    CHECK_EQ(f.generation(), 1ull);
    sector_erase(f, 0x20000); poll_done(f, 0x20000, 0x80);   // already blank: no change
    CHECK_EQ(f.generation(), 1ull);
    CHECK_EQ(f.stats().sector_erases, 2ull);
    // small boot sectors
    sector_erase(f, 0x4000); poll_done(f, 0x4000, 0x80);
    CHECK_EQ(f.data()[0x3FFF], before[0x3FFF]); CHECK_EQ(f.data()[0x4000], 0xFFu);
    CHECK_EQ(f.data()[0x5FFF], 0xFFu);              CHECK_EQ(f.data()[0x6000], before[0x6000]);
    // chip erase
    chip_erase(f);
    CHECK_EQ(f.stats().chip_erases, 1ull);
    const unsigned n2 = poll_done(f, 0, 0x80);
    CHECK(n2 >= f.busy_reads_erase);
    bool blank = true;
    for (uint8_t b : f.data()) blank &= b == 0xFF;
    CHECK(blank);
    // writes during the erase are ignored
    Flash g; g.load(pattern(0x200000));
    sector_erase(g, 0x10000);
    g.write(0x10010, 2, 0x0000);
    CHECK_EQ(g.stats().writes_while_busy, 1ull);
    poll_done(g, 0x10000, 0x80);
    CHECK_EQ(g.read(0x10010, 2), 0xFFFFu);
}

static void t_sequences() {
    std::printf("bad and partial sequences\n");
    Flash f; f.load(pattern(0x200000));
    const auto before = f.data();
    f.write(0x100, 2, 0xAA);                            // wrong address
    CHECK_EQ(f.stats().bad_sequences, 1ull);
    f.write(A1, 2, 0xAA); f.write(A2, 2, 0x56);         // wrong second byte
    CHECK_EQ(f.stats().bad_sequences, 2ull);
    f.write(A1, 2, 0xAA); f.write(A2, 2, 0x55); f.write(A1, 2, 0x77);      // unknown command
    CHECK_EQ(f.stats().bad_sequences, 3ull);
    f.write(A1, 2, 0xAA); f.write(A2, 2, 0x55); f.write(0x100, 2, 0xA0);   // right command, wrong address
    CHECK_EQ(f.stats().bad_sequences, 4ull);
    CHECK(f.data() == before);
    CHECK(!f.busy());
    // F0 abandons a sequence half way
    f.write(A1, 2, 0xAA); f.write(A2, 2, 0x55); f.write(0, 2, 0xF0);
    f.write(A1, 2, 0xA0);                               // must not be taken as a program command
    CHECK_EQ(f.stats().bad_sequences, 5ull);
    // erase sequence with a wrong last command
    erase_prefix(f); f.write(0x20000, 2, 0x31);
    CHECK_EQ(f.stats().bad_sequences, 6ull);
    CHECK(f.data() == before);
    // chip erase command needs the unlock address
    erase_prefix(f); f.write(0x20000, 2, 0x10);
    CHECK_EQ(f.stats().bad_sequences, 7ull);
    CHECK(f.data() == before);
    CHECK_EQ(f.generation(), 0ull);
    // sector address can be a byte write too (the command byte in the low lane)
    unlock(f, 0x80); f.write(A1, 1, 0xAA); f.write(A2 + 1, 1, 0x55); f.write(0x30000 + 1, 1, 0x30);
    CHECK(f.busy()); CHECK_EQ(f.stats().sector_erases, 1ull);
}

static void t_persist() {
    std::printf("host files\n");
    const std::string dir = std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp";
    const std::string p = dir + "/rs7000_persist_test.bin";
    std::remove(p.c_str()); std::remove((p + ".tmp").c_str());
    std::vector<uint8_t> out;
    size_t found = 0;
    CHECK(load_exact(p, 16, &out) == LoadResult::Missing);
    auto data = pattern(16);
    std::string err;
    CHECK(save_atomic(p, data, &err));
    CHECK(load_exact(p, 16, &out, &found) == LoadResult::Loaded);
    CHECK(out == data);
    CHECK(load_exact(p, 32, &out, &found) == LoadResult::WrongSize);
    CHECK_EQ(found, size_t(16));
    CHECK(std::fopen((p + ".tmp").c_str(), "rb") == nullptr);        // no temp file left
    auto data2 = pattern(16); data2[3] ^= 0xFF;
    CHECK(save_atomic(p, data2));                                     // replace an existing file
    CHECK(load_exact(p, 16, &out) == LoadResult::Loaded && out == data2);
    CHECK(!save_atomic(dir + "/no_such_dir_xyz/f.bin", data, &err));
    CHECK(!err.empty());
    // empty file
    CHECK(save_atomic(p, {}));
    CHECK(load_exact(p, 16, &out, &found) == LoadResult::WrongSize && found == 0);

    Tracker t;
    t.set_saved(data);
    CHECK(!t.differs(data));
    CHECK(!t.save_if_changed(p, data));                                // unchanged: nothing written
    CHECK(load_exact(p, 16, &out) == LoadResult::WrongSize);           // still the empty file from above
    CHECK(t.save_if_changed(p, data2));
    CHECK(load_exact(p, 16, &out) == LoadResult::Loaded && out == data2);
    CHECK(!t.save_if_changed(p, data2));
    CHECK(!t.save_if_changed(dir + "/no_such_dir_xyz/f.bin", data));   // failure leaves the tracker alone
    CHECK(t.differs(data));
    std::remove(p.c_str());

    // the full round trip: program, save, reload into a fresh chip
    Flash a; a.load(pattern(0x200000));
    sector_erase(a, 0x50000); poll_done(a, 0x50000, 0x80);
    program(a, 0x50010, 0xBEEF); poll_done(a, 0x50010, 0x80 & 0xBEEF);
    const std::string fp = dir + "/rs7000_flash_test.bin";
    CHECK(save_atomic(fp, a.data()));
    std::vector<uint8_t> back;
    CHECK(load_exact(fp, 0x200000, &back) == LoadResult::Loaded);
    Flash b; b.load(back);
    CHECK(b.read(0x50010, 2) == 0xBEEFu && b.data() == a.data() && b.generation() == 0);
    std::remove(fp.c_str());
}

int main() {
    t_geometry(); t_read(); t_autoselect(); t_program(); t_erase(); t_sequences(); t_persist();
    std::printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
