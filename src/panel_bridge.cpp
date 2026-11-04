#include "rs7000lcd/panel_bridge.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

namespace rs7000lcd {

// ---------------------------------------------------------------------------------------------- JSON
namespace {
struct Parser {
    const std::string& s;
    size_t i = 0;
    int depth = 0;
    explicit Parser(const std::string& t) : s(t) {}
    void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i; }
    bool lit(const char* w) {
        size_t n = 0;
        while (w[n]) ++n;
        if (s.compare(i, n, w) != 0) return false;
        i += n;
        return true;
    }
    static void utf8(std::string& o, uint32_t c) {
        if (c < 0x80) o += char(c);
        else if (c < 0x800) { o += char(0xC0 | (c >> 6)); o += char(0x80 | (c & 63)); }
        else { o += char(0xE0 | (c >> 12)); o += char(0x80 | ((c >> 6) & 63)); o += char(0x80 | (c & 63)); }
    }
    bool str(std::string* out) {
        if (i >= s.size() || s[i] != '"') return false;
        ++i;
        while (i < s.size()) {
            const unsigned char c = (unsigned char)s[i++];
            if (c == '"') return true;
            if (c < 0x20) return false;
            if (c != '\\') { *out += char(c); continue; }
            if (i >= s.size()) return false;
            const char e = s[i++];
            switch (e) {
                case '"': *out += '"'; break;
                case '\\': *out += '\\'; break;
                case '/': *out += '/'; break;
                case 'b': *out += '\b'; break;
                case 'f': *out += '\f'; break;
                case 'n': *out += '\n'; break;
                case 'r': *out += '\r'; break;
                case 't': *out += '\t'; break;
                case 'u': {
                    if (i + 4 > s.size()) return false;
                    uint32_t v = 0;
                    for (int k = 0; k < 4; ++k) {
                        const char h = s[i++];
                        v <<= 4;
                        if (h >= '0' && h <= '9') v |= uint32_t(h - '0');
                        else if (h >= 'a' && h <= 'f') v |= uint32_t(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') v |= uint32_t(h - 'A' + 10);
                        else return false;
                    }
                    if (v >= 0xD800 && v < 0xE000) v = '?';        // surrogates: the protocol is ASCII
                    utf8(*out, v);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }
    bool value(Json* out) {
        if (++depth > 16) return false;
        struct Leave { int& d; ~Leave() { --d; } } leave{depth};
        ws();
        if (i >= s.size()) return false;
        const char c = s[i];
        if (c == '{') {
            ++i;
            out->type = Json::Type::Object;
            ws();
            if (i < s.size() && s[i] == '}') { ++i; return true; }
            for (;;) {
                ws();
                std::string k;
                if (!str(&k)) return false;
                ws();
                if (i >= s.size() || s[i++] != ':') return false;
                Json v;
                if (!value(&v)) return false;
                out->obj.emplace_back(std::move(k), std::move(v));
                ws();
                if (i >= s.size()) return false;
                if (s[i] == ',') { ++i; continue; }
                if (s[i] == '}') { ++i; return true; }
                return false;
            }
        }
        if (c == '[') {
            ++i;
            out->type = Json::Type::Array;
            ws();
            if (i < s.size() && s[i] == ']') { ++i; return true; }
            for (;;) {
                Json v;
                if (!value(&v)) return false;
                out->arr.push_back(std::move(v));
                if (out->arr.size() > 4096) return false;
                ws();
                if (i >= s.size()) return false;
                if (s[i] == ',') { ++i; continue; }
                if (s[i] == ']') { ++i; return true; }
                return false;
            }
        }
        if (c == '"') { out->type = Json::Type::String; return str(&out->str); }
        if (lit("true")) { out->type = Json::Type::Bool; out->b = true; return true; }
        if (lit("false")) { out->type = Json::Type::Bool; out->b = false; return true; }
        if (lit("null")) { out->type = Json::Type::Null; return true; }
        // number
        const size_t st = i;
        if (i < s.size() && s[i] == '-') ++i;
        size_t digits = 0;
        while (i < s.size() && ((s[i] >= '0' && s[i] <= '9') || s[i] == '.' || s[i] == 'e' || s[i] == 'E' || s[i] == '+' || s[i] == '-')) { ++i; ++digits; }
        if (digits == 0) return false;
        const std::string t = s.substr(st, i - st);
        char* end = nullptr;
        const double d = std::strtod(t.c_str(), &end);
        if (!end || *end != 0 || !std::isfinite(d)) return false;
        out->type = Json::Type::Number;
        out->num = d;
        return true;
    }
};
}  // namespace

bool Json::parse(const std::string& text, Json* out) {
    Parser p(text);
    Json v;
    if (!p.value(&v)) return false;
    p.ws();
    if (p.i != text.size()) return false;
    *out = std::move(v);
    return true;
}

const Json* Json::get(const std::string& key) const {
    if (type != Type::Object) return nullptr;
    for (auto& kv : obj) if (kv.first == key) return &kv.second;
    return nullptr;
}

bool Json::as_int(long lo, long hi, long* out) const {
    if (type != Type::Number) return false;
    if (num != std::floor(num) || num < double(lo) || num > double(hi)) return false;
    *out = long(num);
    return true;
}

// ---------------------------------------------------------------------------------------------- bridge
PanelBridge::PanelBridge(Panel& panel, WsServer& ws) : panel_(panel), ws_(ws) {
    panel_.on_led_word = [this](unsigned g, uint16_t) { dirty_ = uint16_t(dirty_ | (1u << g)); };
    ws_.on_open = [this](int id) { opened_.push_back(id); };
    ws_.on_text = [this](int id, const std::string& t) { cur_client_ = id; handle_message(t); cur_client_ = 0; };
    ws_.on_close = [this](int id) {
        audio_clients_.erase(std::remove(audio_clients_.begin(), audio_clients_.end(), id), audio_clients_.end());
        if (audio_clients_.empty()) audio_pending_.clear();
        const size_t had = proll_clients_.size();
        proll_clients_.erase(std::remove(proll_clients_.begin(), proll_clients_.end(), id), proll_clients_.end());
        if (had && proll_clients_.empty() && on_proll) on_proll(false);
    };
}

std::string PanelBridge::pack_audio_block(const int16_t* lr, size_t frames, uint32_t rate, uint32_t seq) {
    std::string b(16 + frames * 4, '\0');
    auto le32 = [&](size_t at, uint32_t v) { for (int i = 0; i < 4; ++i) b[at + size_t(i)] = char((v >> (8 * i)) & 255); };
    b[0] = 'R'; b[1] = 'S'; b[2] = 'A'; b[3] = '1';
    le32(4, rate);
    b[8] = 2; b[9] = 0; b[10] = 0; b[11] = 0;
    le32(12, seq);
    for (size_t i = 0; i < frames * 2; ++i) {
        const uint16_t v = uint16_t(lr[i]);
        b[16 + 2 * i] = char(v & 255); b[17 + 2 * i] = char(v >> 8);
    }
    return b;
}

void PanelBridge::send_audio(const int16_t* lr, size_t frames) {
    if (audio_clients_.empty()) return;
    constexpr size_t kBlock = 441;                          // 10 ms at 44.1 kHz
    audio_pending_.insert(audio_pending_.end(), lr, lr + frames * 2);
    size_t at = 0;
    while (audio_pending_.size() - at >= kBlock * 2) {
        const std::string msg = pack_audio_block(audio_pending_.data() + at, kBlock, 44100, audio_seq_++);
        at += kBlock * 2;
        for (int id : audio_clients_) {
            if (ws_.backlog(id) > audio_backlog_limit) { stats_.audio_skipped++; continue; }
            ws_.send_binary(id, msg);
            stats_.audio_blocks++;
        }
    }
    audio_pending_.erase(audio_pending_.begin(), audio_pending_.begin() + long(at));
}

uint64_t PanelBridge::now_ms() const {
    using namespace std::chrono;
    return uint64_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

std::string PanelBridge::leds_message() const {
    std::string m = "{\"t\":\"leds\",\"on\":[";
    bool first = true;
    for (unsigned g = 0; g < Panel::kLedGroups; ++g)
        for (unsigned b = 0; b < 16; ++b)
            if ((panel_.led_word(g) >> b) & 1) {
                if (!first) m += ',';
                first = false;
                m += std::to_string((g << 4) | b);
            }
    return m + "]}";
}

std::vector<uint8_t> PanelBridge::pack_1bpp(const std::vector<uint8_t>& on, int w, int h) {
    const int stride = (w + 7) / 8;
    std::vector<uint8_t> out(size_t(stride) * size_t(h), 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (on[size_t(y) * size_t(w) + size_t(x)]) out[size_t(y) * size_t(stride) + size_t(x >> 3)] |= uint8_t(0x80 >> (x & 7));
    return out;
}

std::string PanelBridge::pack_lcd_message(const std::vector<uint8_t>& packed, int w, int h) {
    return "{\"t\":\"lcd\",\"w\":" + std::to_string(w) + ",\"h\":" + std::to_string(h) + ",\"fmt\":\"1bpp\",\"data\":\"" + base64_encode(packed) + "\"}";
}

void PanelBridge::push_lcd(bool force, int only_client) {
    if (!lcd_) return;
    std::vector<uint8_t> p;
    int w = 0, h = 0;
    if (!lcd_(p, w, h)) return;
    const bool changed = p != last_lcd_;
    if (!changed && !force) return;
    last_lcd_ = p;
    const std::string m = pack_lcd_message(p, w, h);
    if (only_client >= 0) { if (ws_.send_text(only_client, m)) stats_.lcd_msgs++; }
    else if (ws_.clients()) { ws_.broadcast_text(m); stats_.lcd_msgs++; }
}

std::string PanelBridge::card_message() const {
    return std::string("{\"t\":\"card\",\"inserted\":") + (panel_.card() ? "true" : "false") + "}";
}

void PanelBridge::send_card_state() {
    if (ws_.clients()) ws_.broadcast_text(card_message());
}

void PanelBridge::send_pot(unsigned slot, uint8_t raw) {
    if (ws_.clients()) ws_.broadcast_text("{\"t\":\"pot\",\"slot\":" + std::to_string(slot) + ",\"v\":" + std::to_string(raw) + "}");
}

void PanelBridge::set_naming(bool on) {
    if (on == naming_) return;
    naming_ = on;
    if (ws_.clients()) ws_.broadcast_text(naming_message());
}

std::string PanelBridge::pots_message() const {
    std::string m = "{\"t\":\"pots\",\"v\":[";
    for (unsigned s = 0; s < Panel::kSlots; ++s) { if (s) m += ','; m += std::to_string(pot_view ? pot_view(s) : panel_.pot(s)); }
    return m + "]}";
}

void PanelBridge::service() {
    ws_.poll();
    if (!opened_.empty()) {
        const std::vector<int> ids = std::move(opened_);
        opened_.clear();
        for (int id : ids) {
            ws_.send_text(id, card_message());
            ws_.send_text(id, leds_message());
            ws_.send_text(id, pots_message());
            ws_.send_text(id, naming_message());
            if (setup_message) ws_.send_text(id, setup_message());
            stats_.led_msgs++;
            push_lcd(true, id);
        }
        dirty_ = 0;
    }
    if (dirty_) {
        if (ws_.clients()) {
            for (unsigned g = 0; g < Panel::kLedGroups; ++g)
                if (dirty_ & (1u << g)) {
                    ws_.broadcast_text("{\"t\":\"ledw\",\"g\":" + std::to_string(g) + ",\"w\":" + std::to_string(panel_.led_word(g)) + "}");
                    stats_.led_msgs++;
                }
        }
        dirty_ = 0;
    }
    for (unsigned port = 0; port < 2; ++port) {
        std::vector<uint8_t>& q = midi_pending_[port];
        if (q.empty()) continue;
        if (ws_.clients()) {
            std::string m = std::string("{\"t\":\"midi\",\"port\":\"") + char('A' + port) + "\",\"b\":[";
            for (size_t i = 0; i < q.size(); ++i) { if (i) m += ','; m += std::to_string(q[i]); }
            m += "]";
            bool timed = !midi_msgs_[port].empty();
            for (const auto& x : midi_msgs_[port]) if (x.second < 0) timed = false;
            if (timed) {
                m += ",\"m\":[";
                char buf[64];
                for (size_t i = 0; i < midi_msgs_[port].size(); ++i) {
                    std::snprintf(buf, sizeof buf, "%s[%zu,%.3f]", i ? "," : "", midi_msgs_[port][i].first, midi_msgs_[port][i].second * 1e-6);
                    m += buf;
                }
                m += "]";
            }
            ws_.broadcast_text(m + "}");
            stats_.midi_out_msgs++;
            if (on_midi_sent) on_midi_sent(port, q.size(), midi_emu_ns_[port]);
        }
        q.clear();
        midi_msgs_[port].clear();
    }
    if (ws_.clients() && lcd_) {
        const uint64_t t = now_ms();
        if (t - last_lcd_ms_ >= lcd_interval_ms) { last_lcd_ms_ = t; push_lcd(false, -1); }
    }
}

void PanelBridge::say(const char* fmt, ...) {
    if (!log) return;
    char b[160];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    log(b);
}

void PanelBridge::handle_message(const std::string& text) {
    stats_.messages++;
    Json j;
    if (!Json::parse(text, &j) || j.type != Json::Type::Object) { stats_.bad++; return; }
    const Json* t = j.get("t");
    if (!t || t->type != Json::Type::String) { stats_.bad++; return; }
    auto num = [&](const char* k, long lo, long hi, long* out) { const Json* v = j.get(k); return v && v->as_int(lo, hi, out); };
    auto flag = [&](const char* k, bool* out) { const Json* v = j.get(k); if (!v || v->type != Json::Type::Bool) return false; *out = v->b; return true; };
    long a = 0, b = 0;
    bool f = false;
    const std::string& k = t->str;
    if (k == "hello") { stats_.hello++; }
    else if (k == "sw") {
        if (num("code", 0, 255, &a) && flag("down", &f)) {
            stats_.sw++;
            if (a != 0x59) panel_.set_switch(unsigned(a), f);       // 0x59 is the card, reported by "card"
            if (on_switch) on_switch(unsigned(a), f);
            say("sw 0x%02X %s", unsigned(a), f ? "down" : "up");
        }
        else stats_.bad++;
    } else if (k == "pot") {
        if (num("slot", 0, Panel::kSlots - 1, &a) && num("v", 0, 255, &b)) { stats_.pot++; panel_.set_pot(unsigned(a), uint8_t(b)); say("pot %ld = %ld", a, b); }
        else stats_.bad++;
    } else if (k == "enc") {
        if (num("k", 0, 3, &a) && num("d", -64, 64, &b) && b != 0) {      // d = several detents at once (queued)
            stats_.enc++;
            for (long i = 0; i < (b > 0 ? b : -b); ++i) panel_.encoder_step(unsigned(a), b > 0 ? 1 : -1);
            say("encoder %ld %s%ld", a, b > 0 ? "+" : "", b);
        }
        else stats_.bad++;
    } else if (k == "pad") {
        if (num("n", 0, 1, &a) && flag("down", &f)) {
            stats_.pad++;
            // "vel" is the hit strength as a MIDI velocity; the pad circuit reads LOWER for a harder hit, so the slot-15
            // reading is converted here (the page's preceding "pot" 15 = vel x 2 would play the opposite velocity).
            long vel = 0;
            if (f && num("vel", 1, 127, &vel)) panel_.set_pot(Panel::kPadVelocitySlot, Panel::pad_reading(unsigned(vel)));
            panel_.pad(unsigned(a), f);
            if (vel) say("pad %ld down vel %ld (reading %u)", a, vel, unsigned(Panel::pad_reading(unsigned(vel))));
            else say("pad %ld %s", a, f ? "down" : "up");
        }
        else stats_.bad++;
    } else if (k == "card") {
        if (flag("inserted", &f)) { stats_.card++; panel_.set_card(f); say("card %s", f ? "inserted" : "ejected"); }
        else stats_.bad++;
    } else if (k == "vol") {
        const Json* w = j.get("which");
        const Json* v = j.get("v");
        if (w && w->type == Json::Type::String && v && v->is_num() && v->num >= 0 && v->num <= 1) {
            stats_.vol++;
            (w->str == "rec" ? rec_volume_x1000 : master_volume_x1000) = long(v->num * 1000 + 0.5);
        } else stats_.bad++;
    } else if (k == "audio") {
        if (flag("on", &f) && cur_client_) {
            stats_.audio++;
            audio_clients_.erase(std::remove(audio_clients_.begin(), audio_clients_.end(), cur_client_), audio_clients_.end());
            if (f) audio_clients_.push_back(cur_client_);
            if (audio_clients_.empty()) audio_pending_.clear();
            ws_.send_text(cur_client_, f ? "{\"t\":\"audio\",\"on\":true,\"rate\":44100,\"ch\":2,\"fmt\":\"s16le\"}"
                                         : "{\"t\":\"audio\",\"on\":false}");
            say("audio %s", f ? "on" : "off");
        } else stats_.bad++;
    } else if (k == "midi") {
        const Json* by = j.get("b");
        std::vector<uint8_t> bytes;
        bool ok = by && by->type == Json::Type::Array && !by->arr.empty() && by->arr.size() <= 4096;
        for (size_t i = 0; ok && i < by->arr.size(); ++i) { long v = 0; ok = by->arr[i].as_int(0, 255, &v); bytes.push_back(uint8_t(v)); }
        if (ok) {
            stats_.midi_in_msgs++; stats_.midi_in_bytes += bytes.size();
            if (on_midi_in) on_midi_in(bytes);
            if (log && !(bytes.size() == 1 && bytes[0] >= 0xF8)) {           // not each clock / active-sensing byte
                std::string l = "midi in";
                for (size_t i = 0; i < bytes.size() && i < 16; ++i) { char h[4]; std::snprintf(h, sizeof h, " %02X", bytes[i]); l += h; }
                if (bytes.size() > 16) l += " ...";
                log(l);
            }
        } else stats_.bad++;
    } else if (k == "pickup") {
        if (flag("on", &f)) { stats_.pickup++; if (on_pickup) on_pickup(f); say("midi cc pickup %s", f ? "on" : "off"); }
        else stats_.bad++;
    } else if (k == "limiter") {
        if (flag("on", &f)) { stats_.limiter++; if (on_limiter) on_limiter(f); say("limiter %s", f ? "on" : "off"); }
        else stats_.bad++;
    } else if (k == "proll") {
        if (flag("on", &f) && cur_client_ != 0) {
            // On while any connected page wants it (several pages can be connected; the
            // page sends its button state on connect, which must not switch off the bridge's Piano Roll).
            stats_.proll++;
            proll_clients_.erase(std::remove(proll_clients_.begin(), proll_clients_.end(), cur_client_), proll_clients_.end());
            if (f) proll_clients_.push_back(cur_client_);
            if (on_proll) on_proll(!proll_clients_.empty());
            say("piano roll %s (%u page(s) want it)", f ? "on" : "off", unsigned(proll_clients_.size()));
        } else if (flag("on", &f)) { stats_.proll++; if (on_proll) on_proll(f); say("piano roll %s", f ? "on" : "off"); }
        else stats_.bad++;
    } else if (k == "setup_apply" || k == "ls") {
        if (on_setup) on_setup(j, cur_client_);
        say("%s", k.c_str());
    } else if (k == "proll_close") {
        stats_.proll++;
        if (on_proll_close) on_proll_close();
        say("piano roll closed");
    } else if (k == "proll_edit") {
        stats_.proll++;
        if (on_proll_edit) on_proll_edit(j);
        if (const Json* e = j.get("ev"); e && e->type == Json::Type::Array) say("piano roll edit: %lu events", static_cast<unsigned long>(e->arr.size()));
    } else if (k == "state") {
        stats_.state++;
        if (const Json* vol = j.get("vol"); vol && vol->type == Json::Type::Object) {
            if (const Json* m = vol->get("master"); m && m->is_num() && m->num >= 0 && m->num <= 1) master_volume_x1000 = long(m->num * 1000 + 0.5);
            if (const Json* r = vol->get("rec"); r && r->is_num() && r->num >= 0 && r->num <= 1) rec_volume_x1000 = long(r->num * 1000 + 0.5);
        }
        // Knob positions in a state report are NOT applied.  The firmware treats any change of an analog input as the
        // knob being turned and jumps that parameter to the knob's position, and a page reports its knobs (drawn near
        // their minimum) when it connects: applying them turned TRACK VOLUME, CUTOFF, the EG etc. almost fully down
        // the moment a page connected, so notes played silently.  A real unit's parameters only change when a knob is
        // turned, so only "pot" messages (the user turning a knob) reach the firmware.  The pad velocity (slot 15,
        // not a knob: read by the pads only when they are hit) is still taken from the report.
        if (const Json* pots = j.get("pots"); pots && pots->type == Json::Type::Array && pots->arr.size() > Panel::kPadVelocitySlot) {
            long v;
            if (pots->arr[Panel::kPadVelocitySlot].as_int(0, 255, &v)) panel_.set_pot(Panel::kPadVelocitySlot, uint8_t(v));
        }
        if (const Json* sw = j.get("sw"); sw && sw->type == Json::Type::Array)
            for (size_t i = 0; i < sw->arr.size() && i < Panel::kColumns; ++i) { long v; if (sw->arr[i].as_int(0, 255, &v)) panel_.set_column(unsigned(i), uint8_t(v)); }
        // The MASTER EFFECT knobs are the exception: the page remembers them from the last session and they are put
        // back (after the effect type in "sw" above has been taken), so the effect sounds as the knobs show.
        if (const Json* pots = j.get("pots"); on_mfx_restore && pots && pots->type == Json::Type::Array && pots->arr.size() >= Panel::kSlots)
            for (unsigned s : {6u, 14u, 22u, 7u}) { long v; if (pots->arr[s].as_int(0, 255, &v)) on_mfx_restore(s, uint8_t(v)); }
        if (const Json* g = j.get("gpio"); g && g->type == Json::Type::Object) {
            if (const Json* e = g->get("effect"); e && e->type == Json::Type::Bool) panel_.set_switch(0x58, e->b);
            // gpio.card is ignored on purpose: the emulator owns the card state (a fresh page starts with no card) and
            // tells the page with a "card" message when it connects.
        }
    } else stats_.unknown++;
}


void PanelBridge::midi_out(unsigned port, uint8_t b, double emu_ns) {
    if (port > 1) return;
    midi_emu_ns_[port] = emu_ns;
    MidiAsm& a = midi_asm_[port];
    auto out = [&](const uint8_t* p, size_t n) {
        midi_pending_[port].insert(midi_pending_[port].end(), p, p + n);
        midi_msgs_[port].push_back({n, emu_ns});
    };
    auto data_bytes = [](uint8_t st) -> unsigned {
        switch (st & 0xF0) {
        case 0xC0: case 0xD0: return 1;
        case 0xF0: return st == 0xF2 ? 2 : (st == 0xF1 || st == 0xF3) ? 1 : 0;
        default: return 2;
        }
    };
    if (b >= 0xF8) { out(&b, 1); return; }                       // real time: on its own, wherever it comes
    if (a.sysex) {
        a.msg.push_back(b);
        if (b == 0xF7) { out(a.msg.data(), a.msg.size()); a.msg.clear(); a.sysex = false; return; }
        if (!(b & 0x80)) { if (a.msg.size() > 65536) { a.msg.clear(); a.sysex = false; } return; }
        a.msg.pop_back(); a.msg.clear(); a.sysex = false;          // a status byte ends a broken SysEx
    }
    if (b == 0xF0) { a.msg.assign(1, b); a.sysex = true; a.running = 0; return; }
    if (b & 0x80) {
        a.msg.assign(1, b); a.need = data_bytes(b); a.running = b < 0xF0 ? b : 0;
        if (!a.need) { out(a.msg.data(), 1); a.msg.clear(); }
        return;
    }
    if (a.msg.empty()) { if (!a.running) return; a.msg.assign(1, a.running); a.need = data_bytes(a.running); }
    a.msg.push_back(b);
    if (--a.need == 0) { out(a.msg.data(), a.msg.size()); a.msg.clear(); }
}

}  // namespace rs7000lcd
