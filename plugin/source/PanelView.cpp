// The front panel in JUCE.  A port of NativePanel::Gui (src/native_panel.cpp); the comments there apply here too.
#include "PanelView.h"

#include "PluginProcessor.h"

#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#define STB_IMAGE_IMPLEMENTATION                  // (only its zlib decoder: the artwork and the font are zlib streams)
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wsign-compare"
#if !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#endif
#include "stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <lunasvg.h>

#include "rs7000lcd/panel_bridge.hpp"     // Json

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace rs7000lcd::native_assets {
extern const unsigned char panel_svg_z[]; extern const size_t panel_svg_z_size;
extern const unsigned char font_ttf_z[]; extern const size_t font_ttf_z_size;
extern const unsigned char knob_strip_png[]; extern const size_t knob_strip_png_size;
extern const char index_json[];
}  // namespace rs7000lcd::native_assets

#ifndef RS7007_VERSION
#define RS7007_VERSION "dev"                              // (plugin/CMakeLists.txt sets both)
#endif
#ifndef RS7007_HOMEPAGE
#define RS7007_HOMEPAGE "https://github.com/sneak-thief/RS7007"
#endif

namespace rs7007 {

using rs7000lcd::Json;
namespace native_assets = rs7000lcd::native_assets;

namespace {
using clk = std::chrono::steady_clock;
uint64_t now_ms() { return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(clk::now().time_since_epoch()).count()); }
double norm_deg(double a) { return std::fmod(std::fmod(a, 360.0) + 540.0, 360.0) - 180.0; }
double num(const Json* j, double d = 0) { return j && j->is_num() ? j->num : d; }
std::string str(const Json* j) { return j && j->type == Json::Type::String ? j->str : std::string(); }
juce::Colour rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) { return juce::Colour(r, g, b, a); }

// ---- the LCD's look: the browser page's colours and arithmetic (ui/web/panel.js), as native_panel.cpp ----
using Rgb = std::array<double, 3>;
const Rgb LCD_BG{0xB7, 0xBD, 0x0D}, LCD_FG{0x18, 0x22, 0x10}, LCD_GAP{0xA5, 0xAA, 0x0C};
const Rgb LCD_WHITE_BG{0xF0, 0xF1, 0xEC}, LCD_WHITE_FG{0x1A, 0x1C, 0x1E}, LCD_WHITE_GAP{0xD8, 0xD9, 0xD4};
constexpr double LCD_LINE = 1.0 / 8;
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
bool from_oklch(double L, double C, double h, Rgb& out) {
    const double A = C * std::cos(h), B = C * std::sin(h);
    const double l = std::pow(L + 0.3963377774 * A + 0.2158037573 * B, 3), m = std::pow(L - 0.1055613458 * A - 0.0638541728 * B, 3),
                 q = std::pow(L - 0.0894841775 * A - 1.2914855480 * B, 3);
    const double v[3] = {4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * q, -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * q,
                         -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * q};
    for (double x : v) if (x < -1e-4 || x > 1 + 1e-4) return false;
    for (int i = 0; i < 3; ++i) out[i] = std::round(gam(std::clamp(v[i], 0.0, 1.0)));
    return true;
}
Rgb hue_turn(const Rgb& rgb, double turn) {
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
    const double shade = std::max(0.0, k - 0.7) / 0.3 * 0.18;
    const Rgb bg = mix(BG, FG, shade), gap = mix(GAP, FG, shade);
    if (!inv) return {bg, fg, gap};
    return {fg, bg, mix(fg, black, 0.18)};
}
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

enum Why { kMouse = 1, kHold = 2, kClick = 4, kKey = 1000 };   // kKey + key code
constexpr uint32_t kBackdrop = 0xFF16171Au;

// an ARGB image from premultiplied 0xAARRGGBB pixels
juce::Image to_image(const std::vector<uint32_t>& px, int w, int h, bool alpha) {
    juce::Image img(alpha ? juce::Image::ARGB : juce::Image::RGB, w, h, false, juce::SoftwareImageType());
    juce::Image::BitmapData bd(img, juce::Image::BitmapData::writeOnly);
    for (int y = 0; y < h; ++y) {
        uint8_t* row = bd.getLinePointer(y);
        const uint32_t* src = &px[size_t(y) * size_t(w)];
        if (alpha && bd.pixelStride == 4) { std::memcpy(row, src, size_t(w) * 4); continue; }
        for (int x = 0; x < w; ++x) {
            const uint32_t p = src[x];
            uint8_t* d = row + x * bd.pixelStride;
            if (bd.pixelStride == 4) std::memcpy(d, &p, 4);
            else { d[0] = uint8_t(p); d[1] = uint8_t(p >> 8); d[2] = uint8_t(p >> 16); }   // (JUCE's RGB: B, G, R in memory)
        }
    }
    return img;
}
}  // namespace

// ================================================================================================ the view
struct PanelView::Impl {
    PanelView& v;
    Processor& proc;
    PanelLink& link;
    Impl(PanelView& view, Processor& p) : v(view), proc(p), link(p.link) {}

    bool ok = false;
    juce::String load_error;
    // ---- geometry (panel units = the SVG viewBox) ----
    double vx = 0, vy = 0, vw = 0, vh = 0, S = 3; int W = 0, H = 0;
    double mn_x = 78.44, mn_y = 227.2, mn_w = 7.97, mn_h = 8.52;     // the menu icon, left of MASTER EFFECT (index "menu")
    std::unique_ptr<lunasvg::Document> doc;
    struct Set { std::string id, attr, on, off; };
    struct State {
        double bx, by, bw, bh;
        std::vector<Set> set;
        juce::Image img; int px = 0, py = 0, pw = 0, ph = 0;
        bool done = false;
    };
    std::vector<State> states;
    std::map<int, int> led_patch;
    std::map<std::string, int> face_patch;
    int card_patch = -1;
    int rw = 0, rh = 0;
    float zr = 1;
    juce::Image base;
    std::vector<uint32_t> base_px;
    int want_w = 0, want_h = 0; uint64_t want_since = 0;
    struct Job { uint64_t gen = 0; int rw = 0, rh = 0; float k = 1; std::shared_ptr<const std::vector<uint32_t>> base; };
    struct Done { uint64_t gen; int idx; int px, py, pw, ph; std::vector<uint32_t> pixels; };
    std::thread worker;
    std::mutex wm;
    std::condition_variable wcv;
    Job job; bool job_new = false, wquit = false;
    std::deque<int> urgent;
    std::vector<Done> done_q;
    uint64_t gen = 0;
    std::string svg_text;
    juce::Typeface::Ptr typeface;
    // The knobs (and the effect selector and the encoders) are pictures, as on the page and in the panel window: a strip
    // of knob_frames frames over one notch period (ui/knob_render.py); each shows the frame for its angle.
    juce::Image knob_strip;
    int knob_frames = 16, knob_fw = 0, knob_fh = 0;
    struct KnobPic { std::string id; double x, y, w, h; };
    std::vector<KnobPic> knob_pics;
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
    double lcdw_y = 0, lcdw_h = 0;

    // ---- state ----
    std::map<int, std::set<int>> sources;
    std::map<int, bool> sw_state;
    std::vector<double> knob_v;
    uint8_t pot_raw[PanelLink::kSlots] = {};
    double enc_angle[4] = {};                          // degrees: 7.5 per detent (a third of the knob's notch spacing)
    int pad_down[2] = {0, 0};
    int pad_vel = 100;
    PanelLink::View view;
    std::vector<uint8_t> lcd_bits = std::vector<uint8_t>(240 * 64, 0);
    uint32_t lcd_seq = 0;
    bool help = false;
    juce::Image lcd_img;
    int lcd_tw = 0, lcd_th = 0; bool lcd_stale = true;
    LcdAxis lcd_ax, lcd_ay;
    bool pop = false; int pop_drag = -1, pop_hover = -1;
    std::string readout; double ro_x = 0, ro_y = 0; uint64_t ro_until = 0;
    int hover = -1, menu_hover = -1;
    struct Drag {
        int hit = -1; Kind kind = Btn; bool right = false; float x = 0, y = 0, x0 = 0, y0 = 0; double v0 = 0, acc = 0;
        int k = 0, dir = 1; bool spun = false, moved = false, rel = false; uint64_t hold_start = 0, next_tick = 0;
    } drag;
    std::string last_knob_down; uint64_t last_knob_t = 0;
    std::map<int, int> key_held;                      // JUCE key code -> the panel code it pressed
    bool shift_down = false, ctrl_down = false;
    int click_code = -1; uint64_t click_until = 0;
    bool dirty = true;
    Processor::Status last_status = Processor::Status::Idle;
    juce::String last_status_text;

