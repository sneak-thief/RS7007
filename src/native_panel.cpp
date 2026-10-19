// Native front panel window (SDL2).  See include/rs7000lcd/native_panel.hpp.
#include "rs7000lcd/native_panel.hpp"

#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES
#endif
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#define SDL_MAIN_HANDLED
#include <SDL.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#include "stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include "rs7000lcd/panel_bridge.hpp"     // Json

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace rs7000lcd {
namespace native_assets {
extern const unsigned char base_png[]; extern const size_t base_png_size;
extern const unsigned char atlas_png[]; extern const size_t atlas_png_size;
extern const unsigned char font_png[]; extern const size_t font_png_size;
extern const char index_json[];
}  // namespace native_assets

namespace {
using clk = std::chrono::steady_clock;
uint64_t now_ms() { return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(clk::now().time_since_epoch()).count()); }
double norm_deg(double a) { return std::fmod(std::fmod(a, 360.0) + 540.0, 360.0) - 180.0; }
double num(const Json* j, double d = 0) { return j && j->is_num() ? j->num : d; }
std::string str(const Json* j) { return j && j->type == Json::Type::String ? j->str : std::string(); }

constexpr uint8_t LCD_BG[3] = {0xA8, 0xEE, 0x00}, LCD_FG[3] = {0x1E, 0x2A, 0x14}, LCD_GAP[3] = {0x98, 0xD6, 0x00};

// Reasons a switch is closed (several can hold one key down at once, as on the page).
enum Why { kMouse = 1, kHold = 2, kFx = 3, kClick = 4, kKey = 1000 };   // kKey + scancode
}  // namespace

// ================================================================================================ the window
struct NativePanel::Gui {
    NativePanel& np;
    explicit Gui(NativePanel& p) : np(p) {}

    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    SDL_Texture *base = nullptr, *atlas = nullptr, *font = nullptr, *lcd = nullptr, *disc = nullptr, *bar = nullptr, *ring = nullptr;
    float ui = 1;                                     // display scale (DPI / 96)

    // ---- geometry (panel units = the SVG viewBox) ----
    double vx = 0, vy = 0, S = 3; int W = 0, H = 0;
    struct Patch { int x, y, w, h, ax, ay; };
    std::vector<Patch> patches;
    std::map<int, int> led_patch;                     // LED id -> patch
    std::map<std::string, int> face_patch;            // button / pad id -> "down" patch
    int card_patch = -1;
    enum Kind { Btn, Knob, Enc, Sel, Pad, Card };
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
    std::map<int, std::string> btn_label;
    struct Glyph { float x, y, w, h, ox, oy, adv; };
    Glyph glyphs[128] = {};
    float font_px = 32, font_ascent = 0;

    // ---- state ----
    std::map<int, std::set<int>> sources;             // code -> reasons it is closed
    std::map<int, bool> sw_state;
    std::vector<double> knob_v;
    uint8_t pot_raw[Panel::kSlots] = {};
    int fx_pos = 0;
    int mfx_saved[4] = {-1, -1, -1, -1};             // MASTER EFFECT 1..4 (slots 6, 14, 22, 7) from the settings file, raw
    bool restoring(int slot) const { static const int s[4] = {6, 14, 22, 7}; for (int i = 0; i < 4; ++i) if (s[i] == slot) return mfx_saved[i] >= 0; return false; }
    int enc_angle[4] = {};
    int pad_down[2] = {0, 0};                         // reason, 0 = up
    int pad_vel = 100;
    uint16_t leds[Panel::kLedGroups] = {};
    bool card_in = false, led_test = false, help = false;
    std::vector<uint8_t> lcd_bits = std::vector<uint8_t>(240 * 64, 0);
    uint32_t lcd_seq = ~0u;
    std::string status;
    std::string readout; double ro_x = 0, ro_y = 0; uint64_t ro_until = 0;
    int hover = -1, bar_hover = -1, bar_down = -1;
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
    float bar_h() const { return std::round(34 * ui); }
    float ox = 0, oy = 0, z = 1;
    void layout() {
        int w = 0, h = 0;
        SDL_GetRendererOutputSize(ren, &w, &h);
        const float avail_h = std::max(1.f, float(h) - bar_h());
        z = std::min(float(w) / float(W), avail_h / float(H));
        ox = (float(w) - float(W) * z) / 2;
        oy = bar_h() + (avail_h - float(H) * z) / 2;
    }
    float sx(double u) const { return ox + float((u - vx) * S) * z; }
    float sy(double u) const { return oy + float((u - vy) * S) * z; }
    float su(double u) const { return float(u * S) * z; }                 // a length
    double ux(float px) const { return (px - ox) / (S * z) + vx; }
    double uy(float py) const { return (py - oy) / (S * z) + vy; }

