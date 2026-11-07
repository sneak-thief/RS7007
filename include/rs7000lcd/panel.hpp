// Front-panel hardware as the RS7000 firmware sees it (docs/RS7000_panel_map.md).
//
//   SW-S   0x14180000  16-bit  switch-matrix column strobe (one bit per column, columns 0..10)
//   SW-IN  0x18100000   8-bit  switch-matrix rows for the strobed columns, 1 = closed
//   LED-S  0x14100000  16-bit  LED strobe, active low (14 lines)
//   LED-D  0x14140000  16-bit  LED data, active high (16 lines)
//
//   PTD0 (PDDR bit 0)  EFFECT switch, high = pressed                     firmware 0x6BC2C
//   PTC0 (PCDR bit 0)  SmartMedia card detect, low = card in [I]         firmware 0x6BC70
//   PTC5 (PCDR bit 5)  EFFECT LED, low = lit                             LED id 0xA0
//   PTC7:6             analog multiplexer bank                           firmware 0x36664
//   PE2 (PEDR bit 2)   backup battery switch IC22, low = BATT connected  firmware 0x8C025114
//   ADC AN0..AN7       the multiplexed knobs (slot = bank * 8 + channel)  firmware 0x36698 / 0x365D8
//   PTF7..4 / PTF3..0  encoder k: A = PTF(7-k), B = PTF(3-k); A is a latched pulse, B is the direction level [I]
//   PTE0               pulsed low then high by the encoder handler (0x6AE0E area): clears the latches [I]
//   PTH3 / PTH4        pad 1 / pad 2, high = struck                       firmware 0x35390
//
// The panel keeps the user-side state (pressed switches, knob positions, encoders, pads, card) and the
// firmware-side state (strobe latches, LED words).  It knows nothing about sockets; the harness connects it to the
// UI with a WebSocket bridge (include/rs7000lcd/panel_bridge.hpp).
#pragma once

#include <cstdint>
#include <deque>
#include <functional>

#include "rs7000lcd/sh3_bus.hpp"

namespace rs7000lcd { class StateIO; }
namespace rs7000lcd {

class Panel {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    static constexpr uint32_t kSwSPhys = 0x14180000;
    static constexpr uint32_t kSwInPhys = 0x18100000;
    static constexpr uint32_t kLedSPhys = 0x14100000;
    static constexpr uint32_t kLedDPhys = 0x14140000;
    static constexpr unsigned kColumns = 11;
    static constexpr unsigned kSlots = 24;
    static constexpr unsigned kPadVelocitySlot = 15;
    static constexpr unsigned kLedGroups = 16;
    static constexpr uint8_t kEffectLedId = 0xA0;       // GPIO, not part of the LED-S/LED-D matrix
    // LED-S pattern (before inversion) for refresh phase g = 0..9, the table at flash 0x35BD8C.
    static const uint16_t kStrobe[10];

    // ---- what the user does -----------------------------------------------------------------
    // Matrix codes are column * 8 + row (0..87); 0x58 is the EFFECT button on PTD0.  Returns false for other codes.
    // A key's state is shown to the firmware for at least `key_dwell` scans of its column (the OS reads one column
    // about every 1 ms, so a pass over the matrix takes about 11 ms); changes that come sooner are queued and shown
    // in order.  So a press and release in the same instant, or a quick second press, is never lost or merged,
    // however the host's input happens to fall between the emulator's bursts.  The OS needs 3 (measured: with 2, a
    // third of quick taps were lost; with 0, half).  At most one press waits; a key pressed faster than that drops the
    // extra presses rather than playing them late.  0 = apply at once.
    bool set_switch(unsigned code, bool down);
    bool switch_down(unsigned code) const;           // the state the firmware sees now
    unsigned key_dwell = 3;
    size_t switch_queued() const;                   // changes still waiting to be shown
    void set_column(unsigned column, uint8_t rows);       // whole matrix column at once (UI state snapshot)
    void set_pot(unsigned slot, uint8_t v);              // analog slot 0..23, 8-bit
    uint8_t pot(unsigned slot) const { return slot < kSlots ? pot_[slot] : 0; }
    // One detent (dir > 0 / < 0; direction mapping is [I], see invert_encoders).  The circuit latches one pulse until the
    // firmware clears it (PE0), so detents that come faster than the firmware reads them are queued and handed over one
    // per clear instead of being lost (up to 256 per encoder).
    void encoder_step(unsigned k, int dir);
    int encoder_pending(unsigned k) const { return k < 4 ? enc_pending_[k] : 0; }
    void pad(unsigned n, bool down);                     // velocity comes from pot slot 15, set before the hit
    // The slot-15 reading for a pad hit of MIDI velocity 1..127 (the reading falls as the hit gets harder; see panel.cpp).
    static uint8_t pad_reading(unsigned velocity);
    static const uint8_t kPadReading[128];
    void set_card(bool inserted);
    bool card() const { return card_; }
    bool invert_encoders = false;                        // swap the meaning of +1 / -1
    bool card_detect_high = false;                       // true: PTC0 high = card in (default: low = in)
    double battery_volts = 3.1;                          // backup cell BT1 (CR2032); 0 = no battery ("Backup Battery Low")
    uint8_t battery_adc() const;                         // what AN7 reads under bank 2 (BATT via IC22, R88/R82)

