#include "rs7000lcd/panel.hpp"

namespace rs7000lcd {

const uint16_t Panel::kStrobe[10] = {0x401, 0x802, 0x1004, 0x2008, 0x10, 0x20, 0x440, 0x880, 0x1100, 0x2200};

// ---------------------------------------------------------------------------------------------- bus registers
uint32_t Panel::Reg::read(uint32_t, unsigned size) {
    switch (k_) {
        case SwS: return p_.sws_;
        case SwIn: p_.stats_.key_scans++; return p_.scan_read();
        case LedS: return p_.leds_;
        case LedD: return p_.ledd_;
    }
    (void)size;
    return 0;
}

void Panel::Reg::write(uint32_t, unsigned size, uint32_t v) {
    // The registers are 16 bits wide on a 16-bit bus; the firmware only uses word writes.  A byte write is taken
    // as the low byte of the word (the offset is not decoded) so a stray access cannot corrupt the high half.
    const uint16_t w = size == 1 ? uint16_t(v & 0xFF) : uint16_t(v);
    switch (k_) {
        case SwS: p_.sws_ = w & 0x7FF; break;
        case SwIn: break;                                   // read-only
        case LedS: p_.leds_ = w; break;
        case LedD: p_.ledd_ = w; p_.led_data(w); break;
    }
}

void Panel::attach(Sh3Bus& bus) {
    bus.map_device("SW-S", kSwSPhys, 2, 2, sw_s_);
    bus.map_device("SW-IN", kSwInPhys, 1, 1, sw_in_);
    bus.map_device("LED-S", kLedSPhys, 2, 2, led_s_dev_);
    bus.map_device("LED-D", kLedDPhys, 2, 2, led_d_dev_);
}

// ---------------------------------------------------------------------------------------------- switches
bool Panel::set_switch(unsigned code, bool down) {
    if (code == 0x58) { effect_ = down; return true; }
    if (code >= kColumns * 8) return false;
    std::deque<bool>& q = queue_[code];
    if (skipping_[code]) {                                           // a dropped press: drop its release too
        if (!down) skipping_[code] = false;
        return true;
    }
    const bool last = q.empty() ? switch_down(code) : q.back();
    if (last == down) return true;                                   // no change
    const unsigned c = code >> 3;
    if (q.empty() && (key_dwell == 0 || !shown_once_[code] || col_reads_[c] - since_[code] >= key_dwell)) {
        apply_switch(code, down, false);
    } else if (down && q.size() >= 2) {
        // Presses of one key faster than the OS can see them (about 66 ms per press and release): one more press waits,
        // later ones are dropped, so nothing plays late.
        skipping_[code] = true;
    } else {
        q.push_back(down);
    }
    return true;
}

// since_ = the column's read count just before the first read that sees the new state (seen_now: this read sees it).
void Panel::apply_switch(unsigned code, bool down, bool seen_now) {
    const unsigned c = code >> 3, r = code & 7;
    matrix_[c] = uint8_t(down ? (matrix_[c] | (1u << r)) : (matrix_[c] & ~(1u << r)));
    since_[code] = col_reads_[c] - (seen_now ? 1u : 0u);
    shown_once_[code] = true;
}

uint8_t Panel::scan_read() {
    for (unsigned c = 0; c < kColumns; ++c) {
        if (!(sws_ & (1u << c))) continue;
        ++col_reads_[c];
        for (unsigned r = 0; r < 8; ++r) {
            const unsigned code = c * 8 + r;
            std::deque<bool>& q = queue_[code];
            if (!q.empty() && col_reads_[c] - since_[code] > key_dwell) { apply_switch(code, q.front(), true); q.pop_front(); }
        }
    }
    return row_bits();
}

size_t Panel::switch_queued() const {
    size_t n = 0;
    for (const auto& q : queue_) n += q.size();
    return n;
}

bool Panel::switch_down(unsigned code) const {
    if (code == 0x58) return effect_;
    if (code >= kColumns * 8) return false;
    return (matrix_[code >> 3] >> (code & 7)) & 1;
}

void Panel::set_column(unsigned column, uint8_t rows) {
    if (column >= kColumns) return;
    matrix_[column] = rows;
    for (unsigned r = 0; r < 8; ++r) { queue_[column * 8 + r].clear(); skipping_[column * 8 + r] = false; }
}

uint8_t Panel::row_bits() const {
    uint8_t v = 0;
    for (unsigned c = 0; c < kColumns; ++c)
        if (sws_ & (1u << c)) v |= matrix_[c];
    return v;
}

// ---------------------------------------------------------------------------------------------- analog
void Panel::set_pot(unsigned slot, uint8_t v) {
    if (slot < kSlots) pot_[slot] = v;
}

// AN6 / AN7 come from IC9 (TC74HC4052, select A/B = PTC6/PTC7 = bank): Y-COM -> AN6 with 0Y VR[1], 1Y VR[2], 2Y VR[3],
// 3Y 3.3 V; X-COM -> AN7 with 0X VR[4], 1X (pad velocity slot), 2X BATT, 3X 3.3 V [F] (owner's schematic).  BATT is the
// lithium cell BT1 through R88 (10k) and the analog switch IC22 (TC7S66F) into R82 (10k) to ground, so it reads half
// the battery voltage while IC22 is on and 0 V (R82) while it is off.  The firmware switches IC22 on by driving PE2 low,
// averages four AN7 conversions under bank 2 and accepts 104..133 (2.7..3.4 V at the cell); anything else raises the
// "Backup Battery Low" message (firmware 0x8C025084, state machine at 0x8C025114).
uint8_t Panel::adc(unsigned channel) const {
    stats_.adc_reads++;
    channel &= 7;
    if (bank_ == 3) return (channel == 6 || channel == 7) ? 0xFF : 0;   // 3Y / 3X tied to 3.3 V (= the ADC reference)
    if (bank_ == 2 && channel == 7) return battery_adc();
    const unsigned slot = bank_ * 8 + channel;
    return slot < kSlots ? pot_[slot] : 0;
}

uint8_t Panel::battery_adc() const {
    if (pedr_ & 0x04) return 0;                                  // PE2 high: IC22 open, R82 pulls BATT to ground
    const double v = battery_volts / 2.0 / 3.3 * 255.0;         // R88 / R82 divider, 3.3 V full scale
    return uint8_t(v <= 0 ? 0 : v >= 255 ? 255 : v + 0.5);
}

// ---------------------------------------------------------------------------------------------- encoders, pads, card
void Panel::encoder_step(unsigned k, int dir) {
    if (k > 3 || dir == 0) return;
    stats_.encoder_steps++;
    const int p = enc_pending_[k] + (dir > 0 ? 1 : -1);
    enc_pending_[k] = p > 256 ? 256 : p < -256 ? -256 : p;
    if (!(enc_latch_ & (1u << k))) latch_next(k);
}

void Panel::latch_next(unsigned k) {
    const int p = enc_pending_[k];
    if (p == 0) return;
    const bool high = (p > 0) != invert_encoders;
    if (high) enc_b_ = uint8_t(enc_b_ | (1u << k)); else enc_b_ = uint8_t(enc_b_ & ~(1u << k));
    enc_latch_ = uint8_t(enc_latch_ | (1u << k));
    enc_pending_[k] = p - (p > 0 ? 1 : -1);
    if (on_irq) on_irq(Irq::Encoder);
}

// Pad strength -> the A/D reading of slot 15 (bank 1, AN7) that the firmware turns into that MIDI velocity.  The
// reading FALLS as the hit gets harder (255 = lightest); the firmware maps it through a curve, measured on the cold-booted
// OS (default settings) by hitting PAD 1 at every reading and logging the note-on on MIDI OUT A: 255 -> 12, 254 -> 18,
// 248 -> 40, 232 -> 64, 200 -> 93, 168 -> 117, 152 and below -> 127.  The table holds, per velocity, the reading whose
// velocity is nearest (13..17 do not exist: 255 gives 12, 254 gives 18; 1..11 give the lightest hit, 12).  A different
// pad sensitivity setting on the unit changes the curve, as it would with real pads.
const uint8_t Panel::kPadReading[128] = {
    255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    254, 254, 254, 254, 254, 254, 253, 253, 253, 253, 253, 252, 252, 252, 252, 251,
    251, 251, 250, 250, 250, 249, 249, 248, 248, 248, 247, 247, 246, 246, 245, 245,
    244, 243, 243, 242, 242, 241, 240, 239, 239, 238, 237, 236, 236, 235, 234, 233,
    232, 231, 230, 229, 228, 227, 226, 225, 224, 223, 222, 221, 220, 219, 218, 216,
    215, 214, 213, 212, 211, 209, 208, 207, 206, 205, 203, 202, 201, 200, 199, 197,
    196, 195, 194, 193, 191, 190, 189, 187, 186, 185, 183, 182, 181, 179, 178, 177,
    175, 174, 173, 171, 170, 168, 167, 165, 164, 162, 161, 159, 158, 156, 154, 152,
};

uint8_t Panel::pad_reading(unsigned velocity) { return kPadReading[velocity > 127 ? 127 : velocity]; }

void Panel::pad(unsigned n, bool down) {
    if (n > 1) return;
    const uint8_t m = uint8_t(1u << n);
    const bool was = pads_ & m;
    pads_ = uint8_t(down ? (pads_ | m) : (pads_ & ~m));
    if (down && !was) { stats_.pad_hits++; if (on_irq) on_irq(Irq::Pad); }
}

void Panel::set_card(bool inserted) {
    if (card_ == inserted) return;
    card_ = inserted;
    if (on_card) on_card(inserted);
}

// ---------------------------------------------------------------------------------------------- pins
uint8_t Panel::ptc_pins() const { return uint8_t((card_ == card_detect_high) ? 1 : 0); }
uint8_t Panel::ptd_pins() const { return effect_ ? 1 : 0; }
uint8_t Panel::ptf_pins() const {
    uint8_t v = 0;
    for (unsigned k = 0; k < 4; ++k) {                       // encoder k: A = PTF(7-k), B = PTF(3-k)
        if (enc_latch_ & (1u << k)) v = uint8_t(v | (0x80u >> k));
        if (enc_b_ & (1u << k)) v = uint8_t(v | (0x08u >> k));
    }
    return v;
}
uint8_t Panel::pth_pins() const { return uint8_t(((pads_ & 1) ? 0x08 : 0) | ((pads_ & 2) ? 0x10 : 0)); }

// ---------------------------------------------------------------------------------------------- firmware writes
void Panel::on_pcdr_write(uint8_t v) {
    pcdr_ = v;
    bank_ = (v >> 6) & 3;
    const bool lit = !(v & 0x20);                            // PTC5 low = EFFECT LED lit
    const uint16_t w = uint16_t((led_[kEffectLedId >> 4] & ~(1u << (kEffectLedId & 15))) | (lit ? 1u << (kEffectLedId & 15) : 0));
    set_word(kEffectLedId >> 4, w);
}

void Panel::on_pedr_write(uint8_t v) {
    if ((pedr_ & 1) && !(v & 1)) {                           // PE0 falling edge clears the encoder latches
        enc_latch_ = 0;
        stats_.encoder_clears++;
        for (unsigned k = 0; k < 4; ++k) latch_next(k);     // queued detents: the next one is waiting for the next read
    }
    pedr_ = v;
}

// ---------------------------------------------------------------------------------------------- LEDs
void Panel::set_word(unsigned g, uint16_t w) {
    if (led_[g] == w) return;
    led_[g] = w;
    if (on_led_word) on_led_word(g, w);
}

void Panel::led_data(uint16_t d) {
    const uint16_t active = uint16_t(~leds_ & 0x3FFF);
    if (!active) { stats_.led_blank++; return; }
    for (unsigned g = 0; g < 10; ++g) {
        if (active != kStrobe[g]) continue;
        stats_.led_commits++;
        // The firmware builds the data from two RAM words for the first four phases (flash 0x4C39C..0x4C3AE, the
        // displacement in "mov.w @(12,r12),r0" is in bytes): low byte from w[g], bits 15..10 from w[g + 6].  Phases
        // 6..9 write w[g + 6] whole, so both phases carry the same value for those six bits.
        if (g < 4) {
            set_word(g, uint16_t((led_[g] & 0xFF00) | (d & 0x00FF)));
            set_word(g + 6, uint16_t((led_[g + 6] & ~0xFC00) | (d & 0xFC00)));
        } else {
            set_word(g, d);
        }
        return;
    }
    stats_.led_unknown++;
}

}  // namespace rs7000lcd
