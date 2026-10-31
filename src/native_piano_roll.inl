// The native panel's Piano Roll window: see native_piano_roll.hpp.  Included at the end of native_panel.cpp (stb_truetype is
// compiled static there).  Behaviour follows ui/web/pianoroll.js (the page's
// window) line by line where it can; docs/PIANO_ROLL.md has the mouse and keys.
// (native_piano_roll.hpp is included by native_panel.cpp)

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace rs7000lcd {

namespace prl {

const SDL_Color kBg{0x1b, 0x1f, 0x28, 255}, kBg2{0x20, 0x25, 0x2f, 255}, kLine{0x2d, 0x33, 0x3f, 255}, kBar{0x62, 0x68, 0x6f, 255},
    kBeat{0x3a, 0x41, 0x50, 255}, kNote{0x83, 0xf6, 0x00, 255}, kCc{0xff, 0xda, 0x00, 255}, kPb{0xff, 0x46, 0x2a, 255},
    kCat{0xb7, 0xbd, 0x0d, 255}, kPat{0xb0, 0xac, 0xa3, 255}, kText{0xd8, 0xdb, 0xe0, 255}, kDim{0x9a, 0x9e, 0xa7, 255},
    kSel{0xff, 0xff, 0xff, 255}, kHead{0xad, 0xc5, 0xff, 255}, kTool{0x20, 0x24, 0x2c, 255}, kRuler{0x2a, 0x2f, 0x3a, 255},
    kBtn{0x2c, 0x31, 0x3b, 255}, kBtnLine{0x45, 0x4b, 0x57, 255}, kWhiteKey{0xe9, 0xe9, 0xe4, 255}, kBlackKey{0x24, 0x29, 0x35, 255};
constexpr int kSnaps[] = {480, 240, 160, 120, 80, 60, 30, 0};
const char* const kSnapNames[] = {"1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/64", "off"};
enum { kBtnSnap, kBtnZoomOut, kBtnZoomIn, kBtnUndo, kBtnRedo };
enum { kPopSnap = 1, kPopCc = 2 };

const char* pr_snap_name(int s) {
    for (size_t i = 0; i < sizeof kSnaps / sizeof kSnaps[0]; ++i) if (kSnaps[i] == s) return kSnapNames[i];
    return "?";
}
std::string pr_note_name(int n) {                           // Yamaha naming: note 60 = C3
    static const char* names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return std::string(names[((n % 12) + 12) % 12]) + std::to_string(n / 12 - 2);
}
std::string pr_cc_name(int c) {
    switch (c) {
    case 1: return "Mod"; case 5: return "Porta"; case 7: return "Vol"; case 10: return "Pan"; case 11: return "Expr"; case 64: return "Sustain";
    case 71: return "Reso"; case 72: return "Rel"; case 73: return "Atk"; case 74: return "Cutoff"; case 75: return "Dec"; case 76: return "LFO spd";
    case 77: return "LFO dep"; case 91: return "Rev"; case 93: return "Cho"; case 94: return "Var"; default: return "";
    }
}
bool pr_black_key(int n) { const int k = ((n % 12) + 12) % 12; return k == 1 || k == 3 || k == 6 || k == 8 || k == 10; }
SDL_Color pr_with_alpha(SDL_Color c, double a) { c.a = Uint8(std::clamp(a, 0.0, 1.0) * 255); return c; }
std::string pr_jesc(const std::string& s) {
    std::string o = "\"";
    for (char ch : s) {
        if (ch == '"' || ch == '\\') { o += '\\'; o += ch; }
        else if (uint8_t(ch) < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", unsigned(uint8_t(ch))); o += b; }
        else o += ch;
    }
    return o + "\"";
}
double pr_num(const Json* j, double dflt) { return j && j->is_num() ? j->num : dflt; }
std::string pr_str(const Json* j) { return j && j->type == Json::Type::String ? j->str : std::string(); }
bool pr_flag(const Json* j) { return j && ((j->type == Json::Type::Bool && j->b) || (j->is_num() && j->num != 0)); }
std::string pr_trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\0')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\0')) --b;
    return s.substr(a, b - a);
}

}  // namespace prl
using namespace prl;

NativePianoRoll::~NativePianoRoll() { shutdown(); }

// ================================================================================================== the window
bool NativePianoRoll::make_window() {
    if (win_) return true;
    const int x = win_x == INT_MIN ? int(SDL_WINDOWPOS_CENTERED) : win_x, y = win_y == INT_MIN ? int(SDL_WINDOWPOS_CENTERED) : win_y;
    win_ = SDL_CreateWindow("Piano Roll", x, y, std::max(420, win_w), std::max(300, win_h), SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN);
    if (!win_) { say(std::string("window failed: ") + SDL_GetError()); return false; }
    SDL_SetWindowMinimumSize(win_, 420, 300);
    ren_ = SDL_CreateRenderer(win_, -1, SDL_RENDERER_ACCELERATED);      // (no vsync: the panel window's present paces the loop)
    if (!ren_) ren_ = SDL_CreateRenderer(win_, -1, SDL_RENDERER_SOFTWARE);
    if (!ren_) { SDL_DestroyWindow(win_); win_ = nullptr; return false; }
    SDL_SetRenderDrawBlendMode(ren_, SDL_BLENDMODE_BLEND);
    wid_ = SDL_GetWindowID(win_);
    row_ = std::round(12 * ui);
    ppx_ = 0.1 * ui;
    if (!cur_arrow_) {
        cur_arrow_ = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
        cur_we_ = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZEWE);
        cur_move_ = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZEALL);
        cur_ns_ = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZENS);
    }
    return true;
}

void NativePianoRoll::show() {
    if (shown_ || !make_window()) return;
    SDL_ShowWindow(win_);
    shown_ = true; dirty_ = true; centre_due_ = true;
    set_title();
    say("shown");
}

void NativePianoRoll::hide() {
    stop_note();
    if (!shown_) return;
    save_geometry();
    SDL_HideWindow(win_);
    shown_ = false; pop_.open = false; drag_ = Drag{}; rubber_ = false;
    say("hidden");
}

void NativePianoRoll::save_geometry() {
    if (!win_ || !shown_) return;
    SDL_GetWindowPosition(win_, &win_x, &win_y);
    SDL_GetWindowSize(win_, &win_w, &win_h);
#if !defined(_WIN32)
    // X11 window managers place the frame where it is asked, but report the inside: keep the frame's position, or the
    // window would creep down by its title bar every session.  (Windows uses the inside both ways.)
    int top = 0, left = 0, bottom = 0, right = 0;
    if (SDL_GetWindowBordersSize(win_, &top, &left, &bottom, &right) == 0) { win_x -= left; win_y -= top; }
#endif
}

void NativePianoRoll::shutdown() {
    stop_note();
    save_geometry();
    for (auto& f : faces_) if (f.second.tex) SDL_DestroyTexture(f.second.tex);
    faces_.clear();
    if (ren_) SDL_DestroyRenderer(ren_);
    if (win_) SDL_DestroyWindow(win_);
    ren_ = nullptr; win_ = nullptr; wid_ = 0; shown_ = false;
    for (SDL_Cursor* c : {cur_arrow_, cur_we_, cur_move_, cur_ns_}) if (c) SDL_FreeCursor(c);
    cur_arrow_ = cur_we_ = cur_move_ = cur_ns_ = cur_now_ = nullptr;
}

void NativePianoRoll::set_enabled(bool on) {
    enabled = on;
    if (send_on) send_on(on);                            // on: the emulator answers with the current phrase (or "closed")
    say(on ? "on" : "off");
    if (!on) hide();
    else if (info_.valid) show();
}

void NativePianoRoll::set_title() {
    if (!win_) return;
    std::string t = "Piano Roll";
    if (info_.valid) {
        char b[160];
        const char sec = info_.section >= 0 && info_.section < 16 ? char('A' + info_.section) : '?';
        std::snprintf(b, sizeof b, " - Pattern %02d | Section %c | Track %d", info_.pattern + 1, sec, info_.track + 1);   // (ASCII: X11 drops other titles)
        t += b;
        const std::string nm = pr_trim(info_.name);
        if (info_.preset > 0) { std::snprintf(b, sizeof b, " | preset %04d", info_.preset); t += b; if (!nm.empty()) t += " " + nm; t += " (read only)"; }
        else if (info_.phrase >= 0) { std::snprintf(b, sizeof b, " | phrase %03d", info_.phrase + 1); t += b; if (!nm.empty()) t += " " + nm; }
        const long bars = std::lround(double(info_.len) / double(std::max<uint32_t>(1, info_.bar)));
        std::snprintf(b, sizeof b, " | %ld bar%s", bars, bars == 1 ? "" : "s");
        t += b;
    }
    if (t != info_.title) { info_.title = t; SDL_SetWindowTitle(win_, t.c_str()); say("title " + t); }
}

