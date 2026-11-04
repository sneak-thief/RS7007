// Native front panel window (SDL2).  See include/rs7000lcd/native_panel.hpp.
#include "rs7000lcd/native_panel.hpp"

#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES
#endif
#include <algorithm>
#include <climits>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

#define SDL_MAIN_HANDLED
#include <SDL.h>

#define STB_IMAGE_IMPLEMENTATION                  // (only its zlib decoder: the artwork and the font are zlib streams)
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#include "stb_image.h"
#include "stb_truetype.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <lunasvg.h>

#include "native_piano_roll.hpp"

#include "rs7000lcd/panel_bridge.hpp"     // Json
#include "rs7000lcd/file_dialog.hpp"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace rs7000lcd {
namespace native_assets {
extern const unsigned char panel_svg_z[]; extern const size_t panel_svg_z_size;
extern const unsigned char font_ttf_z[]; extern const size_t font_ttf_z_size;
extern const unsigned char knob_strip_png[]; extern const size_t knob_strip_png_size;
extern const char index_json[];
}  // namespace native_assets

namespace {
using clk = std::chrono::steady_clock;
uint64_t now_ms() { return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(clk::now().time_since_epoch()).count()); }
double norm_deg(double a) { return std::fmod(std::fmod(a, 360.0) + 540.0, 360.0) - 180.0; }
double num(const Json* j, double d = 0) { return j && j->is_num() ? j->num : d; }
std::string str(const Json* j) { return j && j->type == Json::Type::String ? j->str : std::string(); }

// ---- the LCD's look: the same colours and arithmetic as the browser page (ui/web/panel.js, lcdBase / lcdColors) ----
using Rgb = std::array<double, 3>;
const Rgb LCD_BG{0xB7, 0xBD, 0x0D}, LCD_FG{0x18, 0x22, 0x10}, LCD_GAP{0xA5, 0xAA, 0x0C};
const Rgb LCD_WHITE_BG{0xF0, 0xF1, 0xEC}, LCD_WHITE_FG{0x1A, 0x1C, 0x1E}, LCD_WHITE_GAP{0xD8, 0xD9, 0xD4};
constexpr double LCD_LINE = 1.0 / 8;                  // the line between dots: 1/8 of the dot pitch
Rgb mix(const Rgb& a, const Rgb& b, double t) { Rgb r; for (int i = 0; i < 3; ++i) r[i] = std::round(a[i] + (b[i] - a[i]) * t); return r; }
double lin(double c) { c /= 255; return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }
double gam(double c) { return 255 * (c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1 / 2.4) - 0.055); }
void to_oklch(const Rgb& rgb, double& L, double& C, double& h) {
    const double r = lin(rgb[0]), g = lin(rgb[1]), b = lin(rgb[2]);
    const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b), m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b),
                 q = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    L = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * q;
    const double A = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * q, B = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * q;
    C = std::hypot(A, B); h = std::atan2(B, A);
}
bool from_oklch(double L, double C, double h, Rgb& out) {        // false when outside sRGB
    const double A = C * std::cos(h), B = C * std::sin(h);
    const double l = std::pow(L + 0.3963377774 * A + 0.2158037573 * B, 3), m = std::pow(L - 0.1055613458 * A - 0.0638541728 * B, 3),
                 q = std::pow(L - 0.0894841775 * A - 1.2914855480 * B, 3);
    const double v[3] = {4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * q, -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * q,
                         -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * q};
    for (double x : v) if (x < -1e-4 || x > 1 + 1e-4) return false;
    for (int i = 0; i < 3; ++i) out[i] = std::round(gam(std::clamp(v[i], 0.0, 1.0)));
    return true;
}
Rgb hue_turn(const Rgb& rgb, double turn) {           // same lightness, hue + turn (0..1), chroma cut back to fit
    if (turn == 0) return rgb;
    double L, C, h; to_oklch(rgb, L, C, h);
    const double a = h + turn * 2 * M_PI;
    Rgb best; from_oklch(L, 0, 0, best);
    double lo = 0, hi = C;
    for (int i = 0; i < 18; ++i) { const double c = (lo + hi) / 2; Rgb v; if (from_oklch(L, c, a, v)) { best = v; lo = c; } else hi = c; }
    Rgb v; return from_oklch(L, hi, a, v) ? v : best;
}
struct LcdCols { Rgb bg, fg, gap; };
LcdCols lcd_colors(int contrast, int hue, bool inv) {
    const double t = hue <= 90 ? hue / 90.0 : 1, turn = std::fmod(t, 1.0);
    Rgb BG = hue_turn(LCD_BG, turn), FG = hue_turn(LCD_FG, turn), GAP = hue_turn(LCD_GAP, turn);
    if (hue > 90) { const double w = (hue - 90) / 10.0; BG = mix(BG, LCD_WHITE_BG, w); FG = mix(FG, LCD_WHITE_FG, w); GAP = mix(GAP, LCD_WHITE_GAP, w); }
    const double k = contrast / 100.0;
    const Rgb black{0, 0, 0};
    const Rgb fg = k <= 0.5 ? mix(BG, FG, 0.12 + 0.88 * k / 0.5) : mix(FG, black, (k - 0.5) / 0.5 * 0.6);
    const double shade = std::max(0.0, k - 0.7) / 0.3 * 0.18;               // unlit dots darken at the top of the range
    const Rgb bg = mix(BG, FG, shade), gap = mix(GAP, FG, shade);
    if (!inv) return {bg, fg, gap};
    return {fg, bg, mix(fg, black, 0.18)};                                    // inverted: light dots on the dark colour
}
// Per axis: for each screen pixel, the dots it overlaps and how much of the pixel each dot's inside covers (lcdAxis).
struct LcdAxis { std::vector<std::vector<std::pair<int, float>>> w; };
LcdAxis lcd_axis(int px, int dots) {
    LcdAxis ax; ax.w.resize(size_t(px));
    const double s = double(dots) / px, inner = 1 - LCD_LINE;
    for (int p = 0; p < px; ++p) {
        const double a = p * s, b = a + s;
        for (int d = int(std::floor(a)); d < std::min(dots, int(std::ceil(b))); ++d) {
            const double len = std::min(b, d + inner) - std::max(a, double(d));
            if (len > 0) ax.w[size_t(p)].push_back({d, float(len / s)});
        }
    }
    return ax;
}

// Reasons a switch is closed (several can hold one key down at once, as on the page).
enum Why { kMouse = 1, kHold = 2, kFx = 3, kClick = 4, kKey = 1000 };   // kKey + scancode
}  // namespace

// ================================================================================================ the window
struct NativePanel::Gui {
    NativePanel& np;
    explicit Gui(NativePanel& p) : np(p) {}

    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    SDL_Texture *base = nullptr, *lcd = nullptr, *disc = nullptr, *bar = nullptr, *ring = nullptr;
    // The knobs (and the effect selector and the encoders) are pictures, as on the page: a strip of KNOB_FRAMES frames over
    // one notch period (ui/knob_render.py); each shows the frame for its angle, so the notches turn and the light stays.
    SDL_Texture* knob_tex = nullptr;
    int knob_frames = 16, knob_fw = 0, knob_fh = 0;
    struct KnobPic { std::string id; double x, y, w, h; };
    std::vector<KnobPic> knob_pics;
    float ui = 1;                                     // display scale (DPI / 96)

    // ---- geometry (panel units = the SVG viewBox) ----
    double vx = 0, vy = 0, vw = 0, vh = 0, S = 3; int W = 0, H = 0;   // W x H: the reference size (S px per unit)
    // the toolbar's strip in the panel (index "bar": x0, y0, x1, y1), above MASTER EFFECT / SAMPLING, as on the page
    // the menu icon, left of the MASTER EFFECT bar (index "menu": x, y, w, h); the menu opens under it
    double mn_x = 78.44, mn_y = 227.2, mn_w = 7.97, mn_h = 8.52;
    // ---- the artwork, drawn from the SVG at the window's pixel size (ui/native_assets.py) ----
    std::unique_ptr<lunasvg::Document> doc;
    struct Set { std::string id, attr, on, off; };
    struct State {                                    // an LED lit, a key down, the card in: what changes, and where
        double bx, by, bw, bh;                        // panel units
        std::vector<Set> set;
        SDL_Texture* tex = nullptr; int px = 0, py = 0, pw = 0, ph = 0;   // pixels that differ, at the raster's scale
        bool done = false;
    };
    std::vector<State> states;
    std::map<int, int> led_patch;                     // LED id -> state
    std::map<std::string, int> face_patch;            // button / pad id -> "down" state
    int card_patch = -1;
    int rw = 0, rh = 0;                               // the raster's size in pixels (the panel at zoom zr)
    float zr = 1;
    std::vector<uint32_t> base_px;                    // its pixels (ARGB), to find what a state changes
    int want_w = 0, want_h = 0; uint64_t want_since = 0;
    // The states are drawn by a thread of their own, with its own copy of the document (each takes ~9 ms: lunasvg
    // walks the whole panel even for a small box), so the window never waits for them.
    struct Job { uint64_t gen = 0; int rw = 0, rh = 0; float k = 1; std::shared_ptr<const std::vector<uint32_t>> base; };
    struct Done { uint64_t gen; int idx; int px, py, pw, ph; std::vector<uint32_t> pixels; };
    std::thread worker;
    std::mutex wm;
    std::condition_variable wcv;
    Job job; bool job_new = false, wquit = false;
    std::deque<int> urgent;                           // states the window wants now (drawn first)
    std::vector<Done> done_q;
    uint64_t gen = 0;
    std::string svg_text;
    // ---- text: DejaVu Sans drawn by stb_truetype at the size asked for ----
    stbtt_fontinfo font_info{};
    float font_em = 1;                                // (ascent - descent) / units per em: stbtt sizes by height
    struct Face { SDL_Texture* tex = nullptr; stbtt_bakedchar ch[96]; int tw = 0, th = 0; float ascent = 0; };
    std::map<int, Face> faces;
    enum Kind { Btn, Knob, Enc, Sel, Pad, Card, Menu };
    struct Hit { Kind kind; std::string id, title; int code = -1, k = -1, n = -1; bool circle = false; double cx = 0, cy = 0, r = 0, x = 0, y = 0, w = 0, h = 0; };
    std::vector<Hit> hits;
    struct Ptr { double cx, cy, ang, x1, y1, x2, y2; };
    std::map<std::string, Ptr> ptrs;
    struct Mark { double cx, cy, x1, y1, x2, y2, dx, dy, dr; };
    Mark marks[4] = {};
    struct KnobDef { std::string id, label, pkind; std::vector<std::string> names; int slot = -1; double x, y, value; };
    std::vector<KnobDef> knobs;
    std::map<std::string, int> knob_idx;
    struct { double x, y, ang0, step; int code0; std::vector<std::string> names; } sel{};
    struct PadDef { double x, y, w, h; };
    PadDef pads[2] = {};
    double lcd_x = 0, lcd_y = 0, lcd_w = 0, lcd_h = 0, pot_min = 240, pot_max = -60;
    double lcdw_y = 0, lcdw_h = 0;                 // the LCD window (the artwork's lcd-back): taller than the 240x64 dots
    std::map<int, std::string> btn_label;

    // ---- the Piano Roll window (native_piano_roll.inl) ----
    NativePianoRoll pr;

    // ---- state ----
    std::map<int, std::set<int>> sources;             // code -> reasons it is closed
    std::map<int, bool> sw_state;
    std::vector<double> knob_v;
    uint8_t pot_raw[Panel::kSlots] = {};
    int fx_pos = 0;
    int mfx_saved[4] = {-1, -1, -1, -1};             // MASTER EFFECT 1..4 (slots 6, 14, 22, 7) from the settings file, raw
    bool restoring(int slot) const { static const int s[4] = {6, 14, 22, 7}; for (int i = 0; i < 4; ++i) if (s[i] == slot) return mfx_saved[i] >= 0; return false; }
    double enc_angle[4] = {};                            // degrees: 7.5 per detent (a third of the knob's notch spacing)
    int pad_down[2] = {0, 0};                         // reason, 0 = up
    int pad_vel = 100;
    uint16_t leds[Panel::kLedGroups] = {};
    bool card_in = false, led_test = false, help = false;
    std::vector<uint8_t> lcd_bits = std::vector<uint8_t>(240 * 64, 0);
    uint32_t lcd_seq = ~0u;
    // the LCD's look (the LCD Contrast button; saved in the settings file) and its picture at the size it is shown
    int lcd_contrast = 50, lcd_hue = 0; bool lcd_inv = false;
    int lcd_tw = 0, lcd_th = 0; bool lcd_stale = true;
    LcdAxis lcd_ax, lcd_ay;
    bool pop = false; int pop_drag = -1, pop_hover = -1;   // the LCD Contrast popup; 0 contrast, 1 hue, 2 INV, 3 reset
    std::string status;
    std::string readout; double ro_x = 0, ro_y = 0; uint64_t ro_until = 0;
    int hover = -1;
    struct Drag {
        int hit = -1; Kind kind = Btn; int button = 0; float x = 0, y = 0, x0 = 0, y0 = 0; double v0 = 0, acc = 0;
        int k = 0, dir = 1; bool spun = false, moved = false, rel = false; uint64_t hold_start = 0, next_tick = 0;
    } drag;
    std::string last_knob_down; uint64_t last_knob_t = 0;
    std::map<int, int> key_held;                      // scancode -> the panel code it pressed (released as that)
    int click_code = -1; uint64_t click_until = 0;    // an encoder click holds its F key for 120 ms
    int win_w = 0, win_h = 0; bool win_max = false;
    bool dirty = true;

    // ---- view transform ----
    // The toolbar is drawn in the panel itself (draw_bar), so the whole window is the panel's.
    float ox = 0, oy = 0, z = 1;
    void layout() {
        int w = 0, h = 0;
        SDL_GetRendererOutputSize(ren, &w, &h);
        z = std::min(float(w) / float(W), std::max(1.f, float(h)) / float(H));
        ox = std::round((float(w) - float(W) * z) / 2);       // whole pixels: the artwork is drawn 1:1
        oy = std::round((float(h) - float(H) * z) / 2);
    }
    float sx(double u) const { return ox + float((u - vx) * S) * z; }
    float sy(double u) const { return oy + float((u - vy) * S) * z; }
    float su(double u) const { return float(u * S) * z; }                 // a length
    double ux(float px) const { return (px - ox) / (S * z) + vx; }
    double uy(float py) const { return (py - oy) / (S * z) + vy; }

