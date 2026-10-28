// Piano roll: the phrase of the current pattern track, read from and written to the OS's memory (docs/PIANO_ROLL.md).
//
// What the OS (V1.22) keeps where, all [I] (read off the firmware and checked in RAM dumps):
//   * pattern memory is a heap of 128-byte blocks at 0x8C400000; block n = 0x8C400000 + n x 0x80, and the u16 at
//     0x8C50CC50 + 2n is the next block of its chain (0xFFFF = last, 0xFEFE = free).  "slb_GetFcbMemAdrs" at flash
//     0x9C066 is the address rule.
//   * the current pattern's trailer is kept at 0x8C526C8A (the same 0xD00 bytes as in an .R2P file): +0x34 is the
//     table of the 256 user phrases (first block of each chain, 0xFEFE = unused), +0x258 + section x 0x42 the section
//     records (+2 + track: cell kind, 0xF8 = user phrase; +0x12 + track: phrase number).  The stored copy of every
//     style's trailer is a chain whose first block is the u16 at 0x8C525C58 + 4 x style.
//   * current style 0x8C527B09, section 0x8C527B0A, track 0x8C527B0E (pattern mode: 0x8C52652A = 0).
//   * the phrase edit pages: 0x8C507803 = 0xC6 (Edit Change), 0xC7 (Insert) or 0xC8 (View Filter), and the LCD's
//     title shows EDIT (0xC6 is also the pattern play page after power-on).
//   * a phrase: 28-byte header, then the event stream (the .R2P grammar, 480 ticks per quarter note) up to F2.
// The OS edits a copy of the phrase and writes it to a new chain when its edit page is left; the piano roll does the
// same: an edit is written to a new chain, the phrase table (working and stored copy) is pointed at it, and the
// previous chain is freed if the piano roll had made it.  If the OS was in its own edit page, its copy would replace
// the piano roll's version when that page is left, so the piano roll's latest version is written again then.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "rs7000lcd/panel_bridge.hpp"     // Json

namespace rs7000lcd {


namespace proll {

// One event of a phrase.  Shown kinds: note, cc, pitch bend, channel and polyphonic aftertouch; everything else
// (program change, RPN/NRPN, system exclusive, tempo, no-op bytes) is kept as raw bytes and written back unchanged.
struct Event {
    enum Kind : uint8_t { Note, Cc, Bend, ChanAt, PolyAt, Raw };
    uint32_t t = 0;
    Kind kind = Raw;
    uint8_t a = 0, b = 0;            // note / cc number / poly note, velocity / value (bend: 14-bit in v14)
    uint16_t v14 = 0;
    uint32_t gate = 0;
    std::vector<uint8_t> raw;        // Raw: the bytes as stored
};

// Decode the event stream (bytes after the 28-byte header).  Returns false if it has no F2 inside `n` bytes.
// `end` = the tick of the F2 (the phrase length).
bool decode(const uint8_t* p, size_t n, std::vector<Event>* out, uint32_t* end);
// Encode events (any order; sorted by time, kept stable) followed by the delta to `end` and F2.  Gaps are split at
// bar lines when `bar` is given (the OS does that in some phrases, not all; 0 = never: gaps become one delta).
std::vector<uint8_t> encode(std::vector<Event> ev, uint32_t end, uint32_t bar = 0);

}  // namespace proll

class PianoRoll {
public:
    // Memory access (the CPU's view: virtual addresses).
    std::function<uint8_t(uint32_t)> rd8;
    std::function<void(uint32_t, uint8_t)> wr8;
    std::function<std::vector<uint8_t>()> lcd_bits;        // the LCD, 240 x 64, 1 = dark (finds the EDIT title)