    // ---- view transform (logical pixels) ----
    float ox = 0, oy = 0, z = 1;
    void layout() {
        const float w = float(v.getWidth()), h = float(v.getHeight());
        z = std::min(w / float(W), std::max(1.f, h) / float(H));
        ox = std::round((w - float(W) * z) / 2);
        oy = std::round((h - float(H) * z) / 2);
    }
    float sx(double u) const { return ox + float((u - vx) * S) * z; }
    float sy(double u) const { return oy + float((u - vy) * S) * z; }
    float su(double u) const { return float(u * S) * z; }
    double ux(float px) const { return (px - ox) / (S * z) + vx; }
    double uy(float py) const { return (py - oy) / (S * z) + vy; }

    // ================================================================================== the artwork
    void raster(int w, int h) {
        rw = std::max(1, w); rh = std::max(1, h);
        zr = float(rw) / float(W);
        base_px.assign(size_t(rw) * size_t(rh), kBackdrop);
        lunasvg::Bitmap bm(reinterpret_cast<uint8_t*>(base_px.data()), rw, rh, rw * 4);
        const float k = float(rw) / float(vw);
        doc->render(bm, lunasvg::Matrix(k, 0, 0, k, 0, 0));
        base = to_image(base_px, rw, rh, false);
        for (State& st : states) { st.img = {}; st.done = false; }
        std::lock_guard<std::mutex> g(wm);
        job = Job{++gen, rw, rh, k, std::make_shared<const std::vector<uint32_t>>(base_px)};
        job_new = true; urgent.clear();
        wcv.notify_one();
    }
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
    Done draw_state(lunasvg::Document& d, std::vector<std::pair<lunasvg::Element, const Set*>>& set, const State& st, const Job& j) const {
        Done r{0, 0, 0, 0, 0, 0, {}};
        const float k = j.k;
        const int x0 = std::clamp(int(std::floor((st.bx - vx) * k)), 0, j.rw), y0 = std::clamp(int(std::floor((st.by - vy) * k)), 0, j.rh);
        const int x1 = std::clamp(int(std::ceil((st.bx + st.bw - vx) * k)), 0, j.rw), y1 = std::clamp(int(std::ceil((st.by + st.bh - vy) * k)), 0, j.rh);
        const int w = x1 - x0, h = y1 - y0;
        if (w <= 0 || h <= 0) return r;
        std::vector<uint32_t> px(size_t(w) * size_t(h), kBackdrop);
        for (auto& e : set) e.first.setAttribute(e.second->attr, e.second->on);
        lunasvg::Bitmap bm(reinterpret_cast<uint8_t*>(px.data()), w, h, w * 4);
        d.render(bm, lunasvg::Matrix(k, 0, 0, k, -float(x0), -float(y0)));
        for (auto it = set.rbegin(); it != set.rend(); ++it) it->first.setAttribute(it->second->attr, it->second->off);
        const std::vector<uint32_t>& base_ = *j.base;
        int mx0 = w, my0 = h, mx1 = -1, my1 = -1;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                uint32_t& p = px[size_t(y) * size_t(w) + size_t(x)];
                const uint32_t b = base_[size_t(y0 + y) * size_t(j.rw) + size_t(x0 + x)];
                const bool same = std::abs(int(p & 0xFF) - int(b & 0xFF)) <= 2 && std::abs(int((p >> 8) & 0xFF) - int((b >> 8) & 0xFF)) <= 2 &&
                                  std::abs(int((p >> 16) & 0xFF) - int((b >> 16) & 0xFF)) <= 2;
                if (same) p = 0;                                     // transparent (premultiplied: all zero)
                else { p |= 0xFF000000u; mx0 = std::min(mx0, x); my0 = std::min(my0, y); mx1 = std::max(mx1, x); my1 = std::max(my1, y); }
            }
        if (mx1 < 0) return r;
        r.px = x0 + mx0; r.py = y0 + my0; r.pw = mx1 - mx0 + 1; r.ph = my1 - my0 + 1;
        r.pixels.resize(size_t(r.pw) * size_t(r.ph));
        for (int y = 0; y < r.ph; ++y) std::memcpy(&r.pixels[size_t(y) * size_t(r.pw)], &px[size_t(my0 + y) * size_t(w) + size_t(mx0)], size_t(r.pw) * 4);
        return r;
    }
    bool collect_states() {
        std::vector<Done> q;
        { std::lock_guard<std::mutex> g(wm); q.swap(done_q); }
        bool any = false;
        for (Done& r : q) {
            if (r.gen != gen) continue;
            State& st = states[size_t(r.idx)];
            if (st.done) continue;
            st.done = true; any = true;
            if (r.pixels.empty()) continue;
            st.img = to_image(r.pixels, r.pw, r.ph, true);
            st.px = r.px; st.py = r.py; st.pw = r.pw; st.ph = r.ph;
        }
        return any;
    }

    // ---- text ----
    juce::Font font(float size) const {             // size = the em, as the toolbar's CSS
        juce::Font f(typeface);
        return f.withPointHeight(size);
    }
    float text_width(const std::string& s, float size) const { return font(size).getStringWidthFloat(juce::String(s)); }
    void text(juce::Graphics& g, float x, float y, const std::string& s, float size, juce::Colour c) const {   // y = top of the line
        const juce::Font f = font(size);
        g.setFont(f); g.setColour(c);
        g.drawSingleLineText(juce::String(s), int(std::round(x)), int(std::round(y + f.getAscent())));
    }

    bool load() {
        Json j;
        if (!Json::parse(native_assets::index_json, &j) || j.type != Json::Type::Object) { load_error = "bad built-in panel index"; return false; }
        S = num(j.get("scale"), 3);
        const Json* vv = j.get("view");
        vx = num(&vv->arr[0]); vy = num(&vv->arr[1]); vw = num(&vv->arr[2]); vh = num(&vv->arr[3]);
        W = int(num(&j.get("size")->arr[0])); H = int(num(&j.get("size")->arr[1]));
        static std::vector<unsigned char> ttf;                  // lunasvg keeps a pointer to it: for the whole run
        static std::once_flag once;
        std::call_once(once, [&] {
            int n = 0;
            char* t = stbi_zlib_decode_malloc(reinterpret_cast<const char*>(native_assets::font_ttf_z), int(native_assets::font_ttf_z_size), &n);
            if (!t) return;
            ttf.assign(t, t + n); STBI_FREE(t);
            lunasvg_add_font_face_from_data(str(j.get("font")->get("family")).c_str(), false, false, ttf.data(), ttf.size(), nullptr, nullptr);
        });
        if (ttf.empty()) { load_error = "cannot unpack the built-in font"; return false; }
        typeface = juce::Typeface::createSystemTypefaceFor(ttf.data(), ttf.size());
        {
            int n = 0;
            char* t = stbi_zlib_decode_malloc(reinterpret_cast<const char*>(native_assets::panel_svg_z), int(native_assets::panel_svg_z_size), &n);
            if (!t) { load_error = "cannot unpack the built-in panel artwork"; return false; }
            svg_text.assign(t, size_t(n));
            STBI_FREE(t);
            doc = lunasvg::Document::loadFromData(svg_text);
            if (!doc) { load_error = "cannot read the built-in panel artwork"; return false; }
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
        knob_frames = std::max(1, int(num(j.get("knob_frames"), 16)));
        if (const Json* kp = j.get("knob_pics"); kp && kp->type == Json::Type::Array)
            for (const Json& k : kp->arr) knob_pics.push_back(KnobPic{str(k.get("id")), num(k.get("x")), num(k.get("y")), num(k.get("w")), num(k.get("h"))});
        knob_strip = juce::ImageFileFormat::loadFrom(native_assets::knob_strip_png, native_assets::knob_strip_png_size);
        if (knob_strip.isValid()) { knob_fw = knob_strip.getWidth() / knob_frames; knob_fh = knob_strip.getHeight(); }
        knob_v.assign(knobs.size(), 0);
        // the knobs where the machine has them
        link.pots(pot_raw);
        for (size_t i = 0; i < knobs.size(); ++i) {
            const KnobDef& k = knobs[i];
            knob_v[i] = k.slot >= 0 ? pot_raw[k.slot] / 255.0 : k.id == "master_vol" ? link.master_vol.load() : k.id == "rec_vol" ? link.rec_vol.load() : k.value;
        }
        return true;
    }
    void start_worker() { worker = std::thread([this] { work(); }); }
    void stop_worker() {
        if (!worker.joinable()) return;
        { std::lock_guard<std::mutex> g(wm); wquit = true; }
        wcv.notify_all();
        worker.join();
    }

    // ================================================================================== input -> the machine
    void notify(int code) {
        const bool down = !sources[code].empty();
        if (sw_state[code] == down) return;
        sw_state[code] = down;
        link.push({PanelEvent::Sw, code, down ? 1 : 0});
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

    void set_knob(int i, double val, bool quiet) {
        val = std::clamp(val, 0.0, 1.0);
        knob_v[size_t(i)] = val;
        const KnobDef& k = knobs[size_t(i)];
        if (k.slot >= 0) {
            const int raw = int(std::lround(val * 255));
            if (raw != pot_raw[k.slot]) { pot_raw[k.slot] = uint8_t(raw); if (!quiet) link.push({PanelEvent::Pot, k.slot, raw}); }
        } else if (k.id == "master_vol") link.master_vol = val;
        else if (k.id == "rec_vol") link.rec_vol = val;
        dirty = true;
    }
    bool led(int id) const { return ((view.leds[(id >> 4) & 15] >> (id & 15)) & 1) != 0; }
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
    int fx_pos() const { return std::clamp(link.fx_pos.load(), 0, 7); }
    void set_fx(int k) { link.fx_pos = std::clamp(k, 0, 7); dirty = true; }
    int fx_from_point(double px, double py) const {
        const double a = std::atan2(-(py - sel.y), px - sel.x) * 180 / M_PI;
        int best = 0; double bd = 1e9;
        for (int k = 0; k < 8; ++k) { const double d = std::fabs(norm_deg(a - (sel.ang0 - k * sel.step))); if (d < bd) { bd = d; best = k; } }
        return best;
    }
    int enc_total[4] = {}; uint64_t enc_last[4] = {};
    void enc_show(int k, int d) {
        const uint64_t t = now_ms();
        if (t - enc_last[k] > 900) enc_total[k] = 0;
        enc_total[k] += d; enc_last[k] = t;
        char b[48]; std::snprintf(b, sizeof b, "ENC %d  %s%d", k + 1, enc_total[k] > 0 ? "+" : "", enc_total[k]);
        show(marks[k].cx, marks[k].cy - 12, b, 900);
    }
    void enc_turn(int k, int d) {
        if (!d) return;
        enc_angle[k] = std::fmod(std::fmod(enc_angle[k] + d * 7.5, 360.0) + 360.0, 360.0);
        for (int left = d; left != 0;) { const int n = std::clamp(left, -64, 64); link.push({PanelEvent::Enc, k, n}); left -= n; }
        enc_show(k, d);
        dirty = true;
    }
    void pad_press(int n, int why, int vel) {
        if (pad_down[n]) return;
        pad_down[n] = why;
        link.push({PanelEvent::Pad, n, 1, vel});
        dirty = true;
    }
    void pad_release(int n, int why) {
        if (pad_down[n] != why) return;
        pad_down[n] = 0;
        link.push({PanelEvent::Pad, n, 0, 0});
        dirty = true;
    }
    void show(double x, double y, const std::string& t, int ms) { readout = t; ro_x = x; ro_y = y; ro_until = now_ms() + uint64_t(ms); dirty = true; }

    // ================================================================================== drawing helpers
    void patch(juce::Graphics& g, int idx) {
        if (idx < 0) return;
        State& st = states[size_t(idx)];
        if (!st.done) {
            std::lock_guard<std::mutex> l(wm);
            if (std::find(urgent.begin(), urgent.end(), idx) == urgent.end()) { urgent.push_back(idx); wcv.notify_one(); }
            return;
        }
        if (!st.img.isValid()) return;
        const float k = z / zr;                                         // logical pixels per raster pixel
        g.drawImage(st.img, juce::Rectangle<float>(ox + st.px * k, oy + st.py * k, st.pw * k, st.ph * k));
    }
    static void line(juce::Graphics& g, float x1, float y1, float x2, float y2, float w, juce::Colour c) {
        juce::Path p; p.startNewSubPath(x1, y1); p.lineTo(x2, y2);
        g.setColour(c);
        g.strokePath(p, juce::PathStrokeType(w, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    static void dot(juce::Graphics& g, float x, float y, float r, juce::Colour c) { g.setColour(c); g.fillEllipse(x - r, y - r, 2 * r, 2 * r); }
    static void rot(double a, double cx, double cy, double& x, double& y) {
        const double r = a * M_PI / 180, dx = x - cx, dy = y - cy;
        x = cx + dx * std::cos(r) - dy * std::sin(r);
        y = cy + dx * std::sin(r) + dy * std::cos(r);
    }
    void pointer(juce::Graphics& g, const Ptr& p, double a, double width, juce::Colour c) {
        double x1 = p.x1, y1 = p.y1, x2 = p.x2, y2 = p.y2;
        rot(a, p.cx, p.cy, x1, y1); rot(a, p.cx, p.cy, x2, y2);
        line(g, sx(x1), sy(y1), sx(x2), sy(y2), std::max(1.f, su(width)), c);
    }
    static void fill(juce::Graphics& g, float x, float y, float w, float h, juce::Colour c) { g.setColour(c); g.fillRect(x, y, w, h); }
    static void frame(juce::Graphics& g, float x, float y, float w, float h, float t, juce::Colour c) { g.setColour(c); g.drawRect(x, y, w, h, t); }
    static void rrect(juce::Graphics& g, float x, float y, float w, float h, float r, juce::Colour c) {
        g.setColour(c); g.fillRoundedRectangle(x, y, w, h, std::min({r, w / 2, h / 2}));
    }
    static void rbutton(juce::Graphics& g, float x, float y, float w, float h, juce::Colour f, juce::Colour l, float r = 6) {
        rrect(g, x, y, w, h, r, l);
        rrect(g, x + 1, y + 1, w - 2, h - 2, std::max(0.f, r - 1), f);
    }

    // ---- the menu: the drawn icon left of MASTER EFFECT opens it (hit kind "menu"), as on the page and in the panel
    // window.  Setup is the plug-in's (ROM files, card folder, MIDI); the host does the audio.
    enum MenuId { kProll, kPickup, kContrast, kCard, kKeys, kSetup, kHome, kVersion };
    struct MenuItem { int id; std::string label; float x, y, w, h; };
    std::vector<MenuItem> menu_items;
    bool menu_open = false;
    // the format this instance was loaded as (the CLAP wrapper leaves JUCE's wrapper type unset)
    std::string format_name() const {
        switch (proc.wrapperType) {
        case juce::AudioProcessor::wrapperType_VST3: return "VST3";
        case juce::AudioProcessor::wrapperType_AudioUnit: return "AU";
        case juce::AudioProcessor::wrapperType_Standalone: return "Standalone";
        default: return "CLAP";
        }
    }
    std::string menu_label(int id) const {
        switch (id) {
        case kProll: return "Piano Roll"; case kPickup: return "MIDI CC Pickup"; case kContrast: return "LCD Contrast";
        case kHome: return "RS7007 on GitHub"; case kVersion: return "RS7007 " + format_name() + " " RS7007_VERSION;
        case kCard: return view.card ? "Card in (eject)" : "Card out (insert)"; case kKeys: return "Keys";
        default: return "Setup...";
        }
    }
    void layout_menu() {
        menu_items.clear();
        const float fs = 14, h = 30;
        float w = 0;
        for (int id : {kProll, kPickup, kContrast, kCard, kKeys, kSetup, kHome, kVersion}) w = std::max(w, text_width(menu_label(id), fs));
        w = std::round(w + 24 + 28);
        const float x = std::round(sx(mn_x)) + 6;
        float y = std::round(sy(mn_y + mn_h + 1.5)) + 6;
        for (int id : {kProll, kPickup, kContrast, kCard, kKeys, kSetup, kHome, kVersion}) { menu_items.push_back({id, menu_label(id), x, y, w, h}); y += h + 2; }
    }
    int menu_hit(float x, float y) const {
        if (!menu_open) return -1;
        for (size_t i = 0; i < menu_items.size(); ++i) {
            const MenuItem& m = menu_items[i];
            if (x >= m.x && x < m.x + m.w && y >= m.y && y < m.y + m.h) return int(i);
        }
        return -1;
    }
    bool menu_box(float x, float y) const {
        if (!menu_open || menu_items.empty()) return false;
        const MenuItem& a = menu_items.front(); const MenuItem& b = menu_items.back();
        return x >= a.x - 6 && x < a.x + a.w + 6 && y >= a.y - 6 && y < b.y + b.h + 6;
    }
    bool menu_checked(int id) const {
        return (id == kProll && v.proll_on && v.proll_on()) || (id == kPickup && link.pickup.load()) || (id == kContrast && pop) || (id == kKeys && help) || (id == kCard && view.card);
    }
    void menu_click(int i) {
        const int id = menu_items[size_t(i)].id;
        if (id == kVersion) return;                                     // (a line of text)
        if (id == kHome) { menu_open = false; dirty = true; juce::URL(RS7007_HOMEPAGE).launchInDefaultBrowser(); return; }
        if (id == kProll) { if (v.on_proll) v.on_proll(); }          // a check mark, as MIDI CC Pickup
        else if (id == kPickup) { const bool on = !link.pickup.load(); link.pickup = on; link.push({PanelEvent::Pickup, on ? 1 : 0}); }
        else if (id == kContrast) { pop = !pop; pop_drag = -1; }
        else if (id == kCard) link.push({PanelEvent::Card, view.card ? 0 : 1});
        else if (id == kKeys) { help = !help; menu_open = false; }
        else if (id == kSetup) { menu_open = false; pop = false; if (v.on_setup) v.on_setup(); }
        dirty = true;
    }
    void draw_menu(juce::Graphics& g) {
        if (link.naming.load()) {                         // a naming page: the letter keys are alphabetical
            const float fs = std::max(6.f, su(5.4)), x = sx(mn_x + mn_w + 1.6), y = sy(mn_y + .3), h = su(mn_h - .6);
            const float w = std::round(text_width("ABC", fs) + 2 * su(2.4));
            rrect(g, x, y, w, h, su(1.5), rgba(0xff, 0x9d, 0x1a));
            text(g, x + su(2.4), y + (h - fs * 1.15f) / 2, "ABC", fs, rgba(0x11, 0x11, 0x11));
        }
        if (menu_open || menu_hover_icon) fill(g, sx(mn_x - 1.5), sy(mn_y - 1.5), su(mn_w + 3), su(mn_h + 3), rgba(0xff, 0x9d, 0x1a, 0x55));
        layout_menu();
        if (!menu_open) return;
        const MenuItem& a = menu_items.front(); const MenuItem& b = menu_items.back();
        const float bx = a.x - 6, by = a.y - 6, bw = a.w + 12, bh = b.y + b.h - a.y + 12;
        rrect(g, bx + 2, by + 8, bw, bh, 10, rgba(0, 0, 0, 0x60));
        rbutton(g, bx, by, bw, bh, rgba(0x1f, 0x21, 0x25, 0xf5), rgba(0x34, 0x37, 0x3d), 10);
        for (size_t i = 0; i < menu_items.size(); ++i) {
            const MenuItem& m = menu_items[i];
            const bool on = menu_checked(m.id);
            if (m.id == kVersion) {                              // the version: a quiet line, not an item
                text(g, m.x + 12, m.y + (m.h - 12 * 1.2f) / 2, m.label, 12, rgba(0x9a, 0x9e, 0xa7));
                continue;
            }
            if (int(i) == menu_hover || on) rrect(g, m.x, m.y, m.w, m.h, 6, rgba(0x2b, 0x2e, 0x34));
            if (on) {
                const float cx = m.x + m.w - 18, cy = m.y + m.h / 2;
                line(g, cx - 5, cy, cx - 1.5f, cy + 3.5f, 2, rgba(0xff, 0x9d, 0x1a));
                line(g, cx - 1.5f, cy + 3.5f, cx + 5, cy - 4, 2, rgba(0xff, 0x9d, 0x1a));
            }
            text(g, m.x + 12, m.y + (m.h - 14 * 1.2f) / 2, m.label, 14, rgba(0xe8, 0xe9, 0xec));
        }
    }
    bool menu_hover_icon = false;

    // ---- the LCD Contrast popup ----
    struct PopGeo { float x, y, w, h, col[2], sl_top, sl_h, inv_x, inv_y, inv_w, inv_h, rs_x, rs_y, rs_w, rs_h; };
    PopGeo pop_geo() const {
        PopGeo g{};
        const MenuItem* b = nullptr;
        for (const MenuItem& t : menu_items) if (t.id == kContrast) b = &t;
        const float cw = 46, gap = 14, pad = 10;
        g.w = std::round(2 * cw + gap + 2 * pad);
        g.sl_h = 160;
        g.h = std::round(pad + 16 + 8 + g.sl_h + 8 + 14 + 8 + 18 + 8 + 20 + 8);
        const float ow = float(v.getWidth());
        const float oh = float(v.getHeight());
        g.x = std::round(std::clamp(b ? b->x + b->w + 18 : ow / 2 - g.w / 2, 4.f, std::max(4.f, ow - g.w - 4)));   // right of the menu
        g.y = std::round(std::clamp(b ? b->y - 6 : sy(mn_y + mn_h), 4.f, std::max(4.f, oh - g.h - 4)));
        g.col[0] = g.x + pad + cw / 2; g.col[1] = g.x + pad + cw + gap + cw / 2;
        g.sl_top = g.y + pad + 16 + 8;
        const float row = g.sl_top + g.sl_h + 8 + 14 + 8;
        g.inv_w = 50; g.inv_h = 18; g.inv_x = g.x + (g.w - g.inv_w) / 2; g.inv_y = row;
        g.rs_w = std::round(text_width("reset", 11) + 14); g.rs_h = 20;
        g.rs_x = std::round(g.x + (g.w - g.rs_w) / 2); g.rs_y = row + g.inv_h + 8;
        return g;
    }
    int pop_part(float x, float y) const {
        const PopGeo g = pop_geo();
        if (x < g.x || x >= g.x + g.w || y < g.y || y >= g.y + g.h) return -2;
        for (int c = 0; c < 2; ++c)
            if (std::fabs(x - g.col[c]) <= 14 && y >= g.sl_top - 8 && y <= g.sl_top + g.sl_h + 8) return c;
        if (x >= g.inv_x && x < g.inv_x + g.inv_w && y >= g.inv_y && y < g.inv_y + g.inv_h) return 2;
        if (x >= g.rs_x && x < g.rs_x + g.rs_w && y >= g.rs_y && y < g.rs_y + g.rs_h) return 3;
        return -1;
    }
    void set_look(int contrast, int hue, bool inv) {
        ViewState& vs = proc.view;
        contrast = std::clamp(contrast, 0, 100); hue = std::clamp(hue, 0, 100);
        if (contrast == vs.lcd_contrast && hue == vs.lcd_hue && inv == vs.lcd_inv) return;
        vs.lcd_contrast = contrast; vs.lcd_hue = hue; vs.lcd_inv = inv;
        lcd_stale = true; dirty = true;
    }
    void pop_slide(int c, float y) {
        const PopGeo g = pop_geo();
        const int val = int(std::lround((g.sl_top + g.sl_h - y) / g.sl_h * 100));
        const ViewState& vs = proc.view;
        if (c == 0) set_look(val, vs.lcd_hue, vs.lcd_inv); else set_look(vs.lcd_contrast, val, vs.lcd_inv);
    }
    void draw_pop(juce::Graphics& g) {
        const PopGeo p = pop_geo();
        const ViewState& vs = proc.view;
        const juce::Colour ink = rgba(0xe8, 0xe9, 0xec), dim = rgba(0x9a, 0x9e, 0xa7), acc = rgba(0xff, 0x9d, 0x1a);
        rrect(g, p.x + 2, p.y + 8, p.w, p.h, 8, rgba(0, 0, 0, 0x50));
        rbutton(g, p.x, p.y, p.w, p.h, rgba(0x1f, 0x21, 0x25), rgba(0x34, 0x37, 0x3d));
        const float top = p.y + 10;
        const std::string cv = std::to_string(vs.lcd_contrast);
        text(g, p.col[0] - text_width(cv, 12) / 2, top, cv, 12, ink);
        const Rgb sw = lcd_colors(50, vs.lcd_hue, false).bg;
        rrect(g, p.col[1] - 9, top + 1, 18, 14, 3, rgba(0, 0, 0, 0x66));
        rrect(g, p.col[1] - 8, top + 2, 16, 12, 2, rgba(uint8_t(sw[0]), uint8_t(sw[1]), uint8_t(sw[2])));
        const int vals[2] = {vs.lcd_contrast, vs.lcd_hue};
        const char* names[2] = {"Contrast", "Hue"};
        for (int c = 0; c < 2; ++c) {
            const float cx = p.col[c], t = 4, fy = p.sl_top + p.sl_h * (1 - vals[c] / 100.f);
            rrect(g, cx - t / 2, p.sl_top, t, p.sl_h, t / 2, rgba(0x3a, 0x3d, 0x44));
            rrect(g, cx - t / 2, fy, t, p.sl_top + p.sl_h - fy, t / 2, acc);
            const float r = pop_drag == c || pop_hover == c ? 8.f : 7.f;
            rrect(g, cx - r, fy - r, 2 * r, 2 * r, r, acc);
            text(g, cx - text_width(names[c], 11) / 2, p.sl_top + p.sl_h + 8, names[c], 11, dim);
        }
        const float bs = 13, bx = p.inv_x + 4, by = p.inv_y + (p.inv_h - bs) / 2;
        if (vs.lcd_inv) {
            rrect(g, bx, by, bs, bs, 2, acc);
            line(g, bx + bs * 0.22f, by + bs * 0.52f, bx + bs * 0.42f, by + bs * 0.72f, 2, rgba(0x11, 0x11, 0x11));
            line(g, bx + bs * 0.42f, by + bs * 0.72f, bx + bs * 0.80f, by + bs * 0.28f, 2, rgba(0x11, 0x11, 0x11));
        } else {
            rbutton(g, bx, by, bs, bs, rgba(0x10, 0x11, 0x13), pop_hover == 2 ? rgba(0x9a, 0x9e, 0xa7) : rgba(0x76, 0x7a, 0x82), 2);
        }
        text(g, bx + bs + 5, p.inv_y + (p.inv_h - 12) / 2 - 1, "INV", 12, ink);
        rbutton(g, p.rs_x, p.rs_y, p.rs_w, p.rs_h, rgba(0x1f, 0x21, 0x25), pop_hover == 3 ? rgba(0x5a, 0x5f, 0x69) : rgba(0x34, 0x37, 0x3d));
        text(g, p.rs_x + 7, p.rs_y + (p.rs_h - 11) / 2 - 1.5f, "reset", 11, ink);
    }

    // ---- the LCD, at the size it is shown in physical pixels ----
    void draw_lcd(juce::Graphics& g, float ps) {
        const int x0 = int(std::lround(sx(lcd_x) * ps)), x1 = int(std::lround(sx(lcd_x + lcd_w) * ps));
        const int y0 = int(std::lround(sy(lcd_y) * ps)), y1 = int(std::lround(sy(lcd_y + lcd_h) * ps));
        const int w = std::max(1, x1 - x0), h = std::max(1, y1 - y0);
        const ViewState& vs = proc.view;
        const LcdCols col = lcd_colors(vs.lcd_contrast, vs.lcd_hue, vs.lcd_inv);
        {
            const juce::Colour bgc = rgba(uint8_t(col.bg[0]), uint8_t(col.bg[1]), uint8_t(col.bg[2]));
            const float wx0 = sx(lcd_x - 1.2), wx1 = sx(lcd_x + lcd_w + 1.2), wy0 = sy(lcdw_y), wy1 = sy(lcdw_y + lcdw_h);
            fill(g, wx0, wy0, wx1 - wx0, wy1 - wy0, bgc);
            frame(g, wx0, wy0, wx1 - wx0, wy1 - wy0, 1.f / ps, juce::Colours::black);
        }
        if (!lcd_img.isValid() || w != lcd_tw || h != lcd_th) {
            lcd_img = juce::Image(juce::Image::RGB, w, h, false, juce::SoftwareImageType());
            lcd_tw = w; lcd_th = h;
            lcd_ax = lcd_axis(w, 240); lcd_ay = lcd_axis(h, 64);
            lcd_stale = true;
        }
        if (lcd_stale) {
            juce::Image::BitmapData bd(lcd_img, juce::Image::BitmapData::writeOnly);
            for (int y = 0; y < h; ++y) {
                const auto& yw = lcd_ay.w[size_t(y)];
                for (int x = 0; x < w; ++x) {
                    const auto& xw = lcd_ax.w[size_t(x)];
                    double lit = 0, dark = 0;
                    for (const auto& [dy, wy] : yw) {
                        const uint8_t* bits = &lcd_bits[size_t(dy) * 240];
                        for (const auto& [dx, wx] : xw) { const double a = double(wy) * wx; if (bits[dx]) lit += a; else dark += a; }
                    }
                    const double gp = 1 - lit - dark;
                    uint8_t c[3];
                    for (int i = 0; i < 3; ++i) c[i] = uint8_t(std::clamp(std::lround(col.fg[i] * lit + col.bg[i] * dark + col.gap[i] * gp), 0L, 255L));
                    bd.setPixelColour(x, y, juce::Colour(c[0], c[1], c[2]));
                }
            }
            lcd_stale = false;
        }
        g.drawImage(lcd_img, juce::Rectangle<float>(x0 / ps, y0 / ps, w / ps, h / ps));
        // not running yet: say why, on the LCD
        if (proc.status() != Processor::Status::Running) {
            const juce::String t = proc.status_text();
            if (t.isNotEmpty()) {
                const float fs = std::max(9.f, su(5.5));
                g.setFont(font(fs));
                g.setColour(rgba(uint8_t(col.fg[0]), uint8_t(col.fg[1]), uint8_t(col.fg[2])));
                g.drawFittedText(t, juce::Rectangle<int>(int(x0 / ps), int(y0 / ps), int(w / ps), int(h / ps)).reduced(int(su(3))), juce::Justification::centred, 3);
            }
        }
    }

    // ================================================================================== paint
    void paint(juce::Graphics& g) {
        layout();
        const float ps = g.getInternalContext().getPhysicalPixelScaleFactor();
        g.fillAll(juce::Colour(kBackdrop));
        if (!ok) { g.setColour(juce::Colours::white); g.drawText(load_error, v.getLocalBounds(), juce::Justification::centred); return; }
        const int pw = std::max(1, int(std::lround(W * z * ps))), ph = std::max(1, int(std::lround(H * z * ps)));
        if (pw != rw || ph != rh) {
            if (pw != want_w || ph != want_h) { want_w = pw; want_h = ph; want_since = now_ms(); }
            if (!base.isValid() || now_ms() - want_since >= 120) raster(pw, ph);
        }
        g.drawImage(base, juce::Rectangle<float>(ox, oy, W * z, H * z));
        draw_lcd(g, ps);
        for (auto& [id, idx] : led_patch) if (led(id)) patch(g, idx);
        for (const Hit& h : hits) {
            if (h.kind == Btn && sw_down(h.code)) { auto it = face_patch.find(h.id); if (it != face_patch.end()) patch(g, it->second); }
            if (h.kind == Pad && pad_down[h.n]) { auto it = face_patch.find(h.id); if (it != face_patch.end()) patch(g, it->second); }
        }
        if (view.card) patch(g, card_patch);
        // the knobs' pictures, each at the frame for its angle (as the page's knobFrame)
        if (knob_strip.isValid() && knob_fw > 0) {
            g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
            for (const KnobPic& kp : knob_pics) {
                double rotd = 0;
                if (kp.id.rfind("enc", 0) == 0 && kp.id.size() > 3) rotd = enc_angle[std::clamp(kp.id[3] - '1', 0, 3)];
                else if (kp.id == "fx_type") { if (auto it = ptrs.find(kp.id); it != ptrs.end()) rotd = norm_deg(it->second.ang - (sel.ang0 - fx_pos() * sel.step)); }
                else if (auto ki = knob_idx.find(kp.id); ki != knob_idx.end()) {
                    if (auto it = ptrs.find(kp.id); it != ptrs.end())
                        rotd = norm_deg(it->second.ang - (pot_min + (pot_max - pot_min) * knob_v[size_t(ki->second)]));
                }
                const double step = 360.0 / 16;                         // the notch period
                const int fr = int(std::lround(std::fmod(std::fmod(rotd, step) + step, step) / step * knob_frames)) % knob_frames;
                g.drawImage(knob_strip, int(std::round(sx(kp.x))), int(std::round(sy(kp.y))), int(std::round(su(kp.w))), int(std::round(su(kp.h))),
                            fr * knob_fw, 0, knob_fw, knob_fh);
            }
        }
        for (size_t i = 0; i < knobs.size(); ++i) {
            auto it = ptrs.find(knobs[i].id);
            if (it == ptrs.end()) continue;
            const double deg = pot_min + (pot_max - pot_min) * knob_v[i];
            const juce::Colour c = knobs[i].id == "rec_vol" ? rgba(0xFF, 0x46, 0x2A) : juce::Colours::white;
            pointer(g, it->second, norm_deg(it->second.ang - deg), 1.3, c);
        }
        if (auto it = ptrs.find("fx_type"); it != ptrs.end())
            pointer(g, it->second, norm_deg(it->second.ang - (sel.ang0 - fx_pos() * sel.step)), 1.3, juce::Colours::white);
        for (int k = 0; k < 4; ++k) {
            const Mark& m = marks[k];
            double x1 = m.x1, y1 = m.y1, x2 = m.x2, y2 = m.y2, dx = m.dx, dy = m.dy;
            rot(enc_angle[k], m.cx, m.cy, x1, y1); rot(enc_angle[k], m.cx, m.cy, x2, y2); rot(enc_angle[k], m.cx, m.cy, dx, dy);
            line(g, sx(x1), sy(y1), sx(x2), sy(y2), std::max(1.f, su(1.1)), rgba(0x44, 0x44, 0x44));
            dot(g, sx(dx), sy(dy), std::max(0.8f, su(m.dr)), rgba(0xcc, 0x33, 0x33));
        }
        for (size_t i = 0; i < hits.size(); ++i) {
            const Hit& h = hits[i];
            const bool hv = int(i) == hover && drag.hit < 0, dr = int(i) == drag.hit;
            if (!h.circle) {
                const float x = sx(h.x), y = sy(h.y), w = su(h.w), hh = su(h.h);
                if (h.kind == Btn && held(h.code)) { fill(g, x, y, w, hh, rgba(0xff, 0x9d, 0x1a, 0x30)); frame(g, x, y, w, hh, std::max(1.f, su(0.9)), rgba(0xff, 0x9d, 0x1a)); }
                else if (hv && (h.kind == Btn || h.kind == Pad || h.kind == Card)) fill(g, x, y, w, hh, rgba(0xff, 0xb4, 0x3a, 0x22));
            } else if (dr || hv) {
                g.setColour(dr ? rgba(0xff, 0x9d, 0x1a) : rgba(0xff, 0x9d, 0x1a, 0x88));
                const float r = su(h.r);
                g.drawEllipse(sx(h.cx) - r, sy(h.cy) - r, 2 * r, 2 * r, std::max(1.5f, r * 0.04f));
            }
        }
        if (!readout.empty() && now_ms() < ro_until) {
            const float size = 14, tw = text_width(readout, size), pad = 7;
            float x = sx(ro_x) - tw / 2 - pad, y = sy(ro_y) - size - 2 * pad;
            x = std::clamp(x, 2.f, std::max(2.f, float(v.getWidth()) - tw - 2 * pad - 2));
            y = std::max(y, 2.f);
            fill(g, x, y, tw + 2 * pad, size + 2 * pad, rgba(0x11, 0x12, 0x14, 0xe8));
            frame(g, x, y, tw + 2 * pad, size + 2 * pad, 1, rgba(0xff, 0x9d, 0x1a, 0xaa));
            text(g, x + pad, y + pad - size * 0.12f, readout, size, juce::Colours::white);
        }
        draw_menu(g);
        if (pop) draw_pop(g);
        if (help) draw_help(g);
        dirty = false;
    }
    void draw_help(juce::Graphics& g) {
        static const char* rows[][2] = {
            {"Q W E R T Y U I O P", "SECTION A - J"}, {"A S D F G H J K L", "TRACK 1 - 9"}, {"Z X C V B N M", "TRACK 10 - 16"},
            {"A - Z when naming", "\"ABC keys\" in the toolbar: A - J = SECTION, K - Z = TRACK 1 - 16"},
            {"1 - 9, 0, -", "1 SAVE, 2 LOAD, 3 JOB, 4 VOICE EDIT, 5 EFFECT, 6 SETUP, 7 GROOVE, 8 PLAY FX, 9 MIDI DELAY, 0 MASTER, - MIXER"},
            {"Enter / Esc", "EDIT/ENTER / EXIT"}, {"F1 - F4", "F1 - F4 (or click the encoders)"}, {"F5 F6 F7", "MUTE/SOLO, STORE, SCENE"},
            {"F8 - F12", "MEMORY 1 - 5"}, {"Backspace / Tab", "TRANSPOSE (CAPS when naming) / PATT CHAIN"},
            {"Shift / Ctrl", "SHIFT / TRACK SELECT (held)"}, {"[ ] \\", "RETURN TO ZERO, STOP, PLAY"}, {"; ' / =", "<< REWIND, >> FAST FORWARD / REC"},
            {", . `", "OCT DOWN, OCT UP, TAP"}, {"Space / Delete", "PAD 1 / PAD 2"},
            {"Arrows", "encoder 1 (left/right), encoder 2 (up/down)"}, {"PgUp PgDn Home End", "encoder 3, encoder 4"},
            {"Alt+1 - Alt+=", "F1 - F12 (Alt+1-4 F1-F4, Alt+5 6 7 MUTE/SOLO STORE SCENE, Alt+8 9 0 - = MEMORY 1-5)"},
            {"Alt+arrows / Alt+Space", "encoder 3 (up/down), encoder 4 (right/left) / PAD 2"}, {"", ""},
            {"Mouse", "click = press (hold to hold) | right-click or Alt+click latches a key"},
            {"", "knobs: drag up/down or scroll, Alt = fine, double-click = drawn position"},
            {"", "encoders: click = F1 - F4, drag any direction, press and hold to spin, scroll = 1 detent"},
            {"", "pads: click height sets the velocity | card slot: click to insert / eject"},
            {"", "The host may keep some keys for itself: click the panel first."},
            {"", ""}, {"", "Keys / Esc / click closes this"}};
        const float ow = float(v.getWidth()), oh = float(v.getHeight());
        const int n = int(sizeof rows / sizeof rows[0]);
        const float size = std::clamp(oh / (n * 1.55f + 4), 8.f, 15.f), lh = size * 1.55f;
        const float bw = std::min(ow - 20, size * 66), bh = lh * float(n) + 2 * size;
        const float x = (ow - bw) / 2, y = std::max(6.f, (oh - bh) / 2);
        fill(g, 0, 0, ow, oh, rgba(0, 0, 0, 0x90));
        fill(g, x, y, bw, bh, rgba(0x1c, 0x1e, 0x22, 0xf4));
        frame(g, x, y, bw, bh, 1, rgba(0x3a, 0x3d, 0x44));
        float yy = y + size;
        for (auto& r : rows) {
            text(g, x + size, yy, r[0], size, rgba(0xff, 0xc0, 0x60));
            text(g, x + size * 13.5f, yy, r[1], size, rgba(0xe6, 0xe6, 0xe6));
            yy += lh;
        }
    }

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
        juce::MouseCursor c = juce::MouseCursor::NormalCursor;
        if (i >= 0) { const Kind k = hits[size_t(i)].kind; c = k == Knob ? juce::MouseCursor::UpDownResizeCursor : k == Enc ? juce::MouseCursor::UpDownLeftRightResizeCursor : juce::MouseCursor::PointingHandCursor; }
        v.setMouseCursor(c);
    }
    void mouse_down(const juce::MouseEvent& e) {
        const float ex = e.position.x, ey = e.position.y;
        const bool alt = e.mods.isAltDown(), right = e.mods.isPopupMenu();
        v.grabKeyboardFocus();
        if (help) { help = false; dirty = true; return; }
        if (pop) {
            const int part = pop_part(ex, ey);
            if (part >= -1) {
                if (right) return;
                const ViewState& vs = proc.view;
                if (part == 0 || part == 1) {
                    if (e.getNumberOfClicks() == 2) { set_look(part == 0 ? 50 : vs.lcd_contrast, part == 1 ? 0 : vs.lcd_hue, vs.lcd_inv); return; }
                    pop_drag = part; pop_slide(part, ey);
                } else if (part == 2) set_look(vs.lcd_contrast, vs.lcd_hue, !vs.lcd_inv);
                else if (part == 3) set_look(50, 0, false);
                dirty = true;
                return;
            }
            const int b = menu_hit(ex, ey);
            if (b < 0 || menu_items[size_t(b)].id != kContrast) { pop = false; dirty = true; }
        }
        if (menu_open) {
            if (const int b = menu_hit(ex, ey); b >= 0) { if (!right) menu_click(b); return; }
            if (menu_box(ex, ey)) return;
            const int i = hit_at(ex, ey);
            menu_open = false; dirty = true;                     // a click elsewhere closes the menu (and still counts)
            if (i >= 0 && hits[size_t(i)].kind == Menu) return;
        }
        const int i = hit_at(ex, ey);
        if (i < 0 || drag.hit >= 0) return;
        const Hit& h = hits[size_t(i)];
        drag = Drag{};
        drag.hit = i; drag.kind = h.kind; drag.right = right; drag.x = drag.x0 = ex; drag.y = drag.y0 = ey;
        switch (h.kind) {
        case Btn:
            if (right || alt) { toggle_hold(h.code); drag.hit = -1; }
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
            drag.k = h.k; drag.dir = ux(ex) >= h.cx ? 1 : -1;
            drag.hold_start = now_ms(); drag.next_tick = drag.hold_start + 380;
            enc_show(h.k, 0);
            break;
        case Sel: { const int k = fx_from_point(ux(ex), uy(ey)); set_fx(k); show(sel.x, sel.y - 12, sel.names[size_t(k)], 1400); break; }
        case Pad: {
            const double frac = (h.y + h.h - uy(ey)) / h.h;
            const int vel = std::clamp(int(std::lround(1 + (frac - 0.05) / (0.90 - 0.05) * 126)), 1, 127);
            pad_press(h.n, kMouse, vel);
            show(pads[h.n].x, pads[h.n].y - pads[h.n].h / 2, "vel " + std::to_string(vel), 700);
            break;
        }
        case Card: link.push({PanelEvent::Card, view.card ? 0 : 1}); drag.hit = -1; break;
        case Menu: menu_open = !menu_open; if (!menu_open) pop = false; drag.hit = -1; break;
        }
        dirty = true;
    }
    void mouse_drag(const juce::MouseEvent& e) {
        const float ex = e.position.x, ey = e.position.y;
        if (pop_drag >= 0) { pop_slide(pop_drag, ey); return; }
        if (drag.hit < 0) return;
        const Hit& h = hits[size_t(drag.hit)];
        const bool fine = e.mods.isAltDown();
        if (drag.kind == Knob) {
            auto it = knob_idx.find(h.id);
            const float range = fine ? 900.f : 170.f;
            set_knob(it->second, drag.v0 + (drag.y0 - ey) / range, false);
            show(knobs[size_t(it->second)].x, knobs[size_t(it->second)].y - 10, knob_text(it->second), 1500);
        } else if (drag.kind == Enc) {
            float mx = ex - drag.x, my = ey - drag.y;
            drag.x = ex; drag.y = ey;
            if (!drag.rel && std::fabs(ex - drag.x0) + std::fabs(ey - drag.y0) > 6) {
                drag.rel = true;
                e.source.enableUnboundedMouseMovement(true, false);       // the pointer is captured: no screen edge to hit
            }
            mx = std::clamp(mx, -150.f, 150.f); my = std::clamp(my, -150.f, 150.f);
            const double d = mx - my, speed = std::fabs(d);
            drag.acc += d * (speed > 24 ? 3 : speed > 10 ? 1.8 : 1);
            if (!drag.moved && std::fabs(drag.acc) >= 3) drag.moved = true;
            int steps = 0;
            while (drag.acc >= 9) { ++steps; drag.acc -= 9; }
            while (drag.acc <= -9) { --steps; drag.acc += 9; }
            if (steps) { drag.spun = true; enc_turn(drag.k, steps); }
        } else if (drag.kind == Sel) {
            const int k = fx_from_point(ux(ex), uy(ey));
            if (k != fx_pos()) { set_fx(k); show(sel.x, sel.y - 12, sel.names[size_t(k)], 1400); }
        }
    }
    void mouse_move(const juce::MouseEvent& e) {
        const float ex = e.position.x, ey = e.position.y;
        if (pop) { const int p = pop_part(ex, ey); if (p != pop_hover) { pop_hover = p; dirty = true; } if (p >= -1) return; }
        const int h = hit_at(ex, ey), b = menu_hit(ex, ey);
        const bool mi = h >= 0 && hits[size_t(h)].kind == Menu;
        if (h != hover || b != menu_hover || mi != menu_hover_icon) { hover = h; menu_hover = b; menu_hover_icon = mi; set_cursor(b >= 0 ? -1 : h); dirty = true; }
    }
    void mouse_up(const juce::MouseEvent& e) {
        if (pop_drag >= 0) { pop_drag = -1; dirty = true; return; }
        if (drag.hit < 0) return;
        const Hit& h = hits[size_t(drag.hit)];
        if (drag.kind == Btn) release(h.code, kMouse);
        else if (drag.kind == Pad) pad_release(h.n, kMouse);
        else if (drag.kind == Enc) {
            if (drag.rel) e.source.enableUnboundedMouseMovement(false);
            if (!drag.moved && !drag.spun) enc_click(drag.k);
        }
        drag = Drag{};
        dirty = true;
    }
    void wheel(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) {
        const float ex = e.position.x, ey = e.position.y;
        const float dy = w.isReversed ? -w.deltaY : w.deltaY;
        if (dy == 0) return;
        const int up = dy > 0 ? 1 : -1;
        if (pop) {
            const int part = pop_part(ex, ey);
            if (part >= -1) {
                const ViewState& vs = proc.view;
                if (part == 0) set_look(vs.lcd_contrast + up, vs.lcd_hue, vs.lcd_inv);
                else if (part == 1) set_look(vs.lcd_contrast, vs.lcd_hue + up, vs.lcd_inv);
                return;
            }
        }
        const int i = hit_at(ex, ey);
        if (i < 0) return;
        const Hit& h = hits[size_t(i)];
        const bool fine = e.mods.isAltDown();
        if (h.kind == Enc) enc_turn(h.k, up);
        else if (h.kind == Knob) {
            auto it = knob_idx.find(h.id);
            if (it == knob_idx.end()) return;
            set_knob(it->second, knob_v[size_t(it->second)] + up * (fine ? 0.004 : 0.02), false);
            show(knobs[size_t(it->second)].x, knobs[size_t(it->second)].y - 10, knob_text(it->second), 1200);
        } else if (h.kind == Sel) { set_fx(fx_pos() + up); show(sel.x, sel.y - 12, sel.names[size_t(fx_pos())], 1400); }
    }
    // The key map of the native panel (README_NATIVE_PANEL.md, docs/PANEL_KEYS.md).
    static int key_code(const juce::KeyPress& k, bool naming) {
        const int c = k.getKeyCode();
        using KP = juce::KeyPress;
        if (c == KP::returnKey) return 0x27;
        if (c == KP::escapeKey) return 0x23;
        if (c == KP::F1Key) return 0x38; if (c == KP::F2Key) return 0x39; if (c == KP::F3Key) return 0x3A; if (c == KP::F4Key) return 0x3B;
        if (c == KP::F5Key) return 0x03; if (c == KP::F6Key) return 0x28; if (c == KP::F7Key) return 0x29;
        if (c == KP::F8Key) return 0x2A; if (c == KP::F9Key) return 0x2B; if (c == KP::F10Key) return 0x20; if (c == KP::F11Key) return 0x21;
        if (c == KP::F12Key) return 0x22;
        if (c == KP::backspaceKey) return 0x02;
        if (c == KP::tabKey) return 0x3D;
        switch (c) {
        case '1': return 0x24; case '2': return 0x25; case '3': return 0x26; case '4': return 0x2C; case '5': return 0x2D;
        case '6': return 0x2E; case '7': return 0x34; case '8': return 0x35; case '9': return 0x36; case '0': return 0x2F;
        case '-': case '_': return 0x37;
        case '[': case '{': return 0x42; case ']': case '}': return 0x43; case '\\': case '|': return 0x44;
        case '=': case '+': return 0x41; case ';': case ':': return 0x45; case '\'': case '"': return 0x46;
        case ',': case '<': return 0x30; case '.': case '>': return 0x31; case '`': case '~': return 0x1F;
        default: break;
        }
        static const int sec[] = {0x05, 0x06, 0x07, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E};
        const int u = (c >= 'a' && c <= 'z') ? c - 'a' + 'A' : c;
        if (u < 'A' || u > 'Z') return -1;
        const char ch = char(u);
        if (naming) return ch <= 'J' ? sec[ch - 'A'] : 0x08 + (ch - 'K');
        static const char* rows = "QWERTYUIOP", *tracks = "ASDFGHJKLZXCVBNM";
        if (const char* p = std::strchr(rows, ch)) return sec[p - rows];
        if (const char* p = std::strchr(tracks, ch)) return 0x08 + int(p - tracks);
        return -1;
    }
    static bool enc_key(int c, int& k, int& d) {
        using KP = juce::KeyPress;
        if (c == KP::rightKey) { k = 0; d = 1; return true; } if (c == KP::leftKey) { k = 0; d = -1; return true; }
        if (c == KP::upKey) { k = 1; d = 1; return true; } if (c == KP::downKey) { k = 1; d = -1; return true; }
        if (c == KP::pageUpKey) { k = 2; d = 1; return true; } if (c == KP::pageDownKey) { k = 2; d = -1; return true; }
        if (c == KP::homeKey) { k = 3; d = 1; return true; } if (c == KP::endKey) { k = 3; d = -1; return true; }
        return false;
    }
    // Alt stands in for the keys a laptop keyboard may not have (docs/PANEL_KEYS.md): Alt+1..= = F1..F12, Alt+arrows =
    // encoders 3 and 4, Alt+Space = PAD 2.
    static int alt_code(int c) {
        switch (c) {
        case '1': return 0x38; case '2': return 0x39; case '3': return 0x3A; case '4': return 0x3B; case '5': return 0x03; case '6': return 0x28;
        case '7': return 0x29; case '8': return 0x2A; case '9': return 0x2B; case '0': return 0x20; case '-': case '_': return 0x21;
        case '=': case '+': return 0x22;
        default: return -1;
        }
    }
    static bool alt_enc_key(int c, int& k, int& d) {
        using KP = juce::KeyPress;
        if (c == KP::upKey) { k = 2; d = 1; return true; } if (c == KP::downKey) { k = 2; d = -1; return true; }
        if (c == KP::rightKey) { k = 3; d = 1; return true; } if (c == KP::leftKey) { k = 3; d = -1; return true; }
        return false;
    }
    void enc_click(int k) {
        if (click_code >= 0) release(click_code, kClick);
        click_code = 0x38 + k; click_until = now_ms() + 120;
        press(click_code, kClick);
        show(marks[k].cx, marks[k].cy - 12, "F" + std::to_string(k + 1), 600);
    }
    bool key_down(const juce::KeyPress& kp) {
        const int c = kp.getKeyCode();
        if (help && c == juce::KeyPress::escapeKey) { help = false; dirty = true; return true; }
        if (c == juce::KeyPress::escapeKey && (pop || pop_drag >= 0 || menu_open)) { pop = false; pop_drag = -1; menu_open = false; dirty = true; return true; }
        if (kp.getModifiers().isCommandDown() != kp.getModifiers().isCtrlDown()) return false;   // (Cmd on a Mac)
        const bool alt = kp.getModifiers().isAltDown();
        int k = 0, d = 0;
        if (alt && alt_enc_key(c, k, d)) { enc_turn(k, d); return true; }
        if (!alt && enc_key(c, k, d)) { enc_turn(k, d); return true; }
        if (c == juce::KeyPress::spaceKey || c == juce::KeyPress::deleteKey) {
            const int n = c == juce::KeyPress::spaceKey && !alt ? 0 : 1;
            if (!key_held.count(c)) { key_held[c] = -1 - n; pad_press(n, kKey + c, pad_vel); }
            return true;
        }
        if (key_held.count(c)) return true;                             // (auto-repeat)
        const int code = alt ? alt_code(c) : key_code(kp, link.naming.load());
        if (code < 0) return false;
        key_held[c] = code; press(code, kKey + c);
        return true;
    }
    void key_state() {                                                  // releases what is no longer down
        for (auto it = key_held.begin(); it != key_held.end();) {
            if (juce::KeyPress::isKeyCurrentlyDown(it->first)) { ++it; continue; }
            if (it->second < 0) pad_release(-1 - it->second, kKey + it->first);
            else release(it->second, kKey + it->first);
            it = key_held.erase(it);
        }
    }
    void modifiers(const juce::ModifierKeys& m) {
        if (m.isShiftDown() != shift_down) { shift_down = m.isShiftDown(); if (shift_down) press(0x40, kKey - 1); else release(0x40, kKey - 1); }
        if (m.isCtrlDown() != ctrl_down) { ctrl_down = m.isCtrlDown(); if (ctrl_down) press(0x04, kKey - 2); else release(0x04, kKey - 2); }
    }
    void release_all_input(bool latches) {
        for (auto& [code, why] : sources) {
            std::set<int> keep;
            if (!latches) for (int w : why) if (w == kHold) keep.insert(w);
            if (keep != why) { why = keep; notify(code); }
        }
        for (int n = 0; n < 2; ++n) if (pad_down[n]) pad_release(n, pad_down[n]);
        key_held.clear();
        shift_down = ctrl_down = false;
        drag = Drag{};
    }

    // ================================================================================== the machine's state
    void pull() {
        const uint32_t had = lcd_seq;
        const uint16_t old_leds0 = view.leds[0];
        uint16_t old[PanelLink::kLedGroups];
        std::memcpy(old, view.leds, sizeof old);
        const bool old_card = view.card;
        link.pull(view, lcd_seq);
        (void)old_leds0;
        if (std::memcmp(old, view.leds, sizeof old) != 0 || old_card != view.card) dirty = true;
        if (view.lcd_seq != had && view.lcd.size() == lcd_bits.size()) { lcd_bits = view.lcd; lcd_seq = view.lcd_seq; lcd_stale = true; dirty = true; }
        for (auto& [slot, raw] : view.pot_moves)
            for (size_t i = 0; i < knobs.size(); ++i)
                if (knobs[i].slot == int(slot)) { set_knob(int(i), raw / 255.0, true); pot_raw[slot] = raw; }
        const auto st = proc.status();
        const juce::String t = proc.status_text();
        if (st != last_status || t != last_status_text) { last_status = st; last_status_text = t; dirty = true; }
    }
    void tick() {
        if (!ok) return;
        if (drag.hit >= 0 && drag.kind == Enc && !drag.moved) {        // press and hold spins: 6 detents a second rising to 40
            const uint64_t t = now_ms();
            if (t >= drag.next_tick) {
                const double hold = double(t - drag.hold_start) / 1000.0, rate = std::min(40.0, 6 + hold * 14);
                drag.spun = true; enc_turn(drag.k, drag.dir);
                drag.next_tick = t + uint64_t(1000 / rate);
            }
        }
        if (click_code >= 0 && now_ms() >= click_until) { release(click_code, kClick); click_code = -1; }
        if (!key_held.empty()) key_state();
        pull();
        const uint64_t t = now_ms();
        if (!readout.empty() && t >= ro_until && ro_until) { ro_until = 0; dirty = true; }
        const bool resize_due = want_w && (want_w != rw || want_h != rh) && t - want_since >= 120;
        if (collect_states()) dirty = true;
        if (dirty || resize_due) v.repaint();
    }
};

// ================================================================================================ PanelView
PanelView::PanelView(Processor& p) : m_(std::make_unique<Impl>(*this, p)) {
    setOpaque(true);
    setWantsKeyboardFocus(true);
    setMouseClickGrabsKeyboardFocus(true);
    m_->ok = m_->load();
    if (m_->ok) m_->start_worker();
    startTimerHz(60);
}

PanelView::~PanelView() {
    stopTimer();
    m_->release_all_input(true);                     // nothing stays pressed when the editor closes
    m_->stop_worker();
}

bool PanelView::loaded() const { return m_->ok; }
juce::Typeface::Ptr PanelView::typeface() const { return m_->typeface; }
int PanelView::shown_pot(unsigned slot) const { return slot < PanelLink::kSlots ? m_->pot_raw[slot] : -1; }
int PanelView::ref_width() const { return m_->W > 0 ? m_->W : 1956; }
int PanelView::ref_height() const { return m_->H > 0 ? m_->H : 1512; }
void PanelView::paint(juce::Graphics& g) { m_->paint(g); }
void PanelView::resized() { m_->dirty = true; repaint(); }
void PanelView::mouseDown(const juce::MouseEvent& e) { if (m_->ok) m_->mouse_down(e); repaint(); }
void PanelView::mouseDrag(const juce::MouseEvent& e) { if (m_->ok) m_->mouse_drag(e); }
void PanelView::mouseUp(const juce::MouseEvent& e) { if (m_->ok) m_->mouse_up(e); repaint(); }
void PanelView::mouseMove(const juce::MouseEvent& e) { if (m_->ok) m_->mouse_move(e); }
void PanelView::mouseExit(const juce::MouseEvent&) { if (m_->drag.hit < 0) { m_->hover = m_->menu_hover = -1; m_->menu_hover_icon = false; m_->dirty = true; } }
void PanelView::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) { if (m_->ok) m_->wheel(e, w); }
bool PanelView::keyPressed(const juce::KeyPress& k) { return m_->ok && m_->key_down(k); }
bool PanelView::keyStateChanged(bool) { if (m_->ok && !m_->key_held.empty()) m_->key_state(); return false; }
void PanelView::modifierKeysChanged(const juce::ModifierKeys& m) { if (m_->ok) m_->modifiers(m); }
void PanelView::focusLost(FocusChangeType) { m_->release_all_input(false); }
void PanelView::timerCallback() { m_->tick(); }

}  // namespace rs7007