// ================================================================================================== messages
void NativePianoRoll::receive(const Json& m) {
    const std::string t = pr_str(m.get("t"));
    if (t == "proll_pos") {
        pos_.valid = true;
        pos_.tick = (long long)pr_num(m.get("tick"), -1);
        pos_.bar = long(pr_num(m.get("bar"), 0));
        pos_.play = pr_flag(m.get("play"));
        pos_.rate = pr_num(m.get("rate"), 0);
        pos_.delay = pr_num(m.get("delay"), 0);
        pos_.at = now_;
        dirty_ = true;
        return;
    }
    if (t != "proll") return;
    if (!pr_flag(m.get("open"))) { info_.valid = false; hide(); return; }
    const std::string key = pr_str(m.get("key"));
    const bool same_phrase = info_.valid && info_.key == key;
    info_.valid = true;
    info_.key = key;
    info_.pattern = int(pr_num(m.get("pattern"), 0)); info_.section = int(pr_num(m.get("section"), 0)); info_.track = int(pr_num(m.get("track"), 0));
    info_.phrase = int(pr_num(m.get("phrase"), -1)); info_.preset = int(pr_num(m.get("preset"), 0)); info_.name = pr_str(m.get("name"));
    info_.len = uint32_t(std::max(1.0, pr_num(m.get("len"), 1920))); info_.bar = uint32_t(std::max(1.0, pr_num(m.get("bar"), 1920)));
    info_.beat = uint32_t(std::max(1.0, pr_num(m.get("beat"), 480)));
    info_.ch = m.get("ch") ? int(pr_num(m.get("ch"), 0)) : info_.track;
    info_.readonly = pr_flag(m.get("readonly"));
    const long rev = long(pr_num(m.get("rev"), 0));
    if (drag_.kind == kNone) {                           // (a reply in the middle of a drag waits: the drag ends with its own edit)
        std::vector<std::pair<double, int>> keep;
        if (same_phrase) for (int id : sel_) if (const Note* n = note_by_id(id)) keep.push_back({n->t, n->n});
        notes_.clear(); ctl_.clear(); sel_.clear();
        if (const Json* ev = m.get("ev"))
            for (const Json& e : ev->arr) {
                if (e.arr.size() < 3) continue;
                const double et = e.arr[0].num;
                const std::string k = e.arr[1].str;
                if (k == "n" && e.arr.size() >= 5) notes_.push_back({et, int(e.arr[2].num), int(e.arr[3].num), e.arr[4].num, next_id_++});
                else if ((k == "c" || k == "p") && e.arr.size() >= 4) ctl_.push_back({et, k[0], int(e.arr[2].num), int(e.arr[3].num)});
                else if (k == "b" || k == "a") ctl_.push_back({et, k[0], 0, int(e.arr[2].num)});
            }
        for (const Note& n : notes_)
            for (const auto& [kt, kn] : keep) if (kt == n.t && kn == n.n) sel_.insert(n.id);
    }
    if (!same_phrase) { undo_.clear(); redo_.clear(); }
    rev_ = rev;
    if (pr_flag(m.get("applied"))) saved_at_ = now_;
    const std::string err = pr_str(m.get("error"));
    status_ = !err.empty() ? err
            : info_.readonly ? (pr_str(m.get("why")).empty() ? std::string("read only") : pr_str(m.get("why")))
            : pr_flag(m.get("osedit")) ? "the RS7000 is on its own edit page: your first change leaves it (EXIT), so that you hear the changes"
            : saved_at_ && now_ - saved_at_ < 4000 ? "saved to the pattern" : "";
    sending_since_ = 0;
    set_title();
    if (enabled) { const bool was = shown_; show(); if (!same_phrase && was) centre_due_ = true; }
    char b[96];
    std::snprintf(b, sizeof b, "phrase %d notes %zu ctl %zu%s", info_.phrase, notes_.size(), ctl_.size(), info_.readonly ? " readonly" : "");
    say(b);
    dirty_ = true;
}

// ================================================================================================== editing
bool NativePianoRoll::same(const Snap& a, const Snap& b) {
    if (a.notes.size() != b.notes.size() || a.ctl.size() != b.ctl.size()) return false;
    for (size_t i = 0; i < a.notes.size(); ++i) {
        const Note &x = a.notes[i], &y = b.notes[i];
        if (x.t != y.t || x.n != y.n || x.v != y.v || x.g != y.g || x.id != y.id) return false;
    }
    for (size_t i = 0; i < a.ctl.size(); ++i) {
        const Ctl &x = a.ctl[i], &y = b.ctl[i];
        if (x.t != y.t || x.k != y.k || x.c != y.c || x.v != y.v) return false;
    }
    return true;
}

void NativePianoRoll::restore(const Snap& s) { notes_ = s.notes; ctl_ = s.ctl; sel_.clear(); }

void NativePianoRoll::commit() {
    if (!have_before_) return;
    have_before_ = false;
    if (!same(before_, snapshot())) {
        undo_.push_back(before_);
        if (undo_.size() > 200) undo_.erase(undo_.begin());
        redo_.clear();
        send_edit_now();
    }
    dirty_ = true;
}

void NativePianoRoll::send_edit_now() {
    struct E { long t; std::string s; };
    std::vector<E> ev;
    char b[96];
    for (const Note& n : notes_) {
        std::snprintf(b, sizeof b, "[%ld,\"n\",%d,%d,%ld]", std::lround(n.t), n.n, n.v, std::max(1L, std::lround(n.g)));
        ev.push_back({std::lround(n.t), b});
    }
    for (const Ctl& c : ctl_) {
        if (c.k == 'b' || c.k == 'a') std::snprintf(b, sizeof b, "[%ld,\"%c\",%d]", std::lround(c.t), c.k, c.v);
        else std::snprintf(b, sizeof b, "[%ld,\"%c\",%d,%d]", std::lround(c.t), c.k, c.c, c.v);
        ev.push_back({std::lround(c.t), b});
    }
    std::stable_sort(ev.begin(), ev.end(), [](const E& a, const E& c) { return a.t < c.t; });
    std::string m = "{\"t\":\"proll_edit\",\"rev\":" + std::to_string(rev_) + ",\"key\":" + pr_jesc(info_.key) + ",\"ev\":[";
    for (size_t i = 0; i < ev.size(); ++i) { if (i) m += ','; m += ev[i].s; }
    m += "]}";
    if (send_edit) send_edit(m);
    status_ = "sending ..."; sending_since_ = now_;
    std::snprintf(b, sizeof b, "edit sent: %zu notes, %zu controllers", notes_.size(), ctl_.size());
    say(b);
    dirty_ = true;
}

void NativePianoRoll::do_undo() {
    if (undo_.empty() || !editable()) return;
    redo_.push_back(snapshot()); restore(undo_.back()); undo_.pop_back(); send_edit_now();
}
void NativePianoRoll::do_redo() {
    if (redo_.empty() || !editable()) return;
    undo_.push_back(snapshot()); restore(redo_.back()); redo_.pop_back(); send_edit_now();
}

void NativePianoRoll::play_note(int n) {
    stop_note();
    if (!info_.valid) return;
    playing_ = n; last_played_ = n;
    if (send_midi) send_midi({uint8_t(0x90 | (info_.ch & 15)), uint8_t(n & 127), 100});
    dirty_ = true;
}
void NativePianoRoll::stop_note() {
    stop_note_at_ = 0;
    if (playing_ < 0 || !info_.valid) { playing_ = -1; return; }
    if (send_midi) send_midi({uint8_t(0x80 | (info_.ch & 15)), uint8_t(playing_ & 127), 64});
    playing_ = -1; dirty_ = true;
}
int NativePianoRoll::poly_note() const {                 // poly aftertouch drawn in its lane belongs to the selected note
    for (const Note& n : notes_) if (sel_.count(n.id)) return n.n;
    return playing_ >= 0 ? playing_ : last_played_;
}