    bool enabled = false;
    // Look at the OS: returns a message for the page ({"t":"proll",...}) when what it shows has changed (or `force`),
    // else "".  Also writes the piano roll's version again after the OS has replaced it (see above).
    std::string poll(bool force);
    // {"t":"proll_edit","key":K,"ev":[...]} from the page: write the phrase.  Returns the reply for the page ("" if
    // the edit waits for the OS to leave its edit page; poll() then sends the reply).
    std::string apply(const Json& msg);
    void close();                                          // the user closed the window: it opens with the next EDIT
    // The play head (docs/PIANO_ROLL.md "Play head"): while the window shows a phrase, {"t":"proll_pos","tick":T,
    // "bar":B,"play":P,"rate":R,"delay":D} when the sequencer's position or its play state has changed (or `force`),
    // else "".  T = ticks from the top (-1 = at the top, before the first tick), B = the bar within the pattern,
    // R = ticks per second while playing (measured), D = seconds of sound queued in the emulator (--audio): the page
    // draws the line where the sound being heard is.
    std::string position(double audio_delay_s, bool force = false);
    void key(unsigned code, bool down) { if (code == 0x27 && down) edit_pressed_ = now_(); }   // panel keys (EDIT = 0x27)
    std::function<void()> press_exit;                      // press EXIT once (the harness's key queue)
    // The sequencer's per-tick routine in pattern mode (OS V1.22: 0x8C0E09D8) is about to run: the previous
    // tick is complete and nothing of the sequencer is half-done.  Edits made while the pattern plays wait for this
    // moment (docs/PIANO_ROLL.md "While it plays": an edit applied in the middle of a tick could be overwritten by the
    // sequencer's own copy of a cursor or countdown, and the track then played out of time until RETURN TO ZERO).
    // The harness calls it from a native hook at kSeqTick; it checks the code there first.
    void on_tick();
    static constexpr uint32_t kSeqTick = 0x8C0E09D8u;
    bool sequencer_running() const { return tick_ok_ && now_() - last_tick_ < 4000000ull; }   // a tick in the last 100 ms
    std::function<uint64_t()> now_ = [] { return uint64_t(0); };   // instruction count

    struct Stats { uint64_t polls = 0, sent = 0, edits = 0, rewrites = 0, rejected = 0, blocks_alloc = 0, blocks_freed = 0, retargeted = 0, retarget_failed = 0, deferred = 0, new_phrases = 0; };
    const Stats& stats() const { return stats_; }

    // RAM layout (OS V1.22)
    static constexpr uint32_t kHeap = 0x8C400000u, kChain = 0x8C50CC50u, kBlocks = 0x2000;
    static constexpr uint32_t kTrailer = 0x8C526C8Au, kStyleDir = 0x8C525C58u;
    static constexpr uint32_t kStyle = 0x8C527B09u, kSection = 0x8C527B0Au, kTrack = 0x8C527B0Eu, kSongMode = 0x8C52652Au;
    static constexpr uint32_t kPage = 0x8C507801u, kScreen = 0x8C507803u;
    static constexpr uint32_t kSongPos = 0x8C527B84u, kBarInPattern = 0x8C527B88u;   // 32-bit / 16-bit, big-endian
    static constexpr uint32_t kInBar = 0x8C527B8Eu, kBarLength = 0x8C524DDAu;          // u16: ticks into the bar / per bar
    // The sequencer's stream cursors (docs/PIANO_ROLL.md "While it plays"): 8-byte entries {u16 first block, u16
    // current block, u32 read address}; track t (0..15) of the playing section reads with entry 16 + t and waits
    // the u16 countdown at kCountdown + 2t (ticks) before it reads on from the address.
    static constexpr uint32_t kCursors = 0x8C50CA28u, kCountdown = 0x8C524D30u;
    static constexpr unsigned kCursorCount = 69, kPlayCursor0 = 16;
    // u16: bit t set = track t is left out of play (no phrase when the section was set up); read by the countdown
    // routine 0x8C0E1508 with the bit table at flash 0x8038B7B4 (1 << t).
    static constexpr uint32_t kNoPhraseMask = 0x8C5256EEu;
    // 12 bytes per cursor at kTrackTime + 12 x cursor: u16 +0 = the time in the bar of the event the countdown runs
    // to, u16 +6 = the song tick of that bar's start, u8 +8 = its sixteenth in the bar (the delta reader 0x8C0DEB5C
    // computes the next countdown from these, not from the countdown alone).
    static constexpr uint32_t kTrackTime = 0x8C5256F4u;