    // ================================================================================== loading
    // ---- the artwork at the window's size ----
    static constexpr uint32_t kBackdrop = 0xFF16171Au;     // the window's background (around the panel)
    // Draw the panel (everything dark and up) at w x h pixels.  The states are drawn again when they are next needed.
    void raster(int w, int h) {
        rw = std::max(1, w); rh = std::max(1, h);
        zr = float(rw) / float(W);
        base_px.assign(size_t(rw) * rh, kBackdrop);
        lunasvg::Bitmap bm(reinterpret_cast<uint8_t*>(base_px.data()), rw, rh, rw * 4);
        const float k = float(rw) / float(vw);                 // pixels per unit (the SVG's own size is vw x vh units)
        doc->render(bm, lunasvg::Matrix(k, 0, 0, k, 0, 0));
        if (base) SDL_DestroyTexture(base);
        base = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, rw, rh);
        if (base) { SDL_UpdateTexture(base, nullptr, base_px.data(), rw * 4); SDL_SetTextureBlendMode(base, SDL_BLENDMODE_NONE); }
        for (State& st : states) { if (st.tex) SDL_DestroyTexture(st.tex); st.tex = nullptr; st.done = false; }
        std::lock_guard<std::mutex> g(wm);              // the worker draws every state again at this size
        job = Job{++gen, rw, rh, k, std::make_shared<const std::vector<uint32_t>>(base_px)};
        job_new = true; urgent.clear();
        wcv.notify_one();
    }
    // the worker thread
    void work() {
        std::unique_ptr<lunasvg::Document> d = lunasvg::Document::loadFromData(svg_text);
        if (!d) return;
        std::vector<std::vector<std::pair<lunasvg::Element, const Set*>>> els(states.size());
        for (size_t i = 0; i < states.size(); ++i)
            for (const Set& s : states[i].set) if (lunasvg::Element e = d->getElementById(s.id)) els[i].push_back({e, &s});
        Job j;
        size_t next = 0;
        for (;;) {
            int idx = -1;
            {
                std::unique_lock<std::mutex> g(wm);
                wcv.wait(g, [&] { return wquit || job_new || (j.gen && (next < states.size() || !urgent.empty())); });
                if (wquit) return;
                if (job_new) { j = job; job_new = false; next = 0; }
                if (!urgent.empty()) { idx = urgent.front(); urgent.pop_front(); }
                else idx = int(next++);
            }
            if (idx < 0 || size_t(idx) >= states.size()) continue;
            Done r = draw_state(*d, els[size_t(idx)], states[size_t(idx)], j);
            r.gen = j.gen; r.idx = idx;
            std::lock_guard<std::mutex> g(wm);
            done_q.push_back(std::move(r));
        }
    }
    // A state's pixels: its box drawn with the state's attributes, kept where it differs from the dark panel (so
    // neighbouring states that overlap do not hide each other).
    Done draw_state(lunasvg::Document& d, std::vector<std::pair<lunasvg::Element, const Set*>>& set, const State& st, const Job& j) const {
        Done r{0, 0, 0, 0, 0, 0, {}};
        const float k = j.k;
        const int x0 = std::clamp(int(std::floor((st.bx - vx) * k)), 0, j.rw), y0 = std::clamp(int(std::floor((st.by - vy) * k)), 0, j.rh);
        const int x1 = std::clamp(int(std::ceil((st.bx + st.bw - vx) * k)), 0, j.rw), y1 = std::clamp(int(std::ceil((st.by + st.bh - vy) * k)), 0, j.rh);
        const int w = x1 - x0, h = y1 - y0;
        if (w <= 0 || h <= 0) return r;
        std::vector<uint32_t> px(size_t(w) * h, kBackdrop);
        for (auto& e : set) e.first.setAttribute(e.second->attr, e.second->on);
        lunasvg::Bitmap bm(reinterpret_cast<uint8_t*>(px.data()), w, h, w * 4);
        d.render(bm, lunasvg::Matrix(k, 0, 0, k, -float(x0), -float(y0)));
        for (auto it = set.rbegin(); it != set.rend(); ++it) it->first.setAttribute(it->second->attr, it->second->off);
        const std::vector<uint32_t>& base_ = *j.base;
        int mx0 = w, my0 = h, mx1 = -1, my1 = -1;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                uint32_t& p = px[size_t(y) * w + x];
                const uint32_t b = base_[size_t(y0 + y) * j.rw + x0 + x];
                const bool same = std::abs(int(p & 0xFF) - int(b & 0xFF)) <= 2 && std::abs(int((p >> 8) & 0xFF) - int((b >> 8) & 0xFF)) <= 2 &&
                                  std::abs(int((p >> 16) & 0xFF) - int((b >> 16) & 0xFF)) <= 2;
                if (same) p &= 0x00FFFFFFu;                     // transparent, but its colour kept (no dark fringe when filtered)
                else { p |= 0xFF000000u; mx0 = std::min(mx0, x); my0 = std::min(my0, y); mx1 = std::max(mx1, x); my1 = std::max(my1, y); }
            }
        if (mx1 < 0) return r;                                  // nothing changes at this size
        r.px = x0 + mx0; r.py = y0 + my0; r.pw = mx1 - mx0 + 1; r.ph = my1 - my0 + 1;
        r.pixels.resize(size_t(r.pw) * r.ph);
        for (int y = 0; y < r.ph; ++y) std::memcpy(&r.pixels[size_t(y) * r.pw], &px[size_t(my0 + y) * w + mx0], size_t(r.pw) * 4);
        return r;
    }
    // finished states -> textures (window thread)
    bool collect_states() {
        std::vector<Done> q;
        { std::lock_guard<std::mutex> g(wm); q.swap(done_q); }
        bool any = false;
        for (Done& r : q) {
            if (r.gen != gen) continue;                         // drawn for an earlier size
            State& st = states[size_t(r.idx)];
            if (st.done) continue;
            st.done = true; any = true;
            if (r.pixels.empty()) continue;
            st.tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, r.pw, r.ph);
            if (!st.tex) continue;
            SDL_UpdateTexture(st.tex, nullptr, r.pixels.data(), r.pw * 4);
            SDL_SetTextureBlendMode(st.tex, SDL_BLENDMODE_BLEND);
            st.px = r.px; st.py = r.py; st.pw = r.pw; st.ph = r.ph;
        }
        return any;
    }
    // ---- text ----
    Face& face(float size) {
        const int px = std::clamp(int(std::lround(size)), 6, 96);
        auto it = faces.find(px);
        if (it != faces.end()) return it->second;
        if (faces.size() > 12) { for (auto& f : faces) if (f.second.tex) SDL_DestroyTexture(f.second.tex); faces.clear(); }
        Face& f = faces[px];
        const float height = float(px) * font_em;            // stbtt sizes by ascent - descent, the toolbar by the em
        int tw = 256, th = 64;
        std::vector<unsigned char> a;
        for (;;) {
            a.assign(size_t(tw) * th, 0);
            if (stbtt_BakeFontBitmap(font_info.data, 0, height, a.data(), tw, th, 32, 96, f.ch) > 0) break;
            if (tw <= th) tw *= 2; else th *= 2;
            if (tw > 4096) break;
        }
        std::vector<uint32_t> rgba(a.size());
        for (size_t i = 0; i < a.size(); ++i) rgba[i] = (uint32_t(a[i]) << 24) | 0xFFFFFFu;
        f.tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, tw, th);
        if (f.tex) { SDL_UpdateTexture(f.tex, nullptr, rgba.data(), tw * 4); SDL_SetTextureBlendMode(f.tex, SDL_BLENDMODE_BLEND); }
        f.tw = tw; f.th = th;
        int asc = 0, desc = 0, gap = 0;
        stbtt_GetFontVMetrics(&font_info, &asc, &desc, &gap);
        f.ascent = float(asc) * stbtt_ScaleForPixelHeight(&font_info, height);
        return f;
    }
    // Anti-aliased white shapes for pointers and outlines, drawn by the renderer's linear filtering.
    SDL_Texture* make_sprite(int n, const std::function<float(float, float)>& alpha) {
        std::vector<uint32_t> px(size_t(n) * n);
        for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
            const float a = std::clamp(alpha(x + 0.5f, y + 0.5f), 0.f, 1.f);
            px[size_t(y) * n + x] = (uint32_t(a * 255 + 0.5f) << 24) | 0xFFFFFF;
        }
        SDL_Texture* t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, n, n);
        SDL_UpdateTexture(t, nullptr, px.data(), n * 4);
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        return t;
    }

    bool load(std::string* err) {
        Json j;
        if (!Json::parse(native_assets::index_json, &j) || j.type != Json::Type::Object) { *err = "bad built-in panel index"; return false; }
        S = num(j.get("scale"), 3);
        const Json* v = j.get("view");
        vx = num(&v->arr[0]); vy = num(&v->arr[1]); vw = num(&v->arr[2]); vh = num(&v->arr[3]);
        W = int(num(&j.get("size")->arr[0])); H = int(num(&j.get("size")->arr[1]));
        // the font (also for the card's label in the SVG), then the SVG
        static std::vector<unsigned char> ttf;                  // lunasvg keeps a pointer to it: for the whole run
        if (ttf.empty()) {
            int n = 0;
            char* t = stbi_zlib_decode_malloc(reinterpret_cast<const char*>(native_assets::font_ttf_z), int(native_assets::font_ttf_z_size), &n);
            if (!t) { *err = "cannot unpack the built-in font"; return false; }
            ttf.assign(t, t + n); STBI_FREE(t);
            lunasvg_add_font_face_from_data(str(j.get("font")->get("family")).c_str(), false, false, ttf.data(), ttf.size(), nullptr, nullptr);
        }
        if (!stbtt_InitFont(&font_info, ttf.data(), stbtt_GetFontOffsetForIndex(ttf.data(), 0))) { *err = "bad built-in font"; return false; }
        {
            int asc = 0, desc = 0, gap = 0;
            stbtt_GetFontVMetrics(&font_info, &asc, &desc, &gap);
            font_em = float(asc - desc) * stbtt_ScaleForMappingEmToPixels(&font_info, 1);
        }
        {
            int n = 0;
            char* t = stbi_zlib_decode_malloc(reinterpret_cast<const char*>(native_assets::panel_svg_z), int(native_assets::panel_svg_z_size), &n);
            if (!t) { *err = "cannot unpack the built-in panel artwork"; return false; }
            svg_text.assign(t, size_t(n));
            doc = lunasvg::Document::loadFromData(svg_text);
            STBI_FREE(t);
            if (!doc) { *err = "cannot read the built-in panel artwork"; return false; }
        }
        for (const Json& p : j.get("states")->arr) {
            State st;
            const Json* b = p.get("box");
            st.bx = num(&b->arr[0]); st.by = num(&b->arr[1]); st.bw = num(&b->arr[2]); st.bh = num(&b->arr[3]);
            for (const Json& x : p.get("set")->arr)
                st.set.push_back(Set{str(&x.arr[0]), str(&x.arr[1]), str(&x.arr[2]), str(&x.arr[3])});
            const std::string kind = str(p.get("kind"));
            const int idx = int(states.size());
            states.push_back(std::move(st));
            if (kind == "led") led_patch[int(num(p.get("key")))] = idx;
            else if (kind == "down") face_patch[str(p.get("key"))] = idx;
            else if (kind == "card") card_patch = idx;
        }
        for (const Json& h : j.get("hits")->arr) {
            Hit x;
            const std::string k = str(h.get("kind"));
            x.kind = k == "btn" ? Btn : k == "knob" ? Knob : k == "enc" ? Enc : k == "sel" ? Sel : k == "pad" ? Pad : k == "menu" ? Menu : Card;
            x.id = str(h.get("id")); x.title = str(h.get("title"));
            x.code = int(num(h.get("code"), -1)); x.k = int(num(h.get("k"), -1)); x.n = int(num(h.get("n"), -1));
            x.circle = str(h.get("shape")) == "circle";
            x.cx = num(h.get("cx")); x.cy = num(h.get("cy")); x.r = num(h.get("r"));
            x.x = num(h.get("x")); x.y = num(h.get("y")); x.w = num(h.get("w")); x.h = num(h.get("h"));
            hits.push_back(x);
        }
        for (const Json& p : j.get("ptrs")->arr)
            ptrs[str(p.get("id"))] = Ptr{num(p.get("cx")), num(p.get("cy")), num(p.get("ang")), num(p.get("x1")), num(p.get("y1")), num(p.get("x2")), num(p.get("y2"))};
        for (const Json& m : j.get("marks")->arr) {
            const int k = int(num(m.get("k")));
            if (k >= 0 && k < 4) marks[k] = Mark{num(m.get("cx")), num(m.get("cy")), num(m.get("x1")), num(m.get("y1")), num(m.get("x2")), num(m.get("y2")),
                                                   num(m.get("dx")), num(m.get("dy")), num(m.get("dr"))};
        }
        for (const Json& k : j.get("knobs")->arr) {
            KnobDef d;
            d.id = str(k.get("id")); d.label = str(k.get("label"));
            d.slot = k.get("slot") && k.get("slot")->is_num() ? int(k.get("slot")->num) : -1;
            d.x = num(k.get("x")); d.y = num(k.get("y")); d.value = num(k.get("value"));
            if (const Json* p = k.get("param"); p && p->type == Json::Type::Object) {
                if (const Json* f = p->get("fixed")) { d.pkind = "fixed"; d.names.push_back(str(f)); }
                for (const char* key : {"sel", "afp"})
                    if (const Json* a = p->get(key); a && a->type == Json::Type::Array) { d.pkind = key; for (const Json& s : a->arr) d.names.push_back(str(&s)); }
            }
            knob_idx[d.id] = int(knobs.size());
            knobs.push_back(d);
        }
        const Json* s = j.get("selector");
        sel.x = num(s->get("x")); sel.y = num(s->get("y")); sel.ang0 = num(s->get("ang0")); sel.step = num(s->get("step")); sel.code0 = int(num(s->get("code0")));
        for (const Json& n : s->get("names")->arr) sel.names.push_back(str(&n));
        for (const Json& p : j.get("pads")->arr) {
            const int n = int(num(p.get("n")));
            if (n == 0 || n == 1) pads[n] = PadDef{num(p.get("x")), num(p.get("y")), num(p.get("w")), num(p.get("h"))};
        }
        if (const Json* m = j.get("menu"); m && m->type == Json::Type::Object) {
            mn_x = num(m->get("x"), mn_x); mn_y = num(m->get("y"), mn_y); mn_w = num(m->get("w"), mn_w); mn_h = num(m->get("h"), mn_h);
        }
        const Json* l = j.get("lcd_canvas");
        lcd_x = num(l->get("x")); lcd_y = num(l->get("y")); lcd_w = num(l->get("w")); lcd_h = num(l->get("h"));
        if (const Json* lw = j.get("lcd")) { lcdw_y = num(lw->get("y")); lcdw_h = num(lw->get("h")); } else { lcdw_y = lcd_y; lcdw_h = lcd_h; }
        pot_min = num(j.get("pot_min_deg"), 240); pot_max = num(j.get("pot_max_deg"), -60);
        for (const Json& b : j.get("buttons")->arr) btn_label[int(num(b.get("code")))] = str(b.get("label"));
        disc = make_sprite(32, [](float x, float y) { return 16.f - std::hypot(x - 16, y - 16) + 0.5f; });
        bar = make_sprite(32, [](float, float y) { return 16.f - std::fabs(y - 16) + 0.5f; });
        ring = make_sprite(128, [](float x, float y) { const float d = std::fabs(std::hypot(x - 64, y - 64) - 61.5f); return 2.5f - d; });
        knob_v.assign(knobs.size(), 0);
        knob_frames = int(num(j.get("knob_frames"), 16));
        if (const Json* kp = j.get("knob_pics"); kp && kp->type == Json::Type::Array)
            for (const Json& k : kp->arr) knob_pics.push_back(KnobPic{str(k.get("id")), num(k.get("x")), num(k.get("y")), num(k.get("w")), num(k.get("h"))});
        {
            int w = 0, h = 0, ch = 0;
            unsigned char* px = stbi_load_from_memory(native_assets::knob_strip_png, int(native_assets::knob_strip_png_size), &w, &h, &ch, 4);
            if (px) {
                knob_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
                if (knob_tex) {
                    SDL_UpdateTexture(knob_tex, nullptr, px, w * 4);
                    SDL_SetTextureBlendMode(knob_tex, SDL_BLENDMODE_BLEND);
                    SDL_SetTextureScaleMode(knob_tex, SDL_ScaleModeBest);
                }
                knob_fw = w / std::max(1, knob_frames); knob_fh = h;
                stbi_image_free(px);
            }
        }
        for (size_t i = 0; i < knobs.size(); ++i) knob_v[i] = knobs[i].value;
        return true;
    }

    // ================================================================================== settings
    void load_settings() {
        std::ifstream f(np.settings_file);
        std::string line;
        while (std::getline(f, line)) {
            const size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
            const double d = std::atof(v.c_str());
            if (k == "master_vol") np.master_vol_ = std::clamp(d, 0.0, 1.0);
            else if (k == "rec_vol") np.rec_vol_ = std::clamp(d, 0.0, 1.0);
            else if (k == "pickup") np.pickup_ = d != 0;
            else if (k == "limiter") np.limiter_ = d != 0;
            else if (k == "fx") fx_pos = std::clamp(int(d), 0, 7);
            else if (k.rfind("mfx", 0) == 0 && k.size() == 4 && k[3] >= '1' && k[3] <= '4') mfx_saved[k[3] - '1'] = std::clamp(int(d), 0, 255);
            else if (k == "win_w") win_w = int(d);
            else if (k == "win_h") win_h = int(d);
            else if (k == "win_max") win_max = d != 0;
            else if (k == "lcd_contrast") lcd_contrast = std::clamp(int(d), 0, 100);
            else if (k == "lcd_hue") lcd_hue = std::clamp(int(d), 0, 100);
            else if (k == "lcd_inv") lcd_inv = d != 0;
            else if (k == "proll") pr.enabled = d != 0;
            else if (k == "proll_x") pr.win_x = int(d);
            else if (k == "proll_y") pr.win_y = int(d);
            else if (k == "proll_w") pr.win_w = std::max(420, int(d));
            else if (k == "proll_h") pr.win_h = std::max(300, int(d));
            else if (k == "proll_split") pr.split = std::clamp(d, 0.2, 0.9);
            else if (k == "proll_snap") { for (int s : {480, 240, 160, 120, 80, 60, 30, 0}) if (int(d) == s && !v.empty()) pr.snap = s; }
            else if (k == "proll_lanes") {
                pr.lanes.clear();
                std::stringstream ss(v);
                for (std::string id; std::getline(ss, id, ',');) if (!id.empty()) pr.lanes.push_back(id);
            }
        }
    }
    void save_settings() {
        std::ofstream f(np.settings_file);
        if (!f) return;
        f << "# RS7000 native panel (rs7000_boot --panel-native)\n";
        f << "master_vol=" << np.master_vol_.load() << "\nrec_vol=" << np.rec_vol_.load() << "\npickup=" << (np.pickup_.load() ? 1 : 0) << "\nlimiter=" << (np.limiter_.load() ? 1 : 0)
          << "\nfx=" << fx_pos << "\nmfx1=" << int(pot_raw[6]) << "\nmfx2=" << int(pot_raw[14]) << "\nmfx3=" << int(pot_raw[22])
          << "\nmfx4=" << int(pot_raw[7]) << "\nwin_w=" << win_w << "\nwin_h=" << win_h << "\nwin_max=" << (win_max ? 1 : 0)
          << "\nlcd_contrast=" << lcd_contrast << "\nlcd_hue=" << lcd_hue << "\nlcd_inv=" << (lcd_inv ? 1 : 0) << "\n";
        std::string lanes;
        for (const std::string& l : pr.lanes) lanes += (lanes.empty() ? "" : ",") + l;
        f << "proll=" << (pr.enabled ? 1 : 0) << "\nproll_split=" << pr.split << "\nproll_snap=" << pr.snap << "\nproll_lanes=" << lanes << "\n";
        if (pr.win_x != INT_MIN) f << "proll_x=" << pr.win_x << "\nproll_y=" << pr.win_y << "\n";
        f << "proll_w=" << pr.win_w << "\nproll_h=" << pr.win_h << "\n";
    }

    // ================================================================================== input -> emulator
    void notify(int code) {
        const bool down = !sources[code].empty();
        if (sw_state[code] == down) return;
        sw_state[code] = down;
        np.push({Event::Sw, code, down ? 1 : 0});
        dirty = true;
    }
    void press(int code, int why) { sources[code].insert(why); notify(code); }
    void release(int code, int why) { auto it = sources.find(code); if (it != sources.end()) { it->second.erase(why); notify(code); } }
    void toggle_hold(int code) {
        auto& s = sources[code];
        if (s.count(kHold)) s.erase(kHold); else s.insert(kHold);
        notify(code); dirty = true;
    }
    bool held(int code) const { auto it = sources.find(code); return it != sources.end() && it->second.count(kHold); }
    bool sw_down(int code) const { auto it = sw_state.find(code); return it != sw_state.end() && it->second; }

    void set_knob(int i, double v, bool quiet) {
        v = std::clamp(v, 0.0, 1.0);
        knob_v[size_t(i)] = v;
        const KnobDef& k = knobs[size_t(i)];
        if (k.slot >= 0) {
            const int raw = int(std::lround(v * 255));
            if (raw != pot_raw[k.slot]) { pot_raw[k.slot] = uint8_t(raw); if (!quiet) np.push({Event::Pot, k.slot, raw}); }
        } else if (k.id == "master_vol") np.master_vol_ = v;
        else if (k.id == "rec_vol") np.rec_vol_ = v;
        dirty = true;
    }
    void reset_knobs() { for (size_t i = 0; i < knobs.size(); ++i) set_knob(int(i), knobs[i].value, false); }
    bool led(int id) const { return ((leds[(id >> 4) & 15] >> (id & 15)) & 1) != 0; }
    std::string knob_text(int i) const {
        const KnobDef& k = knobs[size_t(i)];
        char b[160];
        if (k.slot < 0) { std::snprintf(b, sizeof b, "%s  %d%%", k.label.c_str(), int(std::lround(knob_v[size_t(i)] * 100))); return b; }
        std::string p = k.label;
        if (k.pkind == "fixed" && !k.names.empty() && !k.names[0].empty()) p = k.names[0];
        else if (k.pkind == "sel" && k.names.size() == 2) p = k.names[led(0x7C) ? 1 : 0];
        else if (k.pkind == "afp" && k.names.size() == 3) p = k.names[led(0x8E) ? 1 : led(0x8F) ? 2 : 0];
        std::snprintf(b, sizeof b, "%s: %s  %d", k.label.c_str(), p.c_str(), pot_raw[k.slot] >> 1);
        return b;
    }
    void set_fx(int k, bool force) {
        k = std::clamp(k, 0, 7);
        const int old = fx_pos;
        fx_pos = k;
        if (old != k || force) { release(sel.code0 + old, kFx); press(sel.code0 + k, kFx); }
        dirty = true;
    }
    int fx_from_point(double px, double py) const {
        const double a = std::atan2(-(py - sel.y), px - sel.x) * 180 / M_PI;
        int best = 0; double bd = 1e9;
        for (int k = 0; k < 8; ++k) { const double d = std::fabs(norm_deg(a - (sel.ang0 - k * sel.step))); if (d < bd) { bd = d; best = k; } }
        return best;
    }
    int enc_total[4] = {}; uint64_t enc_last[4] = {};
    void enc_show(int k, int d) {                     // "ENC n +total" while one gesture goes on (as the page)
        const uint64_t t = now_ms();
        if (t - enc_last[k] > 900) enc_total[k] = 0;
        enc_total[k] += d; enc_last[k] = t;
        char b[48]; std::snprintf(b, sizeof b, "ENC %d  %s%d", k + 1, enc_total[k] > 0 ? "+" : "", enc_total[k]);
        show(marks[k].cx, marks[k].cy - 12, b, 900);
    }
    void enc_turn(int k, int d) {
        if (!d) return;
        enc_angle[k] = std::fmod(std::fmod(enc_angle[k] + d * 7.5, 360) + 360, 360);
        for (int left = d; left != 0;) { const int n = std::clamp(left, -64, 64); np.push({Event::Enc, k, n}); left -= n; }
        enc_show(k, d);
        dirty = true;
    }
    void pad_press(int n, int why, int vel) {
        if (pad_down[n]) return;
        pad_down[n] = why;
        np.push({Event::Pad, n, 1, vel});
        dirty = true;
    }
    void pad_release(int n, int why) {
        if (pad_down[n] != why) return;
        pad_down[n] = 0;
        np.push({Event::Pad, n, 0, 0});
        dirty = true;
    }
    void show(double x, double y, const std::string& t, int ms) { readout = t; ro_x = x; ro_y = y; ro_until = now_ms() + uint64_t(ms); dirty = true; }

    // ================================================================================== drawing helpers
    void patch(int idx) {
        if (idx < 0) return;
        State& st = states[size_t(idx)];
        if (!st.done) {                                         // not drawn yet at this size: ask for it first
            std::lock_guard<std::mutex> g(wm);
            if (std::find(urgent.begin(), urgent.end(), idx) == urgent.end()) { urgent.push_back(idx); wcv.notify_one(); }
            return;
        }
        if (!st.tex) return;
        const float k = (base && rw == std::max(1, int(std::lround(W * z)))) ? 1.f : z / zr;   // 1 unless the window is being resized
        SDL_FRect dst{ox + st.px * k, oy + st.py * k, st.pw * k, st.ph * k};
        SDL_RenderCopyF(ren, st.tex, nullptr, &dst);
    }
    void line(float x1, float y1, float x2, float y2, float w, SDL_Color c) {
        const float L = std::hypot(x2 - x1, y2 - y1);
        SDL_SetTextureColorMod(bar, c.r, c.g, c.b); SDL_SetTextureAlphaMod(bar, c.a);
        SDL_SetTextureColorMod(disc, c.r, c.g, c.b); SDL_SetTextureAlphaMod(disc, c.a);
        if (L > 0.01f) {
            SDL_FRect d{(x1 + x2) / 2 - L / 2, (y1 + y2) / 2 - w / 2, L, w};
            SDL_RenderCopyExF(ren, bar, nullptr, &d, std::atan2(y2 - y1, x2 - x1) * 180 / M_PI, nullptr, SDL_FLIP_NONE);
        }
        for (int e = 0; e < 2; ++e) {
            SDL_FRect d{(e ? x2 : x1) - w / 2, (e ? y2 : y1) - w / 2, w, w};
            SDL_RenderCopyF(ren, disc, nullptr, &d);
        }
    }
    void dot(float x, float y, float r, SDL_Color c) {
        SDL_SetTextureColorMod(disc, c.r, c.g, c.b); SDL_SetTextureAlphaMod(disc, c.a);
        SDL_FRect d{x - r, y - r, 2 * r, 2 * r};
        SDL_RenderCopyF(ren, disc, nullptr, &d);
    }
    void circle_outline(float x, float y, float r, SDL_Color c) {
        SDL_SetTextureColorMod(ring, c.r, c.g, c.b); SDL_SetTextureAlphaMod(ring, c.a);
        SDL_FRect d{x - r, y - r, 2 * r, 2 * r};
        SDL_RenderCopyF(ren, ring, nullptr, &d);
    }
    // rotate (x, y) around (cx, cy) by a degrees clockwise (screen y down), as SVG rotate()
    static void rot(double a, double cx, double cy, double& x, double& y) {
        const double r = a * M_PI / 180, dx = x - cx, dy = y - cy;
        x = cx + dx * std::cos(r) - dy * std::sin(r);
        y = cy + dx * std::sin(r) + dy * std::cos(r);
    }
    void pointer(const Ptr& p, double a, double width, SDL_Color c) {
        double x1 = p.x1, y1 = p.y1, x2 = p.x2, y2 = p.y2;
        rot(a, p.cx, p.cy, x1, y1); rot(a, p.cx, p.cy, x2, y2);
        line(sx(x1), sy(y1), sx(x2), sy(y2), std::max(1.f, su(width)), c);
    }
    float text_width(const std::string& s, float size) {
        Face& f = face(size);
        float w = 0;
        for (unsigned char ch : s) if (ch >= 32 && ch < 128) w += f.ch[ch - 32].xadvance;
        return w;
    }
    void text(float x, float y, const std::string& s, float size, SDL_Color c) {     // y = top of the line
        Face& f = face(size);
        if (!f.tex) return;
        SDL_SetTextureColorMod(f.tex, c.r, c.g, c.b); SDL_SetTextureAlphaMod(f.tex, c.a);
        float xx = std::round(x), yy = std::round(y + f.ascent);
        for (unsigned char ch : s) {
            if (ch < 32 || ch >= 128) continue;
            stbtt_aligned_quad q;
            stbtt_GetBakedQuad(f.ch, f.tw, f.th, ch - 32, &xx, &yy, &q, 1);
            if (q.x1 > q.x0) {
                SDL_Rect src{int(q.s0 * f.tw + 0.5f), int(q.t0 * f.th + 0.5f), int((q.s1 - q.s0) * f.tw + 0.5f), int((q.t1 - q.t0) * f.th + 0.5f)};
                SDL_FRect dst{q.x0, q.y0, q.x1 - q.x0, q.y1 - q.y0};
                SDL_RenderCopyF(ren, f.tex, &src, &dst);
            }
        }
    }
    void fill(float x, float y, float w, float h, SDL_Color c) {
        SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, c.a);
        SDL_FRect r{x, y, w, h};
        SDL_RenderFillRectF(ren, &r);
    }
    void frame(float x, float y, float w, float h, float t, SDL_Color c) {
        fill(x, y, w, t, c); fill(x, y + h - t, w, t, c); fill(x, y, t, h, c); fill(x + w - t, y, t, h, c);
    }

    // rounded rectangles, as the page's buttons (border-radius 6 px): filled row by row
    void rrect(float x, float y, float w, float h, float r, SDL_Color c) {
        r = std::min({r, w / 2, h / 2});
        SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, c.a);
        const int y0 = int(std::round(y)), y1 = int(std::round(y + h));
        for (int yy = y0; yy < y1; ++yy) {
            const float cy = float(yy) + 0.5f - y;
            float in = 0;
            if (cy < r) in = r - std::sqrt(std::max(0.f, r * r - (r - cy) * (r - cy)));
            else if (cy > h - r) in = r - std::sqrt(std::max(0.f, r * r - (cy - (h - r)) * (cy - (h - r))));
            SDL_FRect row{std::round(x + in), float(yy), std::round(x + w - in) - std::round(x + in), 1};
            SDL_RenderFillRectF(ren, &row);
        }
    }
    void rbutton(float x, float y, float w, float h, SDL_Color fill_c, SDL_Color line_c, float r = -1) {
        if (r < 0) r = 6 * ui;
        rrect(x, y, w, h, r, line_c);
        rrect(x + 1, y + 1, w - 2, h - 2, std::max(0.f, r - 1), fill_c);
    }

    // ---- the menu: the drawn icon left of MASTER EFFECT opens it (hit kind "menu"), as on the page (web/template.html
    // #bar).  The page's Sound, Hardware view and Full screen are for the browser; this window plays through the
    // emulator.  Piano Roll opens its own window (native_piano_roll.inl); Emulator setup opens the setup dialog.
    enum MenuId { kProll, kPickup, kContrast, kLimiter, kCard, kKeys, kSetup };
    struct MenuItem { int id; std::string label; float x, y, w, h; };
    std::vector<MenuItem> menu_items;
    bool menu_open = false;
    std::string bar_logged;
    float menu_font() const { return 14 * ui; }
    std::string menu_label(int id) const {
        switch (id) {
        case kProll: return "Piano Roll"; case kPickup: return "MIDI CC Pickup"; case kContrast: return "LCD Contrast";
        case kLimiter: return "Limiter"; case kCard: return card_in ? "Card in (eject)" : "Card out (insert)"; case kKeys: return "Keys";
        default: return "Emulator setup...";
        }
    }
    void layout_menu() {
        menu_items.clear();
        std::vector<int> ids{kProll, kPickup, kContrast, kLimiter, kCard, kKeys};
        if (!setup_json.empty()) ids.push_back(kSetup);
        float w = 0;
        for (int id : ids) w = std::max(w, text_width(menu_label(id), menu_font()));
        w = std::round(w + 2 * 12 * ui + 28 * ui);
        const float h = std::round(32 * ui), x = std::round(sx(mn_x)) + 6 * ui;
        float y = std::round(sy(mn_y + mn_h + 1.5)) + 6 * ui;
        for (int id : ids) { menu_items.push_back({id, menu_label(id), x, y, w, h}); y += h + 2 * ui; }
        if (np.log) {                                     // where the items are, for tests (--panel-log)
            std::string l = "menu:";
            for (const MenuItem& m : menu_items) l += " " + m.label + " @" + std::to_string(int(m.x + m.w / 2)) + "," + std::to_string(int(m.y + m.h / 2));
            if (l != bar_logged) { bar_logged = l; np.push({Event::Info, 0, 0, 0, l}); }
        }
    }
    int menu_hit(float x, float y) const {
        if (!menu_open) return -1;
        for (size_t i = 0; i < menu_items.size(); ++i) {
            const MenuItem& m = menu_items[i];
            if (x >= m.x && x < m.x + m.w && y >= m.y && y < m.y + m.h) return int(i);
        }
        return -1;
    }
    bool menu_box(float x, float y) const {               // inside the menu's box (between items too)
        if (!menu_open || menu_items.empty()) return false;
        const MenuItem& a = menu_items.front(); const MenuItem& b = menu_items.back();
        return x >= a.x - 6 * ui && x < a.x + a.w + 6 * ui && y >= a.y - 6 * ui && y < b.y + b.h + 6 * ui;
    }
    bool menu_checked(int id) const {
        return (id == kProll && pr.enabled) || (id == kPickup && np.pickup_.load()) || (id == kContrast && pop) || (id == kKeys && help) ||
               (id == kLimiter && np.limiter_.load()) || (id == kCard && card_in);
    }
    void menu_click(int i) {
        const int id = menu_items[size_t(i)].id;
        if (id == kProll) { pr.set_enabled(!pr.enabled); menu_open = false; }
        else if (id == kPickup) { const bool on = !np.pickup_.load(); np.pickup_ = on; np.push({Event::Pickup, on ? 1 : 0}); }
        else if (id == kContrast) { pop = !pop; pop_drag = -1; }
        else if (id == kKeys) { help = !help; menu_open = false; }
        else if (id == kLimiter) { const bool on = !np.limiter_.load(); np.limiter_ = on; np.push({Event::Limiter, on ? 1 : 0}); }
        else if (id == kCard) np.push({Event::Card, card_in ? 0 : 1});
        else if (id == kSetup) { setup_open(); menu_open = false; }
        dirty = true;
    }
    void draw_menu() {
        // a naming page: the letter keys are alphabetical; "ABC" beside the icon
        if (np.naming_.load()) {
            const float fs = std::max(6.f, su(5.4)), x = sx(mn_x + mn_w + 1.6), y = sy(mn_y + .3), h = su(mn_h - .6);
            const float w = std::round(text_width("ABC", fs) + 2 * su(2.4));
            rrect(x, y, w, h, su(1.5), SDL_Color{0xff, 0x9d, 0x1a, 255});
            text(x + su(2.4), y + (h - fs * 1.15f) / 2, "ABC", fs, SDL_Color{0x11, 0x11, 0x11, 255});
        }
        if (menu_open) fill(sx(mn_x - 1.5), sy(mn_y - 1.5), su(mn_w + 3), su(mn_h + 3), SDL_Color{0xff, 0x9d, 0x1a, 0x55});
        layout_menu();
        if (!menu_open) return;
        const MenuItem& a = menu_items.front(); const MenuItem& b = menu_items.back();
        const float bx = a.x - 6 * ui, by = a.y - 6 * ui, bw = a.w + 12 * ui, bh = b.y + b.h - a.y + 12 * ui;
        rrect(bx + 2 * ui, by + 8 * ui, bw, bh, 10 * ui, SDL_Color{0, 0, 0, 0x60});
        rbutton(bx, by, bw, bh, SDL_Color{0x1f, 0x21, 0x25, 0xf5}, SDL_Color{0x34, 0x37, 0x3d, 255}, 10 * ui);
        const SDL_Color ink{0xe8, 0xe9, 0xec, 255}, acc{0xff, 0x9d, 0x1a, 255};
        for (size_t i = 0; i < menu_items.size(); ++i) {
            const MenuItem& m = menu_items[i];
            const bool on = menu_checked(m.id);
            if (int(i) == menu_hover || on) rrect(m.x, m.y, m.w, m.h, 6 * ui, SDL_Color{0x2b, 0x2e, 0x34, 255});
            if (on) {
                const float cx = m.x + m.w - 18 * ui, cy = m.y + m.h / 2;
                line(cx - 5 * ui, cy, cx - 1.5f * ui, cy + 3.5f * ui, std::max(1.5f, 2 * ui), acc);
                line(cx - 1.5f * ui, cy + 3.5f * ui, cx + 5 * ui, cy - 4 * ui, std::max(1.5f, 2 * ui), acc);
            }
            text(m.x + 12 * ui, m.y + (m.h - menu_font() * 1.2f) / 2, m.label, menu_font(), ink);
        }
    }
    int menu_hover = -1;

    // ---- the emulator setup dialog: rs7000_boot's ROM files, audio output and MIDI ports (emu_setup.hpp).  The
    // emulator thread hands over {"t":"setup",...} (pull); Apply goes back as {"t":"setup_apply",...} (Event::Setup).
    std::string setup_json;                               // the last {"t":"setup"} (empty: not offered)
    struct Opt { std::string value, label; };
    struct SetupView {
        bool open = false;
        std::string flash, style, wave, audio, midi[3];
        bool wave_le = false;
        std::vector<Opt> audio_opts, midi_in_opts, midi_out_opts;
        std::string note; bool note_err = false;
        int drop = -1;                                    // the open list: 0 audio, 1 MIDI IN, 2 OUT A, 3 OUT B
        int hover = -1;
    } su_;
    struct SuHit { int id; float x, y, w, h; };          // ids: 0..2 browse ROM, 3..4 clear style/le, 10..13 lists, 20 apply, 21 close, 100+ list entries
    std::vector<SuHit> su_hits;
    void setup_parse(const std::string& js, SetupView& v) {
        Json j;
        if (!Json::parse(js, &j)) return;
        v.flash = str(j.get("flash")); v.style = str(j.get("style")); v.wave = str(j.get("wave"));
        v.wave_le = j.get("wave_le") && j.get("wave_le")->b;
        auto opts = [](const Json* o, std::vector<Opt>& out, std::string& cur) {
            out.clear();
            if (!o) return;
            cur = str(o->get("cur"));
            if (const Json* a = o->get("opts"); a && a->type == Json::Type::Array)
                for (const Json& e : a->arr) out.push_back({str(e.get("value")), e.get("label") ? str(e.get("label")) : str(e.get("value"))});
        };
        opts(j.get("audio"), v.audio_opts, v.audio);
        if (const Json* m = j.get("midi")) {
            opts(m->get("in"), v.midi_in_opts, v.midi[0]);
            opts(m->get("a"), v.midi_out_opts, v.midi[1]);
            std::vector<Opt> tmp; opts(m->get("b"), tmp, v.midi[2]);
        }
    }
    void setup_open() { if (setup_json.empty()) return; const std::string n = su_.note; setup_parse(setup_json, su_); su_.open = true; su_.drop = -1; su_.note.clear(); (void)n; dirty = true; }
    std::string setup_request() const {
        auto q = [](const std::string& v) { std::string o = "\""; for (char c : v) { if (c == '"' || c == '\\') o += '\\'; o += c; } return o + "\""; };
        return "{\"t\":\"setup_apply\",\"flash\":" + q(su_.flash) + ",\"style\":" + q(su_.style) + ",\"wave\":" + q(su_.wave) +
               ",\"wave_le\":" + (su_.wave_le ? "true" : "false") + ",\"audio\":" + q(su_.audio) + ",\"midi_in\":" + q(su_.midi[0]) +
               ",\"midi_a\":" + q(su_.midi[1]) + ",\"midi_b\":" + q(su_.midi[2]) + "}";
    }
    std::string elide(const std::string& t, float size, float w) {
        if (text_width(t, size) <= w) return t;
        for (size_t k = 1; k < t.size(); ++k) { std::string e = "..." + t.substr(k); if (text_width(e, size) <= w) return e; }
        return "...";
    }
    const std::vector<Opt>& su_opts(int d) const { return d == 0 ? su_.audio_opts : d == 1 ? su_.midi_in_opts : su_.midi_out_opts; }
    std::string& su_val(int d) { return d == 0 ? su_.audio : su_.midi[d - 1]; }
    std::string su_label(int d) {
        const std::string& v = su_val(d);
        if (v.empty()) return "(none)";
        for (const Opt& o : su_opts(d)) if (o.value == v) return o.label;
        return v;
    }
    void draw_setup(float ow, float oh) {
        su_hits.clear();
        const float fs = 13 * ui, rh = 30 * ui, pad = 18 * ui, lw = 150 * ui;
        const float bw = std::min(ow - 20 * ui, 760 * ui), bh = 14 * rh;
        const float x = std::round((ow - bw) / 2), y = std::round(std::max(10 * ui, (oh - bh) / 2));
        fill(0, 0, ow, oh, SDL_Color{0, 0, 0, 0x90});
        rbutton(x, y, bw, bh, SDL_Color{0x1f, 0x21, 0x25, 255}, SDL_Color{0x34, 0x37, 0x3d, 255}, 12 * ui);
        const SDL_Color ink{0xe8, 0xe9, 0xec, 255}, dim{0x9a, 0x9e, 0xa7, 255}, field{0x10, 0x11, 0x13, 255}, ln{0x34, 0x37, 0x3d, 255};
        float yy = y + pad;
        text(x + pad, yy, "Emulator setup", 17 * ui, ink); yy += rh;
        text(x + pad, yy, "ROM files", 14 * ui, ink);
        text(x + pad + 90 * ui, yy + 2 * ui, "changing them restarts the emulator (the SRAM and the card are saved first)", 11.5f * ui, dim); yy += rh;
        const float fx = x + pad + lw, fw = bw - 2 * pad - lw;
        auto button = [&](int id, float bx, float by, float w, const std::string& t) {
            rbutton(bx, by, w, rh - 6 * ui, su_.hover == id ? SDL_Color{0x2b, 0x2e, 0x34, 255} : SDL_Color{0x1f, 0x21, 0x25, 255}, ln, 6 * ui);
            text(bx + (w - text_width(t, fs)) / 2, by + (rh - 6 * ui - fs * 1.2f) / 2, t, fs, ink);
            su_hits.push_back({id, bx, by, w, rh - 6 * ui});
        };
        const char* rl[3] = {"Flash (4 MB)", "Style ROM (optional)", "Wave ROM (16 MB)"};
        std::string* rv[3] = {&su_.flash, &su_.style, &su_.wave};
        for (int r = 0; r < 3; ++r) {
            text(x + pad, yy + 4 * ui, rl[r], fs, dim);
            const float bwid = 90 * ui, cw = r == 1 ? 64 * ui : 0;
            const float pw = fw - bwid - 6 * ui - (cw ? cw + 6 * ui : 0);
            rbutton(fx, yy, pw, rh - 6 * ui, field, ln, 6 * ui);
            text(fx + 8 * ui, yy + (rh - 6 * ui - fs * 1.2f) / 2, rv[r]->empty() ? "(none)" : elide(*rv[r], fs, pw - 16 * ui), fs, rv[r]->empty() ? dim : ink);
            button(r, fx + pw + 6 * ui, yy, bwid, "Browse...");
            if (r == 1) button(3, fx + pw + 12 * ui + bwid, yy, cw, "Clear");
            yy += rh;
        }
        // little-endian
        {
            const float bs = 14 * ui, bx = fx, by = yy + 4 * ui;
            if (su_.wave_le) rrect(bx, by, bs, bs, 3 * ui, SDL_Color{0xff, 0x9d, 0x1a, 255});
            else rbutton(bx, by, bs, bs, field, SDL_Color{0x76, 0x7a, 0x82, 255}, 3 * ui);
            text(bx + bs + 8 * ui, yy + 2 * ui, "the wave image is little-endian (--swp-wave-le)", fs, dim);
            su_hits.push_back({4, bx, by - 2 * ui, fw, bs + 4 * ui});
            yy += rh;
        }
        yy += 6 * ui;
        text(x + pad, yy, "Audio and MIDI", 14 * ui, ink);
        text(x + pad + 120 * ui, yy + 2 * ui, "applied at once", 11.5f * ui, dim); yy += rh;
        const char* ll[4] = {"Audio output", "MIDI IN from", "MIDI OUT A to", "MIDI OUT B to"};
        float list_y[4];
        for (int d = 0; d < 4; ++d) {
            text(x + pad, yy + 4 * ui, ll[d], fs, dim);
            rbutton(fx, yy, fw, rh - 6 * ui, su_.hover == 10 + d ? SDL_Color{0x18, 0x19, 0x1c, 255} : field, su_.drop == d ? SDL_Color{0xff, 0x9d, 0x1a, 255} : ln, 6 * ui);
            text(fx + 8 * ui, yy + (rh - 6 * ui - fs * 1.2f) / 2, elide(su_label(d), fs, fw - 40 * ui), fs, ink);
            const float ax = fx + fw - 18 * ui, ay = yy + (rh - 6 * ui) / 2;
            line(ax - 4 * ui, ay - 2 * ui, ax, ay + 2 * ui, std::max(1.f, 1.5f * ui), dim); line(ax, ay + 2 * ui, ax + 4 * ui, ay - 2 * ui, std::max(1.f, 1.5f * ui), dim);
            su_hits.push_back({10 + d, fx, yy, fw, rh - 6 * ui});
            list_y[d] = yy + rh - 4 * ui;
            yy += rh;
        }
        yy += 4 * ui;
        text(x + pad, yy, elide(su_.note, fs, bw - 2 * pad), fs, su_.note_err ? SDL_Color{0xe5, 0x48, 0x4d, 255} : dim);
        const float by = y + bh - pad - (rh - 6 * ui);
        button(21, x + bw - pad - 90 * ui, by, 90 * ui, "Close");
        button(20, x + bw - pad - 190 * ui, by, 90 * ui, "Apply");
        // the open list, over everything
        if (su_.drop >= 0) {
            std::vector<Opt> opts{{"", "(none)"}};
            for (const Opt& o : su_opts(su_.drop)) opts.push_back(o);
            const float ih = 26 * ui, lh = std::min(float(opts.size()) * ih + 8 * ui, oh - list_y[su_.drop] - 8 * ui);
            rbutton(fx, list_y[su_.drop], fw, lh, SDL_Color{0x1f, 0x21, 0x25, 255}, SDL_Color{0xff, 0x9d, 0x1a, 255}, 6 * ui);
            for (size_t k = 0; k < opts.size(); ++k) {
                const float iy = list_y[su_.drop] + 4 * ui + float(k) * ih;
                if (iy + ih > list_y[su_.drop] + lh) break;
                if (su_.hover == 100 + int(k)) rrect(fx + 4 * ui, iy, fw - 8 * ui, ih, 4 * ui, SDL_Color{0x2b, 0x2e, 0x34, 255});
                text(fx + 12 * ui, iy + (ih - fs * 1.2f) / 2, elide(opts[k].label, fs, fw - 24 * ui), fs, opts[k].value == su_val(su_.drop) ? SDL_Color{0xff, 0x9d, 0x1a, 255} : ink);
                su_hits.push_back({100 + int(k), fx, iy, fw, ih});
            }
        }
    }
    int setup_hit(float x, float y) const {
        int best = -1;                                    // the open list's entries are on top (added last)
        for (const SuHit& h : su_hits) if (x >= h.x && x < h.x + h.w && y >= h.y && y < h.y + h.h) best = h.id;
        return best;
    }
    void setup_click(int id) {
        if (su_.drop >= 0 && id >= 100) {
            const int k = id - 100;
            su_val(su_.drop) = k == 0 ? std::string() : su_opts(su_.drop)[size_t(k - 1)].value;
            su_.drop = -1; dirty = true; return;
        }
        su_.drop = -1;
        if (id >= 0 && id <= 2) {
            std::string* v = id == 0 ? &su_.flash : id == 1 ? &su_.style : &su_.wave;
            std::string out, err;
            static const char* titles[3] = {"Flash image (IC37 + IC79)", "Style ROM (IC93)", "Wave ROM image"};
            if (pick_file(titles[id], *v, &out, &err)) *v = out;
            else if (!err.empty()) { su_.note = err; su_.note_err = true; }
        } else if (id == 3) su_.style.clear();
        else if (id == 4) su_.wave_le = !su_.wave_le;
        else if (id >= 10 && id <= 13) su_.drop = id - 10;
        else if (id == 20) { su_.note = "Applying..."; su_.note_err = false; np.push({Event::Setup, 0, 0, 0, setup_request()}); }
        else if (id == 21) su_.open = false;
        dirty = true;
    }

    // ---- the LCD Contrast popup (the page's #contrast-pop): Contrast and Hue sliders, INV, reset ----
    struct PopGeo { float x, y, w, h, col[2], sl_top, sl_h, inv_x, inv_y, inv_w, inv_h, rs_x, rs_y, rs_w, rs_h; };
    PopGeo pop_geo() {
        PopGeo g{};
        const MenuItem* b = nullptr;
        for (const MenuItem& t : menu_items) if (t.id == kContrast) b = &t;
        const float cw = 46 * ui, gap = 14 * ui, pad = 10 * ui;
        g.w = std::round(2 * cw + gap + 2 * pad);
        g.sl_h = std::round(160 * ui);
        g.h = std::round(pad + 16 * ui + 8 * ui + g.sl_h + 8 * ui + 14 * ui + 8 * ui + 18 * ui + 8 * ui + 20 * ui + 8 * ui);
        int ow = 0, oh = 0; SDL_GetRendererOutputSize(ren, &ow, &oh);
        g.x = std::round(std::clamp(b ? b->x + b->w + 18 * ui : float(ow) / 2 - g.w / 2, 4.f, float(ow) - g.w - 4));   // right of the menu
        g.y = std::round(std::clamp(b ? b->y - 6 * ui : sy(mn_y + mn_h), 4.f, std::max(4.f, float(oh) - g.h - 4)));
        g.col[0] = g.x + pad + cw / 2; g.col[1] = g.x + pad + cw + gap + cw / 2;
        g.sl_top = g.y + pad + 16 * ui + 8 * ui;
        const float row = g.sl_top + g.sl_h + 8 * ui + 14 * ui + 8 * ui;
        g.inv_w = 50 * ui; g.inv_h = 18 * ui; g.inv_x = g.x + (g.w - g.inv_w) / 2; g.inv_y = row;
        g.rs_w = std::round(text_width("reset", 11 * ui) + 14 * ui); g.rs_h = 20 * ui;
        g.rs_x = std::round(g.x + (g.w - g.rs_w) / 2); g.rs_y = row + g.inv_h + 8 * ui;
        return g;
    }
    int pop_part(float x, float y) {                // -1 = in the popup but on nothing, -2 = outside it
        const PopGeo g = pop_geo();
        if (x < g.x || x >= g.x + g.w || y < g.y || y >= g.y + g.h) return -2;
        for (int c = 0; c < 2; ++c)
            if (std::fabs(x - g.col[c]) <= 14 * ui && y >= g.sl_top - 8 * ui && y <= g.sl_top + g.sl_h + 8 * ui) return c;
        if (x >= g.inv_x && x < g.inv_x + g.inv_w && y >= g.inv_y && y < g.inv_y + g.inv_h) return 2;
        if (x >= g.rs_x && x < g.rs_x + g.rs_w && y >= g.rs_y && y < g.rs_y + g.rs_h) return 3;
        return -1;
    }
    void set_look(int contrast, int hue, bool inv) {
        contrast = std::clamp(contrast, 0, 100); hue = std::clamp(hue, 0, 100);
        if (contrast == lcd_contrast && hue == lcd_hue && inv == lcd_inv) return;
        lcd_contrast = contrast; lcd_hue = hue; lcd_inv = inv;
        lcd_stale = true; dirty = true;
    }
    void log_look() {
        char b[80]; std::snprintf(b, sizeof b, "lcd contrast %d hue %d inv %d", lcd_contrast, lcd_hue, lcd_inv ? 1 : 0);
        np.push({Event::Info, 0, 0, 0, b});
    }
    void pop_slide(int c, float y) {
        const PopGeo g = pop_geo();
        const int v = int(std::lround((g.sl_top + g.sl_h - y) / g.sl_h * 100));
        if (c == 0) set_look(v, lcd_hue, lcd_inv); else set_look(lcd_contrast, v, lcd_inv);
    }
    void draw_pop() {
        const PopGeo g = pop_geo();
        const SDL_Color ink{0xe8, 0xe9, 0xec, 255}, dim{0x9a, 0x9e, 0xa7, 255}, acc{0xff, 0x9d, 0x1a, 255};
        rrect(g.x + 2 * ui, g.y + 8 * ui, g.w, g.h, 8 * ui, SDL_Color{0, 0, 0, 0x50});     // shadow
        rbutton(g.x, g.y, g.w, g.h, SDL_Color{0x1f, 0x21, 0x25, 255}, SDL_Color{0x34, 0x37, 0x3d, 255});
        const float top = g.y + 10 * ui;
        // Contrast: its number; Hue: a swatch of the panel colour
        const std::string cv = std::to_string(lcd_contrast);
        text(g.col[0] - text_width(cv, 12 * ui) / 2, top, cv, 12 * ui, ink);
        const Rgb sw = lcd_colors(50, lcd_hue, false).bg;
        rrect(g.col[1] - 9 * ui, top + 1 * ui, 18 * ui, 14 * ui, 3 * ui, SDL_Color{0, 0, 0, 0x66});
        rrect(g.col[1] - 8 * ui, top + 2 * ui, 16 * ui, 12 * ui, 2 * ui, SDL_Color{Uint8(sw[0]), Uint8(sw[1]), Uint8(sw[2]), 255});
        const int vals[2] = {lcd_contrast, lcd_hue};
        const char* names[2] = {"Contrast", "Hue"};
        for (int c = 0; c < 2; ++c) {
            const float cx = g.col[c], t = 4 * ui, fy = g.sl_top + g.sl_h * (1 - vals[c] / 100.f);
            rrect(cx - t / 2, g.sl_top, t, g.sl_h, t / 2, SDL_Color{0x3a, 0x3d, 0x44, 255});
            rrect(cx - t / 2, fy, t, g.sl_top + g.sl_h - fy, t / 2, acc);
            const float r = (pop_drag == c || pop_hover == c ? 8.f : 7.f) * ui;
            rrect(cx - r, fy - r, 2 * r, 2 * r, r, acc);
            const float lw = text_width(names[c], 11 * ui);
            text(cx - lw / 2, g.sl_top + g.sl_h + 8 * ui, names[c], 11 * ui, dim);
        }
        // INV
        const float bs = 13 * ui, bx = g.inv_x + 4 * ui, by = g.inv_y + (g.inv_h - bs) / 2;
        if (lcd_inv) {
            rrect(bx, by, bs, bs, 2 * ui, acc);
            line(bx + bs * 0.22f, by + bs * 0.52f, bx + bs * 0.42f, by + bs * 0.72f, std::max(1.5f, 2 * ui), SDL_Color{0x11, 0x11, 0x11, 255});
            line(bx + bs * 0.42f, by + bs * 0.72f, bx + bs * 0.80f, by + bs * 0.28f, std::max(1.5f, 2 * ui), SDL_Color{0x11, 0x11, 0x11, 255});
        } else {
            rbutton(bx, by, bs, bs, SDL_Color{0x10, 0x11, 0x13, 255}, pop_hover == 2 ? SDL_Color{0x9a, 0x9e, 0xa7, 255} : SDL_Color{0x76, 0x7a, 0x82, 255}, 2 * ui);
        }
        text(bx + bs + 5 * ui, g.inv_y + (g.inv_h - 12 * ui) / 2 - 1 * ui, "INV", 12 * ui, ink);
        // reset
        rbutton(g.rs_x, g.rs_y, g.rs_w, g.rs_h, SDL_Color{0x1f, 0x21, 0x25, 255}, pop_hover == 3 ? SDL_Color{0x5a, 0x5f, 0x69, 255} : SDL_Color{0x34, 0x37, 0x3d, 255});
        text(g.rs_x + 7 * ui, g.rs_y + (g.rs_h - 11 * ui) / 2 - 1.5f * ui, "reset", 11 * ui, ink);
    }

    // ---- the LCD: drawn at the size it is shown, every screen pixel the exact share of dot and line it covers ----
    void draw_lcd() {
        const int x0 = int(std::lround(sx(lcd_x))), x1 = int(std::lround(sx(lcd_x + lcd_w)));
        const int y0 = int(std::lround(sy(lcd_y))), y1 = int(std::lround(sy(lcd_y + lcd_h)));
        const int w = std::max(1, x1 - x0), h = std::max(1, y1 - y0);
        const LcdCols col = lcd_colors(lcd_contrast, lcd_hue, lcd_inv);
        // The window round the dots (the SVG's lcd-back: wider and taller than 240 x 64) in the panel colour, and its
        // 1 px outline on top, so none of the artwork's green backing (or its anti-aliased edge) shows.
        {
            const SDL_Color bgc{Uint8(col.bg[0]), Uint8(col.bg[1]), Uint8(col.bg[2]), 255};
            const int wx0 = int(std::lround(sx(lcd_x - 1.2))), wx1 = int(std::lround(sx(lcd_x + lcd_w + 1.2)));
            const int wy0 = int(std::lround(sy(lcdw_y))), wy1 = int(std::lround(sy(lcdw_y + lcdw_h)));
            fill(float(wx0), float(wy0), float(wx1 - wx0), float(y0 - wy0), bgc);                 // above
            fill(float(wx0), float(y0 + h), float(wx1 - wx0), float(wy1 - y0 - h), bgc);          // below
            fill(float(wx0), float(y0), float(x0 - wx0), float(h), bgc);                         // left
            fill(float(x0 + w), float(y0), float(wx1 - x0 - w), float(h), bgc);                  // right
            frame(float(wx0), float(wy0), float(wx1 - wx0), float(wy1 - wy0), 1.f, SDL_Color{0, 0, 0, 255});
        }
        if (!lcd || w != lcd_tw || h != lcd_th) {
            if (lcd) SDL_DestroyTexture(lcd);
            lcd = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
            lcd_tw = w; lcd_th = h;
            lcd_ax = lcd_axis(w, 240); lcd_ay = lcd_axis(h, 64);
            lcd_stale = true;
        }
        if (lcd && lcd_stale) {
            void* px = nullptr; int pitch = 0;
            if (SDL_LockTexture(lcd, nullptr, &px, &pitch) == 0) {
                for (int y = 0; y < h; ++y) {
                    uint32_t* row = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(px) + size_t(y) * size_t(pitch));
                    const auto& yw = lcd_ay.w[size_t(y)];
                    for (int x = 0; x < w; ++x) {
                        const auto& xw = lcd_ax.w[size_t(x)];
                        double lit = 0, dark = 0;
                        for (const auto& [dy, wy] : yw) {
                            const uint8_t* bits = &lcd_bits[size_t(dy) * 240];
                            for (const auto& [dx, wx] : xw) { const double a = double(wy) * wx; if (bits[dx]) lit += a; else dark += a; }
                        }
                        const double gp = 1 - lit - dark;
                        uint32_t v = 0xFF000000u;
                        for (int i = 0; i < 3; ++i)
                            v |= uint32_t(std::clamp(std::lround(col.fg[i] * lit + col.bg[i] * dark + col.gap[i] * gp), 0L, 255L)) << (16 - 8 * i);
                        row[x] = v;
                    }
                }
                SDL_UnlockTexture(lcd);
                lcd_stale = false;
            }
        }
        if (lcd) { SDL_Rect d{x0, y0, w, h}; SDL_RenderCopy(ren, lcd, nullptr, &d); }
    }

    // ================================================================================== render
    void render() {
        layout();
        int ow = 0, oh = 0;
        SDL_GetRendererOutputSize(ren, &ow, &oh);
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(ren, 0x16, 0x17, 0x1a, 255);
        SDL_RenderClear(ren);

        // the artwork at this size: drawn again once the size has stayed the same for 120 ms (while the window is being
        // resized, the last drawing is scaled)
        const int pw = std::max(1, int(std::lround(W * z))), ph = std::max(1, int(std::lround(H * z)));
        if (pw != rw || ph != rh) {
            if (pw != want_w || ph != want_h) { want_w = pw; want_h = ph; want_since = now_ms(); }
            if (!base || now_ms() - want_since >= 120) raster(pw, ph);
        }
        const bool exact = pw == rw && ph == rh;
        SDL_FRect pd{ox, oy, exact ? float(rw) : W * z, exact ? float(rh) : H * z};
        SDL_RenderCopyF(ren, base, nullptr, &pd);
        draw_lcd();
        // LEDs and segments
        for (auto& [id, idx] : led_patch) if (led_test || led(id)) patch(idx);
        // keys / pads down (switch closed, or pad hit) and latched keys
        for (const Hit& h : hits) {
            if (h.kind == Btn && sw_down(h.code)) { auto it = face_patch.find(h.id); if (it != face_patch.end()) patch(it->second); }
            if (h.kind == Pad && pad_down[h.n]) { auto it = face_patch.find(h.id); if (it != face_patch.end()) patch(it->second); }
        }
        if (card_in) patch(card_patch);
        // the knobs' pictures, each at the frame for its angle (as the page's knobFrame)
        if (knob_tex)
            for (const KnobPic& kp : knob_pics) {
                double rotd = 0;
                if (kp.id.rfind("enc", 0) == 0) rotd = enc_angle[std::clamp(kp.id[3] - '1', 0, 3)];
                else if (kp.id == "fx_type") { if (auto it = ptrs.find(kp.id); it != ptrs.end()) rotd = norm_deg(it->second.ang - (sel.ang0 - fx_pos * sel.step)); }
                else if (auto ki = knob_idx.find(kp.id); ki != knob_idx.end()) {
                    if (auto it = ptrs.find(kp.id); it != ptrs.end())
                        rotd = norm_deg(it->second.ang - (pot_min + (pot_max - pot_min) * knob_v[size_t(ki->second)]));
                }
                const double step = 360.0 / 16;                   // the notch period
                const int fr = int(std::lround(std::fmod(std::fmod(rotd, step) + step, step) / step * knob_frames)) % knob_frames;
                SDL_Rect src{fr * knob_fw, 0, knob_fw, knob_fh};
                SDL_FRect dst{sx(kp.x), sy(kp.y), su(kp.w), su(kp.h)};
                SDL_RenderCopyF(ren, knob_tex, &src, &dst);
            }
        // knob pointers, selector, encoder marks
        for (size_t i = 0; i < knobs.size(); ++i) {
            auto it = ptrs.find(knobs[i].id);
            if (it == ptrs.end()) continue;
            const double deg = pot_min + (pot_max - pot_min) * knob_v[i];
            const SDL_Color c = knobs[i].id == "rec_vol" ? SDL_Color{0xFF, 0x46, 0x2A, 255} : SDL_Color{255, 255, 255, 255};   // REC VOLUME: red
            pointer(it->second, norm_deg(it->second.ang - deg), 1.3, c);
        }
        if (auto it = ptrs.find("fx_type"); it != ptrs.end())
            pointer(it->second, norm_deg(it->second.ang - (sel.ang0 - fx_pos * sel.step)), 1.3, SDL_Color{255, 255, 255, 255});
        for (int k = 0; k < 4; ++k) {
            const Mark& m = marks[k];
            double x1 = m.x1, y1 = m.y1, x2 = m.x2, y2 = m.y2, dx = m.dx, dy = m.dy;
            rot(enc_angle[k], m.cx, m.cy, x1, y1); rot(enc_angle[k], m.cx, m.cy, x2, y2); rot(enc_angle[k], m.cx, m.cy, dx, dy);
            line(sx(x1), sy(y1), sx(x2), sy(y2), std::max(1.f, su(1.1)), SDL_Color{0x44, 0x44, 0x44, 255});
            dot(sx(dx), sy(dy), std::max(0.8f, su(m.dr)), SDL_Color{0xcc, 0x33, 0x33, 255});
        }
        // hover / latch / drag highlights
        for (size_t i = 0; i < hits.size(); ++i) {
            const Hit& h = hits[i];
            const bool hv = int(i) == hover && drag.hit < 0, dr = int(i) == drag.hit;
            if (!h.circle) {
                const float x = sx(h.x), y = sy(h.y), w = su(h.w), hh = su(h.h);
                if (h.kind == Btn && held(h.code)) { fill(x, y, w, hh, SDL_Color{0xff, 0x9d, 0x1a, 0x30}); frame(x, y, w, hh, std::max(1.f, su(0.9)), SDL_Color{0xff, 0x9d, 0x1a, 255}); }
                else if (hv && (h.kind == Btn || h.kind == Pad || h.kind == Card)) fill(x, y, w, hh, SDL_Color{0xff, 0xb4, 0x3a, 0x22});
            } else if (dr || hv) {
                circle_outline(sx(h.cx), sy(h.cy), su(h.r), dr ? SDL_Color{0xff, 0x9d, 0x1a, 255} : SDL_Color{0xff, 0x9d, 0x1a, 0x88});
            }
        }
        // readout bubble
        if (!readout.empty() && now_ms() < ro_until) {
            const float size = 14 * ui, tw = text_width(readout, size), pad = 7 * ui;
            float x = sx(ro_x) - tw / 2 - pad, y = sy(ro_y) - size - 2 * pad;
            x = std::clamp(x, 2.f, float(ow) - tw - 2 * pad - 2);
            y = std::max(y, 2.f);
            fill(x, y, tw + 2 * pad, size + 2 * pad, SDL_Color{0x11, 0x12, 0x14, 0xe8});
            frame(x, y, tw + 2 * pad, size + 2 * pad, 1, SDL_Color{0xff, 0x9d, 0x1a, 0xaa});
            text(x + pad, y + pad - size * 0.12f, readout, size, SDL_Color{255, 255, 255, 255});
        }
        draw_menu();
        if (pop) draw_pop();
        if (help) draw_help(float(ow), float(oh));
        if (su_.open) draw_setup(float(ow), float(oh));
        SDL_RenderPresent(ren);
        dirty = false;

    }
    void draw_help(float ow, float oh) {
        static const char* rows[][2] = {
            {"Q W E R T Y U I O P", "SECTION A - J"}, {"A S D F G H J K L", "TRACK 1 - 9"}, {"Z X C V B N M", "TRACK 10 - 16"},
            {"A - Z when naming", "JOB 26 / 36 names and SAVE FILE NAME (\"ABC keys\" above): A - J = SECTION, K - Z = TRACK 1 - 16"},
            {"1 - 9, 0, -", "1 SAVE, 2 LOAD, 3 JOB, 4 VOICE EDIT, 5 EFFECT, 6 SETUP, 7 GROOVE, 8 PLAY FX, 9 MIDI DELAY, 0 MASTER, - MIXER"},
            {"Enter / Esc", "EDIT/ENTER / EXIT"}, {"F1 - F4", "F1 - F4 (or click the encoders)"}, {"F5 F6 F7", "MUTE/SOLO, STORE, SCENE"},
            {"F8 - F12", "MEMORY 1 - 5"}, {"Backspace / Tab", "TRANSPOSE (CAPS when naming) / PATT CHAIN"},
            {"Shift / Ctrl", "SHIFT / TRACK SELECT (held)"}, {"[ ] \\", "RETURN TO ZERO, STOP, PLAY"}, {"; ' / =", "<< REWIND, >> FAST FORWARD / REC"},
            {", . `", "OCT DOWN, OCT UP, TAP"}, {"Space / Delete", "PAD 1 / PAD 2"},
            {"Arrows", "encoder 1 (left/right), encoder 2 (up/down)"}, {"PgUp PgDn Home End", "encoder 3, encoder 4 (hold for key repeat)"},
            {"Alt+1 - Alt+=", "F1 - F12 (Alt+1-4 F1-F4, Alt+5 6 7 MUTE/SOLO STORE SCENE, Alt+8 9 0 - = MEMORY 1-5)"},
            {"Alt+arrows / Alt+Space", "encoder 3 (up/down), encoder 4 (right/left) / PAD 2"}, {"", ""},
            {"Mouse", "click = press (hold to hold) | right-click or Alt+click latches a key"},
            {"", "knobs: drag up/down or scroll, Alt = fine, double-click = drawn position"},
            {"", "encoders: click = F1 - F4, drag any direction, press and hold to spin, scroll = 1 detent"},
            {"", "pads: click height sets the velocity | card slot: click to insert / eject"},
            {"", ""}, {"", "Keys / Esc / click closes this"}};
        const float size = 15 * ui, lh = size * 1.55f;
        const float bw = std::min(ow - 40 * ui, 980 * ui), bh = lh * (sizeof rows / sizeof rows[0]) + 40 * ui;
        const float x = (ow - bw) / 2, y = std::max(10 * ui, (oh - bh) / 2);
        fill(0, 0, ow, oh, SDL_Color{0, 0, 0, 0x90});
        fill(x, y, bw, bh, SDL_Color{0x1c, 0x1e, 0x22, 0xf4});
        frame(x, y, bw, bh, 1, SDL_Color{0x3a, 0x3d, 0x44, 255});
        float yy = y + 20 * ui;
        for (auto& r : rows) {
            text(x + 20 * ui, yy, r[0], size, SDL_Color{0xff, 0xc0, 0x60, 255});
            text(x + 20 * ui + 190 * ui, yy, r[1], size, SDL_Color{0xe6, 0xe6, 0xe6, 255});
            yy += lh;
        }
    }

    void update_lcd() { lcd_stale = true; }

    // ================================================================================== events
    int hit_at(float px, float py) const {
        const double x = ux(px), y = uy(py);
        for (int i = int(hits.size()) - 1; i >= 0; --i) {
            const Hit& h = hits[size_t(i)];
            if (h.circle ? std::hypot(x - h.cx, y - h.cy) <= h.r : (x >= h.x && x <= h.x + h.w && y >= h.y && y <= h.y + h.h)) return i;
        }
        return -1;
    }
    void set_cursor(int i) {
        static SDL_Cursor *arrow = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW), *hand = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_HAND),
                          *ns = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZENS), *all = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZEALL);
        SDL_Cursor* c = arrow;
        if (i >= 0) { const Kind k = hits[size_t(i)].kind; c = k == Knob ? ns : k == Enc ? all : hand; }
        SDL_SetCursor(c);
    }
    void mouse_down(const SDL_MouseButtonEvent& e) {
        const SDL_Keymod mod = SDL_GetModState();
        const bool alt = mod & KMOD_ALT;
        if (su_.open) {
            if (e.button == SDL_BUTTON_LEFT) { const int id = setup_hit(float(e.x), float(e.y)); if (id >= 0) setup_click(id); else if (su_.drop >= 0) { su_.drop = -1; dirty = true; } }
            return;
        }
        if (help) { help = false; dirty = true; return; }
        if (pop) {
            const int part = pop_part(float(e.x), float(e.y));
            if (part >= -1) {
                if (e.button != SDL_BUTTON_LEFT) return;
                if (part == 0 || part == 1) {
                    if (e.clicks == 2) { set_look(part == 0 ? 50 : lcd_contrast, part == 1 ? 0 : lcd_hue, lcd_inv); log_look(); return; }   // as the page: double-click = default
                    pop_drag = part; pop_slide(part, float(e.y));
                } else if (part == 2) { set_look(lcd_contrast, lcd_hue, !lcd_inv); log_look(); }
                else if (part == 3) { set_look(50, 0, false); log_look(); }
                dirty = true;
                return;
            }
            const int b = menu_hit(float(e.x), float(e.y));
            if (b < 0 || menu_items[size_t(b)].id != kContrast) { pop = false; dirty = true; }   // a click outside closes it (and still counts)
        }
        if (menu_open) {
            if (const int b = menu_hit(float(e.x), float(e.y)); b >= 0) { if (e.button == SDL_BUTTON_LEFT) menu_click(b); return; }
            if (menu_box(float(e.x), float(e.y))) return;
            const int i = hit_at(float(e.x), float(e.y));
            menu_open = false; dirty = true;                     // a click elsewhere closes the menu (and still counts)
            if (i >= 0 && hits[size_t(i)].kind == Menu) return;
        }
        const int i = hit_at(float(e.x), float(e.y));
        if (i < 0 || drag.hit >= 0) return;
        const Hit& h = hits[size_t(i)];
        drag = Drag{};
        drag.hit = i; drag.kind = h.kind; drag.button = e.button; drag.x = drag.x0 = float(e.x); drag.y = drag.y0 = float(e.y);
        switch (h.kind) {
        case Btn:
            if (e.button == SDL_BUTTON_RIGHT || alt) { toggle_hold(h.code); drag.hit = -1; }
            else press(h.code, kMouse);
            break;
        case Knob: {
            auto it = knob_idx.find(h.id);
            if (it == knob_idx.end()) { drag.hit = -1; break; }
            const uint64_t t = now_ms();
            if (last_knob_down == h.id && t - last_knob_t < 400) {
                set_knob(it->second, knobs[size_t(it->second)].value, false);
                last_knob_t = 0; drag.hit = -1;
                show(knobs[size_t(it->second)].x, knobs[size_t(it->second)].y - 10, knob_text(it->second), 1200);
                break;
            }
            last_knob_down = h.id; last_knob_t = t;
            drag.v0 = knob_v[size_t(it->second)];
            show(knobs[size_t(it->second)].x, knobs[size_t(it->second)].y - 10, knob_text(it->second), 1500);
            break;
        }
        case Enc:
            drag.k = h.k; drag.dir = ux(float(e.x)) >= h.cx ? 1 : -1;
            drag.hold_start = now_ms(); drag.next_tick = drag.hold_start + 380;
            enc_show(h.k, 0);
            break;
        case Sel: { const int k = fx_from_point(ux(float(e.x)), uy(float(e.y))); set_fx(k, false); show(sel.x, sel.y - 12, sel.names[size_t(k)], 1400); break; }
        case Pad: {
            const double frac = (h.y + h.h - uy(float(e.y))) / h.h;
            const int vel = std::clamp(int(std::lround(1 + (frac - 0.05) / (0.90 - 0.05) * 126)), 1, 127);
            pad_press(h.n, kMouse, vel);
            show(pads[h.n].x, pads[h.n].y - pads[h.n].h / 2, "vel " + std::to_string(vel), 700);
            break;
        }
        case Card: np.push({Event::Card, card_in ? 0 : 1}); drag.hit = -1; break;
        case Menu: menu_open = !menu_open; if (!menu_open) pop = false; drag.hit = -1; break;
        }
        dirty = true;
    }
    void mouse_move(const SDL_MouseMotionEvent& e) {
        if (pop_drag >= 0) { pop_slide(pop_drag, float(e.y)); return; }
        if (pop) { const int p = pop_part(float(e.x), float(e.y)); if (p != pop_hover) { pop_hover = p; dirty = true; } if (p >= -1) return; }
        if (drag.hit < 0) {
            if (su_.open) { const int h = setup_hit(float(e.x), float(e.y)); if (h != su_.hover) { su_.hover = h; dirty = true; } return; }
            const int h = hit_at(float(e.x), float(e.y)), b = menu_hit(float(e.x), float(e.y));
            if (h != hover || b != menu_hover) { hover = h; menu_hover = b; set_cursor(b >= 0 ? -1 : h); dirty = true; }
            return;
        }
        const Hit& h = hits[size_t(drag.hit)];
        const bool fine = SDL_GetModState() & KMOD_ALT;
        if (drag.kind == Knob) {
            auto it = knob_idx.find(h.id);
            const float range = (fine ? 900.f : 170.f) * ui;
            set_knob(it->second, drag.v0 + (drag.y0 - float(e.y)) / range, false);
            show(knobs[size_t(it->second)].x, knobs[size_t(it->second)].y - 10, knob_text(it->second), 1500);
        } else if (drag.kind == Enc) {
            float mx, my;
            if (drag.rel) { mx = float(e.xrel); my = float(e.yrel); }
            else {
                mx = float(e.x) - drag.x; my = float(e.y) - drag.y; drag.x = float(e.x); drag.y = float(e.y);
                if (std::fabs(float(e.x) - drag.x0) + std::fabs(float(e.y) - drag.y0) > 6 * ui) {
                    drag.rel = SDL_SetRelativeMouseMode(SDL_TRUE) == 0;          // pointer captured: no screen edge to hit
                }
            }
            mx = std::clamp(mx / ui, -150.f, 150.f); my = std::clamp(my / ui, -150.f, 150.f);
            const double v = mx - my, speed = std::fabs(v);
            drag.acc += v * (speed > 24 ? 3 : speed > 10 ? 1.8 : 1);
            if (!drag.moved && std::fabs(drag.acc) >= 3) drag.moved = true;
            int steps = 0;
            while (drag.acc >= 9) { ++steps; drag.acc -= 9; }
            while (drag.acc <= -9) { --steps; drag.acc += 9; }
            if (steps) { drag.spun = true; enc_turn(drag.k, steps); }
        } else if (drag.kind == Sel) {
            const int k = fx_from_point(ux(float(e.x)), uy(float(e.y)));
            if (k != fx_pos) { set_fx(k, false); show(sel.x, sel.y - 12, sel.names[size_t(k)], 1400); }
        }
    }
    void mouse_up(const SDL_MouseButtonEvent& e) {
        if (pop_drag >= 0) { if (e.button == SDL_BUTTON_LEFT) { pop_drag = -1; log_look(); dirty = true; } return; }
        if (drag.hit < 0 || e.button != drag.button) return;
        const Hit& h = hits[size_t(drag.hit)];
        if (drag.kind == Btn) release(h.code, kMouse);
        else if (drag.kind == Pad) pad_release(h.n, kMouse);
        else if (drag.kind == Enc) {
            if (drag.rel) SDL_SetRelativeMouseMode(SDL_FALSE);
            if (!drag.moved && !drag.spun) enc_click(drag.k);  // a click = the F key above it
        }
        drag = Drag{};
        dirty = true;
    }
    void wheel(const SDL_MouseWheelEvent& e) {
        if (su_.open) return;
        int mx = 0, my = 0;
        SDL_GetMouseState(&mx, &my);
        if (pop) {
            const int part = pop_part(float(mx), float(my));
            if (part >= -1) {
                const int up = (e.direction == SDL_MOUSEWHEEL_FLIPPED ? -e.y : e.y) > 0 ? 1 : -1;
                if (part == 0) set_look(lcd_contrast + up, lcd_hue, lcd_inv);
                else if (part == 1) set_look(lcd_contrast, lcd_hue + up, lcd_inv);
                return;
            }
        }
        const int i = hit_at(float(mx), float(my));
        if (i < 0 || e.y == 0) return;
        const Hit& h = hits[size_t(i)];
        const int up = (e.direction == SDL_MOUSEWHEEL_FLIPPED ? -e.y : e.y) > 0 ? 1 : -1;
        const bool fine = SDL_GetModState() & KMOD_ALT;
        if (h.kind == Enc) enc_turn(h.k, up);
        else if (h.kind == Knob) {
            auto it = knob_idx.find(h.id);
            if (it == knob_idx.end()) return;
            set_knob(it->second, knob_v[size_t(it->second)] + up * (fine ? 0.004 : 0.02), false);
            show(knobs[size_t(it->second)].x, knobs[size_t(it->second)].y - 10, knob_text(it->second), 1200);
        } else if (h.kind == Sel) { set_fx(fx_pos + up, false); show(sel.x, sel.y - 12, sel.names[size_t(fx_pos)], 1400); }
    }
    // Normal map: QWERTYUIOP = SECTION A..J, ASDFGHJKL ZXCVBNM = TRACK 1..16.  On a naming page (naming = true) the
    // letters are alphabetical instead: A..J = SECTION A..J, K..Z = TRACK 1..16 (docs/PANEL_KEYS.md).
    static int key_code(SDL_Scancode s, bool naming) {
        switch (s) {
        case SDL_SCANCODE_1: return 0x24; case SDL_SCANCODE_2: return 0x25; case SDL_SCANCODE_3: return 0x26; case SDL_SCANCODE_4: return 0x2C;
        case SDL_SCANCODE_5: return 0x2D; case SDL_SCANCODE_6: return 0x2E; case SDL_SCANCODE_7: return 0x34; case SDL_SCANCODE_8: return 0x35;
        case SDL_SCANCODE_9: return 0x36; case SDL_SCANCODE_0: return 0x2F; case SDL_SCANCODE_MINUS: return 0x37;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return 0x27; case SDL_SCANCODE_ESCAPE: return 0x23;
        case SDL_SCANCODE_F1: return 0x38; case SDL_SCANCODE_F2: return 0x39; case SDL_SCANCODE_F3: return 0x3A; case SDL_SCANCODE_F4: return 0x3B;
        case SDL_SCANCODE_F5: return 0x03; case SDL_SCANCODE_F6: return 0x28; case SDL_SCANCODE_F7: return 0x29;
        case SDL_SCANCODE_F8: return 0x2A; case SDL_SCANCODE_F9: return 0x2B; case SDL_SCANCODE_F10: return 0x20; case SDL_SCANCODE_F11: return 0x21;
        case SDL_SCANCODE_F12: return 0x22; case SDL_SCANCODE_BACKSPACE: return 0x02; case SDL_SCANCODE_TAB: return 0x3D;
        case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return 0x40; case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return 0x04;
        case SDL_SCANCODE_LEFTBRACKET: return 0x42; case SDL_SCANCODE_RIGHTBRACKET: return 0x43; case SDL_SCANCODE_BACKSLASH: return 0x44;
        case SDL_SCANCODE_EQUALS: return 0x41; case SDL_SCANCODE_SEMICOLON: return 0x45; case SDL_SCANCODE_APOSTROPHE: return 0x46;
        case SDL_SCANCODE_COMMA: return 0x30; case SDL_SCANCODE_PERIOD: return 0x31; case SDL_SCANCODE_GRAVE: return 0x1F;
        default: break;
        }
        static const int sec[] = {0x05, 0x06, 0x07, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E};
        if (s < SDL_SCANCODE_A || s > SDL_SCANCODE_Z) return -1;
        const char c = char('A' + (s - SDL_SCANCODE_A));
        if (naming) return c <= 'J' ? sec[c - 'A'] : 0x08 + (c - 'K');
        static const char* rows = "QWERTYUIOP", *tracks = "ASDFGHJKLZXCVBNM";
        if (const char* p = std::strchr(rows, c)) return sec[p - rows];
        if (const char* p = std::strchr(tracks, c)) return 0x08 + int(p - tracks);
        return -1;
    }
    void enc_click(int k) {
        if (click_code >= 0) release(click_code, kClick);
        click_code = 0x38 + k; click_until = now_ms() + 120;
        press(click_code, kClick);
        show(marks[k].cx, marks[k].cy - 12, "F" + std::to_string(k + 1), 600);
    }
    static bool enc_key(SDL_Scancode s, int& k, int& d) {
        switch (s) {
        case SDL_SCANCODE_RIGHT: k = 0; d = 1; return true; case SDL_SCANCODE_LEFT: k = 0; d = -1; return true;
        case SDL_SCANCODE_UP: k = 1; d = 1; return true; case SDL_SCANCODE_DOWN: k = 1; d = -1; return true;
        case SDL_SCANCODE_PAGEUP: k = 2; d = 1; return true; case SDL_SCANCODE_PAGEDOWN: k = 2; d = -1; return true;
        case SDL_SCANCODE_HOME: k = 3; d = 1; return true; case SDL_SCANCODE_END: k = 3; d = -1; return true;
        default: return false;
        }
    }
    // Alt stands in for the keys a laptop keyboard may not have (docs/PANEL_KEYS.md): Alt+1..= = F1..F12, Alt+arrows =
    // encoders 3 and 4 (PgUp/PgDn, Home/End), Alt+Space = PAD 2.
    static int alt_code(SDL_Scancode s) {
        switch (s) {
        case SDL_SCANCODE_1: return 0x38; case SDL_SCANCODE_2: return 0x39; case SDL_SCANCODE_3: return 0x3A; case SDL_SCANCODE_4: return 0x3B;
        case SDL_SCANCODE_5: return 0x03; case SDL_SCANCODE_6: return 0x28; case SDL_SCANCODE_7: return 0x29; case SDL_SCANCODE_8: return 0x2A;
        case SDL_SCANCODE_9: return 0x2B; case SDL_SCANCODE_0: return 0x20; case SDL_SCANCODE_MINUS: return 0x21; case SDL_SCANCODE_EQUALS: return 0x22;
        default: return -1;
        }
    }
    static bool alt_enc_key(SDL_Scancode s, int& k, int& d) {
        switch (s) {
        case SDL_SCANCODE_UP: k = 2; d = 1; return true; case SDL_SCANCODE_DOWN: k = 2; d = -1; return true;
        case SDL_SCANCODE_RIGHT: k = 3; d = 1; return true; case SDL_SCANCODE_LEFT: k = 3; d = -1; return true;
        default: return false;
        }
    }
    void key(const SDL_KeyboardEvent& e, bool down) {
        const SDL_Scancode s = e.keysym.scancode;
        if (su_.open) {                                   // the setup dialog takes the keys (Esc closes its list, then it)
            if (down && s == SDL_SCANCODE_ESCAPE) { if (su_.drop >= 0) su_.drop = -1; else su_.open = false; dirty = true; }
            return;
        }
        if (menu_open && s == SDL_SCANCODE_ESCAPE) { if (down) { menu_open = false; pop = false; pop_drag = -1; dirty = true; } return; }
        const bool alt = e.keysym.mod & KMOD_ALT, gui = e.keysym.mod & KMOD_GUI;   // Ctrl is TRACK SELECT, not a modifier here
        int k = 0, d = 0;
        if (down && help && (s == SDL_SCANCODE_ESCAPE)) { help = false; dirty = true; return; }
        if (s == SDL_SCANCODE_ESCAPE && (pop || pop_drag >= 0)) { if (down) { pop = false; pop_drag = -1; dirty = true; } return; }   // closes the popup, not EXIT
        if (s == SDL_SCANCODE_SPACE || s == SDL_SCANCODE_DELETE) {
            const int n = s == SDL_SCANCODE_SPACE && !alt ? 0 : 1;
            if (down) { if (!e.repeat && !gui) pad_press(n, kKey + s, pad_vel); }
            else { pad_release(0, kKey + s); pad_release(1, kKey + s); }
            return;
        }
        if (alt && alt_enc_key(s, k, d)) { if (down) enc_turn(k, d); return; }
        if (enc_key(s, k, d)) { if (down && !alt) enc_turn(k, d); return; }
        if (!down) {
            auto it = key_held.find(s);
            if (it != key_held.end()) { release(it->second, kKey + s); key_held.erase(it); }
            return;
        }
        if (e.repeat || gui || key_held.count(s)) return;
        const int code = alt ? alt_code(s) : key_code(s, np.naming_.load());
        if (code < 0) return;
        key_held[s] = code; press(code, kKey + s);
    }
    void release_all_input() {                           // the window lost focus: nothing stays pressed by mistake
        for (auto& [code, why] : sources) {
            std::set<int> keep;
            for (int w : why) if (w == kHold || w == kFx) keep.insert(w);
            if (keep != why) { why = keep; notify(code); }
        }
        for (int n = 0; n < 2; ++n) if (pad_down[n]) pad_release(n, pad_down[n]);
        key_held.clear();
        if (drag.rel) SDL_SetRelativeMouseMode(SDL_FALSE);
        drag = Drag{};
    }

    // ================================================================================== state from the emulator
    uint32_t setup_seq_seen = 0; std::string setup_new, setup_res; bool setup_changed = false;
    void pull() {
        std::vector<std::pair<unsigned, uint8_t>> moves;
        std::vector<std::string> proll;
        bool lcd_new = false, first = false;
        uint8_t pots[Panel::kSlots];
        {
            std::lock_guard<std::mutex> g(np.mutex_);
            if (std::memcmp(leds, np.leds_, sizeof leds) != 0) { std::memcpy(leds, np.leds_, sizeof leds); dirty = true; }
            if (card_in != np.card_) { card_in = np.card_; dirty = true; }
            if (np.lcd_seq_ != lcd_seq && np.lcd_bits_.size() == lcd_bits.size()) { lcd_bits = np.lcd_bits_; lcd_seq = np.lcd_seq_; lcd_new = true; }
            moves.swap(np.pot_moves_);
            if (np.pots_valid_) { std::memcpy(pots, np.pots_, sizeof pots); first = true; np.pots_valid_ = false; }
            if (status != np.status_) { status = np.status_; dirty = true; }
            proll.swap(np.proll_in_);
            if (np.setup_seq_ != setup_seq_seen) { setup_seq_seen = np.setup_seq_; setup_new = np.setup_info_; setup_res = np.setup_result_; np.setup_result_.clear(); setup_changed = true; }
        }
        for (const std::string& m : proll) { Json j; if (Json::parse(m, &j)) pr.receive(j); }
        if (setup_changed) {
            setup_changed = false;
            if (!setup_new.empty()) {
                if (su_.open && setup_res.empty()) { SetupView t; setup_parse(setup_new, t); su_.audio_opts = t.audio_opts; su_.midi_in_opts = t.midi_in_opts; su_.midi_out_opts = t.midi_out_opts; }
                else if (su_.open) setup_parse(setup_new, su_);    // after an Apply: show what runs now
                setup_json = setup_new;
            }
            if (!setup_res.empty()) {
                Json j;
                if (Json::parse(setup_res, &j)) { su_.note = str(j.get("note")); su_.note_err = !(j.get("ok") && j.get("ok")->b); }
            }
            dirty = true;
        }
        if (lcd_new) { update_lcd(); dirty = true; }
        if (first)                                    // the emulator's knob positions when the window opened
            for (size_t i = 0; i < knobs.size(); ++i) {
                const int s = knobs[i].slot;
                if (s < 0 || restoring(s)) continue;           // MASTER EFFECT knobs from the settings file stay (MfxRestore)
                set_knob(int(i), pots[s] / 255.0, true); pot_raw[s] = pots[s];
            }
        for (auto& [slot, raw] : moves)
            for (size_t i = 0; i < knobs.size(); ++i)
                if (knobs[i].slot == int(slot)) { set_knob(int(i), raw / 255.0, true); pot_raw[slot] = raw; }
    }

    // ================================================================================== main loop
    bool open(std::string* err) {
        SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
        SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
        SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
        if (SDL_Init(SDL_INIT_VIDEO) != 0) { *err = std::string("SDL_Init: ") + SDL_GetError(); return false; }
        float ddpi = 96;
        if (SDL_GetDisplayDPI(0, &ddpi, nullptr, nullptr) == 0 && ddpi > 0) ui = std::clamp(ddpi / 96.f, 1.f, 3.f);
        load_settings();
        SDL_Rect usable{0, 0, 1280, 960};
        SDL_GetDisplayUsableBounds(0, &usable);
        int w = win_w, h = win_h;
        if (w < 400 || h < 300 || w > usable.w || h > usable.h) {     // first run: 90 % of the screen, panel aspect
            const float k = std::min(usable.w * 0.9f / 1956.f, usable.h * 0.9f / 1512.f);   // the panel at 3 px per unit
            w = int(1956 * k); h = int(1512 * k);
        }
        win = SDL_CreateWindow("RS7007", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h,
                               SDL_WINDOW_RESIZABLE | (win_max ? SDL_WINDOW_MAXIMIZED : 0));
        if (!win) { *err = std::string("SDL_CreateWindow: ") + SDL_GetError(); return false; }
        SDL_SetWindowMinimumSize(win, 400, 300);
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
        if (!ren) { *err = std::string("SDL_CreateRenderer: ") + SDL_GetError(); return false; }
        if (!load(err)) return false;
        worker = std::thread([this] { work(); });
        update_lcd();
        // as the page does at start: the effect type switch has one contact closed, the pad velocity input is set
        set_fx(fx_pos, true);
        // the MASTER EFFECT knobs where they were left: drawn there now, and turned there once the OS is ready
        static const int mfx_slot[4] = {6, 14, 22, 7};
        for (int i = 0; i < 4; ++i) {
            if (mfx_saved[i] < 0) continue;
            for (size_t n = 0; n < knobs.size(); ++n)
                if (knobs[n].slot == mfx_slot[i]) { knob_v[n] = mfx_saved[i] / 255.0; pot_raw[mfx_slot[i]] = uint8_t(mfx_saved[i]); }
            np.push({Event::Restore, mfx_slot[i], mfx_saved[i]});
        }
        np.push({Event::Pot, int(Panel::kPadVelocitySlot), 200});
        // the Piano Roll window: the page's messages, through the emulator thread (service())
        pr.font = &font_info; pr.font_em = font_em; pr.ui = ui;
        pr.send_on = [this](bool on) { np.proll_on_ = on; np.push({Event::Proll, on ? 1 : 0}); dirty = true; };
        pr.send_edit = [this](const std::string& j) { np.push({Event::ProllEdit, 0, 0, 0, j}); };
        pr.send_midi = [this](const std::vector<uint8_t>& b) { np.push({Event::Midi, 0, 0, 0, std::string(b.begin(), b.end())}); };
        if (np.log) pr.log = [this](const std::string& l) { np.push({Event::Info, 0, 0, 0, l}); };
        if (pr.enabled) { np.proll_on_ = true; np.push({Event::Proll, 1}); }
        if (np.pickup_.load()) np.push({Event::Pickup, 1});
        if (np.limiter_.load()) np.push({Event::Limiter, 1});
        return true;
    }
    void close() {
        if (worker.joinable()) {
            { std::lock_guard<std::mutex> g(wm); wquit = true; }
            wcv.notify_all();
            worker.join();
        }
        pr.shutdown();                                  // (its geometry first, for the settings)
        if (win) {
            const Uint32 f = SDL_GetWindowFlags(win);
            win_max = f & SDL_WINDOW_MAXIMIZED;
            if (!win_max) SDL_GetWindowSize(win, &win_w, &win_h);
            save_settings();
        }
        for (SDL_Texture* t : {base, lcd, disc, bar, ring, knob_tex}) if (t) SDL_DestroyTexture(t);
        for (State& st : states) if (st.tex) SDL_DestroyTexture(st.tex);
        for (auto& f : faces) if (f.second.tex) SDL_DestroyTexture(f.second.tex);
        if (ren) SDL_DestroyRenderer(ren);
        if (win) SDL_DestroyWindow(win);
        SDL_Quit();
    }
    void run() {
        uint64_t last_render = 0;
        while (!np.stop_.load()) {
            SDL_Event e;
            if (SDL_WaitEventTimeout(&e, 4)) {
                do {
                    // the Piano Roll's window: its own events (keys it does not use reach the panel, as on the page)
                    Uint32 wid = 0;
                    switch (e.type) {
                    case SDL_WINDOWEVENT: wid = e.window.windowID; break;
                    case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: wid = e.button.windowID; break;
                    case SDL_MOUSEMOTION: wid = e.motion.windowID; break;
                    case SDL_MOUSEWHEEL: wid = e.wheel.windowID; break;
                    case SDL_KEYDOWN: case SDL_KEYUP: wid = e.key.windowID; break;
                    default: break;
                    }
                    if (wid && pr.owns(wid)) {
                        if (!pr.event(e) && (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP)) key(e.key, e.type == SDL_KEYDOWN);
                        if (e.type == SDL_WINDOWEVENT) dirty = true;      // (the toolbar's Piano Roll button)
                        continue;
                    }
                    switch (e.type) {
                    case SDL_QUIT: np.quit_ = true; break;
                    case SDL_MOUSEBUTTONDOWN: mouse_down(e.button); break;
                    case SDL_MOUSEBUTTONUP: mouse_up(e.button); break;
                    case SDL_MOUSEMOTION: mouse_move(e.motion); break;
                    case SDL_MOUSEWHEEL: wheel(e.wheel); break;
                    case SDL_KEYDOWN: key(e.key, true); break;
                    case SDL_KEYUP: key(e.key, false); break;
                    case SDL_WINDOWEVENT:
                        if (e.window.event == SDL_WINDOWEVENT_CLOSE) np.quit_ = true;   // (with the Piano Roll open there is no SDL_QUIT)
                        if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) release_all_input();
                        if (e.window.event == SDL_WINDOWEVENT_LEAVE && drag.hit < 0) { hover = -1; menu_hover = -1; }
                        dirty = true;
                        break;
                    default: break;
                    }
                } while (SDL_PollEvent(&e));
            }
            // press-and-hold on an encoder spins it: 6 detents per second rising to 40 over 2.5 s
            if (drag.hit >= 0 && drag.kind == Enc && !drag.moved) {
                const uint64_t t = now_ms();
                if (t >= drag.next_tick) {
                    const double held = double(t - drag.hold_start) / 1000.0, rate = std::min(40.0, 6 + held * 14);
                    drag.spun = true; enc_turn(drag.k, drag.dir);
                    drag.next_tick = t + uint64_t(1000 / rate);
                }
            }
            if (click_code >= 0 && now_ms() >= click_until) { release(click_code, kClick); click_code = -1; }
            pull();
            const uint64_t t = now_ms();
            if (!readout.empty() && t >= ro_until && ro_until) { ro_until = 0; dirty = true; }
            const bool resize_due = want_w && (want_w != rw || want_h != rh) && t - want_since >= 120;
            if (collect_states()) dirty = true;               // states the worker has finished
            if (dirty || resize_due || t - last_render > 250) { render(); last_render = t; }
            pr.frame(t);
        }
    }
};