double NativePianoRoll::snap_t(double t, bool floor_mode) const {
    if (!snap) return std::round(t);
    return (floor_mode ? std::floor(t / snap) : std::round(t / snap)) * snap;
}

NativePianoRoll::Note* NativePianoRoll::note_by_id(int id) {
    for (Note& n : notes_) if (n.id == id) return &n;
    return nullptr;
}

int NativePianoRoll::hit_note(float x, float y) {
    const double t = t_of(x);
    const int n = n_of(y);
    for (size_t i = notes_.size(); i-- > 0;) {
        const Note& nt = notes_[i];
        if (nt.n == n && t >= nt.t && t <= nt.t + std::max(nt.g, 3 / ppx_)) return nt.id;
    }
    return -1;
}

bool NativePianoRoll::lane_def(const std::string& id, LaneDef* d) {
    if (id == "vel") { *d = {id, "Velocity", 'v', 0, 1, 127}; return true; }
    if (id == "b") { *d = {id, "Pitch Bend", 'b', 0, 0, 16383, 8192}; return true; }
    if (id == "a") { *d = {id, "Channel AT", 'a', 0, 0, 127}; return true; }
    if (id == "p") { *d = {id, "Poly AT", 'p', 0, 0, 127}; return true; }
    if (id.size() > 1 && id[0] == 'c' && std::all_of(id.begin() + 1, id.end(), ::isdigit)) {
        const int c = std::atoi(id.c_str() + 1);
        if (c < 0 || c > 127) return false;
        const std::string nm = pr_cc_name(c);
        *d = {id, "CC " + std::to_string(c) + (nm.empty() ? "" : " " + nm), 'c', c, 0, 127};
        return true;
    }
    return false;
}

std::vector<std::string> NativePianoRoll::lanes_present() const {
    std::set<std::string> ids{"vel", "b", "a", "p"};
    for (const Ctl& e : ctl_) ids.insert(e.k == 'c' ? "c" + std::to_string(e.c) : std::string(1, e.k));
    for (const std::string& l : lanes) ids.insert(l);
    std::vector<std::string> v;
    LaneDef d;
    for (const std::string& id : ids) if (lane_def(id, &d)) v.push_back(id);
    auto order = [](const std::string& id) { return id == "vel" ? -3 : id == "b" ? 200 : id == "a" ? 201 : id == "p" ? 202 : std::atoi(id.c_str() + 1); };
    std::sort(v.begin(), v.end(), [&](const std::string& a, const std::string& b) { return order(a) < order(b); });
    return v;
}

void NativePianoRoll::toggle_lane(const std::string& id, int on) {
    auto it = std::find(lanes.begin(), lanes.end(), id);
    const bool want = on < 0 ? it == lanes.end() : on != 0;
    if (want && it == lanes.end()) lanes.push_back(id);
    if (!want && it != lanes.end()) lanes.erase(it);
    say("lane " + id + (want ? " shown" : " hidden"));
    dirty_ = true;
}

void NativePianoRoll::zoom(double f, float cx) {
    const double t = t_of(cx);
    ppx_ = std::clamp(ppx_ * f, 0.01 * ui, 2.0 * ui);
    scroll_x_ = t * ppx_ - double(cx - grid_.x);
    clamp_scroll();
    dirty_ = true;
}

void NativePianoRoll::centre() {
    centre_due_ = false;
    double lo = 128, hi = -1;
    for (const Note& n : notes_) { lo = std::min(lo, double(n.n)); hi = std::max(hi, double(n.n)); }
    const double mid = hi < 0 ? 60 : (lo + hi) / 2;
    scroll_y_ = (127 - mid) * row_ - grid_.h / 2;
    if (grid_.w > 50) ppx_ = std::clamp(double(grid_.w - 30 * ui) / double(std::max(len(), bar())), 0.01 * ui, 2.0 * ui);
    scroll_x_ = 0;
    clamp_scroll();
}

void NativePianoRoll::clamp_scroll() {
    const double cw = std::max<double>(grid_.w, std::ceil((len() + bar()) * ppx_)), ch = 128.0 * row_;
    scroll_x_ = std::clamp(scroll_x_, 0.0, std::max(0.0, cw - grid_.w));
    scroll_y_ = std::clamp(scroll_y_, 0.0, std::max(0.0, ch - grid_.h));
}

bool NativePianoRoll::head_tick(double* out) const {
    if (!pos_.valid || !info_.valid) return false;
    const double b = bar(), L = len();
    double p = pos_.tick < 0 ? 0 : double(pos_.bar) * b + std::fmod(double(pos_.tick), b);
    if (pos_.play && pos_.rate > 0) {
        const double ahead = std::min(0.25, double(now_ - pos_.at) / 1000.0);       // (never far past the last report)
        p += pos_.rate * (ahead - pos_.delay);                                         // where the sound being heard is
    }
    *out = std::fmod(std::fmod(p, L) + L, L);
    return true;
}

// ================================================================================================== layout
void NativePianoRoll::layout() {
    SDL_GetRendererOutputSize(ren_, &W_, &H_);
    const float u = ui;
    const float TB = std::round(36 * u), RU = std::round(18 * u), KW = std::round(52 * u), SB = std::round(11 * u), SPL = std::round(6 * u),
                LB = std::round(28 * u);
    tb_ = {0, 0, float(W_), TB};
    const float body = float(H_) - TB - RU - SPL - LB;
    const float notes_h = std::max(60.f, std::round(body * float(std::clamp(split, 0.2, 0.9))));
    grid_ = {KW, TB + RU, std::max(10.f, float(W_) - KW - SB), std::max(10.f, notes_h - SB)};
    ruler_ = {KW, TB, grid_.w, RU};
    keys_ = {0, grid_.y, KW, grid_.h};
    hsb_ = {grid_.x, grid_.y + grid_.h, grid_.w, SB};
    vsb_ = {grid_.x + grid_.w, grid_.y, SB, grid_.h};
    splitbar_ = {0, hsb_.y + SB, float(W_), SPL};
    chips_ = {0, splitbar_.y + SPL, float(W_), LB};
    lanes_area_ = {0, chips_.y + LB, float(W_), std::max(0.f, float(H_) - (chips_.y + LB))};
    // toolbar buttons
    buttons_.clear();
    const float bh = std::round(24 * u), by = std::round((TB - bh) / 2), size = 12 * u, pad = 9 * u;
    float x = 10 * u;
    text_width("x", size);                               // (the face first)
    const float snap_label = text_width("Snap", size);
    x += snap_label + 6 * u;
    const std::string sl = std::string(pr_snap_name(snap)) + "  v";
    buttons_.push_back({kBtnSnap, sl, {x, by, std::round(text_width("1/16T  v", size) + 2 * pad), bh}});
    x += buttons_.back().r.w + 14 * u;
    for (auto [id, l] : std::vector<std::pair<int, std::string>>{{kBtnZoomOut, "-"}, {kBtnZoomIn, "+"}}) {
        buttons_.push_back({id, l, {x, by, std::round(24 * u), bh}}); x += 24 * u + 4 * u;
    }
    x += 10 * u;
    for (auto [id, l] : std::vector<std::pair<int, std::string>>{{kBtnUndo, "Undo"}, {kBtnRedo, "Redo"}}) {
        const float w = std::round(text_width(l, size) + 2 * pad);
        buttons_.push_back({id, l, {x, by, w, bh}}); x += w + 4 * u;
    }
    // lane chips
    chips_list_.clear();
    float cx = 8 * u;
    const float ch = std::round(20 * u), cy = chips_.y + std::round((LB - ch) / 2), cs = 11 * u;
    LaneDef d;
    for (const std::string& id : lanes_present()) {
        lane_def(id, &d);
        size_t n = 0;
        if (d.kind == 'v') n = notes_.size(); else for (const Ctl& e : ctl_) n += lane_match(d, e);
        const std::string label = d.name + (n ? " (" + std::to_string(n) + ")" : "");
        const float w = std::round(text_width(label, cs) + 22 * u);
        chips_list_.push_back({id, label, {cx, cy, w, ch}}); cx += w + 5 * u;
    }
    const std::string add = "+ CC lane";
    chips_list_.push_back({"+", add, {cx, cy, std::round(text_width(add, cs) + 16 * u), ch}});
    // visible lanes share the bottom
    lane_rects_.clear();
    std::vector<std::string> vis;
    for (const std::string& id : lanes_present()) if (std::find(lanes.begin(), lanes.end(), id) != lanes.end()) vis.push_back(id);
    if (!vis.empty() && lanes_area_.h > 4) {
        const float lh = lanes_area_.h / float(vis.size());
        for (size_t i = 0; i < vis.size(); ++i) {
            const float y0 = std::round(lanes_area_.y + lh * float(i)), y1 = std::round(lanes_area_.y + lh * float(i + 1));
            lane_rects_.push_back({vis[i], {KW, y0 + 1, grid_.w, std::max(4.f, y1 - y0 - 1)}});
        }
    }
    clamp_scroll();
}

