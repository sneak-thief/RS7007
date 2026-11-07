// The plug-in's Piano Roll window: the browser page's Piano Roll (ui/web/pianoroll.js, docs/PIANO_ROLL.md) and the
// panel window's (src/native_piano_roll.inl), drawn with JUCE.  It speaks the same messages: {"t":"proll"} /
// {"t":"proll_pos"} from the machine (PanelLink::take_proll), {"t":"proll_edit"} back, and the keys it plays go to MIDI
// IN.  The logic follows native_piano_roll.inl line by line; only the drawing, the window and the input are JUCE's.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <climits>
#include <cmath>
#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace rs7000lcd { struct Json; }

namespace rs7007 {

class PianoRollView : public juce::Component, private juce::Timer {
public:
    PianoRollView();
    ~PianoRollView() override;

    // ---- set up by the editor ------------------------------------------------------------------------------------
    juce::Typeface::Ptr typeface;
    std::function<void(bool)> send_on;                   // the menu item changed (on: the machine answers with the phrase)
    std::function<void(const std::string&)> send_edit;   // {"t":"proll_edit",...}
    std::function<void()> send_close;                    // the window's close box: closed until the next EDIT
    std::function<void(const std::vector<uint8_t>&)> send_midi;   // a key played (MIDI IN)
    std::function<void(bool)> show_window;               // show / hide the window this view is in
    std::function<void(const std::string&)> set_window_title;
    std::function<bool(const juce::KeyPress&)> pass_key; // keys this window does not use go to the panel
    std::function<void()> pass_key_state;
    std::function<void(const std::string&)> log;
    std::function<void(std::vector<std::string>&)> pull;   // the machine's messages since the last call (PanelLink::take_proll)
    std::function<void()> on_settings;                   // split / snap / lanes changed (for the project)

    // ---- settings (saved with the project) -----------------------------------------------------------------------
    bool enabled = false;
    double split = 0.66;                                 // the notes' share of the height
    int snap = 120;                                      // ticks, 0 = off
    int size_pct = 100;                                  // the toolbar's Size: % of the panel's scale
    std::function<void()> on_size;                       // Size changed
    std::vector<std::string> lanes;                      // visible lanes: "vel", "b", "a", "p", "c74", ...

    void set_enabled(bool on);                           // the menu item / the window's close button
    void receive(const rs7000lcd::Json& m);              // {"t":"proll"} or {"t":"proll_pos"}
    void close_window();                                 // the close box: hidden, still on; EDIT opens it again
    bool shown() const { return shown_; }
    struct Col { uint8_t r, g, b, a; };

    void paint(juce::Graphics&) override;
    void resized() override { dirty_ = true; repaint(); }
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed(const juce::KeyPress&) override;
    bool keyStateChanged(bool) override;
    void focusLost(FocusChangeType) override;

private:
    void timerCallback() override;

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
    std::set<int> sel_;
    int next_id_ = 1;
    double last_len_ = 240; int last_vel_ = 0;
    std::vector<Snap> undo_, redo_;
    bool have_before_ = false; Snap before_;
    std::string status_;
    uint64_t saved_at_ = 0, sending_since_ = 0;

    bool shown_ = false, dirty_ = true, centre_due_ = false;
    uint64_t closed_at_ = 0;                             // the close box (messages sent before it was seen are ignored)
    int W_ = 0, H_ = 0;
    uint64_t now_ = 0, last_draw_ = 0, stop_note_at_ = 0;
    double ppx_ = 0.1;                                   // pixels per tick
    float row_ = 12;                                     // pixels per note row
    double scroll_x_ = 0, scroll_y_ = 0;
    const float ui = 1;                                  // (JUCE's coordinates are already scaled for the display)
    void show();
    void hide();

