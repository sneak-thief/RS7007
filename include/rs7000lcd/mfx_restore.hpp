// MfxRestore: puts the four MASTER EFFECT knobs back where the front end last left them (docs/MASTER_EFFECT_RESTORE.md).
//
// The page (localStorage) and the panel window (rs7000_panel.ini) remember the knobs and the effect type selector.  The
// OS keeps neither across a restart, and it only applies a knob when the knob is turned:
//   * a position that is already there when its knob scan starts (before 20 M instructions) is taken as the starting
//     point and not applied, so the effect parameter keeps its default; at power-on the effect type's defaults are
//     loaded at 40..45 M instructions, after the scan has started, so nothing is turned before 60 M;
//   * choosing an effect type with the selector loads that type's own defaults into the four parameters
//     (0x8C507F69 / 6B / 6D / 6F), whatever the knobs say.
// So the front end sets the selector at once and asks for each knob with request(); a while later (after the selector
// change has been taken, and never before the scan has started) step() turns the knob: first a short way off its
// target, then onto it.  Both moves are big enough for the OS to count as a turn (4 or more counts and a new 7-bit
// value), so the parameter ends at the knob's value even when the potentiometer was already there.
//
// A request that matches a knob this run has already set (restored, or turned by the user) is ignored, so a page that
// reconnects to a running emulator does not nudge anything.  A user turn while a restore is pending wins.
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

namespace rs7000lcd {

class MfxRestore {
public:
    static constexpr unsigned kSlots[4] = {6, 14, 22, 7};                 // MASTER EFFECT 1..4
    static bool is_mfx_slot(unsigned s) { for (unsigned k : kSlots) if (k == s) return true; return false; }

    using PotGet = std::function<uint8_t(unsigned slot)>;
    using PotSet = std::function<void(unsigned slot, uint8_t v)>;
    MfxRestore(PotGet get, PotSet set) : get_(std::move(get)), set_(std::move(set)) {}

    // Not before 60 M instructions: the knob scan has its starting readings by 20 M, but with the selector set at power-on
    // the OS loads the effect type's defaults at 40..45 M and overwrites earlier turns.
    uint64_t earliest = 60'000'000;
    uint64_t delay = 6'000'000;         // after a request: the selector change in the same message is taken first
    uint64_t hold = 3'000'000;          // time at the nudge position (the scan sees it several times)
    uint8_t nudge_by = 32;

    // A knob position from the front end (slot 6 / 14 / 22 / 7; others are ignored).
    void request(unsigned slot, uint8_t v, uint64_t now) {
        Knob* k = find(slot);
        if (!k) return;
        if (k->applied && get_(slot) == v) return;
        k->state = Pending; k->target = v; k->due = now + delay < earliest ? earliest : now + delay; k->before = get_(slot);
    }

    // Call often (every 1 M instructions).  Returns the slots it moved, for logging.
    std::vector<unsigned> step(uint64_t now) {
        std::vector<unsigned> moved;
        for (Knob& k : knobs_) {
            if (k.state == Idle || now < k.due) continue;
            if (k.state == Pending) {
                if (get_(k.slot) != k.before) { k.state = Idle; k.applied = true; continue; }   // the user turned it meanwhile
                k.nudge = k.target >= 128 ? uint8_t(k.target - nudge_by) : uint8_t(k.target + nudge_by);
                set_(k.slot, k.nudge); k.state = Nudged; k.due = now + hold;
            } else {                                                                            // Nudged
                if (get_(k.slot) != k.nudge) { k.state = Idle; k.applied = true; continue; }
                set_(k.slot, k.target); k.state = Idle; k.applied = true; ++restored_;
            }
            moved.push_back(k.slot);
        }
        return moved;
    }

    // The user turned a knob (any slot): a pending restore of it is dropped.
    void turned(unsigned slot) { if (Knob* k = find(slot)) { k->state = Idle; k->applied = true; } }

    bool busy() const { for (const Knob& k : knobs_) if (k.state != Idle) return true; return false; }
    unsigned restored() const { return restored_; }

private:
    enum State { Idle, Pending, Nudged };
    struct Knob { unsigned slot; State state = Idle; uint8_t target = 0, nudge = 0, before = 0; uint64_t due = 0; bool applied = false; };
    Knob* find(unsigned slot) { for (Knob& k : knobs_) if (k.slot == slot) return &k; return nullptr; }
    PotGet get_;
    PotSet set_;
    Knob knobs_[4] = {{6}, {14}, {22}, {7}};
    unsigned restored_ = 0;
};

}  // namespace rs7000lcd