// ================================================================================================== drawing
NativePianoRoll::Face& NativePianoRoll::face(float size) {
    const int px = std::clamp(int(std::lround(size)), 6, 96);
    auto it = faces_.find(px);
    if (it != faces_.end()) return it->second;
    Face& f = faces_[px];
    if (!font || !ren_) return f;
    const float height = float(px) * font_em;
    int tw = 256, th = 64;
    std::vector<unsigned char> a;
    for (;;) {
        a.assign(size_t(tw) * th, 0);
        if (stbtt_BakeFontBitmap(font->data, 0, height, a.data(), tw, th, 32, 96, f.ch) > 0) break;
        if (tw <= th) tw *= 2; else th *= 2;
        if (tw > 4096) break;
    }
    std::vector<uint32_t> rgba(a.size());
    for (size_t i = 0; i < a.size(); ++i) rgba[i] = (uint32_t(a[i]) << 24) | 0xFFFFFFu;
    f.tex = SDL_CreateTexture(ren_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, tw, th);
    if (f.tex) { SDL_UpdateTexture(f.tex, nullptr, rgba.data(), tw * 4); SDL_SetTextureBlendMode(f.tex, SDL_BLENDMODE_BLEND); }
    f.tw = tw; f.th = th;
    int asc = 0, desc = 0, gap = 0;
    stbtt_GetFontVMetrics(font, &asc, &desc, &gap);
    f.ascent = float(asc) * stbtt_ScaleForPixelHeight(font, height);
    return f;
}
float NativePianoRoll::text_width(const std::string& s, float size) {
    Face& f = face(size);
    float w = 0;
    for (unsigned char ch : s) if (ch >= 32 && ch < 128) w += f.ch[ch - 32].xadvance;
    return w;
}
void NativePianoRoll::text(float x, float y, const std::string& s, float size, SDL_Color c) {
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
            SDL_RenderCopyF(ren_, f.tex, &src, &dst);
        }
    }
}
void NativePianoRoll::fill(float x, float y, float w, float h, SDL_Color c) {
    if (w <= 0 || h <= 0) return;
    SDL_SetRenderDrawColor(ren_, c.r, c.g, c.b, c.a);
    SDL_FRect r{x, y, w, h};
    SDL_RenderFillRectF(ren_, &r);
}
void NativePianoRoll::frame_rect(float x, float y, float w, float h, float t, SDL_Color c) {
    fill(x, y, w, t, c); fill(x, y + h - t, w, t, c); fill(x, y, t, h, c); fill(x + w - t, y, t, h, c);
}

void NativePianoRoll::time_lines(const Rect& r) {
    const double t0 = t_of(r.x), t1 = t_of(r.x + r.w);
    const double step = snap && snap * ppx_ >= 6 * ui ? snap : beat() * ppx_ >= 6 * ui ? beat() : bar();
    for (double t = std::floor(std::max(0.0, t0) / step) * step; t <= t1; t += step) {
        const float x = std::round(x_of(t));
        if (x < r.x || x >= r.x + r.w) continue;
        const long tt = std::lround(t);
        fill(x, r.y, 1, r.h, tt % long(bar()) == 0 ? kBar : tt % long(beat()) == 0 ? kBeat : kLine);
    }
}

void NativePianoRoll::draw_grid() {
    const Rect& g = grid_;
    SDL_Rect clip{int(g.x), int(g.y), int(g.w), int(g.h)};
    SDL_RenderSetClipRect(ren_, &clip);
    fill(g.x, g.y, g.w, g.h, kBg);
    const int n0 = std::clamp(n_of(g.y + g.h), 0, 127), n1 = std::clamp(n_of(g.y), 0, 127);
    for (int n = n0; n <= n1; ++n) {
        if (pr_black_key(n)) fill(g.x, y_of(n), g.w, row_, kBg2);
        if (n % 12 == 0) fill(g.x, y_of(n) + row_ - 1, g.w, 1, kLine);
    }
    time_lines(g);
    const float xe = x_of(len());
    if (xe < g.x + g.w) fill(std::max(g.x, xe), g.y, g.x + g.w - std::max(g.x, xe), g.h, SDL_Color{0, 0, 0, 90});   // beyond the phrase end
    const double t0 = t_of(g.x), t1 = t_of(g.x + g.w);
    for (const Note& nt : notes_) {
        if (nt.t > t1 || nt.t + nt.g < t0 || nt.n < n0 - 1 || nt.n > n1 + 1) continue;
        const float x = x_of(nt.t), y = y_of(nt.n), w = std::max(3.f, float(nt.g * ppx_));
        fill(x, y + 1, w, row_ - 2, pr_with_alpha(kNote, 0.45 + 0.55 * nt.v / 127.0));
        const bool s = sel_.count(nt.id) != 0;
        frame_rect(x, y + 1, w, row_ - 2, s ? std::max(1.f, std::round(2 * ui)) : 1.f, s ? kSel : SDL_Color{0, 0, 0, 150});
        if (w > 34 * ui && row_ >= 10 * ui) text(x + 3 * ui, y + 1, pr_note_name(nt.n), 9 * ui, SDL_Color{0x11, 0x11, 0x11, 255});
    }
    for (const Ctl& e : ctl_) {                          // poly aftertouch marks on their notes' rows
        if (e.k != 'p' || e.t < t0 || e.t > t1 || e.c < n0 || e.c > n1) continue;
        const float x = x_of(e.t), y = y_of(e.c), hh = (row_ - 3) * float(e.v) / 127.f;
        fill(x - 1, y + row_ - 2 - hh, 3, hh, kPat);
    }
    if (rubber_) {                                       // dashed rectangle
        const Rect& r = rubber_r_;
        const float dash = 4 * ui, gap = 3 * ui;
        for (float x = r.x; x < r.x + r.w; x += dash + gap) { const float w = std::min(dash, r.x + r.w - x); fill(x, r.y, w, 1, kSel); fill(x, r.y + r.h, w, 1, kSel); }
        for (float y = r.y; y < r.y + r.h; y += dash + gap) { const float h = std::min(dash, r.y + r.h - y); fill(r.x, y, 1, h, kSel); fill(r.x + r.w, y, 1, h, kSel); }
    }
    SDL_RenderSetClipRect(ren_, nullptr);
}

void NativePianoRoll::draw_keys() {
    const Rect& k = keys_;
    SDL_Rect clip{int(k.x), int(k.y), int(k.w), int(k.h)};
    SDL_RenderSetClipRect(ren_, &clip);
    fill(k.x, k.y, k.w, k.h, kWhiteKey);
    const int n0 = std::clamp(n_of(grid_.y + grid_.h), 0, 127), n1 = std::clamp(n_of(grid_.y), 0, 127);
    for (int n = n0; n <= n1; ++n) {
        const float y = y_of(n);
        if (pr_black_key(n)) fill(k.x, y, k.w * 0.62f, row_, kBlackKey);
        if (n % 12 == 0 || n % 12 == 5) fill(k.x, y + row_ - 1, k.w, 1, SDL_Color{0x9a, 0x9a, 0x96, 255});
        if (n % 12 == 0 && row_ >= 8 * ui) text(k.x + k.w - 24 * ui, y + row_ - 11 * ui, pr_note_name(n), 9 * ui, kBlackKey);
        if (playing_ == n) fill(k.x, y, k.w, row_, kNote);
    }
    SDL_RenderSetClipRect(ren_, nullptr);
}