// ================================================================================================ NativePanel
NativePanel::NativePanel(Panel& panel) : panel_(panel) {}
NativePanel::~NativePanel() { stop(); }

void NativePanel::push(const Event& e) {
    std::lock_guard<std::mutex> g(mutex_);
    events_.push_back(e);
}

void NativePanel::set_status(const std::string& s) {
    std::lock_guard<std::mutex> g(mutex_);
    status_ = s;
}

void NativePanel::proll_message(const std::string& json) {
    std::lock_guard<std::mutex> g(mutex_);
    if (proll_in_.size() > 256) proll_in_.erase(proll_in_.begin());     // (nobody reads them: the window is closed)
    proll_in_.push_back(json);
}

void NativePanel::setup_info(const std::string& json) {
    std::lock_guard<std::mutex> g(mutex_);
    setup_info_ = json; ++setup_seq_;
}

void NativePanel::setup_result(const std::string& json) {
    std::lock_guard<std::mutex> g(mutex_);
    setup_result_ = json; ++setup_seq_;
}

void NativePanel::send_pot(unsigned slot, uint8_t raw) {
    std::lock_guard<std::mutex> g(mutex_);
    pot_moves_.push_back({slot, raw});
}

// ---- macOS: the window on the main thread -----------------------------------------------------------------------
// run_with_window_thread keeps the main thread waiting for a job; start() hands it the window (gui_main) when the
// program runs that way.
#ifdef __APPLE__
namespace {
std::mutex g_main_mutex;
std::condition_variable g_main_cv;
std::function<void()> g_main_job;
bool g_main_waiting = false, g_program_done = false;

bool post_to_main(std::function<void()> job) {
    std::lock_guard<std::mutex> g(g_main_mutex);
    if (!g_main_waiting || g_main_job) return false;
    g_main_job = std::move(job);
    g_main_cv.notify_all();
    return true;
}
}  // namespace

