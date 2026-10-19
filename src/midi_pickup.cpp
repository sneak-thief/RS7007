#include "rs7000lcd/midi_pickup.hpp"

#include <cstdlib>

namespace rs7000lcd {

namespace {
constexpr uint32_t kTrackBlock = 0x8C520C00, kTrackStride = 0x52;   // as KnobSync (docs/KNOB_SYNC.md)
constexpr uint8_t kDryVari = 0x10;
unsigned data_bytes(uint8_t status) {
    switch (status & 0xF0) {
    case 0xC0: case 0xD0: return 1;
    case 0xF0:
        switch (status) { case 0xF1: case 0xF3: return 1; case 0xF2: return 2; default: return 0; }
    default: return 2;
    }
}
}  // namespace

// Measured on the emulated OS (V1.22, default settings): each knob sends this CC on its track's channel, and a CC
// received on channel n changes that offset of track n's voice block (README_MIDI.md).
const std::array<MidiPickup::Map, 20>& MidiPickup::knob_ccs() {
    static const std::array<Map, 20> m{{
        {5, 0x34},  {7, 0x03},  {16, 0x1A}, {17, 0x19}, {18, 0x3D}, {19, 0x4D}, {71, 0x4A}, {72, 0x3E},
        {73, 0x3B}, {74, 0x49}, {75, 0x3C}, {76, 0x16}, {77, 0x18}, {80, 0x3F}, {81, 0x40}, {82, 0x41},
        {83, 0x42}, {91, 0x12}, {93, 0x11}, {94, kDryVari}}};
    return m;
}

int MidiPickup::current(unsigned channel, unsigned cc) const {
    if (channel > 15 || cc > 127) return -1;
    for (const Map& e : knob_ccs()) {
        if (e.cc != cc) continue;
        const uint32_t T = kTrackBlock + kTrackStride * channel;
        if (e.offset == kDryVari) {              // VARI rises to 127 over the first half, then DRY falls (CC 94 = knob)
            const int vari = rd_(T + 0x10), dry = rd_(T + 0x13);
            return dry >= 127 ? vari / 2 : 64 + (127 - dry) / 2;
        }
        return rd_(T + e.offset) & 0x7F;
    }
    return -1;
}

void MidiPickup::set_enabled(bool on) {
    enabled_ = on;
    for (auto& ch : st_) ch.fill(State{});
}

void MidiPickup::message(std::vector<uint8_t>& out, uint64_t insn) {
    const uint8_t s = msg_[0];
    if ((s & 0xF0) == 0xB0 && msg_.size() == 3) {
        const unsigned ch = s & 0x0F, cc = msg_[1];
        const int v = msg_[2];
        const int r = current(ch, cc);
        if (r >= 0) {
            State& st = st_[ch][cc];
            // picked up earlier, but the parameter has since changed by other means: pick it up again
            if (st.picked && r != st.expect && insn - st.passed_at > settle_insns) { st.picked = false; st.last_in = -1; }
            if (!st.picked) {
                const bool reached = std::abs(v - r) <= 1;
                const bool crossed = st.last_in >= 0 && ((st.last_in < r && v > r) || (st.last_in > r && v < r));
                if (!reached && !crossed) { st.last_in = v; ++stats_.held; return; }
                st.picked = true;
                ++stats_.pickups;
            }
            st.last_in = st.expect = v;
            st.passed_at = insn;
        }
    }
    out.insert(out.end(), msg_.begin(), msg_.end());
    ++stats_.passed;
}

std::vector<uint8_t> MidiPickup::filter(const std::vector<uint8_t>& in, uint64_t insn) {
    if (!enabled_) return in;
    std::vector<uint8_t> out;
    out.reserve(in.size());
    for (uint8_t b : in) {
        if (b >= 0xF8) { out.push_back(b); continue; }                    // real-time: any time, passes
        if (sysex_) {
            if (!(b & 0x80)) { out.push_back(b); continue; }
            sysex_ = false;                                                 // F7, or any status byte, ends SysEx
            if (b == 0xF7) { out.push_back(b); continue; }
        }
        if (b == 0xF0) { sysex_ = true; running_ = 0; need_ = 0; msg_.clear(); out.push_back(b); continue; }
        if (b & 0x80) {
            msg_.assign(1, b);
            need_ = data_bytes(b);
            running_ = b < 0xF0 ? b : 0;                                     // system common cancels running status
            if (need_ == 0) { out.push_back(b); msg_.clear(); }
            continue;
        }
        if (msg_.empty()) {                                                 // data byte: running status
            if (!running_) { out.push_back(b); continue; }                  // stray byte: leave it to the OS
            msg_.assign(1, running_);
            need_ = data_bytes(running_);
        }
        msg_.push_back(b);
        if (--need_ == 0) { message(out, insn); msg_.clear(); }
    }
    return out;
}

}  // namespace rs7000lcd
