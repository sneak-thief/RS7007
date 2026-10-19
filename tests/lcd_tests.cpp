// Self-contained tests: no framework.  Expected pixels are computed here
// independently of the renderer.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "rs7000lcd/demo_scene.hpp"
#include "rs7000lcd/png_writer.hpp"
#include "rs7000lcd/trace.hpp"

using namespace rs7000lcd;
using namespace rs7000lcd::demo;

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

struct Test { const char* name; std::function<void()> fn; };

// ---- helpers -------------------------------------------------------------
static int panel_on_count(const VirtualLcd& p) {
    int n = 0;
    for (uint8_t v : p.on_bitmap()) n += v;
    return n;
}

// Independent text model: pixel of a glyph cell.
static bool glyph_px(char ch, int cx, int cy) {   // cx 0..5, cy 0..7
    auto g = cg_bytes(ch);
    return cx < 6 && cy < 8 && ((g[cy] >> (7 - cx)) & 1);
}

static void init_with_font(Rs7000Lcd& l) {
    firmware_init(l);
    upload_font(l);
}

// ---- tests ---------------------------------------------------------------
static void t_golden_init() {
    Rs7000Lcd a, b;
    for (auto& v : a.controller().vram()) v = 0xA5;     // prove the clear really clears
    std::string e = replay_trace_file(a, std::string(DATA_DIR) + "/rs7000_init.trace");
    CHECK(e.empty());
    if (!e.empty()) std::printf("  %s\n", e.c_str());
    firmware_init(b);
    const auto& s = a.controller().state();
    CHECK(s.initialised);
    CHECK_EQ(s.fx, 6); CHECK_EQ(s.fy, 8); CHECK_EQ(s.cr, 41); CHECK_EQ(s.tcr, 100); CHECK_EQ(s.lf, 64);
    CHECK_EQ(s.ap, 40);
    CHECK_EQ(s.m0, 1); CHECK_EQ(s.m1, 0); CHECK_EQ(s.m2, 0); CHECK(!s.ws); CHECK(s.iv);
    CHECK_EQ(s.sad1, 0x0A00); CHECK_EQ(s.sad2, 0x0000); CHECK_EQ(s.sl1, 65); CHECK_EQ(s.sl2, 65);
    CHECK_EQ(s.sag, 0xF000);
    CHECK_EQ(s.hdot, 0);
    CHECK(s.mx == MX_XOR); CHECK(!s.dm1); CHECK(!s.dm2); CHECK(!s.ov);
    CHECK(s.display_on); CHECK_EQ(s.fc, 0); CHECK_EQ(s.fp1, 1); CHECK_EQ(s.fp2, 1); CHECK_EQ(s.fp3, 0);
    CHECK_EQ(s.crx, 5); CHECK_EQ(s.cry, 7); CHECK(s.cm);
    CHECK_EQ(s.csr, 0x8000);
    bool zero = true;
    for (uint8_t v : a.controller().vram()) zero &= (v == 0);
    CHECK(zero);
    // trace file and hand-coded init agree
    const auto& t = b.controller().state();
    CHECK(std::memcmp(&s, &t, sizeof s) == 0 || (s.sad1 == t.sad1 && s.csr == t.csr && s.fp1 == t.fp1));
    CHECK(a.controller().vram() == b.controller().vram());
    double fps = 1e9 / a.controller().frame_period_ns();
    CHECK(fps > 69.3 && fps < 69.5);
    CHECK(a.controller().warnings().empty());
    CHECK_EQ(panel_on_count(a.refresh()), 0);   // blank after clear
}

static void t_bus_and_status() {
    Sed1335Config cfg; cfg.busy_ns = 1000;
    Rs7000Lcd l(cfg);
    CHECK_EQ(l.read16(0), 0);
    l.write16(2, CMD_SLEEP_IN);                 // any access
    CHECK_EQ(l.read16(0) & 0x40, 0x40);
    l.tick(999); CHECK_EQ(l.read16(0) & 0x40, 0x40);
    l.tick(1);   CHECK_EQ(l.read16(0) & 0x40, 0);
    // byte lanes: even address never reaches the controller
    Rs7000Lcd m;
    m.write8(0, 0x40); m.write8(2, 0x40);       // dropped
    m.write8(3, CMD_CSRW);                      // reaches the command port
    m.write8(1, 0x34); m.write8(1, 0x12);
    m.write8(3, CMD_CSRR);
    CHECK_EQ(m.read8(3), 0x34); CHECK_EQ(m.read8(3), 0x12);
    CHECK_EQ(m.read8(2), 0);
}

