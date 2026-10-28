#include "rs7000lcd/knob_sync.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace rs7000lcd {

namespace {
constexpr uint32_t kTrackBlock = 0x8C520C00, kTrackStride = 0x52;    // voice / mixer parameters of a track
constexpr uint32_t kSeqBlock = 0x8C527300, kSeqStride = 0x5C;        // sequence play FX of a track
int sgn8(uint8_t v) { return int(int8_t(v)); }
int rnd(double x) { return int(std::lround(x)); }
}  // namespace

unsigned KnobSync::track() const {
    unsigned mode = rd_(0x8C52652A);              // the OS's "current track" routine, RAM 0x8C0D608C
    if (mode == 3) mode = rd_(0x8C52652B);
    return mode == 0 ? rd_(0x8C527B0E) : rd_(0x8C527B0C);
}

KnobSync::Param KnobSync::param(unsigned slot) const {
    const unsigned t = track();
    if (t >= 16) return {};                       // song-mode tracks: not mapped
    const uint32_t T = kTrackBlock + kTrackStride * t, S = kSeqBlock + kSeqStride * t;
    const unsigned sel = select_mode(), afp = afp_mode();
    const uint32_t eg = afp == 2 ? 0x3F : afp == 3 ? 0x44 : 0x3B;     // AMP / FILTER / PITCH envelope: A D S R
    switch (slot) {
    case 1: return {Kind::DryVari, T + 0x10};
    case 2: return {Kind::Plain, T + 0x03};       // track volume
    case 5: return {Kind::Plain, T + 0x49};       // cutoff
    case 13: return {Kind::Plain, T + 0x4A};      // resonance
    case 21: return {Kind::Plain, T + 0x4D};      // filter EG depth
    case 9: return {Kind::Plain, T + 0x11};       // delay / chorus send
    case 17: return {Kind::Plain, T + 0x12};      // reverb send
    case 10: return {Kind::Plain, T + 0x16};      // LFO speed
    case 20: return {Kind::Plain, T + 0x34};      // portamento time
    case 12: return {Kind::PitchBend, T + 0x38};
    case 3: return {Kind::Plain, T + eg + 0};     // EG attack
    case 11: return {Kind::Plain, T + eg + 1};    // EG decay
    case 19: return {Kind::Plain, T + eg + 2};    // EG sustain
    case 4: return {Kind::Plain, T + eg + 3};     // EG release
    case 18: return {Kind::Plain, T + (afp == 2 ? 0x19 : afp == 3 ? 0x18 : 0x1A)};   // LFO depth (amp / filter / pitch)
    case 0: return sel == 2 ? Param{Kind::Gate, S + 0x04} : Param{Kind::Beat, S + 0x06};
    case 8: return sel == 2 ? Param{Kind::Plain, S + 0x10} : Param{Kind::Clock, S + 0x07};   // MIDI delay / clock shift
    case 16: return sel == 2 ? Param{Kind::Velo, S + 0x05} : Param{Kind::Swing, S + 0x08};
    default: return {};                           // MASTER EFFECT knobs (global, ranges depend on the effect), 15, 23
    }
}

int KnobSync::stored_value(const Param& p) const {
    switch (p.kind) {
    case Kind::DryVari: {                         // first half of the knob raises VARI (+0) to 127, the second lowers DRY (+3)
        const int vari = rd_(p.addr), dry = rd_(p.addr + 3);
        return dry >= 127 ? vari / 2 : 64 + (127 - dry) / 2;
    }
    case Kind::PitchBend: return ((rd_(p.addr) << 8) | rd_(p.addr + 1)) >> 7;   // 14-bit word, centre 0x2000
    case Kind::Clock: case Kind::Swing: case Kind::Velo: return sgn8(rd_(p.addr));
    default: return rd_(p.addr);
    }
}

int KnobSync::inverse(Kind k, int x) const {
    int v;
    switch (k) {
    case Kind::Beat: v = rnd(x * 12.7); break;
    case Kind::Gate: v = rnd(x * 64.0 / 100.0); break;
    case Kind::Clock: v = 64 + rnd(x / 1.5); break;
    case Kind::Swing: v = 64 + rnd(x * 64.0 / 120.0); break;
    case Kind::Velo: v = 64 + rnd(x / 2.0); break;
    default: v = x; break;
    }
    return std::clamp(v, 0, 127);
}

int KnobSync::target_raw(unsigned slot) const {
    const Param p = param(slot);
    if (p.kind == Kind::None) return -1;
    const Kind k = (p.kind == Kind::DryVari || p.kind == Kind::PitchBend) ? Kind::Plain : p.kind;
    const int v7 = inverse(k, stored_value(p));
    return v7 >= 127 ? 255 : v7 * 2;
}

// Only the knob as drawn moves.  The emulated potentiometer and the OS's scan bytes keep the position the knob was last
// turned to, as on the unit, where a knob stays put when its parameter changes.  Moving the potentiometer (and patching
// the scan's copies so the OS would see no turn) raced the OS's scan: now and then it caught the old and the new reading
// a few counts apart, took that for a turn, and a knob turn makes the OS stop playing the track's recorded controller
// (owner's BLACK_RA, track 9: its CC 74 sweep stopped one or two bars after PLAY whenever track 9 was selected).  When
// the knob is next turned, the page sends its new position from where it is drawn, and the OS takes it as a turn.
void KnobSync::move(unsigned slot, uint8_t raw) {
    shown_[slot] = raw;
    ++stats_.resyncs;
}

int KnobSync::shown(unsigned slot) const {
    if (slot >= kSlots) return 0;
    return shown_[slot] >= 0 ? shown_[slot] : pot_(slot);
}

std::vector<unsigned> KnobSync::step(uint64_t insn) {
    std::vector<unsigned> moved;
    ++stats_.steps;
    // not before the OS has set up its knob modes (during boot the RAM is not the OS's yet)
    const unsigned sel = select_mode(), afp = afp_mode();
    if (sel < 1 || sel > 2 || afp < 1 || afp > 3) return moved;
    if (!primed_) { seen_.fill(-1); shown_.fill(-1); last_addr_.fill(0); primed_ = true; }
    for (unsigned s = 0; s < kSlots; ++s) {
        const int now = pot_(s);
        if (seen_[s] >= 0 && now != seen_[s]) { hold_until_[s] = insn + holdoff_insns; shown_[s] = -1; }   // turned (user / --pot)
        seen_[s] = now;
        const Param p = param(s);
        if (p.kind == Kind::None) { last_addr_[s] = 0; continue; }
        const int value = stored_value(p);
        // Move a knob only when what it shows has changed under it: another parameter (track or knob mode) or another
        // value (pattern loaded, MIDI, an edit page).  A knob the user is turning only follows its own value.
        if (insn < hold_until_[s]) {
            if (last_addr_[s] == p.addr && last_kind_[s] == p.kind) { last_value_[s] = value; continue; }
            // The knob now stands for another parameter (track or knob mode changed while it was being turned, e.g. a
            // control surface that switches AMP/FILTER/PITCH right after a turn): show that one, the hold was for the
            // parameter that was turned.
            hold_until_[s] = 0;
        }
        const bool changed = last_addr_[s] != p.addr || last_kind_[s] != p.kind || last_value_[s] != value;
        last_addr_[s] = p.addr; last_kind_[s] = p.kind; last_value_[s] = value;
        if (!changed) continue;
        const int raw = target_raw(s);
        if (raw < 0 || raw == shown(s)) continue;
        move(s, uint8_t(raw));
        moved.push_back(s);
    }
    return moved;
}

}  // namespace rs7000lcd
