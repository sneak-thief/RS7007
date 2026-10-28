// Piano roll: see include/rs7000lcd/piano_roll.hpp and docs/PIANO_ROLL.md.
#include "rs7000lcd/piano_roll.hpp"

#include <algorithm>
#include <cstdio>

#include "rs7000lcd/panel_bridge.hpp"     // Json

namespace rs7000lcd {

namespace proll {

bool decode(const uint8_t* p, size_t n, std::vector<Event>* out, uint32_t* end) {
    out->clear();
    uint32_t t = 0;
    size_t i = 0;
    auto raw = [&](size_t len) { Event e; e.t = t; e.kind = Event::Raw; e.raw.assign(p + i, p + i + len); out->push_back(std::move(e)); i += len; };
    while (i < n) {
        const uint8_t b = p[i];
        const size_t left = n - i;
        if (b < 0x80) { raw(1); continue; }                                 // a stray data byte (the OS skips it)
        switch (b >> 4) {
        case 0x8: case 0x9: t += b & 0x1F; ++i; continue;
        case 0xA: case 0xB: if (left < 2) return false; t += ((b & 0x1F) << 7) | (p[i + 1] & 0x7F); i += 2; continue;
        case 0xC: { if (left < 3) return false; Event e; e.t = t; e.kind = Event::Note; e.gate = b & 0xF; e.a = p[i + 1]; e.b = p[i + 2]; out->push_back(e); i += 3; continue; }
        case 0xD: { if (left < 4) return false; Event e; e.t = t; e.kind = Event::Note; e.gate = ((b & 0xFu) << 7) | (p[i + 1] & 0x7F); e.a = p[i + 2]; e.b = p[i + 3]; out->push_back(e); i += 4; continue; }
        case 0xE: {
            if (left < 6) return false;
            Event e; e.t = t; e.kind = Event::Note;
            e.gate = ((b & 0xFu) << 21) | (uint32_t(p[i + 1] & 0x7F) << 14) | (uint32_t(p[i + 2] & 0x7F) << 7) | (p[i + 3] & 0x7F);
            e.a = p[i + 4]; e.b = p[i + 5]; out->push_back(e); i += 6; continue;
        }
        default: break;
        }
        switch (b) {
        case 0xF2: *end = t; return true;
        case 0xF3: if (left < 6) return false; raw(6); break;                // RPN / NRPN
        case 0xF5: if (left < 3) return false; raw(3); break;                // tempo
        case 0xF6: { size_t q = i + 1; while (q < n && p[q] != 0xF7) ++q; if (q >= n) return false; raw(q + 1 - i); break; }   // sysex
        case 0xFA: { if (left < 3) return false; Event e; e.t = t; e.kind = Event::PolyAt; e.a = p[i + 1]; e.b = p[i + 2]; out->push_back(e); i += 3; break; }
        case 0xFB: { if (left < 3) return false; Event e; e.t = t; e.kind = Event::Cc; e.a = p[i + 1]; e.b = p[i + 2]; out->push_back(e); i += 3; break; }
        case 0xFC: if (left < 5) return false; raw(5); break;                // program change with bank
        case 0xFD: { if (left < 2) return false; Event e; e.t = t; e.kind = Event::ChanAt; e.b = p[i + 1]; out->push_back(e); i += 2; break; }
        case 0xFE: { if (left < 3) return false; Event e; e.t = t; e.kind = Event::Bend; e.v14 = uint16_t((p[i + 1] & 0x7F) | ((p[i + 2] & 0x7F) << 7)); out->push_back(e); i += 3; break; }
        default: raw(1); break;                                              // F0 F1 F4 F7 F8 F9 FF: no operands
        }
    }
    return false;
}

std::vector<uint8_t> encode(std::vector<Event> ev, uint32_t end, uint32_t bar) {
    // by time; events at the same time keep their order (apply() puts kept events, then controllers, then notes)
    std::stable_sort(ev.begin(), ev.end(), [](const Event& x, const Event& y) { return x.t < y.t; });
    std::vector<uint8_t> o;
    uint32_t t = 0;
    auto one = [&](uint32_t d) {
        while (d >= 4096) { o.push_back(0xBF); o.push_back(0x7F); d -= 4095; }
        if (d >= 32) { o.push_back(uint8_t(0xA0 | (d >> 7))); o.push_back(uint8_t(d & 0x7F)); }
        else if (d) o.push_back(uint8_t(0x80 | d));
    };
    // a gap is split at bar lines, as the OS writes it (one delta to the bar line, one per whole bar, the rest)
    auto delta = [&](uint32_t from, uint32_t to) {
        if (!bar) { one(to - from); return; }
        while (to > from) {
            const uint32_t next = (from / bar + 1) * bar;
            if (next >= to) { one(to - from); return; }
            one(next - from); from = next;
        }
    };
    for (const Event& e : ev) {
        if (e.t > t) { delta(t, e.t); t = e.t; }
        switch (e.kind) {
        case Event::Note: {
            const uint32_t g = std::min<uint32_t>(e.gate, (1u << 25) - 1);
            if (g < 16) { o.push_back(uint8_t(0xC0 | g)); }
            else if (g < 2048) { o.push_back(uint8_t(0xD0 | (g >> 7))); o.push_back(uint8_t(g & 0x7F)); }
            else { o.push_back(uint8_t(0xE0 | ((g >> 21) & 0xF))); o.push_back(uint8_t((g >> 14) & 0x7F)); o.push_back(uint8_t((g >> 7) & 0x7F)); o.push_back(uint8_t(g & 0x7F)); }
            o.push_back(e.a & 0x7F); o.push_back(e.b & 0x7F);
            break;
        }
        case Event::Cc: o.push_back(0xFB); o.push_back(e.a & 0x7F); o.push_back(e.b & 0x7F); break;
        case Event::Bend: o.push_back(0xFE); o.push_back(uint8_t(e.v14 & 0x7F)); o.push_back(uint8_t((e.v14 >> 7) & 0x7F)); break;
        case Event::ChanAt: o.push_back(0xFD); o.push_back(e.b & 0x7F); break;
        case Event::PolyAt: o.push_back(0xFA); o.push_back(e.a & 0x7F); o.push_back(e.b & 0x7F); break;
        case Event::Raw: o.insert(o.end(), e.raw.begin(), e.raw.end()); break;
        }
    }
    if (end > t) delta(t, end);
    o.push_back(0xF2);
    return o;
}

}  // namespace proll

namespace {
constexpr size_t kHeader = 0x1C;
std::string jstr(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (u < 0x20 || u >= 0x7F) o += ' ';
        else o += c;
    }
    return o + "\"";
}
}  // namespace

