// Piano roll (include/rs7000lcd/piano_roll.hpp): the phrase codec and writing a phrase into a model of the OS's memory.
//
//   piano_roll_tests [FILE.R2A | FILE.R2P ...]
//
// With pattern files given, every user phrase in them is decoded and encoded again, and must come out byte for byte.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "rs7000lcd/panel_bridge.hpp"
#include "rs7000lcd/piano_roll.hpp"

using namespace rs7000lcd;

static int g_fail = 0, g_checks = 0;
static void check(bool ok, const std::string& what) { ++g_checks; if (!ok) { ++g_fail; std::printf("  FAIL %s\n", what.c_str()); } }

// Round trip of one event stream (bytes from the end of the 28-byte header).  The OS sometimes splits a gap into
// several delta events (after deleting events, at bar lines), which encode() writes as one, so `exact` says whether
// the bytes came back the same; the events (time, kind, values, order) and the length must always.
static bool same_events(const std::vector<proll::Event>& a, const std::vector<proll::Event>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].t != b[i].t || a[i].kind != b[i].kind || a[i].a != b[i].a || a[i].b != b[i].b || a[i].v14 != b[i].v14 || a[i].gate != b[i].gate || a[i].raw != b[i].raw) return false;
    return true;
}
static bool round_trip(const uint8_t* p, size_t n, std::string* why, bool* exact = nullptr) {
    std::vector<proll::Event> ev; uint32_t end = 0;
    if (!proll::decode(p, n, &ev, &end)) { *why = "no F2"; return false; }
    size_t len = 0;                                        // the stream up to and including its F2
    { std::vector<proll::Event> e2; uint32_t e = 0;
      for (len = 1; len <= n; ++len) if (proll::decode(p, len, &e2, &e)) break; }
    const auto out = proll::encode(ev, end);
    if (exact) *exact = out.size() == len && std::memcmp(out.data(), p, len) == 0;
    std::vector<proll::Event> back; uint32_t end2 = 0;
    if (!proll::decode(out.data(), out.size(), &back, &end2) || end2 != end || !same_events(ev, back)) { *why = "the events differ"; return false; }
    return true;
}

// Pattern files: YSFC container; every EPTN item's phrases (sizes at payload + 0x80, phrases from payload + 0x280).
// Only what is needed here: find "DPTN" and walk the EPTN entries the way r2p_parse.py does is long, so instead every
// phrase-looking block is found by its header (byte 0x0D = 0x1C, bytes 0x1A..0x1B = F0 00).
static void file_round_trips(const char* path) {
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    int n = 0, ok = 0, exact_n = 0;
    for (size_t o = 0; o + 0x80 <= d.size(); o += 0x80) {          // phrases start on 0x80 boundaries of the payload
        for (size_t s = o; s < o + 0x80 && s + 0x1C < d.size(); s += 0x10) {
            if (d[s + 0x0D] != 0x1C || d[s + 0x1A] != 0xF0 || d[s + 0x1B] != 0x00) continue;
            bool name = true;
            for (int i = 0; i < 12; ++i) name = name && d[s + i] >= 0x20 && d[s + i] < 0x7F;
            if (!name) continue;
            std::vector<proll::Event> ev; uint32_t end = 0;
            const size_t len = std::min<size_t>(d.size() - s - 0x1C, 0x40000);
            if (!proll::decode(d.data() + s + 0x1C, len, &ev, &end)) continue;
            std::string why;
            ++n;
            bool exact = false;
            if (round_trip(d.data() + s + 0x1C, len, &why, &exact)) { ++ok; exact_n += exact; }
            else check(false, std::string(path) + ": phrase at file offset " + std::to_string(s) + ": " + why);
            break;
        }
    }
    std::printf("%s: %d phrases, %d encode back to the same events (%d byte for byte)\n", path, n, ok, exact_n);
    check(n > 0, std::string(path) + ": phrases found");
}

// A model of the OS's memory: the block heap, its chain table, the working trailer and a stored copy.
struct Mem {
    std::map<uint32_t, uint8_t> m;
    uint8_t rd(uint32_t a) const { auto it = m.find(a); return it == m.end() ? 0 : it->second; }
    void wr(uint32_t a, uint8_t v) { m[a] = v; }
    void wr16(uint32_t a, uint16_t v) { wr(a, uint8_t(v >> 8)); wr(a + 1, uint8_t(v)); }
    uint16_t rd16(uint32_t a) const { return uint16_t((rd(a) << 8) | rd(a + 1)); }
};

