// Helpers that drive an Rs7000Lcd the way the OS does (init, CG upload, text
// and graphics writes through CSRW + MWRITE).  Used by the demo tool and tests.
// The 5x7 font below is original to this project, drawn as ASCII art.
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include "rs7000lcd/rs7000_lcd.hpp"

namespace rs7000lcd::demo {

constexpr uint16_t kSad1 = 0x0A00;   // text layer
constexpr uint16_t kSad2 = 0x0000;   // graphics layer
constexpr uint16_t kCgVram = 0x7000; // SAG 0xF000 seen through the 15-bit VRAM bus
constexpr int kCols = 40, kRows = 8, kGfxBytesPerLine = 40, kPanelW = 240, kPanelH = 64;

inline void cmd(Rs7000Lcd& l, uint8_t c) { l.write16(2, c); }
inline void dat(Rs7000Lcd& l, uint8_t d) { l.write16(0, d); }
inline void csrw(Rs7000Lcd& l, uint16_t a) { cmd(l, CMD_CSRW); dat(l, a & 0xFF); dat(l, a >> 8); }

// Same bytes, same order as the OS (flash 0x1019E6..0x101A78); see data/rs7000_init.trace.
inline void firmware_init(Rs7000Lcd& l) {
    cmd(l, CMD_SYSTEM_SET);
    for (uint8_t b : {0x31, 0x85, 0x07, 0x28, 0x63, 0x3F, 0x28, 0x00}) dat(l, b);
    cmd(l, CMD_SCROLL);
    for (uint8_t b : {0x00, 0x0A, 0x40, 0x00, 0x00, 0x40}) dat(l, b);
    cmd(l, CMD_CGRAM_ADR); dat(l, 0x00); dat(l, 0xF0);
    cmd(l, CMD_HDOT_SCR);  dat(l, 0x00);
    cmd(l, CMD_OVLAY);     dat(l, 0x01);
    cmd(l, CMD_DISP_OFF);  dat(l, 0x14);
    cmd(l, CMD_CSRFORM);   dat(l, 0x04); dat(l, 0x86);
    cmd(l, CMD_CSRDIR_R);
    csrw(l, 0);
    cmd(l, CMD_MREAD);
    csrw(l, 0);
    cmd(l, CMD_MWRITE);
    for (int i = 0; i < 0x8000; ++i) dat(l, 0x00);
    cmd(l, CMD_DISP_ON);
}

struct Glyph { char ch; std::array<const char*, 7> rows; };

inline const Glyph* glyphs(size_t* n) {
    static const Glyph g[] = {
        {'A', {".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"}},
        {'B', {"####.", "#...#", "#...#", "####.", "#...#", "#...#", "####."}},
        {'C', {".###.", "#...#", "#....", "#....", "#....", "#...#", ".###."}},
        {'D', {"####.", "#...#", "#...#", "#...#", "#...#", "#...#", "####."}},
        {'E', {"#####", "#....", "#....", "####.", "#....", "#....", "#####"}},
        {'F', {"#####", "#....", "#....", "####.", "#....", "#....", "#...."}},
        {'G', {".###.", "#...#", "#....", "#.###", "#...#", "#...#", ".###."}},
        {'H', {"#...#", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"}},
        {'I', {".###.", "..#..", "..#..", "..#..", "..#..", "..#..", ".###."}},
        {'J', {"..###", "...#.", "...#.", "...#.", "...#.", "#..#.", ".##.."}},
        {'K', {"#...#", "#..#.", "#.#..", "##...", "#.#..", "#..#.", "#...#"}},
        {'L', {"#....", "#....", "#....", "#....", "#....", "#....", "#####"}},
        {'M', {"#...#", "##.##", "#.#.#", "#.#.#", "#...#", "#...#", "#...#"}},
        {'N', {"#...#", "##..#", "#.#.#", "#..##", "#...#", "#...#", "#...#"}},
        {'O', {".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."}},
        {'P', {"####.", "#...#", "#...#", "####.", "#....", "#....", "#...."}},
        {'Q', {".###.", "#...#", "#...#", "#...#", "#.#.#", "#..#.", ".##.#"}},
        {'R', {"####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#"}},
        {'S', {".####", "#....", "#....", ".###.", "....#", "....#", "####."}},
        {'T', {"#####", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.."}},
        {'U', {"#...#", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."}},
        {'V', {"#...#", "#...#", "#...#", "#...#", "#...#", ".#.#.", "..#.."}},
        {'W', {"#...#", "#...#", "#...#", "#.#.#", "#.#.#", "##.##", "#...#"}},
        {'X', {"#...#", "#...#", ".#.#.", "..#..", ".#.#.", "#...#", "#...#"}},
        {'Y', {"#...#", "#...#", ".#.#.", "..#..", "..#..", "..#..", "..#.."}},
        {'Z', {"#####", "....#", "...#.", "..#..", ".#...", "#....", "#####"}},
        {'0', {".###.", "#...#", "#..##", "#.#.#", "##..#", "#...#", ".###."}},
        {'1', {"..#..", ".##..", "..#..", "..#..", "..#..", "..#..", ".###."}},
        {'2', {".###.", "#...#", "....#", "...#.", "..#..", ".#...", "#####"}},
        {'3', {"#####", "...#.", "..#..", "...#.", "....#", "#...#", ".###."}},
        {'4', {"...#.", "..##.", ".#.#.", "#..#.", "#####", "...#.", "...#."}},
        {'5', {"#####", "#....", "####.", "....#", "....#", "#...#", ".###."}},
        {'6', {"..##.", ".#...", "#....", "####.", "#...#", "#...#", ".###."}},
        {'7', {"#####", "....#", "...#.", "..#..", ".#...", ".#...", ".#..."}},
        {'8', {".###.", "#...#", "#...#", ".###.", "#...#", "#...#", ".###."}},
        {'9', {".###.", "#...#", "#...#", ".####", "....#", "...#.", ".##.."}},
        {'-', {".....", ".....", ".....", "#####", ".....", ".....", "....."}},
        {'.', {".....", ".....", ".....", ".....", ".....", ".##..", ".##.."}},
        {':', {".....", ".##..", ".##..", ".....", ".##..", ".##..", "....."}},
        {'>', {"#....", ".#...", "..#..", "...#.", "..#..", ".#...", "#...."}},
        {'*', {".....", "#.#.#", ".###.", "#####", ".###.", "#.#.#", "....."}},
        {'#', {".#.#.", ".#.#.", "#####", ".#.#.", "#####", ".#.#.", ".#.#."}},
    };
    *n = sizeof g / sizeof g[0];
    return g;
}

// 8 CG bytes for a character (6 px cell: glyph in bits 7..3, bit 2 blank gap).
inline std::array<uint8_t, 8> cg_bytes(char ch) {
    std::array<uint8_t, 8> out{};
    size_t n;
    const Glyph* g = glyphs(&n);
    for (size_t i = 0; i < n; ++i)
        if (g[i].ch == ch)
            for (int r = 0; r < 7; ++r) {
                uint8_t b = 0;
                for (int x = 0; x < 5; ++x)
                    if (g[i].rows[r][x] == '#') b |= uint8_t(0x80 >> x);
                out[r] = b;
            }
    return out;
}

// Upload codes 0..127 to external CG RAM (ASCII layout), through the bus.
inline void upload_font(Rs7000Lcd& l) {
    csrw(l, kCgVram);
    cmd(l, CMD_MWRITE);
    for (int code = 0; code < 128; ++code)
        for (uint8_t b : cg_bytes(char(code))) dat(l, b);
}

inline void put_text(Rs7000Lcd& l, int col, int row, const std::string& s) {
    csrw(l, uint16_t(kSad1 + row * kCols + col));
    cmd(l, CMD_MWRITE);
    for (char c : s) dat(l, uint8_t(c));
}

// Host-side bitmap of the graphics layer (40 bytes/line, 6 visible bits per byte).
struct GfxBuffer {
    std::array<uint8_t, kGfxBytesPerLine * 64> b{};
    static size_t idx(int x, int y) { return size_t(y) * kGfxBytesPerLine + size_t(x / 6); }
    static uint8_t mask(int x) { return uint8_t(0x80 >> (x % 6)); }
    void plot(int x, int y, bool on = true) {
        if (x < 0 || y < 0 || x >= kPanelW || y >= kPanelH) return;
        if (on) b[idx(x, y)] |= mask(x); else b[idx(x, y)] &= uint8_t(~mask(x));
    }
    bool get(int x, int y) const { return (b[idx(x, y)] & mask(x)) != 0; }
    void hline(int x0, int x1, int y) { for (int x = x0; x <= x1; ++x) plot(x, y); }
    void vline(int x, int y0, int y1) { for (int y = y0; y <= y1; ++y) plot(x, y); }
    void rect(int x0, int y0, int x1, int y1) { hline(x0, x1, y0); hline(x0, x1, y1); vline(x0, y0, y1); vline(x1, y0, y1); }
    void fill(int x0, int y0, int x1, int y1) { for (int y = y0; y <= y1; ++y) hline(x0, x1, y); }
};

inline void flush_gfx(Rs7000Lcd& l, const GfxBuffer& g) {
    csrw(l, kSad2);
    cmd(l, CMD_MWRITE);
    for (uint8_t v : g.b) dat(l, v);
}

// Full demo picture: border, banner text, XOR-inverted bar, waveform.
inline GfxBuffer build_demo(Rs7000Lcd& l) {
    firmware_init(l);
    upload_font(l);
    GfxBuffer g;
    g.rect(0, 0, 239, 63);
    g.fill(10, 32, 129, 39);                 // exactly text row 4 -> its text shows inverted (XOR)
    for (int x = 0; x < 230; ++x) {          // waveform in the bottom band
        double y = 52.0 - 6.0 * std::sin(x * 2.0 * 3.14159265358979323846 / 46.0);
        g.plot(5 + x, int(std::lround(y)));
    }
    flush_gfx(l, g);
    put_text(l, 2, 1, "RS7000 LCD TEST");
    put_text(l, 2, 2, "SED1335 240X64");
    put_text(l, 2, 3, "TEXT XOR GFX >>>");
    put_text(l, 2, 4, "0123456789 ABCDE");
    return g;
}

}  // namespace rs7000lcd::demo