uint16_t PianoRoll::next(uint16_t blk) { const uint32_t a = kChain + 2u * blk; return uint16_t((rd8(a) << 8) | rd8(a + 1)); }
void PianoRoll::set_next(uint16_t blk, uint16_t v) { const uint32_t a = kChain + 2u * blk; wr8(a, uint8_t(v >> 8)); wr8(a + 1, uint8_t(v)); }

// The title bar of the phrase edit pages shows the word EDIT (white on black) at x = 12 or 18: this is it, rows 1-7,
// 25 pixels (1 = dark).  0xC6 is also the page byte of the pattern play page after power-on, so the byte alone is
// not enough.
bool PianoRoll::edit_title() {
    static const char* const kEdit[7] = {
        "1000001000011100011000001", "1011111101101110111110111", "1011111101101110111110111", "1000011101101110111110111",
        "1011111101101110111110111", "1011111101101110111110111", "1000001000011100011110111"};
    if (!lcd_bits) return true;
    const std::vector<uint8_t> px = lcd_bits();
    if (px.size() < 240 * 8) return false;
    for (int x = 0; x <= 40; ++x) {
        bool ok = true;
        for (int y = 0; y < 7 && ok; ++y)
            for (int i = 0; i < 25 && ok; ++i) ok = (px[size_t(y + 1) * 240 + size_t(x + i)] != 0) == (kEdit[y][i] == '1');
        if (ok) return true;
    }
    return false;
}

PianoRoll::Where PianoRoll::where() {
    Where w;
    const uint8_t screen = rd8(kScreen);
    w.edit = rd8(kSongMode) == 0 && (screen == 0xC6 || screen == 0xC7 || screen == 0xC8) && edit_title();
    w.style = rd8(kStyle);
    w.section = rd8(kSection) & 15;
    w.track = rd8(kTrack) & 15;
    const uint32_t rec = kTrailer + 0x258 + 0x42u * uint32_t(w.section);
    const uint8_t kind = rd8(rec + 2 + w.track), num = rd8(rec + 0x12 + w.track);
    if (kind == 0xF8) {
        w.phrase = num;
        const uint32_t a = kTrailer + 0x34 + 2u * num;
        w.first = uint16_t((rd8(a) << 8) | rd8(a + 1));
        w.user = w.first < kBlocks;
    } else if (kind != 0xFE) {
        w.phrase = -2;                         // a preset phrase
        const uint32_t idx = uint32_t((rd8(kPresetFirst + 2u * kind) << 8) | rd8(kPresetFirst + 2u * kind + 1)) + num;
        if (idx < kPresets) {
            const uint32_t a = kPresetAddr + 4u * idx;
            const uint32_t addr = (uint32_t(rd8(a)) << 24) | (uint32_t(rd8(a + 1)) << 16) | (uint32_t(rd8(a + 2)) << 8) | rd8(a + 3);
            if (addr >= 0x400000u && addr < 0x600000u) { w.preset = int(idx); w.preset_addr = 0xA0000000u | addr; }
        }
    }
    return w;
}

std::vector<uint8_t> PianoRoll::read_chain(uint16_t first, size_t max_bytes) {
    std::vector<uint8_t> out;
    uint16_t b = first;
    for (unsigned guard = 0; b < kBlocks && guard < kBlocks && out.size() < max_bytes; ++guard) {
        const uint32_t a = kHeap + 0x80u * b;
        for (uint32_t i = 0; i < 0x80; ++i) out.push_back(rd8(a + i));
        // stop once the event stream has ended (the rest of the chain is padding)
        if (out.size() > kHeader) {
            std::vector<proll::Event> ev; uint32_t end = 0;
            if (proll::decode(out.data() + kHeader, out.size() - kHeader, &ev, &end)) break;
        }
        b = next(b);
    }
    return out;
}

