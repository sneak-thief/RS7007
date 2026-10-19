// LedBeatSync: keeps the OS's sixteenth-note display countdown in step with its beat countdown, so the BPM LEDs in
// bar / beat mode change with the bar, as on the unit (docs/LED_DISPLAY.md).
//
// The OS's clock-pulse handler (24 pulses per quarter note, RAM 0x8C0DD3C4 in V1.22) counts down, among others:
//   * 0x8C524DAC: pulses to the next beat, reset by PLAY; when it goes below 0 the beat length (0x8C524DE0, 24 in
//     x/4; the bar length is 0x8C524DD6) is added;
//   * 0x8C524DB0: pulses to the next sixteenth; reloaded with +6, and only then does it set the flag that rewrites the
//     LED digits (0x8C5068A5).  Nothing resets it (PLAY neither), so its phase against the bar is whatever the free-
//     running clock had when PLAY was pressed: in the emulator the LED digits came 0 to 5 pulses (up to about 110 ms at
//     120 BPM) after the bar, depending on that moment.  The owner's RS7000 shows no lag.
// step() sets the sixteenth countdown to the beat countdown modulo 6 whenever they disagree; both count the same
// pulses, so they then stay in step.  Only for beat lengths that are a whole number of sixteenths.
#pragma once
#include <cstdint>
#include <functional>

namespace rs7000lcd {

class LedBeatSync {
public:
    static constexpr uint32_t kBeatLeft = 0x8C524DACu, kBeatLength = 0x8C524DE0u, kSixteenthLeft = 0x8C524DB0u;
    std::function<uint8_t(uint32_t)> rd8;
    std::function<void(uint32_t, uint8_t)> wr8;
    bool enabled = true;

    // Call every 1 M instructions or so.  Returns true if it corrected the countdown.
    bool step() {
        if (!enabled || !rd8 || !wr8) return false;
        const int beat = s16(kBeatLeft), len = s16(kBeatLength), six = s16(kSixteenthLeft);
        if (len < 6 || len > 384 || len % 6 != 0) return false;                 // not set up, or not whole sixteenths
        if (beat < -1 || beat >= len || six < -1 || six > 5) return false;      // (mid-update or not what we expect)
        const int want = ((beat % 6) + 6) % 6;
        if (six == want) return false;
        wr8(kSixteenthLeft, uint8_t(want >> 8)); wr8(kSixteenthLeft + 1, uint8_t(want));
        ++fixes_;
        return true;
    }
    uint64_t fixes() const { return fixes_; }

private:
    int s16(uint32_t a) const { const int v = (rd8(a) << 8) | rd8(a + 1); return v >= 0x8000 ? v - 0x10000 : v; }
    uint64_t fixes_ = 0;
};

}  // namespace rs7000lcd