static void t_cursor_memory() {
    Rs7000Lcd l; firmware_init(l);
    auto& c = l.controller();
    csrw(l, 0x100); cmd(l, CMD_MWRITE); dat(l, 1); dat(l, 2); dat(l, 3);
    CHECK_EQ(c.vram_peek(0x100), 1); CHECK_EQ(c.vram_peek(0x102), 3); CHECK_EQ(c.state().csr, 0x103);
    csrw(l, 0x100); cmd(l, CMD_MREAD);
    CHECK_EQ(l.read16(2), 1); CHECK_EQ(l.read16(2), 2); CHECK_EQ(l.read16(2), 3);
    cmd(l, CMD_CSRDIR_L); csrw(l, 0x200); cmd(l, CMD_MWRITE); dat(l, 9); dat(l, 8);
    CHECK_EQ(c.vram_peek(0x200), 9); CHECK_EQ(c.vram_peek(0x1FF), 8);
    cmd(l, CMD_CSRDIR_D); csrw(l, 0x300); cmd(l, CMD_MWRITE); dat(l, 7); dat(l, 6);
    CHECK_EQ(c.vram_peek(0x300), 7); CHECK_EQ(c.vram_peek(0x300 + 40), 6);
    cmd(l, CMD_CSRDIR_U); csrw(l, 0x400); cmd(l, CMD_MWRITE); dat(l, 5); dat(l, 4);
    CHECK_EQ(c.vram_peek(0x400), 5); CHECK_EQ(c.vram_peek(0x400 - 40), 4);
    csrw(l, 0xBEEF); cmd(l, CMD_CSRR);
    CHECK_EQ(l.read16(2), 0xEF); CHECK_EQ(l.read16(2), 0xBE);
    // VA15 is not wired: addresses alias at 32 KB
    cmd(l, CMD_CSRDIR_R); csrw(l, 0x8010); cmd(l, CMD_MWRITE); dat(l, 0x77);
    CHECK_EQ(c.vram_peek(0x0010), 0x77);
}

static void t_text_cg() {
    Rs7000Lcd l; init_with_font(l);
    put_text(l, 0, 0, "A");
    put_text(l, 39, 7, "Z");
    const auto& p = l.refresh();
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 6; ++x) {
            CHECK_EQ(p.on(x, y), glyph_px('A', x, y));
            CHECK_EQ(p.on(234 + x, 56 + y), glyph_px('Z', x, y));
        }
    CHECK(l.controller().render().width == 246);       // 41 cells, last one clipped by the panel
    // glyph address is SAG + code*8 + line, seen through VA15-less RAM at 0x7000
    CHECK_EQ(l.controller().vram_peek(uint16_t(kCgVram + 'A' * 8)), cg_bytes('A')[0]);
    // The 41st cell of text row 0 reads SAD1+40, which is also cell 0 of row 1 (AP = 40),
    // so it shows that character.  It lies beyond the 240-px panel and must be clipped.
    put_text(l, 0, 1, "A");
    l.refresh();
    const Frame f = l.controller().render();
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 6; ++x) CHECK_EQ(int(f.at(240 + x, y)), int(glyph_px('A', x, y)));
    int nA = 0, nZ = 0;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 6; ++x) { nA += glyph_px('A', x, y); nZ += glyph_px('Z', x, y); }
    CHECK_EQ(panel_on_count(l.panel()), 2 * nA + nZ);   // A (0,0), A (row 1), Z; nothing from cell 41
}