std::vector<uint8_t> PianoRoll::read_preset(uint32_t addr, size_t max_bytes) {
    std::vector<uint8_t> out;
    while (out.size() < max_bytes) {
        for (uint32_t i = 0; i < 0x80; ++i) out.push_back(rd8(addr + uint32_t(out.size())));
        if (out.size() > kHeader) {
            std::vector<proll::Event> ev; uint32_t end = 0;
            if (proll::decode(out.data() + kHeader, out.size() - kHeader, &ev, &end)) break;
        }
    }
    return out;
}

unsigned PianoRoll::free_blocks() {
    unsigned n = 0;
    for (uint16_t b = 1; b < kBlocks; ++b) if (next(b) == 0xFEFE) ++n;
    return n;
}

std::string PianoRoll::key_of(const Where& w) const {
    return std::to_string(w.style) + "." + std::to_string(w.section) + "." + std::to_string(w.track) + "." + std::to_string(w.phrase) +
           (w.preset >= 0 ? "p" + std::to_string(w.preset) : std::string());
}

std::string PianoRoll::message(const Where& w, bool applied, const std::string& error) {
    if (!session_) return "{\"t\":\"proll\",\"open\":false}";
    std::string m = "{\"t\":\"proll\",\"open\":true,\"key\":" + jstr(key_of(w)) + ",\"rev\":" + std::to_string(rev_) +
                    ",\"pattern\":" + std::to_string(w.style) + ",\"section\":" + std::to_string(w.section) +
                    ",\"track\":" + std::to_string(w.track) + ",\"ch\":" + std::to_string(w.track) + ",\"phrase\":" + std::to_string(w.phrase);
    if (applied) m += ",\"applied\":true";
    if (w.edit) m += ",\"osedit\":true";
    if (!error.empty()) m += ",\"error\":" + jstr(error);
    std::vector<proll::Event> ev;
    uint32_t end = 1920, bar = 1920, beat = 480;
    bool ok = false;
    const bool empty_new = !w.user && w.phrase >= 0 && empty_key_ == key_of(w) && empty_tpl_.size() > kHeader;
    const bool preset = !w.user && w.preset >= 0;      // shown, read only
    const std::vector<uint8_t>& src = empty_new ? empty_tpl_ : last_bytes_;
    if ((w.user || empty_new || preset) && src.size() > kHeader) {
        ok = proll::decode(src.data() + kHeader, src.size() - kHeader, &ev, &end);
        const uint8_t ts = src[0x0D];               // time signature byte: (x >> 3) + 1 beats of x & 7 sixteenths... (README_old_pattern_midi 4.)
        const uint32_t nn = (ts >> 3) + 1u, dd = ts & 7u;
        if (dd == 4 || dd == 2 || dd == 1) { beat = 120 * dd; bar = beat * nn; }
        m += ",\"name\":" + jstr(std::string(src.begin(), src.begin() + 12));
        if (empty_new) m += ",\"new\":true";
    }
    if (preset && ok) m += ",\"preset\":" + std::to_string(w.preset + 1) + ",\"readonly\":true,\"why\":\"a preset phrase: read only\"";
    else if ((!w.user && !empty_new) || !ok) {
        m += ",\"readonly\":true,\"why\":" + jstr(w.phrase == -2 ? "this track plays a preset phrase (read only)"
                                                  : w.phrase < 0 ? "no phrase on this track: record or copy one on the RS7000 first"
                                                                 : "the phrase could not be read");
        return m + ",\"len\":1920,\"bar\":1920,\"beat\":480,\"ev\":[]}";
    }
    m += ",\"len\":" + std::to_string(std::max<uint32_t>(end, 1)) + ",\"bar\":" + std::to_string(bar) + ",\"beat\":" + std::to_string(beat) + ",\"ev\":[";
    bool first = true;
    char b[96];
    for (const auto& e : ev) {
        switch (e.kind) {
        case proll::Event::Note: std::snprintf(b, sizeof b, "[%u,\"n\",%u,%u,%u]", e.t, e.a, e.b, e.gate); break;
        case proll::Event::Cc: std::snprintf(b, sizeof b, "[%u,\"c\",%u,%u]", e.t, e.a, e.b); break;
        case proll::Event::Bend: std::snprintf(b, sizeof b, "[%u,\"b\",%u]", e.t, e.v14); break;
        case proll::Event::ChanAt: std::snprintf(b, sizeof b, "[%u,\"a\",%u]", e.t, e.b); break;
        case proll::Event::PolyAt: std::snprintf(b, sizeof b, "[%u,\"p\",%u,%u]", e.t, e.a, e.b); break;
        default: continue;
        }
        if (!first) m += ',';
        m += b; first = false;
    }
    return m + "]}";
}