void NativePianoRoll::draw_ruler() {
    const Rect& r = ruler_;
    fill(0, r.y, keys_.w, r.h, kRuler);
    SDL_Rect clip{int(r.x), int(r.y), int(r.w), int(r.h)};
    SDL_RenderSetClipRect(ren_, &clip);
    fill(r.x, r.y, r.w, r.h, kRuler);
    const double t0 = t_of(r.x), t1 = t_of(r.x + r.w);
    const double lim = std::min(t1, double(len() + bar()));
    for (long b = long(std::floor(std::max(0.0, t0) / bar())); double(b) * bar() <= lim; ++b) {
        const float x = std::round(x_of(double(b) * bar()));
        fill(x, r.y + 4 * ui, 1, r.h - 4 * ui, kText);
        text(x + 3 * ui, r.y + 2 * ui, std::to_string(b + 1), 10 * ui, kText);
    }
    fill(x_of(len()) - 1, r.y, 2, r.h, kPb);
    SDL_RenderSetClipRect(ren_, nullptr);
}

void NativePianoRoll::draw_lane(const Lane& ln) {
    LaneDef L;
    if (!lane_def(ln.id, &L)) return;
    const Rect& r = ln.r;
    fill(0, r.y, keys_.w, r.h, kTool);
    text(4 * ui, r.y + 3 * ui, L.name.size() > 9 ? L.name.substr(0, 9) : L.name, 10 * ui, kDim);
    SDL_Rect clip{int(r.x), int(r.y), int(r.w), int(r.h)};
    SDL_RenderSetClipRect(ren_, &clip);
    fill(r.x, r.y, r.w, r.h, kBg);
    time_lines(r);
    const SDL_Color col = L.kind == 'v' ? kNote : L.kind == 'c' ? kCc : L.kind == 'b' ? kPb : L.kind == 'a' ? kCat : kPat;
    auto vy = [&](double v) { return float(r.y + r.h - 2 - (r.h - 4) * (v - L.min) / double(L.max - L.min)); };
    if (L.mid >= 0) fill(r.x, std::round(vy(L.mid)), r.w, 1, kLine);
    const float xe = x_of(len());
    if (xe < r.x + r.w) fill(std::max(r.x, xe), r.y, r.x + r.w - std::max(r.x, xe), r.h, SDL_Color{0, 0, 0, 90});
    const float bottom = r.y + r.h;
    if (L.kind == 'v') {
        for (const Note& nt : notes_) {
            const float x = std::round(x_of(nt.t));
            if (x < r.x - 4 || x > r.x + r.w + 4) continue;
            const float y = vy(nt.v);
            const SDL_Color c = pr_with_alpha(col, !sel_.empty() && !sel_.count(nt.id) ? 0.45 : 1.0);
            fill(x, y, 2 * ui, bottom - y, c); fill(x - 2 * ui, y - 1 * ui, 6 * ui, 3 * ui, c);
        }
        SDL_RenderSetClipRect(ren_, nullptr);
        return;
    }
    std::vector<const Ctl*> ev;
    for (const Ctl& e : ctl_) if (lane_match(L, e)) ev.push_back(&e);
    std::stable_sort(ev.begin(), ev.end(), [](const Ctl* a, const Ctl* b) { return a->t < b->t; });
    if (L.kind == 'p') {                                 // separate notes: stems with the note name
        for (const Ctl* e : ev) {
            const float x = std::round(x_of(e->t)), y = vy(e->v);
            fill(x, y, 2 * ui, bottom - y, col); fill(x - 2 * ui, y - 1 * ui, 6 * ui, 3 * ui, col);
            if (x > r.x - 20 && x < r.x + r.w) text(x + 4 * ui, std::max(r.y + 1, y - 8 * ui), pr_note_name(e->c), 9 * ui, kText);
        }
        SDL_RenderSetClipRect(ren_, nullptr);
        return;
    }
    // a step line: the value holds until the next event, the area under it shaded
    const float lw = std::max(1.f, std::round(1.5f * ui));
    for (size_t i = 0; i < ev.size(); ++i) {
        const float x = x_of(ev[i]->t), y = vy(ev[i]->v);
        const float xn = i + 1 < ev.size() ? x_of(ev[i + 1]->t) : r.x + r.w;
        fill(x, y, xn - x, bottom - y, pr_with_alpha(col, 0.28));
        fill(x, y - lw / 2, xn - x, lw, col);
        if (i + 1 < ev.size()) { const float y2 = vy(ev[i + 1]->v); fill(xn - lw / 2, std::min(y, y2), lw, std::abs(y2 - y) + lw / 2, col); }
        if (x > r.x - 4 && x < r.x + r.w + 4) fill(x - 2 * ui, y - 2 * ui, 5 * ui, 5 * ui, col);
    }
    SDL_RenderSetClipRect(ren_, nullptr);
}

void NativePianoRoll::draw_lanes() {
    fill(0, splitbar_.y, splitbar_.w, splitbar_.h, kRuler);
    fill(splitbar_.w / 2 - 12 * ui, splitbar_.y + splitbar_.h / 2 - 1, 24 * ui, 2, kDim);
    fill(0, chips_.y, chips_.w, chips_.h, kTool);
    LaneDef d;
    for (const Chip& c : chips_list_) {
        const bool add = c.id == "+";
        const bool on = !add && std::find(lanes.begin(), lanes.end(), c.id) != lanes.end();
        SDL_Color col = kDim;
        if (!add && lane_def(c.id, &d)) col = d.kind == 'v' ? kNote : d.kind == 'c' ? kCc : d.kind == 'b' ? kPb : d.kind == 'a' ? kCat : kPat;
        fill(c.r.x, c.r.y, c.r.w, c.r.h, on ? pr_with_alpha(col, 0.22) : kBtn);
        frame_rect(c.r.x, c.r.y, c.r.w, c.r.h, 1, on ? col : kBtnLine);
        if (!add) fill(c.r.x + 6 * ui, c.r.y + c.r.h / 2 - 3 * ui, 6 * ui, 6 * ui, col);
        text(c.r.x + (add ? 8 : 16) * ui, c.r.y + (c.r.h - 11 * ui) / 2 - 1 * ui, c.label, 11 * ui, on || add ? kText : kDim);
    }
    fill(0, lanes_area_.y, lanes_area_.w, lanes_area_.h, kTool);
    if (lane_rects_.empty() && lanes_area_.h > 20 * ui)
        text(12 * ui, lanes_area_.y + 8 * ui, "Click a lane above to show its controllers (velocity, CC, pitch bend, aftertouch).", 11 * ui, kDim);
    for (const Lane& ln : lane_rects_) draw_lane(ln);
}

void NativePianoRoll::draw_scrollbars() {
    const double cw = std::max<double>(grid_.w, std::ceil((len() + bar()) * ppx_)), ch = 128.0 * row_;
    fill(hsb_.x, hsb_.y, hsb_.w, hsb_.h, kTool);
    fill(vsb_.x, vsb_.y, vsb_.w, vsb_.h, kTool);
    fill(vsb_.x, hsb_.y, vsb_.w, hsb_.h, kTool);
    const float hw = std::max(20.f, float(hsb_.w * grid_.w / cw)), hx = hsb_.x + float((hsb_.w - hw) * (cw > grid_.w ? scroll_x_ / (cw - grid_.w) : 0));
    const float vh = std::max(20.f, float(vsb_.h * grid_.h / ch)), vy = vsb_.y + float((vsb_.h - vh) * (ch > grid_.h ? scroll_y_ / (ch - grid_.h) : 0));
    fill(hx + 1, hsb_.y + 2, hw - 2, hsb_.h - 4, SDL_Color{0x55, 0x5b, 0x67, 255});
    fill(vsb_.x + 2, vy + 1, vsb_.w - 4, vh - 2, SDL_Color{0x55, 0x5b, 0x67, 255});
}

void NativePianoRoll::draw_head() {
    double t = 0;
    if (!head_tick(&t)) return;
    const float x = x_of(t);
    if (x < grid_.x || x > grid_.x + grid_.w) return;
    const float w = std::max(1.f, std::round(2 * ui));
    fill(x - w / 2, ruler_.y, w, hsb_.y - ruler_.y, kHead);
    for (const Lane& ln : lane_rects_) fill(x - w / 2, ln.r.y, w, ln.r.h, kHead);
}

