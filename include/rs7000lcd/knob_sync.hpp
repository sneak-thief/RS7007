// KnobSync: keeps the emulated knobs (and the page's drawing of them) at the values the OS holds for the current track
// and knob mode.  The RS7000's knobs are plain potentiometers, so the OS keeps its own copy of every knob parameter
// per track; when the track or the knob mode changes, the physical knobs no longer show those values.  In the emulator
// the knobs can be moved, so KnobSync reads the OS's parameters and sets each knob to match (the page then redraws it).
//
// What it relies on (RS7000 OS, all [I], read off the firmware and measured by sweeping each knob, see
// docs/KNOB_SYNC.md):
//   * current track: 0x8C527B0E (0 = track 1) in pattern mode (mode byte 0x8C52652A = 0), else 0x8C527B0C;
//   * knob modes: SEQUENCE PLAY FX select 0x8C507ED6 (1 / 2), AMP / FILTER / PITCH 0x8C507ED9 (1 / 2 / 3);
//   * per-track voice block 0x8C520C00 + 0x52 x track, sequence-FX block 0x8C527300 + 0x5C x track;
//   * the knob scan: raw readings at 0x8C5046FA + slot, two samples at 0x8C50472D / 0x8C504745 + slot, the last
//     reported reading at 0x8C50475D + slot.  A slot is reported (and its parameter written) only when the samples move
//     4 or more counts away from the last reported one, so writing all four with the new position moves the knob
//     without the OS seeing a turn.
// A knob moves only when the parameter it shows changes under it (another track or knob mode, a pattern load); a knob
// the user (or --pot) is turning follows its own value and is never pulled back.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace rs7000lcd {

class KnobSync {
public:
    using Read8 = std::function<uint8_t(uint32_t addr)>;          // SH-3 address (0x8C......)
    using PotGet = std::function<uint8_t(unsigned slot)>;

    KnobSync(Read8 rd, PotGet pot) : rd_(std::move(rd)), pot_(std::move(pot)) { shown_.fill(-1); }

    // Call regularly with the CPU's instruction count.  Returns the slots whose drawn position changed (to tell the
    // page; the position is shown(slot)).  The potentiometer itself is never moved: see move() in knob_sync.cpp.
    std::vector<unsigned> step(uint64_t insn);
    // Where the knob is drawn (raw 0..255): the OS's value after a sync, else the potentiometer's position.
    int shown(unsigned slot) const;

    // The knob position (raw 0..255) the OS's value for `slot` corresponds to, or -1 for a slot that is not synced.
    int target_raw(unsigned slot) const;

    unsigned track() const;                       // 0..15 (or the song-mode index)
    unsigned select_mode() const { return rd_(0x8C507ED6); }
    unsigned afp_mode() const { return rd_(0x8C507ED9); }

    uint64_t holdoff_insns = 12'000'000;          // after a turn, leave the knob alone this long (0.3 s of CPU time)
    struct Stats { uint64_t resyncs = 0, steps = 0; };
    const Stats& stats() const { return stats_; }

    static constexpr unsigned kSlots = 24;

private:
    enum class Kind { None, Plain, DryVari, PitchBend, Beat, Gate, Clock, Swing, Velo };
    struct Param { Kind kind = Kind::None; uint32_t addr = 0; };
    Param param(unsigned slot) const;
    int stored_value(const Param& p) const;       // the OS's value (signed where the OS stores it signed)
    int inverse(Kind k, int value) const;         // stored value -> 7-bit knob value (the OS's curve, measured)
    void move(unsigned slot, uint8_t raw);

    Read8 rd_; PotGet pot_;
    std::array<int, kSlots> seen_{};              // pot value last seen (-1 = unknown)
    std::array<int, kSlots> shown_{};             // drawn position after a sync (-1 = the pot's own position)
    std::array<uint64_t, kSlots> hold_until_{};
    std::array<uint32_t, kSlots> last_addr_{};    // parameter (address and kind) and value the knob was last set for
    std::array<Kind, kSlots> last_kind_{};
    std::array<int, kSlots> last_value_{};
    bool primed_ = false;
    Stats stats_;
};

}  // namespace rs7000lcd