std::string PianoRoll::poll(bool force) {
    if (!rd8) return "";
    if (deferred_.active && !sequencer_running()) {                  // the pattern stopped: no tick will come
        deferred_.active = false;
        deferred_.reply = apply_now(deferred_.msg); deferred_.reply_ready = true;
    }
    if (deferred_.reply_ready) { deferred_.reply_ready = false; ++stats_.sent; return deferred_.reply; }
    if (!sequencer_running()) collect();                             // (while it plays: at the tick, on_tick())
    if (!enabled) return "";
    ++stats_.polls;
    const Where w = where();
    const bool pattern_mode = rd8(kSongMode) == 0;
    // EDIT pressed: the window opens (when the OS shows its phrase edit page; also if it was already on it)
    const bool armed = edit_pressed_ != ~uint64_t(0) && now_() - edit_pressed_ < 80000000ull;
    if (w.edit && (!last_edit_ || armed)) { session_ = true; edit_pressed_ = ~uint64_t(0); }
    if (!armed) edit_pressed_ = ~uint64_t(0);
    if (!pattern_mode) session_ = false;
    last_edit_ = w.edit;
    // An edit waits while the OS is in its own phrase edit pages (it plays its working copy there and would write
    // that copy back on leaving): EXIT is pressed for the user until the OS is back on its play page.
    std::string reply;
    if (queued_.active) {
        if (!session_ || key_of(w) != queued_.key) { queued_.active = false; reply = message(w, false, "not applied: the RS7000 changed track or page"); }
        else if (w.edit) {
            if (queued_.exits < 6 && (queued_.exits == 0 || now_() - queued_.last >= 10000000ull)) {
                if (press_exit) press_exit();
                ++queued_.exits; queued_.last = now_();
            } else if (queued_.exits >= 6) { queued_.active = false; reply = message(w, false, "not applied: the RS7000 did not leave its edit page"); }
        } else {
            queued_.active = false;
            return apply_or_defer(queued_.msg);
        }
    }
    if (!reply.empty()) return reply;
    if (!session_) {
        if (!was_open_ && !force) return "";
        was_open_ = false;
        ++stats_.sent;
        return "{\"t\":\"proll\",\"open\":false}";
    }
    std::vector<uint8_t> bytes = w.user ? read_chain(w.first) : w.preset >= 0 ? read_preset(w.preset_addr) : std::vector<uint8_t>();
    const std::string key = key_of(w);
    if (!w.user && w.phrase >= 0 && w.edit && empty_key_ != key && find_empty_template(w)) ++rev_;
    if (!force && was_open_ && key == last_key_ && bytes == last_bytes_ && w.edit == last_sent_edit_) return "";
    if (bytes != last_bytes_ || key != last_key_) ++rev_;
    last_key_ = key; last_bytes_ = std::move(bytes);
    was_open_ = true; last_sent_edit_ = w.edit;
    ++stats_.sent;
    return message(w, false, "");
}

void PianoRoll::close() { session_ = false; queued_.active = false; }

bool PianoRoll::write_phrase(const Where& w, const std::vector<uint8_t>& bytes, std::string* why) {
    if (w.phrase < 0 || bytes.empty()) { *why = "no user phrase"; return false; }
    const unsigned n = unsigned((bytes.size() + 0x7F) / 0x80);
    // free blocks, searched from after the last allocation so that recently freed ones are used last
    std::vector<uint16_t> got;
    for (unsigned k = 0; k < kBlocks - 1 && got.size() < n; ++k) {
        const uint16_t b = uint16_t(1 + (cursor_ - 1 + k) % (kBlocks - 1));
        if (next(b) == 0xFEFE) got.push_back(b);
    }
    if (got.size() < n) { *why = "pattern memory is full"; return false; }
    cursor_ = uint16_t(got.back() % (kBlocks - 1) + 1);
    for (unsigned i = 0; i < n; ++i) {
        const uint32_t a = kHeap + 0x80u * got[i];
        for (uint32_t j = 0; j < 0x80; ++j) { const size_t o = size_t(i) * 0x80 + j; wr8(a + j, o < bytes.size() ? bytes[o] : 0); }
        set_next(got[i], i + 1 < n ? got[i + 1] : 0xFFFF);
    }
    stats_.blocks_alloc += n;
    // point the phrase table at it: the working copy of the pattern, and the stored copy of the style
    const uint16_t first = got[0];
    const uint32_t te = kTrailer + 0x34 + 2u * uint32_t(w.phrase);
    const uint16_t old = uint16_t((rd8(te) << 8) | rd8(te + 1));
    wr8(te, uint8_t(first >> 8)); wr8(te + 1, uint8_t(first));
    const uint32_t de = kStyleDir + 4u * uint32_t(w.style);
    const uint16_t stored = uint16_t((rd8(de) << 8) | rd8(de + 1));
    if (stored < kBlocks) {
        bool same = true;                                    // the stored copy must be this pattern's (header and name)
        for (uint32_t i = 0; i < 0x30 && same; ++i) same = rd8(kHeap + 0x80u * stored + i) == rd8(kTrailer + i);
        if (same) {
            uint32_t off = 0x34 + 2u * uint32_t(w.phrase);
            uint16_t b = stored;
            while (off >= 0x80 && b < kBlocks) { b = next(b); off -= 0x80; }
            if (b < kBlocks) { wr8(kHeap + 0x80u * b + off, uint8_t(first >> 8)); wr8(kHeap + 0x80u * b + off + 1, uint8_t(first)); }
        }
    }
    // A track playing the old chain carries on in the new one at the same time, so the edit is heard on this pass.
    std::vector<uint8_t> old_bytes = old < kBlocks ? read_chain(old) : std::vector<uint8_t>();
    if (old < kBlocks) retarget(old, old_bytes, first, bytes);
    // The chain this replaces is freed once nothing reads it (collect()), if the piano roll made it (the OS keeps its
    // own old copies for its undo).  Freeing it at once hung a playing track: its cursor then read freed blocks.
    auto it = std::find(ours_.begin(), ours_.end(), old);
    if (it != ours_.end()) { ours_.erase(it); pending_.push_back({old, std::move(old_bytes), te, true}); }
    else if (old < kBlocks) pending_.push_back({old, std::move(old_bytes), te, false});   // the OS's: never freed, tracks still moved
    ours_.push_back(first);
    collect();
    return true;
}