void NativePianoRoll::draw_toolbar() {
    fill(tb_.x, tb_.y, tb_.w, tb_.h, kTool);
    fill(0, tb_.h - 1, tb_.w, 1, kLine);
    const float size = 12 * ui;
    text(10 * ui, (tb_.h - size) / 2 - 2 * ui, "Snap", size, kDim);
    for (size_t i = 0; i < buttons_.size(); ++i) {
        const Button& b = buttons_[i];
        const bool off = (b.id == kBtnUndo && (undo_.empty() || !editable())) || (b.id == kBtnRedo && (redo_.empty() || !editable()));
        fill(b.r.x, b.r.y, b.r.w, b.r.h, hover_btn_ == int(i) && !off ? SDL_Color{0x3a, 0x40, 0x4c, 255} : kBtn);
        frame_rect(b.r.x, b.r.y, b.r.w, b.r.h, 1, kBtnLine);
        const std::string l = b.id == kBtnSnap ? std::string(pr_snap_name(snap)) + "  v" : b.label;
        const float tw = text_width(l, size);
        text(b.r.x + (b.r.w - tw) / 2, b.r.y + (b.r.h - size) / 2 - 2 * ui, l, size, off ? SDL_Color{0x60, 0x66, 0x70, 255} : kText);
    }
    const float sx = buttons_.empty() ? 10 * ui : buttons_.back().r.x + buttons_.back().r.w + 14 * ui;
    std::string st = status_;
    const float room = tb_.w - sx - 10 * ui;
    while (!st.empty() && text_width(st, 11 * ui) > room) st.pop_back();
    if (st.size() < status_.size() && st.size() > 3) st = st.substr(0, st.size() - 3) + "...";
    text(sx, (tb_.h - 11 * ui) / 2 - 2 * ui, st, 11 * ui, info_.readonly ? kCc : kDim);
}

void NativePianoRoll::open_popup(int kind, float x, float y) {
    pop_ = Popup{};
    pop_.open = true; pop_.kind = kind;
    pop_.item_h = std::round(20 * ui);
    if (kind == kPopSnap) for (size_t i = 0; i < sizeof kSnaps / sizeof kSnaps[0]; ++i) pop_.items.push_back({kSnapNames[i], kSnaps[i]});
    else {
        const auto present = lanes_present();
        for (int c = 0; c < 128; ++c) {
            if (std::find(present.begin(), present.end(), "c" + std::to_string(c)) != present.end()) continue;
            const std::string nm = pr_cc_name(c);
            pop_.items.push_back({"CC " + std::to_string(c) + (nm.empty() ? "" : " " + nm), c});
        }
    }
    float w = 0;
    for (auto& it : pop_.items) w = std::max(w, text_width(it.first, 11 * ui));
    const float h = std::min(float(pop_.items.size()) * pop_.item_h, std::min(320 * ui, float(H_) - 8 * ui));
    w += 24 * ui;
    x = std::clamp(x, 2.f, std::max(2.f, float(W_) - w - 2));
    if (y + h > float(H_) - 2) y = std::max(2.f, y - h - 26 * ui);
    pop_.r = {x, y, w, h};
    dirty_ = true;
}

void NativePianoRoll::draw_popup() {
    if (!pop_.open) return;
    const Rect& r = pop_.r;
    fill(r.x + 3, r.y + 3, r.w, r.h, SDL_Color{0, 0, 0, 90});
    fill(r.x, r.y, r.w, r.h, SDL_Color{0x26, 0x2b, 0x35, 255});
    frame_rect(r.x, r.y, r.w, r.h, 1, kBtnLine);
    SDL_Rect clip{int(r.x), int(r.y), int(r.w), int(r.h)};
    SDL_RenderSetClipRect(ren_, &clip);
    for (size_t i = 0; i < pop_.items.size(); ++i) {
        const float y = r.y + float(i) * pop_.item_h - float(pop_.scroll);
        if (y + pop_.item_h < r.y || y > r.y + r.h) continue;
        const bool cur = pop_.kind == kPopSnap && pop_.items[i].second == snap;
        if (int(i) == pop_.hover) fill(r.x, y, r.w, pop_.item_h, SDL_Color{0x3a, 0x40, 0x4c, 255});
        text(r.x + 12 * ui, y + (pop_.item_h - 11 * ui) / 2 - 1 * ui, pop_.items[i].first, 11 * ui, cur ? kNote : kText);
    }
    SDL_RenderSetClipRect(ren_, nullptr);
}

void NativePianoRoll::draw() {
    layout();
    if (centre_due_ && grid_.w > 50) centre();
    SDL_SetRenderDrawColor(ren_, kBg.r, kBg.g, kBg.b, 255);
    SDL_RenderClear(ren_);
    draw_grid();
    draw_keys();
    draw_ruler();
    draw_scrollbars();
    draw_lanes();
    draw_head();
    draw_toolbar();
    draw_popup();
    SDL_RenderPresent(ren_);
}

void NativePianoRoll::frame(uint64_t now_ms) {
    now_ = now_ms;
    if (stop_note_at_ && now_ >= stop_note_at_) stop_note();
    if (!shown_ || !ren_) return;
    if (saved_at_ && status_ == "saved to the pattern" && now_ - saved_at_ >= 4000) { status_.clear(); dirty_ = true; }
    const bool moving = pos_.valid && pos_.play;
    if (dirty_ || (moving && now_ - last_draw_ >= 16)) {
        dirty_ = false; last_draw_ = now_;
        draw();
    }
}

// ================================================================================================== input
void NativePianoRoll::cursor(SDL_Cursor* c) {
    if (c && c != cur_now_) { SDL_SetCursor(c); cur_now_ = c; }
}

void NativePianoRoll::button(int id) {
    if (id == kBtnSnap) { open_popup(kPopSnap, buttons_[0].r.x, buttons_[0].r.y + buttons_[0].r.h + 2); return; }
    if (id == kBtnZoomOut) zoom(0.8, grid_.x + grid_.w / 2);
    else if (id == kBtnZoomIn) zoom(1.25, grid_.x + grid_.w / 2);
    else if (id == kBtnUndo) do_undo();
    else if (id == kBtnRedo) do_redo();
    dirty_ = true;
}