    // ---- pins the firmware reads (the harness merges these into the on-chip port registers) -------
    uint8_t ptc_pins() const;                            // bit 0
    uint8_t ptd_pins() const;                            // bit 0
    uint8_t ptf_pins() const;                            // bits 7..0
    uint8_t pth_pins() const;                            // bits 4..3
    // ADC: 8-bit result for channel 0..7 under the multiplexer bank last written to PTC7:6.
    uint8_t adc(unsigned channel) const;
    unsigned mux_bank() const { return bank_; }

    // ---- registers the firmware writes (the harness forwards on-chip port writes here) ------------
    void on_pcdr_write(uint8_t v);
    void on_pedr_write(uint8_t v);

    // ---- firmware-side state ----------------------------------------------------------------
    uint16_t led_word(unsigned g) const { return g < kLedGroups ? led_[g] : 0; }
    bool led(unsigned id) const { return ((led_word(id >> 4) >> (id & 15)) & 1) != 0; }
    uint16_t sw_s() const { return sws_; }
    uint16_t led_s() const { return leds_; }
    uint16_t led_d() const { return ledd_; }
    uint8_t row_bits() const;                            // what SW-IN returns now
    uint16_t encoder_latch() const { return enc_latch_; }

    // ---- notifications (may be empty) -------------------------------------------------------
    std::function<void(unsigned g, uint16_t w)> on_led_word;   // a word changed (LED groups 0..15, GPIO LED is group 10 bit 0)
    std::function<void(bool inserted)> on_card;                // the user changed the card state
    // The encoder / pad circuits raise an interrupt; the line number is not known (no kernel to read it from).
    enum class Irq { Encoder, Pad };
    std::function<void(Irq)> on_irq;

    struct Stats {
        uint64_t key_scans = 0;          // SW-IN reads
        uint64_t led_commits = 0;        // LED-D writes while a valid strobe pattern was on LED-S
        uint64_t led_blank = 0;          // LED-D writes with no strobe line active (blanking)
        uint64_t led_unknown = 0;        // LED-D writes with a strobe pattern that is not in the table
        uint64_t adc_reads = 0;
        uint64_t encoder_steps = 0, encoder_clears = 0;
        uint64_t pad_hits = 0;
    };
    const Stats& stats() const { return stats_; }

    // ---- bus devices ------------------------------------------------------------------------
    BusDevice& sw_s_dev() { return sw_s_; }
    BusDevice& sw_in_dev() { return sw_in_; }
    BusDevice& led_s_dev() { return led_s_dev_; }
    BusDevice& led_d_dev() { return led_d_dev_; }
    void attach(Sh3Bus& bus);                            // maps the four registers

private:
    struct Reg : BusDevice {
        enum Kind { SwS, SwIn, LedS, LedD };
        Reg(Panel& p, Kind k) : p_(p), k_(k) {}
        uint32_t read(uint32_t off, unsigned size) override;
        void write(uint32_t off, unsigned size, uint32_t v) override;
        Panel& p_;
        Kind k_;
    };
    void led_data(uint16_t d);
    void set_word(unsigned g, uint16_t w);

    Reg sw_s_{*this, Reg::SwS}, sw_in_{*this, Reg::SwIn}, led_s_dev_{*this, Reg::LedS}, led_d_dev_{*this, Reg::LedD};
    uint8_t matrix_[kColumns] = {};
    uint8_t scan_read();                             // SW-IN read: queued key changes due now are shown first
    void apply_switch(unsigned code, bool down, bool seen_now);
    uint32_t col_reads_[kColumns] = {};              // SW-IN reads with that column selected
    uint32_t since_[kColumns * 8] = {};              // col_reads_ of its column when the key's state last changed
    bool shown_once_[kColumns * 8] = {};
    std::deque<bool> queue_[kColumns * 8];
    bool skipping_[kColumns * 8] = {};
    bool effect_ = false;
    bool card_ = false;
    uint8_t pot_[kSlots] = {};
    uint16_t sws_ = 0, leds_ = 0xFFFF, ledd_ = 0;
    uint16_t led_[kLedGroups] = {};
    uint8_t enc_latch_ = 0;              // bit k: encoder k has a pending pulse
    uint8_t enc_b_ = 0;                  // bit k: B level of encoder k (set = high)
    int enc_pending_[4] = {};            // detents not yet latched (the latch holds one; the rest wait for the firmware's clear)
    void latch_next(unsigned k);
    uint8_t pads_ = 0;                   // bit n: pad n struck
    uint8_t pcdr_ = 0, pedr_ = 0;
    unsigned bank_ = 0;
    mutable Stats stats_;
};

}  // namespace rs7000lcd