std::vector<uint16_t> PianoRoll::chain_blocks(uint16_t first) {
    std::vector<uint16_t> v;
    for (uint16_t b = first; b < kBlocks && v.size() < kBlocks; b = next(b)) v.push_back(b);
    return v;
}

namespace {
// The items of a phrase's event stream (after the 28-byte header): offset in the chain, time before the item, and
// for a delta its length in ticks.
struct Item { size_t off; uint32_t t; uint32_t delta; bool end; };
std::vector<Item> stream_items(const std::vector<uint8_t>& b) {
    std::vector<Item> out;
    uint32_t t = 0;
    size_t i = kHeader;
    while (i < b.size()) {
        const uint8_t c = b[i];
        size_t len = 1; uint32_t d = 0; bool end = false;
        if (c < 0x80) len = 1;
        else switch (c >> 4) {
        case 0x8: case 0x9: d = c & 0x1F; break;
        case 0xA: case 0xB: len = 2; d = ((c & 0x1Fu) << 7) | (i + 1 < b.size() ? b[i + 1] & 0x7F : 0); break;
        case 0xC: len = 3; break;
        case 0xD: len = 4; break;
        case 0xE: len = 6; break;
        default:
            switch (c) {
            case 0xF2: end = true; break;
            case 0xF3: len = 6; break;
            case 0xF5: case 0xFA: case 0xFB: case 0xFE: len = 3; break;
            case 0xFC: len = 5; break;
            case 0xFD: len = 2; break;
            case 0xF6: { size_t q = i + 1; while (q < b.size() && b[q] != 0xF7) ++q; len = q + 1 - i; break; }
            default: break;
            }
        }
        out.push_back({i, t, d, end});
        if (end) break;
        t += d; i += len;
    }
    return out;
}
}  // namespace

void PianoRoll::set_track_time(unsigned cursor, int64_t in_bar, int64_t bar_start) {
    const uint32_t bl = uint32_t((rd8(kBarLength) << 8) | rd8(kBarLength + 1));
    if (bl == 0) return;
    while (in_bar < 0) { in_bar += bl; bar_start -= bl; }
    while (in_bar >= int64_t(bl)) { in_bar -= bl; bar_start += bl; }
    const uint32_t st = kTrackTime + 12u * cursor;
    wr8(st, uint8_t(in_bar >> 8)); wr8(st + 1, uint8_t(in_bar));
    wr8(st + 6, uint8_t(uint32_t(bar_start) >> 8)); wr8(st + 7, uint8_t(bar_start));
    wr8(st + 8, uint8_t((in_bar + 60) / 120));                // its sixteenth in the bar
}

unsigned PianoRoll::retarget(uint16_t old_first, const std::vector<uint8_t>& old_bytes, uint16_t new_first, const std::vector<uint8_t>& new_bytes) {
    const std::vector<Item> oi = stream_items(old_bytes), ni = stream_items(new_bytes);
    if (oi.empty() || ni.empty() || !ni.back().end) return 0;
    const std::vector<uint16_t> oc = chain_blocks(old_first), nc = chain_blocks(new_first);
    auto rd16 = [&](uint32_t a) { return uint16_t((rd8(a) << 8) | rd8(a + 1)); };
    auto wr16 = [&](uint32_t a, uint16_t v) { wr8(a, uint8_t(v >> 8)); wr8(a + 1, uint8_t(v)); };
    unsigned moved = 0;
    for (unsigned tr = 0; tr < 16; ++tr) {
        const uint32_t e = kCursors + 8u * (kPlayCursor0 + tr);
        if (rd16(e) != old_first) continue;
        const uint16_t cur = rd16(e + 2);
        const uint32_t ptr = (uint32_t(rd16(e + 4)) << 16) | rd16(e + 6);
        const auto ci = std::find(oc.begin(), oc.end(), cur);
        const uint32_t base = kHeap + 0x80u * cur;
        if (ci == oc.end() || ptr < base || ptr > base + 0x80) { ++stats_.retarget_failed; continue; }
        const size_t off = size_t(ci - oc.begin()) * 0x80 + (ptr - base);
        // where the old cursor is: the item it reads next, its time, and the time of the events already played
        size_t k = 0;
        while (k < oi.size() && oi[k].off < off) ++k;
        if (k >= oi.size() || oi[k].off != off) { ++stats_.retarget_failed; continue; }
        const uint32_t t_ptr = oi[k].t;
        size_t j = k;
        while (j > 0 && oi[j - 1].delta) --j;                        // back over the deltas just read
        const uint32_t t_prev = oi[j].t;                             // events up to here have played
        const uint16_t cd = rd16(kCountdown + 2u * tr);
        const int64_t now = int64_t(t_ptr) - cd;                     // the phrase time it is now
        // in the new chain: the first place whose events have not played (later than t_prev, not before now)
        size_t m = 0;
        while (m < ni.size() && !(int64_t(ni[m].t) >= now && (ni[m].t > t_prev || int64_t(t_prev) < now))) ++m;
        if (m >= ni.size()) m = ni.size() - 1;                       // (the end: the phrase loops from there)
        const size_t noff = ni[m].off;
        const int64_t wait = std::max<int64_t>(0, int64_t(ni[m].t) - now);
        if (noff / 0x80 >= nc.size() || wait > 0xFFFF) { ++stats_.retarget_failed; continue; }
        const uint16_t nb = nc[noff / 0x80];
        const uint32_t naddr = kHeap + 0x80u * nb + uint32_t(noff % 0x80);
        // the sequencer's own record of when that event is due (time in the bar, the bar): moved with it, or the
        // following deltas are counted from the old event's time and the track plays out of time until it is reset
        const uint32_t st = kTrackTime + 12u * (kPlayCursor0 + tr);
        const int64_t in_bar = int64_t(rd16(st)) + (int64_t(ni[m].t) - int64_t(t_ptr));
        set_track_time(kPlayCursor0 + tr, in_bar, int64_t(rd16(st + 6)));
        wr16(kCountdown + 2u * tr, uint16_t(wait));
        wr16(e + 4, uint16_t(naddr >> 16)); wr16(e + 6, uint16_t(naddr));
        wr16(e + 2, nb);
        wr16(e, new_first);
        ++moved; ++stats_.retargeted;
    }
    return moved;
}