void NativePianoRoll::mouse_down(const SDL_MouseButtonEvent& e) {
    const float x = float(e.x), y = float(e.y);
    const SDL_Keymod mod = SDL_GetModState();
    const bool shift = mod & KMOD_SHIFT, ctrl = mod & (KMOD_CTRL | KMOD_GUI), alt = mod & KMOD_ALT;
    dirty_ = true;
    if (pop_.open) {                                     // a popup takes the next click
        if (pop_.r.in(x, y) && e.button == SDL_BUTTON_LEFT) {
            const int i = int((y - pop_.r.y + float(pop_.scroll)) / pop_.item_h);
            if (i >= 0 && i < int(pop_.items.size())) {
                if (pop_.kind == kPopSnap) { snap = pop_.items[size_t(i)].second; say("snap " + std::to_string(snap)); }
                else toggle_lane("c" + std::to_string(pop_.items[size_t(i)].second), 1);
            }
        }
        pop_.open = false;
        return;
    }
    if (tb_.in(x, y)) {
        for (const Button& b : buttons_) if (b.r.in(x, y) && e.button == SDL_BUTTON_LEFT) { button(b.id); return; }
        return;
    }
    if (chips_.in(x, y)) {
        for (const Chip& c : chips_list_)
            if (c.r.in(x, y) && e.button == SDL_BUTTON_LEFT) {
                if (c.id == "+") open_popup(kPopCc, c.r.x, c.r.y + c.r.h + 2);
                else toggle_lane(c.id);
                return;
            }
        return;
    }
    if (splitbar_.in(x, y)) { drag_ = Drag{}; drag_.kind = kSplit; return; }
    if (hsb_.in(x, y)) {
        drag_ = Drag{}; drag_.kind = kHScroll; drag_.x0 = x; drag_.sb0 = scroll_x_;
        const double cw = std::max<double>(grid_.w, std::ceil((len() + bar()) * ppx_));
        const float hw = std::max(20.f, float(hsb_.w * grid_.w / cw)), hx = hsb_.x + float((hsb_.w - hw) * (cw > grid_.w ? scroll_x_ / (cw - grid_.w) : 0));
        if (x < hx || x > hx + hw) { scroll_x_ += (x < hx ? -1 : 1) * grid_.w * 0.9; clamp_scroll(); drag_.sb0 = scroll_x_; }
        return;
    }
    if (vsb_.in(x, y)) {
        drag_ = Drag{}; drag_.kind = kVScroll; drag_.y0 = y; drag_.sb0 = scroll_y_;
        const double ch = 128.0 * row_;
        const float vh = std::max(20.f, float(vsb_.h * grid_.h / ch)), vy = vsb_.y + float((vsb_.h - vh) * (ch > grid_.h ? scroll_y_ / (ch - grid_.h) : 0));
        if (y < vy || y > vy + vh) { scroll_y_ += (y < vy ? -1 : 1) * grid_.h * 0.9; clamp_scroll(); drag_.sb0 = scroll_y_; }
        return;
    }
    if (keys_.in(x, y) && e.button == SDL_BUTTON_LEFT) {
        play_note(std::clamp(n_of(y), 0, 127));
        drag_ = Drag{}; drag_.kind = kKeyPlay;
        SDL_CaptureMouse(SDL_TRUE);
        return;
    }
    for (const Lane& ln : lane_rects_) {
        if (!ln.r.in(x, y)) continue;
        if (!editable() || (e.button != SDL_BUTTON_LEFT && e.button != SDL_BUTTON_RIGHT)) return;
        begin();
        drag_ = Drag{}; drag_.kind = kLaneDraw; drag_.lane = ln.id; drag_.erase = e.button == SDL_BUTTON_RIGHT || alt;
        SDL_CaptureMouse(SDL_TRUE);
        lane_act(x, y);
        return;
    }
    if (!grid_.in(x, y) || !info_.valid) return;
    // ---- the note area
    if (!editable() && e.button != SDL_BUTTON_LEFT) return;
    const int hit = hit_note(x, y);
    if (e.button == SDL_BUTTON_RIGHT) {
        if (hit >= 0 && editable()) {
            begin();
            notes_.erase(std::remove_if(notes_.begin(), notes_.end(), [&](const Note& n) { return n.id == hit; }), notes_.end());
            sel_.erase(hit);
            commit();
            say("note deleted");
        }
        return;
    }
    if (e.button != SDL_BUTTON_LEFT) return;
    if (e.clicks >= 2 && hit < 0 && editable()) {        // double-click on empty space: a new note
        const double t = snap_t(t_of(x), true);
        const int n = n_of(y);
        if (t < 0 || t >= len() || n < 0 || n > 127) return;
        begin();
        const Note nt{t, n, last_vel_ ? last_vel_ : 100, last_len_ > 0 ? last_len_ : (snap ? snap : 120), next_id_++};
        notes_.push_back(nt);
        sel_ = {nt.id};
        commit();
        play_note(n); stop_note_at_ = now_ + 200;
        char b[64]; std::snprintf(b, sizeof b, "note added t %.0f n %d", t, n); say(b);
        return;
    }
    SDL_CaptureMouse(SDL_TRUE);
    if (hit >= 0 && !editable()) { sel_ = {hit}; if (const Note* n = note_by_id(hit)) play_note(n->n); drag_ = Drag{}; drag_.kind = kKeyPlay; return; }
    if (hit >= 0) {
        Note* nt = note_by_id(hit);
        if (!sel_.count(hit)) { if (!(shift || ctrl)) sel_.clear(); sel_.insert(hit); }
        else if (ctrl) { sel_.erase(hit); return; }
        begin();
        const bool edge = x > x_of(nt->t + nt->g) - 6 * ui && nt->g * ppx_ > 10 * ui;
        if (alt) {                                       // copy: the copies stay, the originals are dragged
            std::vector<Note> copies;
            for (const Note& o : notes_) if (sel_.count(o.id)) { Note c = o; c.id = next_id_++; copies.push_back(c); }
            notes_.insert(notes_.end(), copies.begin(), copies.end());
            nt = note_by_id(hit);
        }
        drag_ = Drag{};
        drag_.kind = edge ? kLen : kMove; drag_.x0 = x; drag_.y0 = y; drag_.t0 = t_of(x); drag_.n0 = n_of(y); drag_.ref = hit;
        for (const Note& o : notes_) if (sel_.count(o.id)) drag_.orig.push_back({o.id, o.t, o.n, o.g});
        last_len_ = nt->g;
        play_note(nt->n);
    } else {
        if (!(shift || ctrl)) sel_.clear();
        drag_ = Drag{}; drag_.kind = kRubber; drag_.x0 = x; drag_.y0 = y; drag_.keep = sel_;
    }
}

void NativePianoRoll::lane_act(float x, float y) {
    LaneDef L;
    const Lane* ln = nullptr;
    for (const Lane& l : lane_rects_) if (l.id == drag_.lane) ln = &l;
    if (!ln || !lane_def(drag_.lane, &L)) return;
    const Rect& r = ln->r;
    auto v_of = [&](float yy) { return int(std::lround(std::clamp(L.min + (L.max - L.min) * double(r.y + r.h - 2 - yy) / double(r.h - 4), double(L.min), double(L.max)))); };
    const double t = std::clamp(snap_t(t_of(x), true), 0.0, double(len()) - 1);
    if (L.kind == 'v') {
        std::vector<Note*> near, all;
        for (Note& nt : notes_) if (std::abs(x_of(nt.t) - x) <= 4 * ui) { all.push_back(&nt); if (sel_.empty() || sel_.count(nt.id)) near.push_back(&nt); }
        for (Note* nt : near.empty() ? all : near) { nt->v = std::max(1, v_of(y)); last_vel_ = nt->v; }
        dirty_ = true;
        return;
    }
    // draw from the last point to this one, one event per snap step
    std::vector<double> steps;
    if (!drag_.have_last) steps.push_back(t);
    else {
        const double s = snap ? snap : 30, d = t >= drag_.last_t ? s : -s;
        for (double u = drag_.last_t + d; d > 0 ? u <= t : u >= t; u += d) steps.push_back(u);
        if (steps.empty() || steps.back() != t) steps.push_back(t);
    }
    // everything this lane has in the snap cells the pointer has crossed goes, wherever it sits in the cell
    const double cell = snap ? snap : 30, slop = snap ? 0 : 3 / ppx_;
    double from, to;
    if (!drag_.have_last || t == drag_.last_t) { from = t - slop; to = t + cell; }
    else if (t > drag_.last_t) { from = drag_.last_t + 0.5; to = t + cell; }
    else { from = t - slop; to = drag_.last_t; }
    const int pn = poly_note();
    auto mine = [&](const Ctl& q) { return lane_match(L, q) && (L.kind != 'p' || q.c == pn); };
    ctl_.erase(std::remove_if(ctl_.begin(), ctl_.end(), [&](const Ctl& q) { return mine(q) && q.t >= from && q.t < to; }), ctl_.end());
    const int vy = v_of(y);
    for (double u : steps) {
        if (drag_.erase) continue;
        const int v = !drag_.have_last ? vy : int(std::lround(drag_.last_v + (vy - drag_.last_v) * (u - drag_.last_t) / ((t - drag_.last_t) != 0 ? (t - drag_.last_t) : 1)));
        if (L.kind == 'c') ctl_.push_back({u, 'c', L.cc, v});
        else if (L.kind == 'p') ctl_.push_back({u, 'p', pn, v});
        else ctl_.push_back({u, L.kind, 0, v});
    }
    drag_.have_last = true; drag_.last_t = t; drag_.last_v = vy;
    dirty_ = true;
}

