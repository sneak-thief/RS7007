// The native panel's Piano Roll (rs7000_boot --panel-native): the browser page's Piano Roll window
// (ui/web/pianoroll.js, docs/PIANO_ROLL.md) as an SDL window of its own.  It speaks the same messages as the page:
// {"t":"proll"} / {"t":"proll_pos"} from the emulator, {"t":"proll_edit"} back, and the keys it plays go to MIDI IN.
// Everything here runs on the panel window's thread (NativePanel::Gui owns it).  Internal to native_panel.cpp (which includes native_piano_roll.inl).
#pragma once

#include <SDL.h>

#include <climits>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "rs7000lcd/panel_bridge.hpp"     // Json
#ifndef __STB_INCLUDE_STB_TRUETYPE_H__
#include "stb_truetype.h"
#endif

namespace rs7000lcd {

class NativePianoRoll {
public:
    // ---- set up by the panel window -------------------------------------------------------------------------
    const stbtt_fontinfo* font = nullptr;
    float font_em = 1;                                   // (ascent - descent) / units per em
    float ui = 1;                                        // display scale (DPI / 96)
    std::function<void(bool)> send_on;                   // the Piano Roll button changed
    std::function<void(const std::string&)> send_edit;   // {"t":"proll_edit",...}
    std::function<void(const std::vector<uint8_t>&)> send_midi;   // a key played (MIDI IN)
    std::function<void(const std::string&)> log;         // one line per action (--panel-log; tests find things by it)

    // ---- settings (rs7000_panel.ini) ----------------------------------------------------------------------------
    bool enabled = false;
    int win_x = INT_MIN, win_y = INT_MIN, win_w = 960, win_h = 600;
    double split = 0.66;                                 // the notes' share of the height
    int snap = 120;                                      // ticks, 0 = off
    std::vector<std::string> lanes;                      // visible lanes: "vel", "b", "a", "p", "c74", ...

    ~NativePianoRoll();
    void set_enabled(bool on);                           // the toolbar button / the window's close box
    void receive(const Json& m);                         // {"t":"proll"} or {"t":"proll_pos"}
    bool owns(Uint32 window_id) const { return win_ && window_id == wid_; }
    // An event for this window: true if it was used.  Key presses it does not use go back to the panel (as on the
    // page, where the panel's shortcuts work while the Piano Roll has the focus).
    bool event(const SDL_Event& e);
    void frame(uint64_t now_ms);                         // draws when something changed (and while the play head moves)
    void shutdown();                                     // remembers the geometry, destroys the window
    bool shown() const { return shown_; }

private:
    // ---- the phrase --------------------------------------------------------------------------------------------
    struct Info { bool valid = false; std::string key, name, title; int pattern = 0, section = 0, track = 0, phrase = -1, preset = 0, ch = 0;
                  uint32_t len = 1920, bar = 1920, beat = 480; bool readonly = false; };
    struct Note { double t; int n, v; double g; int id; };
    struct Ctl { double t; char k; int c, v; };          // k: 'c' cc (c = number), 'b' bend (v 0..16383), 'a' chan AT, 'p' poly AT (c = note)
    struct Snap { std::vector<Note> notes; std::vector<Ctl> ctl; };
    Info info_;
    long rev_ = 0;
    std::vector<Note> notes_;
    std::vector<Ctl> ctl_;
    std::set<int> sel_;                                  // selected notes, by id
    int next_id_ = 1;
    double last_len_ = 240; int last_vel_ = 0;
    std::vector<Snap> undo_, redo_;
    bool have_before_ = false; Snap before_;
    std::string status_;
    uint64_t saved_at_ = 0, sending_since_ = 0;

    // ---- the window -------------------------------------------------------------------------------------------
    SDL_Window* win_ = nullptr;
    SDL_Renderer* ren_ = nullptr;
    Uint32 wid_ = 0;
    bool shown_ = false, dirty_ = true, centre_due_ = false;
    int W_ = 0, H_ = 0;
    uint64_t now_ = 0, last_draw_ = 0, stop_note_at_ = 0;
    double ppx_ = 0.1;                                   // pixels per tick
    float row_ = 12;                                     // pixels per note row
    double scroll_x_ = 0, scroll_y_ = 0;
    bool make_window();
    void show();
    void hide();
    void save_geometry();

    // layout (pixels)
    struct Rect { float x = 0, y = 0, w = 0, h = 0; bool in(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; } };
    Rect tb_, ruler_, keys_, grid_, hsb_, vsb_, splitbar_, chips_, lanes_area_;
    struct Lane { std::string id; Rect r; };
    std::vector<Lane> lane_rects_;
    struct Button { int id; std::string label; Rect r; };
    std::vector<Button> buttons_;                        // toolbar
    struct Chip { std::string id; std::string label; Rect r; };
    std::vector<Chip> chips_list_;
    void layout();