void PianoRoll::start_track(unsigned tr, uint16_t first, const std::vector<uint8_t>& bytes) {
    if (tr > 15) return;
    const std::vector<Item> ni = stream_items(bytes);
    const std::vector<uint16_t> nc = chain_blocks(first);
    if (ni.empty() || !ni.back().end || nc.empty() || ni.back().t == 0) return;
    const uint32_t lnew = ni.back().t;
    const uint16_t mask = uint16_t((rd8(kNoPhraseMask) << 8) | rd8(kNoPhraseMask + 1));
    // the time in the section: the sequencer's bar (0x8C527B88) x the bar length (0x8C524DDA) + its position in the
    // bar (0x8C527B8E); they restart with the section, as the phrases do.  At the top (stopped, position -1): 0.
    int64_t now = 0;
    const uint32_t pos = (uint32_t(rd8(kSongPos)) << 24) | (uint32_t(rd8(kSongPos + 1)) << 16) | (uint32_t(rd8(kSongPos + 2)) << 8) | rd8(kSongPos + 3);
    if (pos != 0xFFFFFFFFu) {
        auto r16 = [&](uint32_t a) { return uint32_t((rd8(a) << 8) | rd8(a + 1)); };
        now = int64_t(r16(kBarInPattern)) * r16(kBarLength) + r16(kInBar);
    }
    now = ((now % int64_t(lnew)) + int64_t(lnew)) % int64_t(lnew);
    size_t m = 0;
    while (m < ni.size() && int64_t(ni[m].t) < now) ++m;
    if (m >= ni.size()) m = ni.size() - 1;
    const size_t noff = ni[m].off;
    const int64_t wait = std::max<int64_t>(0, int64_t(ni[m].t) - now);
    if (noff / 0x80 >= nc.size() || wait > 0x7FFF) return;
    const uint16_t nb = nc[noff / 0x80];
    const uint32_t naddr = kHeap + 0x80u * nb + uint32_t(noff % 0x80);
    const uint32_t e = kCursors + 8u * (kPlayCursor0 + tr);
    auto wr16 = [&](uint32_t a, uint16_t v) { wr8(a, uint8_t(v >> 8)); wr8(a + 1, uint8_t(v)); };
    {   // when the first event is due: the time in the bar and the bar (see retarget)
        const int64_t in_bar = pos == 0xFFFFFFFFu ? 0 : int64_t((rd8(kInBar) << 8) | rd8(kInBar + 1));
        const int64_t bar_start = pos == 0xFFFFFFFFu ? 0 : int64_t(pos) + 1 - in_bar;
        set_track_time(kPlayCursor0 + tr, in_bar + wait, bar_start);
    }
    wr16(kCountdown + 2u * tr, uint16_t(wait));
    wr16(e + 4, uint16_t(naddr >> 16)); wr16(e + 6, uint16_t(naddr));
    wr16(e + 2, nb);
    wr16(e, first);
    wr16(kNoPhraseMask, uint16_t(mask & ~(1u << tr)));
}

