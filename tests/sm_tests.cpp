// Tests for the SmartMedia card stack: geometry, SSFDC, ECC, FAT, host bridge,
// NAND chip (driven pin by pin like a driver would) and the bus glue.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>

#include "rs7000sm/host_card.hpp"
#include "rs7000sm/nand_chip.hpp"

using namespace rs7000sm;
namespace fs = std::filesystem;

static int g_fail = 0, g_checks = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        ++g_checks;                                                                 \
        if (!(cond)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)
#define CHECK_EQ(a, b)                                                              \
    do {                                                                            \
        ++g_checks;                                                                 \
        auto va = (a); auto vb = (b);                                               \
        if (!(va == vb)) { ++g_fail; std::printf("  FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, (long long)va, (long long)vb); } \
    } while (0)

static std::mt19937 rng(1234);
static std::vector<uint8_t> random_bytes(size_t n) {
    std::vector<uint8_t> v(n);
    for (auto& b : v) b = uint8_t(rng());
    return v;
}

static fs::path scratch(const char* name) {
    fs::path p = fs::current_path() / "sm_test_tmp" / name;
    fs::remove_all(p);
    fs::create_directories(p);
    return p;
}
static void put(const fs::path& p, const std::vector<uint8_t>& d) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f.write((const char*)d.data(), std::streamsize(d.size()));
}
static std::vector<uint8_t> slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

static void t_geometry_and_addr() {
    Geometry g;
    CHECK(geometry_for_mb(16, &g));
    CHECK_EQ(g.image_bytes(), 1024ull * 32 * 528);
    CHECK_EQ(g.logical_sectors(), 1000u * 32);
    CHECK_EQ(g.addr_cycles, 3);
    Geometry g2;
    CHECK(geometry_for_image_size(g.image_bytes(), &g2) && g2.mb == 16 && g2.device == 0x73);
    CHECK(geometry_for_mb(32, &g) && g.addr_cycles == 3 && g.zones == 2);
    CHECK(geometry_for_mb(64, &g) && g.addr_cycles == 4 && g.zones == 4);   // the OS's "large device" flag
    CHECK(geometry_for_mb(128, &g) && g.addr_cycles == 4 && g.zones == 8);
    CHECK(geometry_for_mb(1, &g) && g.page == 256 && g.spare == 8 && g.sector_pages() == 2);
    CHECK(!geometry_for_mb(3, &g));
    CHECK(geometry_for_id(0x75, &g) && g.mb == 32);

    for (uint32_t l = 0; l < 1000; ++l) {
        uint32_t back = 99999;
        const uint16_t f = encode_block_addr(l);
        CHECK((f & 0xF000) == 0x1000);
        if (!decode_block_addr(f, &back) || back != l) { CHECK(false); break; }
        CHECK(!decode_block_addr(uint16_t(f ^ 1), &back));        // parity catches a single bit flip
    }
    uint32_t x;
    CHECK(!decode_block_addr(0xFFFF, &x));                         // erased
    CHECK(!decode_block_addr(0x2000, &x));                         // wrong tag
    CHECK_EQ(encode_block_addr(0), 0x1001);                    // 0x1000 has one set bit -> parity bit set
    CHECK_EQ(encode_block_addr(1), 0x1002);                    // 0x1002 already has even parity
}

static void t_ecc() {
    uint8_t buf[256], e[3];
    std::memset(buf, 0xFF, 256); ecc256(buf, e);
    CHECK(e[0] == 0xFF && e[1] == 0xFF && e[2] == 0xFF);           // erased page has erased ECC
    std::memset(buf, 0x00, 256); ecc256(buf, e);
    CHECK(e[0] == 0xFF && e[1] == 0xFF && e[2] == 0xFF);
    auto d = random_bytes(256);
    uint8_t good[3];
    ecc256(d.data(), good);
    int corrected = 0;
    for (int byte = 0; byte < 256; byte += 7)
        for (int bit = 0; bit < 8; ++bit) {
            auto bad = d;
            bad[byte] ^= uint8_t(1 << bit);
            uint8_t calc[3];
            ecc256(bad.data(), calc);
            if (ecc256_correct(bad.data(), good, calc) == 1 && bad == d) ++corrected;
        }
    CHECK_EQ(corrected, 37 * 8);
    // an error in the stored ECC itself
    auto copy = d;
    uint8_t flipped[3] = {uint8_t(good[0] ^ 0x04), good[1], good[2]};
    CHECK_EQ(ecc256_correct(copy.data(), flipped, good), 2);
    CHECK(copy == d);
    // two data errors are not correctable
    auto two = d;
    two[3] ^= 1; two[200] ^= 0x10;
    uint8_t calc2[3];
    ecc256(two.data(), calc2);
    CHECK_EQ(ecc256_correct(two.data(), good, calc2), -1);
}

static void t_fat_basic() {
    for (Layout layout : {Layout::Flat, Layout::Mbr}) {
        SectorImage img(32000);
        std::string err;
        CHECK(FatVolume::format(img, layout, "TEST", &err));
        FatVolume v;
        CHECK(v.open(img, &err));
        CHECK(v.is_fat16());
        CHECK_EQ(v.partition_start(), layout == Layout::Mbr ? 32u : 0u);
        auto a = random_bytes(5000), b = random_bytes(100000);
        CHECK(v.mkdir("SONG", 1700000000, &err));
        CHECK(v.mkdir("SONG/SUB", 1700000000, &err));
        CHECK(v.write_file("SONG/A.R2S", a, 1700000000, &err));
        CHECK(v.write_file("big.bin", b, 1700000000, &err));         // lower-case lookup and store
        CHECK(v.write_file("EMPTY.TXT", {}, 1700000000, &err));
        std::vector<uint8_t> out;
        CHECK(v.read_file("song/a.r2s", &out, &err) && out == a);
        CHECK(v.read_file("BIG.BIN", &out, &err) && out == b);
        CHECK(v.read_file("EMPTY.TXT", &out, &err) && out.empty());
        // overwrite with a different size frees the old chain
        const uint32_t before = v.free_clusters();
        CHECK(v.write_file("BIG.BIN", random_bytes(10), 1700000001, &err));
        CHECK(v.free_clusters() > before);
        // reopen from the raw sectors
        FatVolume v2;
        CHECK(v2.open(img, &err));
        std::vector<FatEntry> es;
        CHECK(v2.list("", &es, &err));
        CHECK_EQ(es.size(), 3u);
        CHECK(v2.list("SONG", &es, &err) && es.size() == 2);
        FatEntry fe;
        CHECK(v2.exists("SONG/SUB", &fe) && fe.dir);
        CHECK(v2.exists("EMPTY.TXT", &fe) && fe.size == 0 && fe.mtime == 1700000000 / 2 * 2);
        CHECK(v2.remove("SONG", &err));
        CHECK(!v2.exists("SONG/A.R2S"));
        CHECK(v2.free_clusters() == v2.total_clusters() - 1);       // only BIG.BIN's single cluster is left
    }
}

static void t_fat_limits() {
    SectorImage img(32000);
    std::string err;
    CHECK(FatVolume::format(img, Layout::Flat, "T", &err));
    FatVolume v;
    CHECK(v.open(img, &err));
    CHECK(v.mkdir("D", 0, &err));
    for (int i = 0; i < 300; ++i) {                                  // directory grows over several clusters
        char n[32]; std::snprintf(n, sizeof n, "D/F%04d.DAT", i);
        const bool ok = v.write_file(n, random_bytes(10 + i), 0, &err);
        CHECK(ok);
        if (!ok) break;
    }
    std::vector<FatEntry> es;
    CHECK(v.list("D", &es, &err) && es.size() == 300);
    std::vector<uint8_t> out;
    CHECK(v.read_file("D/F0299.DAT", &out, &err) && out.size() == 309);
    // card full
    CHECK(!v.write_file("HUGE", std::vector<uint8_t>(40u << 20, 1), 0, &err) && err.find("full") != std::string::npos);
    // FAT12 small volume
    SectorImage small(2000);
    CHECK(FatVolume::format(small, Layout::Flat, "S", &err));
    FatVolume s;
    CHECK(s.open(small, &err) && !s.is_fat16());
    auto d = random_bytes(300000);
    CHECK(s.write_file("X.BIN", d, 0, &err));
    CHECK(s.read_file("X.BIN", &out, &err) && out == d);
    // names
    CHECK(FatVolume::short_name("song1.r2s", {}) == std::string("SONG1.R2S"));
    CHECK(FatVolume::short_name("A very long name.wavefile", {}) == std::string("AVERYL~1.WAV"));
    CHECK(FatVolume::short_name("A very long name.wavefile", {"AVERYL~1.WAV"}) == std::string("AVERYL~2.WAV"));
}

static void t_ssfdc_roundtrip() {
    Geometry g;
    CHECK(geometry_for_mb(16, &g));
    NandImage img(g);
    auto sectors = random_bytes(size_t(g.logical_sectors()) * 512);
    SsfdcCard card(img);
    card.build(sectors);
    std::vector<std::string> problems;
    CHECK_EQ(card.mount(&problems), size_t(1000));
    CHECK(problems.empty());
    CHECK_EQ(card.physical_block(0, 0), 1);                          // block 0 is the CIS block
    CHECK(card.read_all(false) == sectors);

    // spare layout of a data page
    const uint8_t* sp = img.page_spare(1 * g.ppb);
    CHECK_EQ(sp[SP_DATA_STATUS], 0xFF); CHECK_EQ(sp[SP_BLOCK_STATUS], 0xFF);
    CHECK(sp[6] == sp[11] && sp[7] == sp[12]);
    uint32_t lba;
    CHECK(decode_block_addr(uint16_t(sp[6] << 8 | sp[7]), &lba) && lba == 0);
    // the CIS block has no logical address
    CHECK(!decode_block_addr(uint16_t(img.page_spare(0)[6] << 8 | img.page_spare(0)[7]), &lba));
    // ... and the RS7000 OS's CIS test wants both address fields = 0x0000 (flash 0x140432) and the first ten bytes of the
    // CIS page to equal its own copy (flash 0x3942DC, checked at 0x13FA8C)
    {
        const uint8_t* sp0 = img.page_spare(0);
        CHECK(sp0[6] == 0 && sp0[7] == 0 && sp0[11] == 0 && sp0[12] == 0);
        const uint8_t want[10] = {0x01, 0x03, 0xD9, 0x01, 0xFF, 0x18, 0x02, 0xDF, 0x01, 0x20};
        CHECK(std::memcmp(img.page_data(0), want, 10) == 0);
    }

    // one flipped data bit is repaired by the ECC
    img.page_data(5 * g.ppb + 3)[100] ^= 0x20;
    size_t fixed = 0, bad = 0;
    CHECK(card.read_all(true, &fixed, &bad) == sectors);
    CHECK_EQ(fixed, size_t(1)); CHECK_EQ(bad, size_t(0));

    // first block address damaged -> the duplicate copy is used
    img.page_spare(7 * g.ppb)[6] ^= 0x01;
    NandImage copy = img;
    SsfdcCard c2(copy);
    CHECK_EQ(c2.mount(&problems), size_t(1000));

    // duplicate mapping is reported
    std::memcpy(copy.page_raw(900 * g.ppb), copy.page_raw(2 * g.ppb), g.raw_page());
    problems.clear();
    c2.mount(&problems);
    CHECK(!problems.empty());

    // multi-zone card and 256-byte pages
    for (int mb : {1, 32}) {
        Geometry gm;
        geometry_for_mb(mb, &gm);
        NandImage im(gm);
        auto sec = random_bytes(size_t(gm.logical_sectors()) * 512);
        SsfdcCard c(im);
        c.build(sec);
        CHECK_EQ(c.mount(), size_t(gm.logical_blocks()));
        CHECK(c.read_all(true) == sec);
    }
    // image file round trip, geometry recognised from size
    const fs::path f = scratch("img") / "c.smc";
    std::string err;
    CHECK(img.save(f.string(), &err));
    NandImage back{Geometry{}};
    CHECK(NandImage::load_new(f.string(), &back, &err));
    CHECK(back.geometry().mb == 16 && back.bytes() == img.bytes());
}

static void t_host_bridge() {
    const fs::path host = scratch("host_in");
    put(host / "SONG" / "DEMO1.R2S", random_bytes(70000));
    // A case-colliding directory is kept apart as SONG~1, never merged.  On a case-insensitive file system (Windows)
    // "song" IS "SONG", so there is no collision to test and the file simply sits in SONG.
    const bool ci = fs::exists(host / "sOnG");
    put(host / "song" / "other.r2s", random_bytes(1234));
    const fs::path other_on_card = ci ? fs::path("SONG") / "OTHER.R2S" : fs::path("SONG~1") / "OTHER.R2S";
    put(host / "SAMPLE" / "kick drum take 3.wav", random_bytes(200000));
    put(host / "SAMPLE" / "kick drum take 4.wav", random_bytes(100));
    put(host / "readme.txt", random_bytes(5));
    put(host / ".hidden", random_bytes(5));
    NandImage card{Geometry{}};
    ImportReport rep;
    std::string err;
    CHECK(build_card(host.string(), 16, Layout::Mbr, &card, &rep, &err));
    CHECK_EQ(rep.files, size_t(5));
    CHECK(rep.skipped.size() == 1);
    CHECK(rep.renamed.size() >= (ci ? 2u : 3u));

    const fs::path out = scratch("host_out");
    ExportReport er;
    CHECK(export_card(card, out.string(), {}, &er, &err));
    CHECK_EQ(er.written, size_t(5));
    CHECK(slurp(out / "SONG" / "DEMO1.R2S") == slurp(host / "SONG" / "DEMO1.R2S"));
    CHECK(slurp(out / other_on_card) == slurp(host / "song" / "other.r2s"));
    CHECK(slurp(out / "SAMPLE" / "KICKDR~1.WAV") == slurp(host / "SAMPLE" / "kick drum take 3.wav"));
    CHECK(slurp(out / "SAMPLE" / "KICKDR~2.WAV") == slurp(host / "SAMPLE" / "kick drum take 4.wav"));
    CHECK(!fs::exists(out / ".hidden"));

    // exporting back into the source folder updates the existing spellings and does not duplicate
    ExportReport er2;
    CHECK(export_card(card, host.string(), {}, &er2, &err));
    CHECK_EQ(er2.written, size_t(0)); CHECK_EQ(er2.unchanged, size_t(5));
    CHECK(fs::exists(host / "readme.txt") && (ci || !fs::exists(host / "README.TXT")));
    if (ci) { bool lower_kept = false; for (auto& e : fs::directory_iterator(host)) lower_kept |= e.path().filename() == "readme.txt"; CHECK(lower_kept); }
    CHECK(fs::exists(host / "SAMPLE" / "kick drum take 3.wav"));

    // change a file on the card, delete another: export updates / prunes
    SectorImage sec; FatVolume vol; std::vector<std::string> notes;
    CHECK(open_volume(card, &sec, &vol, &notes, &err));
    CHECK(vol.write_file("README.TXT", {'h', 'i'}, 0, &err));
    CHECK(vol.remove(other_on_card.generic_string(), &err));
    SsfdcCard(card).build(sec.data);
    ExportReport er3;
    ExportOptions po; po.prune = true;
    CHECK(export_card(card, host.string(), po, &er3, &err));
    CHECK_EQ(er3.written, size_t(1)); CHECK_EQ(er3.pruned, size_t(1));
    CHECK(slurp(host / "readme.txt") == std::vector<uint8_t>({'h', 'i'}));
    CHECK(!fs::exists(host / "song" / "other.r2s"));
    CHECK(!fs::exists(host / ".hidden") == false);                     // hidden files are never touched

    // errors
    CHECK(!build_card("/nonexistent-dir-xyz", 16, Layout::Mbr, &card, nullptr, &err));
    CHECK(!build_card(host.string(), 3, Layout::Mbr, &card, nullptr, &err));
    NandImage blank(card.geometry());
    CHECK(!export_card(blank, out.string(), {}, nullptr, &err));        // blank card has nothing to mount
    // a folder that does not fit
    const fs::path big = scratch("host_big");
    put(big / "huge.bin", random_bytes(3u << 20));
    CHECK(!build_card(big.string(), 1, Layout::Flat, &card, nullptr, &err));
}

// ---- NAND chip, driven the way the OS drives it ---------------------------

struct Pins {
    NandChip& c;
    void ctrl(uint8_t v) { c.write_ctrl(v); }
    void cmd(uint8_t b) { ctrl(0x09); c.data_write(b); ctrl(0x02); }
    void addr(uint8_t b) { ctrl(0x05); c.data_write(b); ctrl(0x02); }
    void wr(uint8_t b) { ctrl(0x01); c.data_write(b); ctrl(0x02); }
    uint8_t rd() { ctrl(0x01); uint8_t v = c.data_read(); ctrl(0x02); return v; }
    void wait() { for (int i = 0; i < 100 && (c.pcdr_bits() & 4); ++i) c.tick(100000); }
    void page_addr(const Geometry& g, uint32_t page, uint8_t col) {
        addr(col); addr(uint8_t(page)); addr(uint8_t(page >> 8));
        if (g.addr_cycles == 4) addr(uint8_t(page >> 16));
    }
};

static void t_nand_chip() {
    Geometry g;
    geometry_for_mb(16, &g);
    NandImage img(g);
    SsfdcCard card(img);
    auto sectors = random_bytes(size_t(g.logical_sectors()) * 512);
    card.build(sectors);
    NandChip chip;
    Pins p{chip};
    CHECK_EQ(chip.pcdr_bits(), 0);                                  // no card
    chip.insert(&img);
    CHECK_EQ(chip.pcdr_bits() & 0x0F, 0x0A);                        // card present (bits 1 and 3), ready

    // reset + status
    p.cmd(0xFF);
    CHECK(chip.pcdr_bits() & 4);                                    // busy after reset
    p.wait();
    CHECK(!(chip.pcdr_bits() & 4));
    p.cmd(0x70);
    CHECK_EQ(p.rd(), 0xC0);                                         // ready, not protected, pass

    // read ID
    p.cmd(0x90); p.addr(0x00);
    CHECK_EQ(p.rd(), 0xEC); CHECK_EQ(p.rd(), 0x73);

    // read a whole data page (command 0x00) and compare, then the spare area (0x50)
    const uint32_t phys_page = 3 * g.ppb + 5;                        // block 3, page 5
    p.cmd(0x00); p.page_addr(g, phys_page, 0);
    CHECK(chip.pcdr_bits() & 4); p.wait();
    bool same = true;
    for (uint32_t i = 0; i < g.page; ++i) same &= p.rd() == img.page_data(phys_page)[i];
    CHECK(same);
    for (uint32_t i = 0; i < g.spare; ++i) same &= p.rd() == img.page_spare(phys_page)[i];   // pointer runs on into the spare
    CHECK(same);
    p.cmd(0x50); p.page_addr(g, phys_page, 0); p.wait();
    for (uint32_t i = 0; i < g.spare; ++i) same &= p.rd() == img.page_spare(phys_page)[i];
    CHECK(same);
    p.cmd(0x01); p.page_addr(g, phys_page, 4); p.wait();             // second half, column 4
    CHECK_EQ(p.rd(), img.page_data(phys_page)[256 + 4]);

    // SSFDC read through the pins: logical sector 2 of the card equals the original data
    uint8_t spare[16];
    const uint32_t sector = 77;
    const uint32_t lb = sector / g.sectors_per_block();
    p.cmd(0x50); p.page_addr(g, (1 + lb) * g.ppb, 0); p.wait();
    for (auto& b : spare) b = p.rd();
    uint32_t lba;
    CHECK(decode_block_addr(uint16_t(spare[6] << 8 | spare[7]), &lba) && lba == lb);
    p.cmd(0x00); p.page_addr(g, (1 + lb) * g.ppb + sector % g.sectors_per_block(), 0); p.wait();
    std::vector<uint8_t> got(512);
    for (auto& b : got) b = p.rd();
    CHECK(std::memcmp(got.data(), &sectors[size_t(sector) * 512], 512) == 0);

    // CE high: bus cycles are ignored
    p.ctrl(0x02);
    chip.data_write(0xFF);                                          // would be a command if selected? CLE is low -> ignored anyway
    CHECK_EQ(chip.data_read(), 0xFF);

    // erase a block, then program a page and read it back (AND semantics)
    const uint32_t blk = 1001;                                       // a free block in zone 0
    p.cmd(0x60); p.addr(uint8_t(blk * g.ppb)); p.addr(uint8_t((blk * g.ppb) >> 8)); p.cmd(0xD0); p.wait();
    p.cmd(0x70); CHECK_EQ(p.rd() & 1, 0);
    CHECK(img.page_raw(blk * g.ppb)[0] == 0xFF);
    auto data = random_bytes(512);
    uint8_t sp[16]; make_spare(g, data.data(), 7, sp);
    p.cmd(0x80); p.page_addr(g, blk * g.ppb, 0);
    for (auto b : data) p.wr(b);
    for (auto b : sp) p.wr(b);
    p.cmd(0x10);
    CHECK(chip.pcdr_bits() & 4); p.wait();
    p.cmd(0x70); CHECK_EQ(p.rd() & 1, 0);
    CHECK(std::memcmp(img.page_data(blk * g.ppb), data.data(), 512) == 0);
    CHECK(std::memcmp(img.page_spare(blk * g.ppb), sp, 16) == 0);
    CHECK(chip.dirty());
    CHECK_EQ(chip.stats().ecc_match, 1u); CHECK_EQ(chip.stats().ecc_mismatch, 0u);
    // programming the same page again can only clear bits
    p.cmd(0x80); p.page_addr(g, blk * g.ppb, 0);
    for (int i = 0; i < 4; ++i) p.wr(0x00);
    p.cmd(0x10); p.wait();
    CHECK(img.page_data(blk * g.ppb)[0] == 0 && img.page_data(blk * g.ppb)[4] == data[4]);
    // spare-only program (pointer C): block status byte
    p.cmd(0x50); p.cmd(0x80); p.page_addr(g, blk * g.ppb + 1, 5);
    p.wr(0x00); p.cmd(0x10); p.wait();
    CHECK_EQ(img.page_spare(blk * g.ppb + 1)[5], 0);

    // write protect: program and erase fail
    chip.set_write_protect(true);
    CHECK_EQ(chip.pcdr_bits() & 0x0F, 0x0A);                        // write protect is not on port C (it is bit 7 of the status byte)
    p.cmd(0x80); p.page_addr(g, blk * g.ppb + 2, 0); p.wr(0); p.cmd(0x10); p.wait();
    p.cmd(0x70); CHECK_EQ(p.rd() & 0x81, 0x01);                      // fail bit set, protect bit (bit 7) clear
    CHECK(img.page_data(blk * g.ppb + 2)[0] == 0xFF);
    CHECK(chip.stats().rejected >= 1);
    chip.set_write_protect(false);

    // unknown command is counted
    p.cmd(0x42);
    CHECK_EQ(chip.stats().bad_commands, 1u);
    chip.eject();
    CHECK_EQ(chip.pcdr_bits(), 0);
    CHECK_EQ(p.rd(), 0xFF);

    // 64 MB card uses four address cycles
    Geometry g64; geometry_for_mb(64, &g64);
    NandImage big(g64);
    NandChip c64; c64.insert(&big);
    Pins p64{c64};
    make_spare(g64, data.data(), 3, sp);
    memcpy(big.page_data(100000), data.data(), 512);
    p64.cmd(0x00); p64.page_addr(g64, 100000, 0); p64.wait();
    CHECK_EQ(p64.rd(), data[0]); CHECK_EQ(p64.rd(), data[1]);
}

static void t_bus_glue() {
    Geometry g;
    geometry_for_mb(16, &g);
    NandImage img(g);
    SsfdcCard(img).build(random_bytes(size_t(g.logical_sectors()) * 512));
    NandChip chip;
    chip.insert(&img);
    SmartMediaPorts ports(chip);
    rs7000lcd::Sh3Bus bus;
    attach_smartmedia(bus, ports);
    // the OS uses the uncached P2 aliases: data 0xB8080000, control 0xB80C0000, byte accesses
    auto cmd = [&](uint8_t c) { bus.write8(0xB80C0000, 0x09); bus.write8(0xB8080000, c); bus.write8(0xB80C0000, 0x02); };
    auto addr = [&](uint8_t a) { bus.write8(0xB80C0000, 0x05); bus.write8(0xB8080000, a); bus.write8(0xB80C0000, 0x02); };
    auto rd = [&]() { bus.write8(0xB80C0000, 0x01); uint8_t v = bus.read8(0xB8080000); bus.write8(0xB80C0000, 0x02); return v; };
    cmd(0x90); addr(0);
    CHECK_EQ(rd(), 0xEC); CHECK_EQ(rd(), 0x73);
    CHECK_EQ(bus.read8(0xB80C0000), 0xFF);                          // latch is write-only
    CHECK_EQ(bus.stats().unmapped_reads + bus.stats().unmapped_writes, 0u);
    // a halfword access to the 8-bit port is split into two byte cycles
    bus.write8(0xB80C0000, 0x09);
    bus.write16(0xB8080000, 0xFF70);                                  // command 0xFF then command 0x70
    bus.write8(0xB80C0000, 0x02);
    CHECK_EQ(chip.stats().resets, 1u);
}

int main() {
    struct T { const char* n; std::function<void()> f; } tests[] = {
        {"geometry & block address", t_geometry_and_addr}, {"ECC", t_ecc}, {"FAT basics", t_fat_basic},
        {"FAT limits & names", t_fat_limits}, {"SSFDC round trip", t_ssfdc_roundtrip},
        {"host folder bridge", t_host_bridge}, {"NAND chip, pin level", t_nand_chip}, {"bus glue", t_bus_glue},
    };
    for (auto& t : tests) {
        int before = g_fail;
        t.f();
        std::printf("[%s] %s\n", g_fail == before ? " ok " : "FAIL", t.n);
    }
    fs::remove_all(fs::current_path() / "sm_test_tmp");
    std::printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