    struct Rect { float x = 0, y = 0, w = 0, h = 0; bool in(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; } };
    Rect tb_, ruler_, keys_, grid_, hsb_, vsb_, splitbar_, chips_, lanes_area_;
    struct Lane { std::string id; Rect r; };
    std::vector<Lane> lane_rects_;
    struct Button { int id; std::string label; Rect r; };
    std::vector<Button> buttons_;
    struct Chip { std::string id; std::string label; Rect r; };
    std::vector<Chip> chips_list_;
    void layout();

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
    int hit_note(float x, float y);
    struct LaneDef { std::string id, name; char kind; int cc = 0, min = 0, max = 127, mid = -1; };
    static bool lane_def(const std::string& id, LaneDef* d);
    std::vector<std::string> lanes_present() const;
    bool lane_match(const LaneDef& L, const Ctl& e) const { return L.kind == 'c' ? e.k == 'c' && e.c == L.cc : e.k == L.kind; }
    void toggle_lane(const std::string& id, int on = -1);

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

    struct Pos { bool valid = false, play = false; long long tick = -1; long bar = 0; double rate = 0, delay = 0; uint64_t at = 0; } pos_;
    bool head_tick(double* t) const;

    // ---- the mouse (as native_piano_roll.inl, with the modifier keys of the event) ------------------------------
    enum DragKind { kNone, kMove, kLen, kRubber, kLaneDraw, kHScroll, kVScroll, kSplit, kKeyPlay };
    struct Orig { int id; double t; int n; double g; };
    struct Drag { DragKind kind = kNone; float x0 = 0, y0 = 0; double t0 = 0; int n0 = 0, ref = -1, last_dn = INT_MIN; std::vector<Orig> orig;
                  std::set<int> keep; std::string lane; bool erase = false; bool have_last = false; double last_t = 0; int last_v = 0;
                  double sb0 = 0; } drag_;
    bool rubber_ = false; Rect rubber_r_;
    int hover_btn_ = -1;
    float mx_ = 0, my_ = 0;
    bool shift_ = false, ctrl_ = false, alt_ = false;
    void down(float x, float y, bool left, bool right, int clicks);
    void move(float x, float y);
    void up();
    void lane_act(float x, float y);
    void button(int id);

    struct Popup { bool open = false; int kind = 0; Rect r; float item_h = 0; double scroll = 0; std::vector<std::pair<std::string, int>> items; int hover = -1; } pop_;
    void open_popup(int kind, float x, float y);
    void draw_popup();

    // ---- drawing ---------------------------------------------------------------------------------------------------
    juce::Graphics* g_ = nullptr;
    bool clipped_ = false;
    juce::Font font(float size) const;
    float text_width(const std::string& s, float size) const;
    void text(float x, float y, const std::string& s, float size, Col c);
    void fill(float x, float y, float w, float h, Col c);
    void frame_rect(float x, float y, float w, float h, float t, Col c);
    void clip(const Rect& r);
    void unclip();
    static Col with_alpha(Col c, double a);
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
    double seen_split_ = -1; int seen_snap_ = -1; std::vector<std::string> seen_lanes_;
};

// The window's content: the view drawn at a scale (the panel's, times Size), so everything in it - rows, text,
// buttons, lines - grows with the panel; the view works in its own unscaled units (JUCE maps the mouse).
class PianoRollHolder : public juce::Component {
public:
    explicit PianoRollHolder(PianoRollView& v) : view_(v) { addAndMakeVisible(view_); }
    void set_scale(float s);
    float scale() const { return scale_; }
    void resized() override;

private:
    PianoRollView& view_;
    float scale_ = 1;
};

// The window the Piano Roll lives in: its own resizable window, over the host (as the panel window's own window).
class PianoRollWindow : public juce::DocumentWindow {
public:
    explicit PianoRollWindow(juce::Component& content);
    void closeButtonPressed() override;
    void moved() override { DocumentWindow::moved(); if (on_geometry) on_geometry(); }
    void resized() override { DocumentWindow::resized(); if (on_geometry) on_geometry(); }
    std::function<void()> on_close, on_geometry;
};

}  // namespace rs7007