unsigned PianoRoll::collect() {
    if (pending_.empty()) return 0;
    unsigned freed = 0;
    for (auto it = pending_.begin(); it != pending_.end();) {
        const std::vector<uint16_t> blocks = chain_blocks(it->old_first);
        // a track still on it (the OS was in the middle of its sequencer when it was moved): move it again
        if (it->table) {
            const uint16_t now_first = uint16_t((rd8(it->table) << 8) | rd8(it->table + 1));
            if (now_first < kBlocks && now_first != it->old_first) retarget(it->old_first, it->old_bytes, now_first, read_chain(now_first));
        }
        bool used = false;
        for (unsigned c = 0; c < kCursorCount && !used; ++c) {
            const uint32_t e = kCursors + 8u * c;
            const uint16_t f = uint16_t((rd8(e) << 8) | rd8(e + 1)), cur = uint16_t((rd8(e + 2) << 8) | rd8(e + 3));
            const uint32_t ptr = (uint32_t(rd8(e + 4)) << 24) | (uint32_t(rd8(e + 5)) << 16) | (uint32_t(rd8(e + 6)) << 8) | rd8(e + 7);
            if (f == 0xFEFE) continue;                // an unused cursor (the OS leaves the last block and address in it)
            for (uint16_t b : blocks)
                if (f == b || cur == b || (ptr >= kHeap + 0x80u * b && ptr < kHeap + 0x80u * b + 0x80)) { used = true; break; }
        }
        if (used) { ++it; continue; }
        if (it->ours) {                                              // ours: free it now
            for (uint16_t b : blocks) { set_next(b, 0xFEFE); ++stats_.blocks_freed; }
            ++freed;
        }
        it = pending_.erase(it);
    }
    return freed;
}

std::string PianoRoll::apply(const Json& msg) {
    ++stats_.edits;
    const Where w = where();
    const Json* key = msg.get("key");
    const bool empty_new = !w.user && w.phrase >= 0 && empty_key_ == key_of(w) && empty_tpl_.size() > kHeader;
    if (!session_ || (!w.user && !empty_new) || !key || key->type != Json::Type::String || key->str != key_of(w)) {
        ++stats_.rejected;
        return message(w, false, "not applied: the RS7000 shows another track now");
    }
    if (w.edit || queued_.active) {                        // after the OS has left its edit page (see poll)
        if (!queued_.active) { queued_.exits = 0; queued_.last = 0; }
        queued_.active = true; queued_.msg = msg; queued_.key = key->str;
        if (!w.edit) return "";
        return poll(false);
    }
    return apply_or_defer(msg);
}

std::string PianoRoll::apply_or_defer(const Json& msg) {
    if (!sequencer_running()) return apply_now(msg);
    // the newest edit replaces one still waiting (each carries the whole phrase)
    deferred_.active = true; deferred_.msg = msg; deferred_.reply_ready = false;
    ++stats_.deferred;
    return "";
}

void PianoRoll::on_tick() {
    if (!tick_checked_) {                                  // the routine this was found at (OS 1.22)
        static const uint8_t kCode[] = {0x2F, 0xE6, 0x2F, 0xD6, 0x2F, 0xC6, 0x2F, 0xB6, 0x2F, 0xA6, 0x2F, 0x96, 0x2F, 0x86,
                                        0x4F, 0x22, 0x4F, 0x12, 0xD4, 0x4E, 0xD9, 0x4E, 0xDE, 0x4F};
        tick_ok_ = true;
        for (size_t i = 0; i < sizeof kCode && tick_ok_; ++i) tick_ok_ = rd8(kSeqTick + uint32_t(i)) == kCode[i];
        tick_checked_ = true;
    }
    if (!tick_ok_) return;
    last_tick_ = now_();
    if (deferred_.active) {
        deferred_.active = false;
        deferred_.reply = apply_now(deferred_.msg); deferred_.reply_ready = true;
    }
    if (!pending_.empty()) collect();
}

bool PianoRoll::find_empty_template(const Where& w) {
    // The OS's working copy: a chain a cursor points at that starts with a phrase header and is in no phrase table
    // entry (seen with OS 1.22: cursor 37 on the edit page, 12 spaces, flags 07 1C 40 00 03 7F 00 03 94 00 00 00,
    // tempo 04B0, F0 00, then the deltas to the section's length and F2).
    std::vector<uint16_t> in_table;
    for (uint32_t i = 0; i < 256; ++i) in_table.push_back(uint16_t((rd8(kTrailer + 0x34 + 2 * i) << 8) | rd8(kTrailer + 0x35 + 2 * i)));
    std::vector<unsigned> order;
    order.push_back(37);
    for (unsigned c = 0; c < kCursorCount; ++c) if (c != 37) order.push_back(c);
    for (unsigned c : order) {
        const uint32_t e = kCursors + 8u * c;
        const uint16_t f = uint16_t((rd8(e) << 8) | rd8(e + 1));
        if (f >= kBlocks || f == 0) continue;
        if (std::find(in_table.begin(), in_table.end(), f) != in_table.end()) continue;
        const uint32_t a = kHeap + 0x80u * f;
        if (rd8(a + 0x0D) != 0x1C || rd8(a + 0x1A) != 0xF0 || rd8(a + 0x1B) != 0x00) continue;
        std::vector<uint8_t> b = read_chain(f, 0x400);
        std::vector<proll::Event> ev; uint32_t end = 0;
        if (b.size() <= kHeader || !proll::decode(b.data() + kHeader, b.size() - kHeader, &ev, &end) || end == 0) continue;
        // keep the header and the length only (the working copy of a new phrase holds no events)
        std::vector<uint8_t> t(b.begin(), b.begin() + kHeader);
        const auto body = proll::encode({}, end);
        t.insert(t.end(), body.begin(), body.end());
        empty_key_ = key_of(w); empty_tpl_ = std::move(t);
        return true;
    }
    return false;
}

