// MidiPickup: soft takeover ("pickup") for incoming MIDI control changes that address a knob parameter.
//
// The RS7000 OS answers the same control change each knob sends (README_MIDI.md; MIDI channel n = track n with the
// default settings).  An external controller whose knob is not where the parameter is would make the value jump.
// With pickup on, such a CC is held back until the controller's value reaches the parameter's current value (or
// crosses it between two messages); from then on it passes, and the parameter (and the emulated knob, via KnobSync)
// follows the controller.  When the parameter changes by other means (the knob turned on the page, another pattern),
// that CC has to be picked up again.
//
// Everything else (notes, other CCs, pitch bend, program change, SysEx, real-time bytes) passes unchanged.  The
// output is the same messages with running status written out.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace rs7000lcd {

class MidiPickup {
public:
    using Read8 = std::function<uint8_t(uint32_t addr)>;   // SH-3 address (0x8C......)
    explicit MidiPickup(Read8 rd) : rd_(std::move(rd)) {}

    // Turning pickup on (again) forgets what was picked up: every knob CC has to reach its parameter first.
    void set_enabled(bool on);
    bool enabled() const { return enabled_; }

    // Bytes on their way to MIDI IN at CPU instruction count `insn`; returns the bytes to deliver.  Off: unchanged.
    std::vector<uint8_t> filter(const std::vector<uint8_t>& in, uint64_t insn);

    // The parameter's current value as a 0..127 CC value for this channel (0..15) and controller, or -1 if that CC
    // is not a knob parameter.
    int current(unsigned channel, unsigned cc) const;

    uint64_t settle_insns = 4'000'000;   // after passing a CC, give the OS this long (0.1 s) to store it

    struct Stats { uint64_t passed = 0, held = 0, pickups = 0; };
    const Stats& stats() const { return stats_; }

    // The controllers the knobs send and answer (track voice block offset; 0x10 = DRY/VARI, decoded specially).
    struct Map { uint8_t cc, offset; };
    static const std::array<Map, 20>& knob_ccs();

private:
    void message(std::vector<uint8_t>& out, uint64_t insn);
    struct State { bool picked = false; int last_in = -1; int expect = -1; uint64_t passed_at = 0; };

    Read8 rd_;
    bool enabled_ = false;
    std::array<std::array<State, 128>, 16> st_{};
    std::vector<uint8_t> msg_;            // message being collected (status first)
    unsigned need_ = 0;                   // data bytes still missing
    uint8_t running_ = 0;
    bool sysex_ = false;
    Stats stats_;
};

}  // namespace rs7000lcd