    // ---- helpers -----------------------------------------------------------------------------------------------
    uint32_t len() const { return info_.valid ? info_.len : 1920; }
    uint32_t bar() const { return info_.valid ? info_.bar : 1920; }
    uint32_t beat() const { return info_.valid ? info_.beat : 480; }
    bool editable() const { return info_.valid && !info_.readonly; }
    double snap_t(double t, bool floor_mode) const;
    float x_of(double t) const { return grid_.x + float(t * ppx_ - scroll_x_); }
    double t_of(float x) const { return (double(x - grid_.x) + scroll_x_) / ppx_; }
    float y_of(int n) const { return grid_.y + float((127 - n) * row_ - scroll_y_); }
    int n_of(float y) const { return 127 - int(std::floor((double(y - grid_.y) + scroll_y_) / row_)); }
    void clamp_scroll();
    Note* note_by_id(int id);
    int hit_note(float x, float y);                      // id, or -1
    struct LaneDef { std::string id, name; char kind; int cc = 0, min = 0, max = 127, mid = -1; };
    static bool lane_def(const std::string& id, LaneDef* d);
    std::vector<std::string> lanes_present() const;
    bool lane_match(const LaneDef& L, const Ctl& e) const { return L.kind == 'c' ? e.k == 'c' && e.c == L.cc : e.k == L.kind; }
    void toggle_lane(const std::string& id, int on = -1);

    // editing
    Snap snapshot() const { return Snap{notes_, ctl_}; }
    static bool same(const Snap& a, const Snap& b);
    void restore(const Snap& s);
    void begin() { before_ = snapshot(); have_before_ = true; }
    void commit();
    void send_edit_now();
    void do_undo();
    void do_redo();
    void play_note(int n);
    void stop_note();
    int playing_ = -1, last_played_ = 60;
    int poly_note() const;
    void zoom(double f, float cx);
    void centre();
    void say(const std::string& s) { if (log) log("proll " + s); }

    // play head ({"t":"proll_pos"})
    struct Pos { bool valid = false, play = false; long long tick = -1; long bar = 0; double rate = 0, delay = 0; uint64_t at = 0; } pos_;
    bool head_tick(double* t) const;

    // ---- mouse ---------------------------------------------------------------------------------------------------
    enum DragKind { kNone, kMove, kLen, kRubber, kLaneDraw, kHScroll, kVScroll, kSplit, kKeyPlay };
    struct Orig { int id; double t; int n; double g; };
    struct Drag { DragKind kind = kNone; float x0 = 0, y0 = 0; double t0 = 0; int n0 = 0, ref = -1, last_dn = INT_MIN; std::vector<Orig> orig;
                  std::set<int> keep; std::string lane; bool erase = false; bool have_last = false; double last_t = 0; int last_v = 0;
                  double sb0 = 0; } drag_;
    bool rubber_ = false; Rect rubber_r_;
    int hover_btn_ = -1;
    float mx_ = 0, my_ = 0;
    void mouse_down(const SDL_MouseButtonEvent& e);
    void mouse_move(const SDL_MouseMotionEvent& e);
    void mouse_up(const SDL_MouseButtonEvent& e);
    void wheel(const SDL_MouseWheelEvent& e);
    bool key(const SDL_KeyboardEvent& e);
    void lane_act(float x, float y);
    void button(int id);
    SDL_Cursor *cur_arrow_ = nullptr, *cur_we_ = nullptr, *cur_move_ = nullptr, *cur_ns_ = nullptr;
    SDL_Cursor* cur_now_ = nullptr;
    void cursor(SDL_Cursor* c);

    // popups: the snap menu and the "+ CC lane" list
    struct Popup { bool open = false; int kind = 0; Rect r; float item_h = 0; double scroll = 0; std::vector<std::pair<std::string, int>> items; int hover = -1; } pop_;
    void open_popup(int kind, float x, float y);
    void draw_popup();

    // ---- drawing -------------------------------------------------------------------------------------------------
    struct Face { SDL_Texture* tex = nullptr; stbtt_bakedchar ch[96]; int tw = 0, th = 0; float ascent = 0; };
    std::map<int, Face> faces_;
    Face& face(float size);
    float text_width(const std::string& s, float size);
    void text(float x, float y, const std::string& s, float size, SDL_Color c);
    void fill(float x, float y, float w, float h, SDL_Color c);
    void frame_rect(float x, float y, float w, float h, float t, SDL_Color c);
    void draw();
    void draw_toolbar();
    void draw_grid();
    void draw_keys();
    void draw_ruler();
    void draw_lane(const Lane& ln);
    void draw_lanes();
    void draw_scrollbars();
    void draw_head();
    void time_lines(const Rect& r);
    void set_title();
};

}  // namespace rs7000lcd