static void t_graphics_layer() {
    Rs7000Lcd l; firmware_init(l);
    GfxBuffer g;
    g.rect(0, 0, 239, 63); g.plot(5, 5); g.plot(6, 5); g.plot(11, 31); g.hline(100, 130, 20);
    flush_gfx(l, g);
    const auto& p = l.refresh();
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 240; ++x) {
            if (p.on(x, y) != g.get(x, y)) { CHECK(false); std::printf("  at %d,%d\n", x, y); y = 64; break; }
        }
    CHECK(l.controller().render().width == 246);
    // only the top six bits of each byte are displayed (FX=6)
    l.controller().vram_poke(0, 0x03);
    l.refresh();
    for (int x = 0; x < 6; ++x) CHECK_EQ(int(l.panel().on(x, 0)), 0);
    l.controller().vram_poke(0, 0x84);                    // bits 7 and 2 -> pixels 0 and 5
    l.refresh();
    for (int x = 0; x < 6; ++x) CHECK_EQ(int(l.panel().on(x, 0)), (x == 0 || x == 5) ? 1 : 0);
}

static void t_demo_scene_matches_model() {
    Rs7000Lcd l;
    GfxBuffer g = build_demo(l);
    const auto& p = l.refresh();
    struct T { int col, row; const char* s; } texts[] = {
        {2, 1, "RS7000 LCD TEST"}, {2, 2, "SED1335 240X64"}, {2, 3, "TEXT XOR GFX >>>"}, {2, 4, "0123456789 ABCDE"}};
    int bad = 0, holes = 0;
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 240; ++x) {
            bool t = false;
            for (auto& s : texts) {
                int cx = x / 6 - s.col, cy = y / 8 - s.row;
                if (cy == 0 && cx >= 0 && cx < (int)std::strlen(s.s)) t = glyph_px(s.s[cx], x % 6, y % 8);
            }
            bool exp = g.get(x, y) ^ t;
            if (g.get(x, y) && t) ++holes;
            if (bool(p.on(x, y)) != exp) ++bad;
        }
    CHECK_EQ(bad, 0);
    CHECK(holes > 20);          // the XOR actually punched holes in the filled bar
    CHECK(panel_on_count(p) > 500);
}

static void t_overlay_modes() {
    // pixel (0,0): glyph 'A' has top row ".###." -> x=0 off, x=1 on.  Gfx: x=0 on, x=1 on.
    struct M { uint8_t ovlay; int p0; int p1; } cases[] = {
        {0x00, 1, 1},   // OR : (0|1, 1|1)
        {0x01, 1, 0},   // XOR: (0^1, 1^1)
        {0x02, 0, 1},   // AND: (0&1, 1&1)
        {0x03, 1, 1},   // priority-OR behaves as OR on a mono panel
    };
    for (auto& c : cases) {
        Rs7000Lcd l; init_with_font(l);
        GfxBuffer g; g.plot(0, 0); g.plot(1, 0); flush_gfx(l, g);
        put_text(l, 0, 0, "A");
        cmd(l, CMD_OVLAY); dat(l, c.ovlay);
        const auto& p = l.refresh();
        CHECK_EQ(int(p.on(0, 0)), c.p0);
        CHECK_EQ(int(p.on(1, 0)), c.p1);
    }
}

static void t_display_flags() {
    Rs7000Lcd l; init_with_font(l);
    GfxBuffer g; g.plot(30, 30); flush_gfx(l, g);
    put_text(l, 0, 0, "A");
    CHECK(panel_on_count(l.refresh()) > 0);
    cmd(l, CMD_DISP_OFF);                                // bare OFF keeps the latched flags
    CHECK_EQ(panel_on_count(l.refresh()), 0);
    cmd(l, CMD_DISP_ON);
    CHECK(panel_on_count(l.refresh()) > 0);
    cmd(l, CMD_DISP_ON); dat(l, 0x04);                   // FP1 on, FP2 (graphics) off
    CHECK_EQ(int(l.refresh().on(30, 30)), 0);
    CHECK_EQ(int(l.panel().on(1, 0)), 1);
    cmd(l, CMD_DISP_ON); dat(l, 0x10);                   // only graphics
    CHECK_EQ(int(l.refresh().on(30, 30)), 1);
    CHECK_EQ(int(l.panel().on(1, 0)), 0);
    cmd(l, CMD_SLEEP_IN);
    CHECK_EQ(panel_on_count(l.refresh()), 0);
}