void NativePianoRoll::mouse_move(const SDL_MouseMotionEvent& e) {
    const float x = float(e.x), y = float(e.y);
    mx_ = x; my_ = y;
    if (pop_.open) {
        const int i = pop_.r.in(x, y) ? int((y - pop_.r.y + float(pop_.scroll)) / pop_.item_h) : -1;
        if (i != pop_.hover) { pop_.hover = i; dirty_ = true; }
        return;
    }
    int hb = -1;
    for (size_t i = 0; i < buttons_.size(); ++i) if (buttons_[i].r.in(x, y)) hb = int(i);
    if (hb != hover_btn_) { hover_btn_ = hb; dirty_ = true; }
    switch (drag_.kind) {
    case kNone: {
        SDL_Cursor* c = cur_arrow_;
        if (splitbar_.in(x, y)) c = cur_ns_;
        else if (grid_.in(x, y)) {
            const int h = hit_note(x, y);
            if (h >= 0) { const Note* nt = note_by_id(h); c = nt && x > x_of(nt->t + nt->g) - 6 * ui && nt->g * ppx_ > 10 * ui ? cur_we_ : cur_move_; }
        }
        cursor(c);
        return;
    }
    case kSplit: {
        const float top = tb_.h + ruler_.h, body = float(H_) - top - splitbar_.h - chips_.h;
        split = std::clamp(double(y - top) / std::max(1.0, double(body)), 0.2, 0.9);
        break;
    }
    case kHScroll: {
        const double cw = std::max<double>(grid_.w, std::ceil((len() + bar()) * ppx_));
        scroll_x_ = drag_.sb0 + double(x - drag_.x0) * cw / hsb_.w; clamp_scroll();
        break;
    }
    case kVScroll: {
        const double ch = 128.0 * row_;
        scroll_y_ = drag_.sb0 + double(y - drag_.y0) * ch / vsb_.h; clamp_scroll();
        break;
    }
    case kKeyPlay:
        if (keys_.in(x, y)) { const int n = std::clamp(n_of(y), 0, 127); if (n != playing_) play_note(n); }
        return;
    case kLaneDraw: lane_act(x, y); return;
    case kRubber: {
        rubber_ = true;
        rubber_r_ = {std::min(x, drag_.x0), std::min(y, drag_.y0), std::abs(x - drag_.x0), std::abs(y - drag_.y0)};
        const double ta = t_of(rubber_r_.x), tb = t_of(rubber_r_.x + rubber_r_.w);
        const int na = n_of(rubber_r_.y + rubber_r_.h), nb = n_of(rubber_r_.y);
        sel_ = drag_.keep;
        for (const Note& nt : notes_) if (nt.n >= na && nt.n <= nb && nt.t < tb && nt.t + nt.g > ta) sel_.insert(nt.id);
        break;
    }
    case kMove: {
        const Orig* ref = nullptr;
        for (const Orig& o : drag_.orig) if (o.id == drag_.ref) ref = &o;
        if (!ref) break;
        double dt = snap_t(ref->t + t_of(x) - drag_.t0, false) - ref->t;
        const int dn = n_of(y) - drag_.n0;
        double min_t = 1e18, max_t = -1e18; int lo = 127, hi = 0;
        for (const Orig& o : drag_.orig) { min_t = std::min(min_t, o.t); max_t = std::max(max_t, o.t); lo = std::min(lo, o.n); hi = std::max(hi, o.n); }
        dt = std::max(dt, -min_t); dt = std::min(dt, double(len()) - 1 - max_t);
        const int dnn = std::clamp(dn, -lo, 127 - hi);
        for (const Orig& o : drag_.orig) if (Note* n = note_by_id(o.id)) { n->t = o.t + dt; n->n = o.n + dnn; }
        if (dnn != drag_.last_dn) { drag_.last_dn = dnn; if (const Note* n = note_by_id(drag_.ref)) play_note(n->n); }
        break;
    }
    case kLen: {
        const Orig* ref = nullptr;
        for (const Orig& o : drag_.orig) if (o.id == drag_.ref) ref = &o;
        if (!ref) break;
        const double end = std::max(ref->t + 1, snap ? snap_t(t_of(x), false) : t_of(x));
        const double dg = end - (ref->t + ref->g);
        for (const Orig& o : drag_.orig) if (Note* n = note_by_id(o.id)) n->g = std::max(snap ? std::min(double(snap), o.g) : 1.0, std::round(o.g + dg));
        if (const Note* n = note_by_id(drag_.ref)) last_len_ = n->g;
        break;
    }
    default: break;
    }
    dirty_ = true;
}

void NativePianoRoll::mouse_up(const SDL_MouseButtonEvent&) {
    SDL_CaptureMouse(SDL_FALSE);
    const DragKind k = drag_.kind;
    if (k == kKeyPlay || k == kMove || k == kLen) stop_note();
    drag_.kind = kNone;
    if (k == kRubber) { rubber_ = false; dirty_ = true; char b[48]; std::snprintf(b, sizeof b, "selected %zu", sel_.size()); say(b); return; }
    if (k == kMove || k == kLen || k == kLaneDraw) commit();
    dirty_ = true;
}

void NativePianoRoll::wheel(const SDL_MouseWheelEvent& e) {
    const SDL_Keymod mod = SDL_GetModState();
    const bool ctrl = mod & (KMOD_CTRL | KMOD_GUI), shift = mod & KMOD_SHIFT;
    const float dy = float(e.y), dx = float(e.x);
    if (pop_.open) {
        const double max_s = std::max(0.0, double(pop_.items.size()) * pop_.item_h - pop_.r.h);
        pop_.scroll = std::clamp(pop_.scroll - dy * pop_.item_h * 3, 0.0, max_s);
        dirty_ = true;
        return;
    }
    const float step = 40 * ui;
    bool lanes_hit = false;
    for (const Lane& ln : lane_rects_) if (ln.r.in(mx_, my_)) lanes_hit = true;
    if (ctrl && (grid_.in(mx_, my_) || lanes_hit || ruler_.in(mx_, my_))) zoom(dy > 0 ? 1.25 : 0.8, grid_.in(mx_, my_) ? mx_ : grid_.x + grid_.w / 2);
    else if (lanes_hit || ruler_.in(mx_, my_) || hsb_.in(mx_, my_)) scroll_x_ -= (dx != 0 ? -dx : dy) * step;
    else if (shift) scroll_x_ -= dy * step;
    else { scroll_y_ -= dy * step; scroll_x_ += dx * step; }
    clamp_scroll();
    dirty_ = true;
}

bool NativePianoRoll::key(const SDL_KeyboardEvent& e) {
    const SDL_Keycode k = e.keysym.sym;
    const bool ctrl = e.keysym.mod & (KMOD_CTRL | KMOD_GUI), shift = e.keysym.mod & KMOD_SHIFT;
    if (ctrl && k == SDLK_z) { if (shift) do_redo(); else do_undo(); say(shift ? "redo" : "undo"); }
    else if (ctrl && k == SDLK_y) { do_redo(); say("redo"); }
    else if (ctrl && k == SDLK_a) { sel_.clear(); for (const Note& n : notes_) sel_.insert(n.id); say("select all"); }
    else if (k == SDLK_DELETE || k == SDLK_BACKSPACE) {
        if (sel_.empty() || !editable()) return false;
        begin();
        notes_.erase(std::remove_if(notes_.begin(), notes_.end(), [&](const Note& n) { return sel_.count(n.id) != 0; }), notes_.end());
        sel_.clear();
        commit();
        say("deleted the selection");
    } else if (k == SDLK_ESCAPE) { if (pop_.open) pop_.open = false; else sel_.clear(); }
    else return false;
    dirty_ = true;
    return true;
}

bool NativePianoRoll::event(const SDL_Event& e) {
    switch (e.type) {
    case SDL_WINDOWEVENT:
        if (e.window.event == SDL_WINDOWEVENT_CLOSE) { set_enabled(false); return true; }   // as the page's x: the button goes off
        if (e.window.event == SDL_WINDOWEVENT_MOVED || e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) save_geometry();
        if (e.window.event == SDL_WINDOWEVENT_LEAVE && drag_.kind == kNone) { hover_btn_ = -1; cursor(cur_arrow_); }
        if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) { stop_note(); if (drag_.kind != kNone) { SDL_MouseButtonEvent b{}; mouse_up(b); } }
        dirty_ = true;
        return true;
    case SDL_MOUSEBUTTONDOWN: mouse_down(e.button); return true;
    case SDL_MOUSEBUTTONUP: mouse_up(e.button); return true;
    case SDL_MOUSEMOTION: mouse_move(e.motion); return true;
    case SDL_MOUSEWHEEL: wheel(e.wheel); return true;
    case SDL_KEYDOWN: return key(e.key);
    case SDL_KEYUP: return false;
    default: return true;
    }
}

}  // namespace rs7000lcd