    // ================================================================================== loading
    SDL_Texture* texture_png(const unsigned char* data, size_t n, std::string* err) {
        int w = 0, h = 0, c = 0;
        unsigned char* px = stbi_load_from_memory(data, int(n), &w, &h, &c, 4);
        if (!px) { *err = "cannot decode built-in image"; return nullptr; }
        SDL_Texture* t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
        if (t) { SDL_UpdateTexture(t, nullptr, px, w * 4); SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND); }
        stbi_image_free(px);
        if (!t) *err = std::string("SDL_CreateTexture: ") + SDL_GetError();
        return t;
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
        vx = num(&v->arr[0]); vy = num(&v->arr[1]);
        W = int(num(&j.get("size")->arr[0])); H = int(num(&j.get("size")->arr[1]));
        for (const Json& p : j.get("patches")->arr) {
            Patch q{int(num(p.get("x"))), int(num(p.get("y"))), int(num(p.get("w"))), int(num(p.get("h"))), int(num(p.get("ax"))), int(num(p.get("ay")))};
            const std::string kind = str(p.get("kind"));
            const int idx = int(patches.size());
            patches.push_back(q);
            if (kind == "led") led_patch[int(num(p.get("key")))] = idx;
            else if (kind == "down") face_patch[str(p.get("key"))] = idx;
            else if (kind == "card") card_patch = idx;
        }
        for (const Json& h : j.get("hits")->arr) {
            Hit x;
            const std::string k = str(h.get("kind"));
            x.kind = k == "btn" ? Btn : k == "knob" ? Knob : k == "enc" ? Enc : k == "sel" ? Sel : k == "pad" ? Pad : Card;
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
        const Json* l = j.get("lcd_canvas");
        lcd_x = num(l->get("x")); lcd_y = num(l->get("y")); lcd_w = num(l->get("w")); lcd_h = num(l->get("h"));
        pot_min = num(j.get("pot_min_deg"), 240); pot_max = num(j.get("pot_max_deg"), -60);
        for (const Json& b : j.get("buttons")->arr) btn_label[int(num(b.get("code")))] = str(b.get("label"));
        const Json* f = j.get("font");
        font_px = float(num(f->get("px"), 32)); font_ascent = float(num(f->get("ascent")));
        for (const Json& g : f->get("glyphs")->arr) {
            const int c = int(num(g.get("c")));
            if (c > 0 && c < 128) glyphs[c] = Glyph{float(num(g.get("x"))), float(num(g.get("y"))), float(num(g.get("w"))), float(num(g.get("h"))),
                                                     float(num(g.get("ox"))), float(num(g.get("oy"))), float(num(g.get("adv")))};
        }
        if (!(base = texture_png(native_assets::base_png, native_assets::base_png_size, err))) return false;
        if (!(atlas = texture_png(native_assets::atlas_png, native_assets::atlas_png_size, err))) return false;
        if (!(font = texture_png(native_assets::font_png, native_assets::font_png_size, err))) return false;
        SDL_SetTextureBlendMode(base, SDL_BLENDMODE_NONE);
        lcd = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 960, 256);
        disc = make_sprite(32, [](float x, float y) { return 16.f - std::hypot(x - 16, y - 16) + 0.5f; });
        bar = make_sprite(32, [](float, float y) { return 16.f - std::fabs(y - 16) + 0.5f; });
        ring = make_sprite(128, [](float x, float y) { const float d = std::fabs(std::hypot(x - 64, y - 64) - 61.5f); return 2.5f - d; });
        knob_v.assign(knobs.size(), 0);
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
        }
    }
    void save_settings() {
        std::ofstream f(np.settings_file);
        if (!f) return;
        f << "# RS7000 native panel (rs7000_boot --panel-native)\n";
        f << "master_vol=" << np.master_vol_.load() << "\nrec_vol=" << np.rec_vol_.load() << "\npickup=" << (np.pickup_.load() ? 1 : 0) << "\nlimiter=" << (np.limiter_.load() ? 1 : 0)
          << "\nfx=" << fx_pos << "\nmfx1=" << int(pot_raw[6]) << "\nmfx2=" << int(pot_raw[14]) << "\nmfx3=" << int(pot_raw[22])
          << "\nmfx4=" << int(pot_raw[7]) << "\nwin_w=" << win_w << "\nwin_h=" << win_h << "\nwin_max=" << (win_max ? 1 : 0) << "\n";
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
        enc_angle[k] = ((enc_angle[k] + d * 15) % 360 + 360) % 360;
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
        const Patch& p = patches[size_t(idx)];
        SDL_Rect src{p.ax, p.ay, p.w, p.h};
        SDL_FRect dst{ox + p.x * z, oy + p.y * z, p.w * z, p.h * z};
        SDL_RenderCopyF(ren, atlas, &src, &dst);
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
    float text_width(const std::string& s, float size) const {
        float w = 0;
        for (unsigned char ch : s) if (ch < 128) w += glyphs[ch].adv;
        return w * size / font_px;
    }
    void text(float x, float y, const std::string& s, float size, SDL_Color c) {     // y = top of the line
        const float k = size / font_px;
        SDL_SetTextureColorMod(font, c.r, c.g, c.b); SDL_SetTextureAlphaMod(font, c.a);
        for (unsigned char ch : s) {
            if (ch >= 128) continue;
            const Glyph& g = glyphs[ch];
            if (ch != ' ' && g.w > 0) {
                SDL_Rect src{int(g.x), int(g.y), int(g.w), int(g.h)};
                SDL_FRect dst{x + g.ox * k, y + g.oy * k, g.w * k, g.h * k};
                SDL_RenderCopyF(ren, font, &src, &dst);
            }
            x += g.adv * k;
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

    // ---- toolbar ----
    struct BarBtn { const char* label; float x, w; };
    std::vector<BarBtn> bar_btns;
    void layout_bar() {
        bar_btns.clear();
        const float size = 14 * ui, pad = 12 * ui;
        float x = 10 * ui + text_width("RS7007", 16 * ui) + 20 * ui;
        for (const char* l : {"LED test", "MIDI CC Pickup", "Reset knobs", "Keys", np.limiter_.load() ? "Limiter On" : "Limiter Off"}) {
            const float w = text_width(l, size) + 2 * pad;
            bar_btns.push_back({l, x, w});
            x += w + 6 * ui;
        }
    }
    int bar_hit(float x, float y) const {
        if (y >= bar_h()) return -1;
        for (size_t i = 0; i < bar_btns.size(); ++i) if (x >= bar_btns[i].x && x < bar_btns[i].x + bar_btns[i].w) return int(i);
        return -1;
    }
    bool bar_pressed(int i) const { return (i == 0 && led_test) || (i == 1 && np.pickup_.load()) || (i == 3 && help) || (i == 4 && np.limiter_.load()); }
    void bar_click(int i) {
        if (i == 0) led_test = !led_test;
        else if (i == 1) { const bool on = !np.pickup_.load(); np.pickup_ = on; np.push({Event::Pickup, on ? 1 : 0}); }
        else if (i == 2) reset_knobs();
        else if (i == 3) help = !help;
        else if (i == 4) { const bool on = !np.limiter_.load(); np.limiter_ = on; np.push({Event::Limiter, on ? 1 : 0}); }
        dirty = true;
    }

    // ================================================================================== render
    void render() {
        layout();
        int ow = 0, oh = 0;
        SDL_GetRendererOutputSize(ren, &ow, &oh);
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(ren, 0x16, 0x17, 0x1a, 255);
        SDL_RenderClear(ren);

        SDL_FRect pd{ox, oy, W * z, H * z};
        SDL_RenderCopyF(ren, base, nullptr, &pd);
        // LCD (4 x 4 cells with a gap line, as the page draws it)
        SDL_FRect ld{sx(lcd_x), sy(lcd_y), su(lcd_w), su(lcd_h)};
        SDL_RenderCopyF(ren, lcd, nullptr, &ld);
        // LEDs and segments
        for (auto& [id, idx] : led_patch) if (led_test || led(id)) patch(idx);
        // keys / pads down (switch closed, or pad hit) and latched keys
        for (const Hit& h : hits) {
            if (h.kind == Btn && sw_down(h.code)) { auto it = face_patch.find(h.id); if (it != face_patch.end()) patch(it->second); }
            if (h.kind == Pad && pad_down[h.n]) { auto it = face_patch.find(h.id); if (it != face_patch.end()) patch(it->second); }
        }
        if (card_in) patch(card_patch);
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
            y = std::max(y, bar_h() + 2);
            fill(x, y, tw + 2 * pad, size + 2 * pad, SDL_Color{0x11, 0x12, 0x14, 0xe8});
            frame(x, y, tw + 2 * pad, size + 2 * pad, 1, SDL_Color{0xff, 0x9d, 0x1a, 0xaa});
            text(x + pad, y + pad - size * 0.12f, readout, size, SDL_Color{255, 255, 255, 255});
        }
        // toolbar
        fill(0, 0, float(ow), bar_h(), SDL_Color{0x1f, 0x21, 0x25, 255});
        fill(0, bar_h() - 1, float(ow), 1, SDL_Color{0x34, 0x37, 0x3d, 255});
        layout_bar();
        text(10 * ui, (bar_h() - 16 * ui) / 2 - 2 * ui, "RS7007", 16 * ui, SDL_Color{255, 255, 255, 255});
        for (size_t i = 0; i < bar_btns.size(); ++i) {
            const BarBtn& b = bar_btns[i];
            const float y = 5 * ui, h = bar_h() - 10 * ui;
            const bool on = bar_pressed(int(i)) || bar_down == int(i);
            fill(b.x, y, b.w, h, on ? SDL_Color{0x2b, 0x2e, 0x34, 255} : SDL_Color{0x26, 0x28, 0x2d, 255});
            frame(b.x, y, b.w, h, 1, on ? SDL_Color{0xff, 0x9d, 0x1a, 255} : bar_hover == int(i) ? SDL_Color{0x5a, 0x5f, 0x69, 255} : SDL_Color{0x3a, 0x3d, 0x44, 255});
            text(b.x + 12 * ui, y + (h - 14 * ui) / 2 - 2 * ui, b.label, 14 * ui, SDL_Color{0xe6, 0xe6, 0xe6, 255});
        }
        if (np.naming_.load()) {                            // a naming page: the letter keys are alphabetical
            const float size = 13 * ui, tw = text_width("ABC keys", size), pad = 8 * ui;
            const float x = (bar_btns.empty() ? 120 * ui : bar_btns.back().x + bar_btns.back().w + 16 * ui);
            fill(x, 7 * ui, tw + 2 * pad, bar_h() - 14 * ui, SDL_Color{0xff, 0x9d, 0x1a, 255});
            text(x + pad, (bar_h() - size) / 2 - 2 * ui, "ABC keys", size, SDL_Color{0x11, 0x11, 0x11, 255});
        }
        if (!status.empty()) {
            const float size = 13 * ui, tw = text_width(status, size);
            const float x = std::max(bar_btns.empty() ? 0.f : bar_btns.back().x + bar_btns.back().w + 16 * ui, float(ow) - tw - 12 * ui);
            text(x, (bar_h() - size) / 2 - 2 * ui, status, size, SDL_Color{0x9a, 0xa0, 0xa8, 255});
        }
        if (help) draw_help(float(ow), float(oh));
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
            {"Arrows", "encoder 1 (left/right), encoder 2 (up/down)"}, {"PgUp PgDn Home End", "encoder 3, encoder 4 (hold for key repeat)"}, {"", ""},
            {"Mouse", "click = press (hold to hold) | right-click or Alt+click latches a key"},
            {"", "knobs: drag up/down or scroll, Alt = fine, double-click = drawn position"},
            {"", "encoders: click = F1 - F4, drag any direction, press and hold to spin, scroll = 1 detent"},
            {"", "pads: click height sets the velocity | card slot: click to insert / eject"},
            {"", ""}, {"", "Keys / Esc / click closes this"}};
        const float size = 15 * ui, lh = size * 1.55f;
        const float bw = std::min(ow - 40 * ui, 980 * ui), bh = lh * (sizeof rows / sizeof rows[0]) + 40 * ui;
        const float x = (ow - bw) / 2, y = std::max(bar_h() + 10 * ui, (oh - bh) / 2);
        fill(0, bar_h(), ow, oh - bar_h(), SDL_Color{0, 0, 0, 0x90});
        fill(x, y, bw, bh, SDL_Color{0x1c, 0x1e, 0x22, 0xf4});
        frame(x, y, bw, bh, 1, SDL_Color{0x3a, 0x3d, 0x44, 255});
        float yy = y + 20 * ui;
        for (auto& r : rows) {
            text(x + 20 * ui, yy, r[0], size, SDL_Color{0xff, 0xc0, 0x60, 255});
            text(x + 20 * ui + 190 * ui, yy, r[1], size, SDL_Color{0xe6, 0xe6, 0xe6, 255});
            yy += lh;
        }
    }

    void update_lcd() {
        void* px = nullptr; int pitch = 0;
        if (SDL_LockTexture(lcd, nullptr, &px, &pitch) != 0) return;
        const uint32_t bg = 0xFF000000u | (LCD_BG[0] << 16) | (LCD_BG[1] << 8) | LCD_BG[2];
        const uint32_t fg = 0xFF000000u | (LCD_FG[0] << 16) | (LCD_FG[1] << 8) | LCD_FG[2];
        const uint32_t gap = 0xFF000000u | (LCD_GAP[0] << 16) | (LCD_GAP[1] << 8) | LCD_GAP[2];
        for (int y = 0; y < 256; ++y) {
            uint32_t* row = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(px) + size_t(y) * pitch);
            for (int x = 0; x < 960; ++x) row[x] = ((x & 3) == 3 || (y & 3) == 3) ? gap : (lcd_bits[size_t(y >> 2) * 240 + (x >> 2)] ? fg : bg);
        }
        SDL_UnlockTexture(lcd);
    }

    // ================================================================================== events
    int hit_at(float px, float py) const {
        if (py < bar_h()) return -1;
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
        if (help) { help = false; dirty = true; return; }
        if (const int b = bar_hit(float(e.x), float(e.y)); b >= 0) { bar_down = b; dirty = true; return; }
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
        }
        dirty = true;
    }
    void mouse_move(const SDL_MouseMotionEvent& e) {
        if (drag.hit < 0) {
            const int h = hit_at(float(e.x), float(e.y)), b = bar_hit(float(e.x), float(e.y));
            if (h != hover || b != bar_hover) { hover = h; bar_hover = b; set_cursor(h); dirty = true; }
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
        if (bar_down >= 0) { if (bar_hit(float(e.x), float(e.y)) == bar_down) bar_click(bar_down); bar_down = -1; dirty = true; return; }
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
        int mx = 0, my = 0;
        SDL_GetMouseState(&mx, &my);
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
    void key(const SDL_KeyboardEvent& e, bool down) {
        const SDL_Scancode s = e.keysym.scancode;
        const bool alt = e.keysym.mod & KMOD_ALT, gui = e.keysym.mod & KMOD_GUI;   // Ctrl is TRACK SELECT, not a modifier here
        int k = 0, d = 0;
        if (down && help && (s == SDL_SCANCODE_ESCAPE)) { help = false; dirty = true; return; }
        if (s == SDL_SCANCODE_SPACE || s == SDL_SCANCODE_DELETE) {
            const int n = s == SDL_SCANCODE_SPACE ? 0 : 1;
            if (down) { if (!e.repeat && !gui && !alt) pad_press(n, kKey + s, pad_vel); }
            else pad_release(n, kKey + s);
            return;
        }
        if (enc_key(s, k, d)) { if (down && !alt) enc_turn(k, d); return; }
        if (!down) {
            auto it = key_held.find(s);
            if (it != key_held.end()) { release(it->second, kKey + s); key_held.erase(it); }
            return;
        }
        if (e.repeat || gui || alt || key_held.count(s)) return;
        const int code = key_code(s, np.naming_.load());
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
    void pull() {
        std::vector<std::pair<unsigned, uint8_t>> moves;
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
            const float k = std::min(usable.w * 0.9f / 1956.f, usable.h * 0.9f / (1629.f + 34 * ui));
            w = int(1956 * k); h = int(1629 * k + 34 * ui);
        }
        win = SDL_CreateWindow("RS7007", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h,
                               SDL_WINDOW_RESIZABLE | (win_max ? SDL_WINDOW_MAXIMIZED : 0));
        if (!win) { *err = std::string("SDL_CreateWindow: ") + SDL_GetError(); return false; }
        SDL_SetWindowMinimumSize(win, 400, 300);
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
        if (!ren) { *err = std::string("SDL_CreateRenderer: ") + SDL_GetError(); return false; }
        if (!load(err)) return false;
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
        if (np.pickup_.load()) np.push({Event::Pickup, 1});
        if (np.limiter_.load()) np.push({Event::Limiter, 1});
        return true;
    }
    void close() {
        if (win) {
            const Uint32 f = SDL_GetWindowFlags(win);
            win_max = f & SDL_WINDOW_MAXIMIZED;
            if (!win_max) SDL_GetWindowSize(win, &win_w, &win_h);
            save_settings();
        }
        for (SDL_Texture* t : {base, atlas, font, lcd, disc, bar, ring}) if (t) SDL_DestroyTexture(t);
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
                    switch (e.type) {
                    case SDL_QUIT: np.quit_ = true; break;
                    case SDL_MOUSEBUTTONDOWN: mouse_down(e.button); break;
                    case SDL_MOUSEBUTTONUP: mouse_up(e.button); break;
                    case SDL_MOUSEMOTION: mouse_move(e.motion); break;
                    case SDL_MOUSEWHEEL: wheel(e.wheel); break;
                    case SDL_KEYDOWN: key(e.key, true); break;
                    case SDL_KEYUP: key(e.key, false); break;
                    case SDL_WINDOWEVENT:
                        if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) release_all_input();
                        if (e.window.event == SDL_WINDOWEVENT_LEAVE && drag.hit < 0) { hover = -1; bar_hover = -1; }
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
            if (dirty || t - last_render > 250) { render(); last_render = t; }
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

void NativePanel::send_pot(unsigned slot, uint8_t raw) {
    std::lock_guard<std::mutex> g(mutex_);
    pot_moves_.push_back({slot, raw});
}

bool NativePanel::start(std::string* err) {
    {
        std::lock_guard<std::mutex> g(mutex_);
        for (unsigned s = 0; s < Panel::kSlots; ++s) pots_[s] = panel_.pot(s);
        pots_valid_ = true;
        card_ = panel_.card();
    }
    thread_ = std::thread([this] { gui_main(); });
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
            if (e.a != 0x59) panel_.set_switch(unsigned(e.a), e.b != 0);
            std::snprintf(b, sizeof b, "sw 0x%02X %s", unsigned(e.a), e.b ? "down" : "up");
            break;
        case Event::Pot: panel_.set_pot(unsigned(e.a), uint8_t(e.b)); std::snprintf(b, sizeof b, "pot %d = %d", e.a, e.b); break;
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
        case Event::Restore: if (on_mfx_restore) on_mfx_restore(unsigned(e.a), uint8_t(e.b)); std::snprintf(b, sizeof b, "restore pot %d = %d", e.a, e.b); break;
        }
        if (log && b[0]) log(b);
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