std::string PianoRoll::apply_now(const Json& msg) {
    const Where w = where();
    const Json* evs = msg.get("ev");
    const bool empty_new = !w.user && w.phrase >= 0 && empty_key_ == key_of(w) && empty_tpl_.size() > kHeader;
    std::vector<uint8_t> cur = empty_new ? empty_tpl_ : read_chain(w.first);
    std::vector<proll::Event> ev;
    uint32_t end = 0;
    if (cur.size() <= kHeader || !proll::decode(cur.data() + kHeader, cur.size() - kHeader, &ev, &end) || !evs || evs->type != Json::Type::Array || evs->arr.size() > 200000) {
        ++stats_.rejected;
        return message(w, false, "not applied: the phrase could not be read");
    }
    std::vector<proll::Event> out;
    std::vector<proll::Event> notes;
    for (auto& e : ev) if (e.kind == proll::Event::Raw) out.push_back(e);   // kept as they are
    const long tmax = end ? long(end) - 1 : 0;
    for (const Json& j : evs->arr) {
        if (j.type != Json::Type::Array || j.arr.size() < 3 || j.arr[1].type != Json::Type::String) continue;
        long t = 0, a = 0, b = 0, g = 0;
        if (!j.arr[0].as_int(0, 1L << 30, &t)) continue;
        proll::Event e;
        e.t = uint32_t(std::min(t, tmax));
        const std::string& k = j.arr[1].str;
        if (k == "n" && j.arr.size() >= 5 && j.arr[2].as_int(0, 127, &a) && j.arr[3].as_int(1, 127, &b) && j.arr[4].as_int(1, (1L << 25) - 1, &g)) {
            e.kind = proll::Event::Note; e.a = uint8_t(a); e.b = uint8_t(b); e.gate = uint32_t(g);
        } else if ((k == "c" || k == "p") && j.arr.size() >= 4 && j.arr[2].as_int(0, 127, &a) && j.arr[3].as_int(0, 127, &b)) {
            e.kind = k == "c" ? proll::Event::Cc : proll::Event::PolyAt; e.a = uint8_t(a); e.b = uint8_t(b);
        } else if (k == "b" && j.arr[2].as_int(0, 16383, &a)) {
            e.kind = proll::Event::Bend; e.v14 = uint16_t(a);
        } else if (k == "a" && j.arr[2].as_int(0, 127, &a)) {
            e.kind = proll::Event::ChanAt; e.b = uint8_t(a);
        } else continue;
        (e.kind == proll::Event::Note ? notes : out).push_back(e);
    }
    out.insert(out.end(), notes.begin(), notes.end());        // same time: kept events, controllers, then notes
    std::vector<uint8_t> bytes(cur.begin(), cur.begin() + kHeader);
    const auto body = proll::encode(out, end);
    bytes.insert(bytes.end(), body.begin(), body.end());
    std::string why;
    if (!write_phrase(w, bytes, &why)) { ++stats_.rejected; return message(w, false, "not applied: " + why); }
    if (empty_new) {
        ++stats_.new_phrases; empty_key_.clear(); empty_tpl_.clear();
        const Where cw = where();
        if (cw.user) start_track(unsigned(w.track), cw.first, read_chain(cw.first));
    }
    Where nw = where();
    last_bytes_ = read_chain(nw.first); last_key_ = key_of(nw);
    ++rev_;
    return message(nw, true, "");
}

std::string PianoRoll::position(double audio_delay_s, bool force) {
    if (!was_open_) { pos_.valid = false; return ""; }
    auto be = [&](uint32_t a, int n) { uint32_t v = 0; for (int i = 0; i < n; ++i) v = (v << 8) | rd8(a + uint32_t(i)); return v; };
    const uint32_t tick = be(kSongPos, 4), bar = be(kBarInPattern, 2);
    const uint64_t now = now_();
    const bool moved = pos_.valid && tick != pos_.tick;
    const bool playing = moved && tick != 0xFFFFFFFFu && tick > pos_.tick && tick - pos_.tick < 100000;
    if (playing) {                                       // ticks per second of unit time (25 ns per instruction)
        if (pos_.playing && now > pos_.change_insn) {
            const double r = double(tick - pos_.change_tick) / (double(now - pos_.change_insn) * 25e-9);
            pos_.rate = pos_.rate > 0 ? pos_.rate * 0.7 + r * 0.3 : r;
        }
        pos_.change_insn = now; pos_.change_tick = tick;
    }
    // unchanged since the last poll: still playing if the last move was recent (a slow tempo moves less than once a poll)
    const bool play_now = playing || (pos_.playing && !moved && now - pos_.change_insn < 4000000);
    const bool changed = !pos_.valid || tick != pos_.tick || play_now != pos_.playing;
    pos_.valid = true; pos_.tick = tick; pos_.insn = now; pos_.playing = play_now;
    if (!play_now) pos_.rate = 0;
    if (!changed && !force) return "";
    char b[200];
    std::snprintf(b, sizeof b, "{\"t\":\"proll_pos\",\"tick\":%lld,\"bar\":%u,\"play\":%s,\"rate\":%.1f,\"delay\":%.3f}",
                  tick == 0xFFFFFFFFu ? -1LL : (long long)tick, bar, play_now ? "true" : "false", pos_.rate, play_now ? audio_delay_s : 0.0);
    return b;
}

}  // namespace rs7000lcd