    // public for tests
    // phrase: user phrase number, -1 = none, -2 = a preset phrase (preset = its index in the style ROM's table, or -1
    // when the ROM is not there; preset_addr = where its bytes are)
    struct Where { bool edit = false; int style = 0, section = 0, track = 0, phrase = -1; uint16_t first = 0xFEFE; bool user = false;
                   int preset = -1; uint32_t preset_addr = 0; };
    Where where();
    std::vector<uint8_t> read_chain(uint16_t first, size_t max_bytes = 0x40000);
    // A preset phrase from the style/data ROM (IC93 at CS0 + 0x400000): the u16 table at 0x430100 gives the first
    // index of each phrase kind (the track's kind byte), the u32 table at 0x430300 the address of each of the 6001
    // phrases (the same 28-byte header and event stream as a user phrase).
    static constexpr uint32_t kPresetFirst = 0xA0430100u, kPresetAddr = 0xA0430300u, kPresets = 6001;
    std::vector<uint8_t> read_preset(uint32_t addr, size_t max_bytes = 0x10000);
    bool write_phrase(const Where& w, const std::vector<uint8_t>& bytes, std::string* why);
    // A track playing the chain at `old_first` (bytes `old_bytes`) is moved to the same musical time in the chain at
    // `new_first` (`new_bytes`): the new events ahead of it play on this pass.  Returns how many tracks were moved.
    unsigned retarget(uint16_t old_first, const std::vector<uint8_t>& old_bytes, uint16_t new_first, const std::vector<uint8_t>& new_bytes);
    // Free the replaced chains that no cursor reads any more (called by poll()).  Returns how many were freed.
    unsigned collect();
    size_t pending_free() const { return pending_.size(); }
    unsigned free_blocks();
    bool edit_title();

private:
    uint16_t next(uint16_t blk);
    void set_next(uint16_t blk, uint16_t v);
    std::string key_of(const Where& w) const;
    std::string message(const Where& w, bool applied, const std::string& error);

    std::string last_key_;
    std::vector<uint8_t> last_bytes_;
    bool last_edit_ = false;
    uint32_t rev_ = 0;
    std::string apply_now(const Json& msg);
    std::string apply_or_defer(const Json& msg);          // now, or at the next sequencer tick if the pattern plays
    // An edit waiting for the next tick, and the reply to send once it is done.
    struct Deferred { bool active = false; Json msg; std::string reply; bool reply_ready = false; };
    Deferred deferred_;
    uint64_t last_tick_ = 0;
    bool tick_ok_ = false, tick_checked_ = false;
    // A phrase number with no chain yet (phrase table entry 0xFEFE: a new phrase chosen for the track): the OS's own
    // working copy while its edit page is open gives the header and the length (header + delta to the end + F2),
    // kept per track key so the first edit can create the phrase from it.
    std::string empty_key_;
    std::vector<uint8_t> empty_tpl_;
    bool find_empty_template(const Where& w);
    // A track whose phrase was just created (it had none, so the OS left it out of play: bit t of kNoPhraseMask set,
    // cursor unused) is let in, its cursor at the place in the new phrase that matches the time of the other tracks.
    void start_track(unsigned tr, uint16_t first, const std::vector<uint8_t>& bytes);
    void set_track_time(unsigned cursor, int64_t in_bar, int64_t bar_start);
    bool session_ = false, was_open_ = false, last_sent_edit_ = false;
    uint64_t edit_pressed_ = ~uint64_t(0);
    struct Queued { bool active = false; std::string key; int exits = 0; uint64_t last = 0; Json msg; };
    Queued queued_;
    uint16_t cursor_ = 1;             // where the next search for free blocks starts
    std::vector<uint16_t> ours_;      // first blocks of chains this class allocated and that are in use
    // chains this class replaced, kept until no cursor reads them (freeing them under a playing track hung it)
    struct Pending { uint16_t old_first; std::vector<uint8_t> old_bytes; uint32_t table; bool ours; };
    std::vector<Pending> pending_;
    std::vector<uint16_t> chain_blocks(uint16_t first);
    Stats stats_;
    struct Pos { bool valid = false, playing = false; uint32_t tick = 0; uint64_t insn = 0, change_insn = 0; uint32_t change_tick = 0; double rate = 0; } pos_;
};

}  // namespace rs7000lcd