static std::vector<uint8_t> phrase_bytes(const std::vector<uint8_t>& stream) {
    std::vector<uint8_t> b = {'T','e','s','t',' ','p','h','r','a','s','e',' ', 0x00, 0x1C, 0x40, 0, 0x7F, 0, 3, 3, 0, 0, 0x05, 0x00, 0x04, 0xB0, 0xF0, 0x00};
    b.insert(b.end(), stream.begin(), stream.end());
    return b;
}

int main(int argc, char** argv) {
    std::printf("codec\n");
    {
        // delta forms, the three note sizes, every controller kind, kept events, F2
        const std::vector<uint8_t> s = {0xFE, 0x00, 0x40, 0xFB, 0x0A, 0x40, 0xC5, 60, 100, 0x9F, 0xD1, 0x05, 62, 90, 0xA3, 0x40,
                                        0xE0, 0x00, 0x27, 0x38, 64, 1, 0xFD, 0x30, 0xFA, 64, 0x20, 0xFC, 0x01, 0x00, 0x00, 0x05,
                                        0xF3, 0x00, 0x00, 0x01, 0x02, 0x03, 0xF6, 0x43, 0x10, 0xF7, 0xF5, 0x2C, 0x0A, 0xF0, 0x81, 0xF2};
        std::vector<proll::Event> ev; uint32_t end = 0;
        check(proll::decode(s.data(), s.size(), &ev, &end), "decodes");
        int notes = 0, raw = 0; for (auto& e : ev) { notes += e.kind == proll::Event::Note; raw += e.kind == proll::Event::Raw; }
        check(notes == 3 && raw == 5, "3 notes, 5 kept events (program change, RPN, sysex, tempo, no-op)");
        check(end == 31 + (3 << 7) + 0x40 + 1, "length = the sum of the deltas: " + std::to_string(end));
        const proll::Event* n2 = nullptr; for (auto& e : ev) if (e.kind == proll::Event::Note && e.a == 62) n2 = &e;
        check(n2 && n2->t == 31 && n2->gate == (1u << 7 | 5) && n2->b == 90, "a 4-byte note: time, gate, velocity");
        const proll::Event* n3 = nullptr; for (auto& e : ev) if (e.kind == proll::Event::Note && e.a == 64) n3 = &e;
        check(n3 && n3->gate == ((0x27u << 7) | 0x38), "a 6-byte note's gate");
        std::string why;
        bool exact = false;
        check(round_trip(s.data(), s.size(), &why, &exact) && exact, "encodes back byte for byte " + why);
        // a long gap: several deltas
        std::vector<proll::Event> e2(1); e2[0].t = 10000; e2[0].kind = proll::Event::Cc; e2[0].a = 7; e2[0].b = 100;
        const auto o = proll::encode(e2, 20000);
        std::vector<proll::Event> back; uint32_t end2 = 0;
        check(proll::decode(o.data(), o.size(), &back, &end2) && back.size() == 1 && back[0].t == 10000 && end2 == 20000, "gaps over 4095 ticks");
    }
    for (int i = 1; i < argc; ++i) file_round_trips(argv[i]);

    std::printf("writing a phrase into the OS's memory (model)\n");
    {
        Mem mem;
        PianoRoll pr;
        pr.rd8 = [&](uint32_t a) { return mem.rd(a); };
        pr.wr8 = [&](uint32_t a, uint8_t v) { mem.wr(a, v); };
        pr.lcd_bits = nullptr;                                     // (no LCD: the page byte decides)
        uint64_t now = 0;
        pr.now_ = [&] { return now; };
        int exits = 0;
        pr.press_exit = [&] { ++exits; mem.wr(PianoRoll::kScreen, 0x03); };   // EXIT: back to the play page
        for (uint16_t b = 0; b < PianoRoll::kBlocks; ++b) mem.wr16(PianoRoll::kChain + 2u * b, 0xFEFE);
        // style 2, section B, track 5 plays user phrase 7 (two blocks at 0x100, 0x101)
        mem.wr(PianoRoll::kStyle, 2); mem.wr(PianoRoll::kSection, 1); mem.wr(PianoRoll::kTrack, 4); mem.wr(PianoRoll::kSongMode, 0);
        const uint32_t rec = PianoRoll::kTrailer + 0x258 + 0x42;
        mem.wr(rec + 2 + 4, 0xF8); mem.wr(rec + 0x12 + 4, 7);
        for (int i = 0; i < 256; ++i) mem.wr16(PianoRoll::kTrailer + 0x34 + 2 * i, 0xFEFE);
        const auto bytes = phrase_bytes({0xC5, 60, 100, 0xA7, 0x00, 0xA7, 0x00, 0xFB, 74, 10, 0xA7, 0x00, 0xA7, 0x00, 0xF2});
        for (size_t i = 0; i < bytes.size(); ++i) mem.wr(PianoRoll::kHeap + 0x100u * 0x80 + uint32_t(i), bytes[i]);
        mem.wr16(PianoRoll::kChain + 2 * 0x100, 0x101); mem.wr16(PianoRoll::kChain + 2 * 0x101, 0xFFFF);
        mem.wr16(PianoRoll::kTrailer + 0x34 + 2 * 7, 0x100);
        // the stored copy of style 2: a chain of 26 blocks from 0x200 with the same trailer bytes
        mem.wr16(PianoRoll::kStyleDir + 4 * 2, 0x200);
        for (uint16_t b = 0; b < 26; ++b) mem.wr16(PianoRoll::kChain + 2u * (0x200 + b), b < 25 ? 0x201 + b : 0xFFFF);
        for (uint32_t i = 0; i < 0xD00; ++i) mem.wr(PianoRoll::kHeap + 0x200u * 0x80 + i, mem.rd(PianoRoll::kTrailer + i));
        for (uint32_t i = 0; i < 0x30; ++i) { mem.wr(PianoRoll::kTrailer + i, uint8_t('A' + i % 26)); mem.wr(PianoRoll::kHeap + 0x200u * 0x80 + i, uint8_t('A' + i % 26)); }
        const unsigned free0 = pr.free_blocks();

        pr.enabled = true;
        mem.wr(PianoRoll::kScreen, 0x03);
        check(pr.poll(false).empty(), "nothing before EDIT");
        mem.wr(PianoRoll::kScreen, 0xC6);                          // EDIT: the Edit Change page
        const std::string m = pr.poll(false);
        check(m.find("\"open\":true") != std::string::npos && m.find("\"track\":4") != std::string::npos && m.find("\"phrase\":7") != std::string::npos,
              "EDIT opens it: track 5, phrase 8");
        check(m.find("[0,\"n\",60,100,5]") != std::string::npos && m.find("[1792,\"c\",74,10]") != std::string::npos && m.find("\"len\":3584") != std::string::npos,
              "the note, the CC, the length: " + m.substr(m.find("\"len\"")));
        // an edit while the OS is on its edit page: EXIT first, then written
        Json j;
        Json::parse("{\"t\":\"proll_edit\",\"key\":\"2.1.4.7\",\"ev\":[[0,\"n\",60,100,5],[480,\"n\",64,90,240],[1792,\"c\",74,99],[100,\"b\",8192]]}", &j);
        const std::string r1 = pr.apply(j);
        check(exits == 1, "EXIT pressed once");
        std::string r2 = r1.find("applied") != std::string::npos ? r1 : pr.poll(false);
        check(r2.find("\"applied\":true") != std::string::npos, "then written: " + r2.substr(0, 120));
        const uint16_t first = mem.rd16(PianoRoll::kTrailer + 0x34 + 2 * 7);
        check(first != 0x100 && first < PianoRoll::kBlocks, "the phrase table points at a new chain");
        check(mem.rd16(PianoRoll::kHeap + 0x200u * 0x80 + 0x34 + 2 * 7) == first, "and so does the stored copy of the pattern");
        check(mem.rd16(PianoRoll::kChain + 2 * 0x100) == 0x101, "the OS's old chain is left alone (its undo)");
        std::vector<uint8_t> chain = pr.read_chain(first);
        std::vector<proll::Event> ev; uint32_t end = 0;
        check(chain.size() > 0x1C && std::memcmp(chain.data(), bytes.data(), 0x1C) == 0, "the header is kept");
        check(proll::decode(chain.data() + 0x1C, chain.size() - 0x1C, &ev, &end) && end == 3584 && ev.size() == 4, "4 events, same length");
        // a second edit: the piano roll's own previous chain is freed
        Json::parse("{\"t\":\"proll_edit\",\"key\":\"2.1.4.7\",\"ev\":[[0,\"n\",60,100,5]]}", &j);
        const std::string r3 = pr.apply(j);
        const uint16_t first2 = mem.rd16(PianoRoll::kTrailer + 0x34 + 2 * 7);
        check(r3.find("applied") != std::string::npos && first2 != first && mem.rd16(PianoRoll::kChain + 2u * first) == 0xFEFE, "the previous chain made by the piano roll is freed");
        check(pr.free_blocks() == free0 - 1, "one block in use for the short phrase: " + std::to_string(free0 - pr.free_blocks()));
        // another track / a stale key: refused
        Json::parse("{\"t\":\"proll_edit\",\"key\":\"2.1.5.7\",\"ev\":[]}", &j);
        check(pr.apply(j).find("not applied") != std::string::npos, "an edit for another track is refused");
        // a preset cell: read only
        mem.wr(rec + 2 + 4, 0x20);
        const std::string ro = pr.poll(false);
        check(ro.find("\"readonly\":true") != std::string::npos, "a preset phrase is read only");
        // closing: no message until the next EDIT
        mem.wr(rec + 2 + 4, 0xF8);
        pr.close();
        check(pr.poll(false).find("\"open\":false") != std::string::npos, "closed");
        check(pr.poll(false).empty(), "and stays closed");
        pr.key(0x27, true);
        mem.wr(PianoRoll::kScreen, 0xC8);
        check(pr.poll(false).find("\"open\":true") != std::string::npos, "EDIT opens it again");

        std::printf("play head\n");
        auto setpos = [&](uint32_t t, uint16_t bar) { for (int i = 0; i < 4; ++i) mem.wr(PianoRoll::kSongPos + i, uint8_t(t >> (24 - 8 * i))); mem.wr16(PianoRoll::kBarInPattern, bar); };
        setpos(0xFFFFFFFFu, 0);
        std::string pm = pr.position(0.0);
        check(pm.find("\"tick\":-1") != std::string::npos && pm.find("\"play\":false") != std::string::npos, "at the top, stopped: " + pm);
        check(pr.position(0.0).empty(), "nothing new: no message");
        // playing at 120 BPM: 24 ticks per 1 M instructions (960 per second)
        uint32_t t = 0;
        for (int i = 0; i < 6; ++i) { now += 1000000; t += 24; setpos(t, 0); pm = pr.position(0.1); }
        check(pm.find("\"play\":true") != std::string::npos && pm.find("\"tick\":144") != std::string::npos, "playing: " + pm);
        const size_t r = pm.find("\"rate\":");
        const double rate = r == std::string::npos ? 0 : std::atof(pm.c_str() + r + 7);
        check(rate > 955 && rate < 965, "the measured rate is 960 ticks per second: " + std::to_string(rate));
        check(pm.find("\"delay\":0.100") != std::string::npos, "the emulator's audio delay goes with it");
        now += 1000000; t += 24; setpos(t, 3);
        check(pr.position(0.1).find("\"bar\":3") != std::string::npos, "the bar within the pattern");
        // stopped: one message, then quiet
        for (int i = 0; i < 6; ++i) { now += 1000000; pm = pr.position(0.1); if (!pm.empty()) break; }
        check(pm.find("\"play\":false") != std::string::npos, "STOP: play false once the position stops moving: " + pm);
        now += 1000000; check(pr.position(0.1).empty(), "then quiet");
        pr.close(); pr.poll(false);
        check(pr.position(0.0).empty(), "nothing while the window is closed");
    }
    std::printf("an edit while the track plays (model)\n");
    {
        Mem mem;
        PianoRoll pr;
        pr.rd8 = [&](uint32_t a) { return mem.rd(a); };
        pr.wr8 = [&](uint32_t a, uint8_t v) { mem.wr(a, v); };
        for (uint16_t b = 0; b < PianoRoll::kBlocks; ++b) mem.wr16(PianoRoll::kChain + 2u * b, 0xFEFE);
        for (unsigned c = 0; c < PianoRoll::kCursorCount; ++c) { mem.wr16(PianoRoll::kCursors + 8 * c, 0xFEFE); mem.wr16(PianoRoll::kCursors + 8 * c + 2, 0xFEFE); }
        mem.wr(PianoRoll::kStyle, 2); mem.wr(PianoRoll::kSection, 1); mem.wr(PianoRoll::kTrack, 4); mem.wr(PianoRoll::kSongMode, 0);
        const uint32_t rec = PianoRoll::kTrailer + 0x258 + 0x42;
        mem.wr(rec + 2 + 4, 0xF8); mem.wr(rec + 0x12 + 4, 7);
        for (int i = 0; i < 256; ++i) mem.wr16(PianoRoll::kTrailer + 0x34 + 2 * i, 0xFEFE);
        // the OS's phrase: a note at 0, 960 ticks, CC 74 = 10, 960 ticks, end (1920)
        const auto old = phrase_bytes({0xC5, 60, 100, 0xA7, 0x40, 0xFB, 74, 10, 0xA7, 0x40, 0xF2});
        for (size_t i = 0; i < old.size(); ++i) mem.wr(PianoRoll::kHeap + 0x100u * 0x80 + uint32_t(i), old[i]);
        mem.wr16(PianoRoll::kChain + 2 * 0x100, 0xFFFF);
        mem.wr16(PianoRoll::kTrailer + 0x34 + 2 * 7, 0x100);
        // track 5 plays it: it has played the note and read the first 960, and waits 500 more ticks (it is now at 460)
        const uint32_t e = PianoRoll::kCursors + 8 * (PianoRoll::kPlayCursor0 + 4), cd = PianoRoll::kCountdown + 2 * 4;
        auto cursor = [&](uint16_t f, uint16_t c, uint32_t a) { mem.wr16(e, f); mem.wr16(e + 2, c); mem.wr16(e + 4, uint16_t(a >> 16)); mem.wr16(e + 6, uint16_t(a)); };
        cursor(0x100, 0x100, PianoRoll::kHeap + 0x100u * 0x80 + 0x1C + 5);
        mem.wr16(cd, 500);
        // the sequencer's record of when that is due: 960 ticks into bar 2 (song tick 1920), sixteenth 8
        mem.wr16(PianoRoll::kBarLength, 1920);
        const uint32_t st = PianoRoll::kTrackTime + 12 * (PianoRoll::kPlayCursor0 + 4);
        mem.wr16(st, 960); mem.wr16(st + 6, 1920); mem.wr(st + 8, 8);
        // the new version: a CC at 600 (ahead of the track), the rest as before
        const auto nw = phrase_bytes({0xC5, 60, 100, 0xA4, 0x58, 0xFB, 74, 99, 0x82, 0xA2, 0x68, 0xFB, 74, 10, 0xA7, 0x40, 0xF2});
        std::string why;
        const PianoRoll::Where w = pr.where();
        check(pr.write_phrase(w, nw, &why), "written " + why);
        const uint16_t f1 = mem.rd16(PianoRoll::kTrailer + 0x34 + 2 * 7);
        const uint32_t a1 = (uint32_t(mem.rd16(e + 4)) << 16) | mem.rd16(e + 6);
        check(mem.rd16(e) == f1 && mem.rd16(e + 2) == f1, "the track's cursor moved to the new chain");
        check(a1 == PianoRoll::kHeap + 0x80u * f1 + 0x1C + 5 && mem.rd16(cd) == 140,
              "at the new CC (600), due in 140 ticks: offset " + std::to_string(int(a1 - PianoRoll::kHeap - 0x80u * f1)) + ", wait " + std::to_string(mem.rd16(cd)));
        check(pr.stats().retargeted == 1 && mem.rd16(PianoRoll::kChain + 2 * 0x100) == 0xFFFF, "the OS's own chain is kept (its undo copy)");
        check(mem.rd16(st) == 600 && mem.rd16(st + 6) == 1920 && mem.rd(st + 8) == 5,
              "the sequencer's due time moves with it (600 in the bar, sixteenth 5): " + std::to_string(mem.rd16(st)) + " " + std::to_string(mem.rd(st + 8)));
        // a second edit: the track moves again, and the first chain (the piano roll's) is freed once nothing reads it
        mem.wr16(cd, 100);                                        // (it is now at 500)
        PianoRoll::Where w2 = pr.where();
        const auto nw2 = phrase_bytes({0xC5, 60, 100, 0xA4, 0x58, 0xFB, 74, 50, 0x82, 0xA2, 0x68, 0xFB, 74, 10, 0xA7, 0x40, 0xF2});
        const uint32_t other = PianoRoll::kCursors + 8 * 40;      // another cursor still reads the first chain
        mem.wr16(other, f1); mem.wr16(other + 2, f1);
        check(pr.write_phrase(w2, nw2, &why), "second edit written");
        const uint16_t f2 = mem.rd16(PianoRoll::kTrailer + 0x34 + 2 * 7);
        check(mem.rd16(e) == f2 && mem.rd16(cd) == 100, "the track moved again (same place: the CC at 600, 100 ticks away)");
        check(mem.rd16(PianoRoll::kChain + 2u * f1) == 0xFFFF && pr.pending_free() >= 1, "the first chain stays while a cursor reads it");
        mem.wr16(other, 0xFEFE);                                  // that cursor is done (unused: its stale block does not count)
        pr.collect();
        check(mem.rd16(PianoRoll::kChain + 2u * f1) == 0xFEFE, "then it is freed");
        // a cursor that is not on an item boundary is left alone (not moved into the middle of an event)
        cursor(f2, f2, PianoRoll::kHeap + 0x80u * f2 + 0x1C + 1);
        const auto nw3 = phrase_bytes({0xC5, 60, 100, 0xA7, 0x40, 0xA7, 0x40, 0xF2});
        const uint64_t failed0 = pr.stats().retarget_failed;
        check(pr.write_phrase(pr.where(), nw3, &why) && pr.stats().retarget_failed > failed0 && mem.rd16(e) == f2 && mem.rd16(PianoRoll::kChain + 2u * f2) != 0xFEFE, "a cursor inside an event is not moved, and its chain is kept");
    }
    std::printf("a new phrase (no chain yet) and edits at the sequencer's tick (model)\n");
    {
        Mem mem;
        PianoRoll pr;
        uint64_t now = 1000;
        pr.now_ = [&] { return now; };
        pr.rd8 = [&](uint32_t a) { return mem.rd(a); };
        pr.wr8 = [&](uint32_t a, uint8_t v) { mem.wr(a, v); };
        pr.enabled = true;
        for (uint16_t b = 0; b < PianoRoll::kBlocks; ++b) mem.wr16(PianoRoll::kChain + 2u * b, 0xFEFE);
        for (unsigned c = 0; c < PianoRoll::kCursorCount; ++c) { mem.wr16(PianoRoll::kCursors + 8 * c, 0xFEFE); mem.wr16(PianoRoll::kCursors + 8 * c + 2, 0xFEFE); }
        mem.wr(PianoRoll::kStyle, 0); mem.wr(PianoRoll::kSection, 0); mem.wr(PianoRoll::kTrack, 15); mem.wr(PianoRoll::kSongMode, 0);
        mem.wr(PianoRoll::kScreen, 0xC6);                          // the OS's edit page (no LCD here: the title counts as shown)
        for (int i = 0; i < 256; ++i) mem.wr16(PianoRoll::kTrailer + 0x34 + 2 * i, 0xFEFE);
        const uint32_t rec = PianoRoll::kTrailer + 0x258;
        mem.wr(rec + 2 + 15, 0xF8); mem.wr(rec + 0x12 + 15, 20);  // track 16: phrase 20, which has no chain
        mem.wr16(PianoRoll::kNoPhraseMask, 0x8000);                // so the OS leaves track 16 out of play
        mem.wr16(PianoRoll::kBarLength, 1920);
        for (int i = 0; i < 4; ++i) mem.wr(PianoRoll::kSongPos + i, 0xFF);   // stopped at the top
        // the OS's working copy on its edit page: blank name, the header, then the deltas to 2 bars and F2
        std::vector<uint8_t> wc = {' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ',' ', 0x07, 0x1C, 0x40, 0, 0x03, 0x7F, 0, 0x03, 0x94, 0, 0, 0, 0x04, 0xB0, 0xF0, 0x00,
                                   0xBE, 0x00, 0xF2};
        for (size_t i = 0; i < wc.size(); ++i) mem.wr(PianoRoll::kHeap + 0x300u * 0x80 + uint32_t(i), wc[i]);
        mem.wr16(PianoRoll::kChain + 2 * 0x300, 0xFFFF);
        mem.wr16(PianoRoll::kCursors + 8 * 37, 0x300); mem.wr16(PianoRoll::kCursors + 8 * 37 + 2, 0x300);
        pr.key(0x27, true);
        const std::string m1 = pr.poll(true);
        check(m1.find("\"new\":true") != std::string::npos && m1.find("\"len\":3840") != std::string::npos && m1.find("readonly") == std::string::npos,
              "opens editable, empty, 2 bars long: " + m1.substr(0, 200));
        mem.wr(PianoRoll::kScreen, 0x30);                          // (the OS has left its edit page)
        Json j;
        Json::parse("{\"t\":\"proll_edit\",\"key\":\"0.0.15.20\",\"ev\":[[0,\"n\",60,100,240],[1920,\"n\",62,100,240]]}", &j);
        const std::string r = pr.apply(j);
        const uint16_t f = mem.rd16(PianoRoll::kTrailer + 0x34 + 2 * 20);
        check(r.find("\"applied\":true") != std::string::npos && f < PianoRoll::kBlocks && pr.stats().new_phrases == 1, "the first edit creates the phrase: " + r.substr(0, 160));
        check(mem.rd(PianoRoll::kHeap + 0x80u * f + 0x0D) == 0x1C && mem.rd(PianoRoll::kHeap + 0x80u * f + 0x18) == 0x04, "with the OS's header");
        const uint32_t e = PianoRoll::kCursors + 8 * (PianoRoll::kPlayCursor0 + 15);
        check(mem.rd16(PianoRoll::kNoPhraseMask) == 0 && mem.rd16(e) == f && mem.rd16(e + 6) == uint16_t(PianoRoll::kHeap + 0x80u * f + 0x1C) &&
              mem.rd16(PianoRoll::kCountdown + 30) == 0, "track 16 is let into play, at the phrase's start");
        // the pattern plays: an edit waits for the sequencer's next tick
        static const uint8_t code[] = {0x2F, 0xE6, 0x2F, 0xD6, 0x2F, 0xC6, 0x2F, 0xB6, 0x2F, 0xA6, 0x2F, 0x96, 0x2F, 0x86, 0x4F, 0x22, 0x4F, 0x12, 0xD4, 0x4E, 0xD9, 0x4E, 0xDE, 0x4F};
        for (size_t i = 0; i < sizeof code; ++i) mem.wr(PianoRoll::kSeqTick + uint32_t(i), code[i]);
        pr.on_tick();
        check(pr.sequencer_running(), "a tick: the sequencer runs");
        Json::parse("{\"t\":\"proll_edit\",\"key\":\"0.0.15.20\",\"ev\":[[0,\"n\",60,100,240]]}", &j);
        check(pr.apply(j).empty() && mem.rd16(PianoRoll::kTrailer + 0x34 + 2 * 20) == f && pr.stats().deferred == 1, "an edit while it plays waits");
        now += 80000; pr.on_tick();
        const uint16_t f2 = mem.rd16(PianoRoll::kTrailer + 0x34 + 2 * 20);
        const std::string r2 = pr.poll(false);
        check(f2 != f && r2.find("\"applied\":true") != std::string::npos, "and is written at the next tick, the reply sent by the next poll");
        now += 5000000;                                            // no tick for 125 ms: stopped
        check(!pr.sequencer_running(), "no ticks: not running");
        Json::parse("{\"t\":\"proll_edit\",\"key\":\"0.0.15.20\",\"ev\":[]}", &j);
        check(pr.apply(j).find("\"applied\":true") != std::string::npos, "then an edit is written at once");
        mem.wr(PianoRoll::kSeqTick, 0x00);                         // another OS version: the hook is not trusted
        PianoRoll pr2; pr2.rd8 = pr.rd8; pr2.wr8 = pr.wr8; pr2.now_ = pr.now_;
        pr2.on_tick();
        check(!pr2.sequencer_running(), "other code at the tick address: edits are not held back");
    }
    std::printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