static void t_hdot_scroll() {
    Rs7000Lcd l; firmware_init(l);
    GfxBuffer g; g.plot(10, 4); g.plot(0, 6); flush_gfx(l, g);
    cmd(l, CMD_HDOT_SCR); dat(l, 2);
    const auto& p = l.refresh();
    CHECK_EQ(int(p.on(8, 4)), 1); CHECK_EQ(int(p.on(10, 4)), 0);
    CHECK_EQ(int(p.on(0, 6)), 0);                         // scrolled off the left edge
    CHECK_EQ(int(p.on(238, 6)), 0);
}

static void t_flashing_and_cursor() {
    Rs7000Lcd l; init_with_font(l);
    put_text(l, 0, 0, "A");
    cmd(l, CMD_DISP_ON); dat(l, 0x18);                  // FP1 = 10 (flash fFR/32)
    CHECK(l.refresh().on(1, 0));                          // frame 0: on phase
    const double per = l.controller().frame_period_ns();
    l.tick(uint64_t(per * 16 + 1000));                    // 16 frames later: off phase
    CHECK_EQ(l.controller().frame_count(), 16u);
    CHECK(!l.refresh().on(1, 0));
    l.tick(uint64_t(per * 16));
    CHECK(l.refresh().on(1, 0));

    // fFR/4 flash toggles every 2 frames
    Rs7000Lcd m; init_with_font(m);
    put_text(m, 0, 0, "A");
    cmd(m, CMD_DISP_ON); dat(m, 0x14 | 0x0C);
    CHECK(m.refresh().on(1, 0));
    m.tick(uint64_t(m.controller().frame_period_ns() * 2 + 1000));
    CHECK(!m.refresh().on(1, 0));

    // block cursor: CSRFORM 04 86 -> 5 wide, 7 lines, drawn over the cell at CSR
    Rs7000Lcd c; firmware_init(c);
    csrw(c, uint16_t(kSad1 + 3));
    cmd(c, CMD_DISP_ON); dat(c, 0x15);                    // FC = 01 (solid)
    const auto& p = c.refresh();
    for (int y = 0; y < 8; ++y)
        for (int x = 15; x < 24; ++x)
            CHECK_EQ(int(p.on(x, y)), (x >= 18 && x < 23 && y < 7) ? 1 : 0);
    // underscore cursor (CM=0): one line at CRY
    cmd(c, CMD_CSRFORM); dat(c, 0x04); dat(c, 0x06);
    const auto& q = c.refresh();
    for (int y = 0; y < 8; ++y) CHECK_EQ(int(q.on(19, y)), y == 6 ? 1 : 0);
}