int run_with_window_thread(int (*fn)(int, char**), int argc, char** argv) {
    { std::lock_guard<std::mutex> g(g_main_mutex); g_main_waiting = true; }
    int rc = 0;
    std::thread program([&] {
        rc = fn(argc, argv);
        std::lock_guard<std::mutex> g(g_main_mutex);
        g_program_done = true;
        g_main_cv.notify_all();
    });
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> l(g_main_mutex);
            g_main_cv.wait(l, [] { return g_main_job || g_program_done; });
            if (!g_main_job) break;
            job = std::move(g_main_job);
            g_main_job = nullptr;
        }
        job();
    }
    program.join();
    return rc;
}
#else
int run_with_window_thread(int (*fn)(int, char**), int argc, char** argv) { return fn(argc, argv); }
#endif

bool NativePanel::start(std::string* err) {
    {
        std::lock_guard<std::mutex> g(mutex_);
        for (unsigned s = 0; s < Panel::kSlots; ++s) seen_pots_[s] = pots_[s] = panel_.pot(s);
        pots_valid_ = true;
        card_ = panel_.card();
    }
#ifdef __APPLE__
    on_main_ = post_to_main([this] { gui_main(); gui_done_ = true; });
#endif
    if (!on_main_) thread_ = std::thread([this] { gui_main(); });
    while (!started_.load() && !failed_.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (failed_.load()) {
        if (thread_.joinable()) thread_.join();
        if (err) *err = start_error_;
        return false;
    }
    return true;
}

void NativePanel::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    while (on_main_ && !gui_done_.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
}

void NativePanel::gui_main() {
    Gui g(*this);
    std::string err;
    if (!g.open(&err)) { start_error_ = err; g.close(); failed_ = true; return; }
    started_ = true;
    g.run();
    g.close();
}

void NativePanel::service() {
    std::vector<Event> ev;
    {
        std::lock_guard<std::mutex> g(mutex_);
        ev.swap(events_);
    }
    for (const Event& e : ev) {
        char b[96] = {0};
        switch (e.kind) {
        case Event::Sw:
            if (e.a != 0x59) { panel_.set_switch(unsigned(e.a), e.b != 0); if (on_switch) on_switch(unsigned(e.a), e.b != 0); }
            std::snprintf(b, sizeof b, "sw 0x%02X %s", unsigned(e.a), e.b ? "down" : "up");
            break;
        case Event::Pot: panel_.set_pot(unsigned(e.a), uint8_t(e.b)); if (unsigned(e.a) < Panel::kSlots) seen_pots_[e.a] = uint8_t(e.b); std::snprintf(b, sizeof b, "pot %d = %d", e.a, e.b); break;
        case Event::Enc:
            for (int i = 0; i < std::abs(e.b); ++i) panel_.encoder_step(unsigned(e.a), e.b > 0 ? 1 : -1);
            std::snprintf(b, sizeof b, "encoder %d %s%d", e.a, e.b > 0 ? "+" : "", e.b);
            break;
        case Event::Pad:
            if (e.b) panel_.set_pot(Panel::kPadVelocitySlot, Panel::pad_reading(unsigned(std::clamp(e.c, 1, 127))));
            panel_.pad(unsigned(e.a), e.b != 0);
            if (e.b) std::snprintf(b, sizeof b, "pad %d down vel %d", e.a, e.c); else std::snprintf(b, sizeof b, "pad %d up", e.a);
            break;
        case Event::Card: panel_.set_card(e.a != 0); std::snprintf(b, sizeof b, "card %s", e.a ? "inserted" : "ejected"); break;
        case Event::Pickup: if (on_pickup) on_pickup(e.a != 0); std::snprintf(b, sizeof b, "midi cc pickup %s", e.a ? "on" : "off"); break;
        case Event::Limiter: if (on_limiter) on_limiter(e.a != 0); std::snprintf(b, sizeof b, "limiter %s", e.a ? "on" : "off"); break;
        case Event::Info: if (log) log(e.s); break;
        case Event::Proll: if (on_proll) on_proll(e.a != 0); std::snprintf(b, sizeof b, "piano roll %s", e.a ? "on" : "off"); break;
        case Event::ProllEdit: if (on_proll_edit) on_proll_edit(e.s); std::snprintf(b, sizeof b, "piano roll edit (%zu bytes)", e.s.size()); break;
        case Event::Setup: if (on_setup) on_setup(e.s); std::snprintf(b, sizeof b, "setup apply"); break;
        case Event::Midi: if (on_midi_in) on_midi_in(std::vector<uint8_t>(e.s.begin(), e.s.end())); std::snprintf(b, sizeof b, "midi in %zu bytes", e.s.size()); break;
        case Event::Restore: if (on_mfx_restore) on_mfx_restore(unsigned(e.a), uint8_t(e.b)); std::snprintf(b, sizeof b, "restore pot %d = %d", e.a, e.b); break;
        }
        if (log && b[0]) log(b);
    }
    // knobs turned by someone else (the browser page, MIDI CCs): the window's pointers follow
    {
        std::lock_guard<std::mutex> g(mutex_);
        for (unsigned s = 0; s < Panel::kSlots; ++s) {
            const uint8_t v = panel_.pot(s);
            if (s == Panel::kPadVelocitySlot || v == seen_pots_[s]) continue;
            seen_pots_[s] = v;
            pot_moves_.push_back({s, v});
        }
    }
    // publish
    std::vector<uint8_t> bits;
    const uint64_t t = now_ms();
    if (lcd_ && t - last_lcd_ms_ >= 20) {
        last_lcd_ms_ = t;
        std::vector<uint8_t> packed; int w = 0, h = 0;
        if (lcd_(packed, w, h) && w > 0 && h > 0) {
            bits.assign(240 * 64, 0);
            const int stride = (w + 7) / 8;
            for (int y = 0; y < std::min(h, 64); ++y)
                for (int x = 0; x < std::min(w, 240); ++x)
                    bits[size_t(y) * 240 + x] = (packed[size_t(y) * stride + (x >> 3)] >> (7 - (x & 7))) & 1;
        }
    }
    std::lock_guard<std::mutex> g(mutex_);
    for (unsigned i = 0; i < Panel::kLedGroups; ++i) leds_[i] = panel_.led_word(i);
    card_ = panel_.card();
    if (!bits.empty() && bits != lcd_bits_) { lcd_bits_.swap(bits); ++lcd_seq_; }
}

}  // namespace rs7000lcd

#include "native_piano_roll.inl"