static void t_png_writer() {
    const int W = 7, H = 5;
    std::vector<uint8_t> rgb(W * H * 3);
    for (size_t i = 0; i < rgb.size(); ++i) rgb[i] = uint8_t(i * 7);
    auto png = encode_png_rgb(W, H, rgb.data());
    const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    CHECK(png.size() > 8 && std::memcmp(png.data(), sig, 8) == 0);
    size_t pos = 8; bool sawIHDR = false, sawIEND = false; std::vector<uint8_t> idat;
    while (pos + 12 <= png.size()) {
        uint32_t len = (png[pos] << 24) | (png[pos + 1] << 16) | (png[pos + 2] << 8) | png[pos + 3];
        std::string type((const char*)&png[pos + 4], 4);
        uint32_t crc = crc32_ieee(&png[pos + 4], 4 + len);
        uint32_t stored = (png[pos + 8 + len] << 24) | (png[pos + 9 + len] << 16) | (png[pos + 10 + len] << 8) | png[pos + 11 + len];
        CHECK_EQ(crc, stored);
        if (type == "IHDR") {
            sawIHDR = true;
            CHECK_EQ(int(png[pos + 11]), W); CHECK_EQ(int(png[pos + 15]), H); CHECK_EQ(int(png[pos + 17]), 2);
        }
        if (type == "IDAT") idat.insert(idat.end(), png.begin() + pos + 8, png.begin() + pos + 8 + len);
        if (type == "IEND") sawIEND = true;
        pos += 12 + len;
    }
    CHECK(sawIHDR && sawIEND);
    // inflate the stored blocks and compare
    std::vector<uint8_t> raw; size_t i = 2;
    while (i + 5 <= idat.size() - 4) {
        bool last = idat[i] & 1; size_t n = idat[i + 1] | (idat[i + 2] << 8);
        raw.insert(raw.end(), idat.begin() + i + 5, idat.begin() + i + 5 + n);
        i += 5 + n; if (last) break;
    }
    CHECK_EQ(raw.size(), size_t(H * (W * 3 + 1)));
    bool same = true;
    for (int y = 0; y < H; ++y) same &= raw[y * (W * 3 + 1)] == 0 && std::memcmp(&raw[y * (W * 3 + 1) + 1], &rgb[y * W * 3], W * 3) == 0;
    CHECK(same);
    CHECK_EQ(crc32_ieee((const uint8_t*)"123456789", 9), 0xCBF43926u);
    CHECK_EQ(adler32((const uint8_t*)"Wikipedia", 9), 0x11E60398u);
}

static void t_trace_errors_and_warnings() {
    Rs7000Lcd l;
    CHECK(replay_trace_text(l, "C 40\nX 1\n").find("line 2") == 0);
    CHECK(!replay_trace_text(l, "D zz\n").empty());
    CHECK(replay_trace_text(l, "# only a comment\n\n").empty());
    Rs7000Lcd m;
    replay_trace_text(m, "C 40\nD 30 85 07 28 63 3F 28 00\nC 59\nD 14\n");   // M0 = 0
    CHECK(!m.controller().warnings().empty());
    CHECK_EQ(m.controller().render().width, 246);
    m.controller().render();
    CHECK_EQ(panel_on_count(m.refresh()), 0);
}

// The LCD traffic the real OS (V1.22, run on the SH-3 interpreter by rs7000_boot) produces up to
// the "Factory Set!" screen, replayed into the controller.
static void t_firmware_boot_trace() {
    Rs7000Lcd l;
    std::string e = replay_trace_file(l, std::string(DATA_DIR) + "/rs7000_boot.trace");
    CHECK(e.empty());
    const auto& p = l.refresh();
    CHECK(l.controller().warnings().empty());
    CHECK_EQ(panel_on_count(p), 6082);                       // reference render, checked by eye
    auto row = [&](int y) { int n = 0; for (int x = 0; x < 240; ++x) n += p.on(x, y); return n; };
    int band = 0, gap = 0;
    for (int y = 0; y < 32; ++y) band += row(y);              // logo banner, inverse video, rows 0..31
    for (int y = 32; y < 40; ++y) gap += row(y);
    CHECK(band > 5000);
    CHECK_EQ(gap, 0);
    CHECK_EQ(row(40), 226);                                   // message box: top and bottom rule
    CHECK_EQ(row(56), 226);
    CHECK_EQ(row(41), 2);                                     // ... and just the two side edges between
}

int main() {
    Test tests[] = {
        {"firmware boot trace", t_firmware_boot_trace},
        {"golden init", t_golden_init}, {"bus & status", t_bus_and_status}, {"cursor memory", t_cursor_memory},
        {"text / external CG", t_text_cg}, {"graphics layer", t_graphics_layer},
        {"demo scene vs model", t_demo_scene_matches_model}, {"overlay modes", t_overlay_modes},
        {"display flags", t_display_flags}, {"hdot scroll", t_hdot_scroll},
        {"flashing & cursor", t_flashing_and_cursor}, {"png writer", t_png_writer},
        {"trace / warnings", t_trace_errors_and_warnings},
    };
    for (auto& t : tests) {
        int before = g_fail;
        t.fn();
        std::printf("[%s] %s\n", g_fail == before ? " ok " : "FAIL", t.name);
    }
    std::printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
