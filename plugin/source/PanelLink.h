// PanelLink: what the plug-in's front panel (PanelView, message thread) and the emulator (the audio thread) say to each
// other, as NativePanel does between its window and rs7000_boot's emulation loop.  The view pushes events (keys, knobs,
// encoders, pads, the card); the audio thread applies them to the Panel device in service() and publishes the LEDs,
// the LCD dots, the card state and knob moves made by the emulator (KnobSync) or the host (MIDI CCs).
//
// Panel state that has to outlive the editor (the effect type selector, the knob positions, MIDI CC Pickup, the
// volume knobs) is kept here, so the machine keeps it while the editor is closed and the project saves it.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace rs7000lcd { class Panel; }

namespace rs7007 {

struct PanelEvent {
    // Proll: the Piano Roll window on (a = 1) / off; ProllEdit: {"t":"proll_edit",...} in s; ProllClose: the window was
    // closed with the phrase open; Midi: bytes for MIDI IN in s (the Piano Roll's keyboard)
    enum Kind { Sw, Pot, Enc, Pad, Card, Pickup, Fx, Proll, ProllEdit, ProllClose, Midi } kind;
    int a = 0, b = 0, c = 0;
    std::string s = {};
};

class PanelLink {
public:
    static constexpr unsigned kSlots = 24, kLedGroups = 16;
    static constexpr int kFxCode0 = 72;                 // MASTER EFFECT TYPE position 0 (the selector's contacts: 72..79)

    // ---- the view (any thread but the audio thread) ----
    void push(const PanelEvent& e);
    struct View {                                       // what the view draws
        uint16_t leds[kLedGroups] = {};
        bool card = false;
        std::vector<uint8_t> lcd;                       // 240 x 64, 1 = dark
        uint32_t lcd_seq = 0;
        std::vector<std::pair<unsigned, uint8_t>> pot_moves;
    };
    // Copies what changed since the last call (LCD only when lcd_seq differs from `have_lcd`).
    void pull(View& v, uint32_t have_lcd);
    void pots(uint8_t out[kSlots]) const;              // the knobs as they are now (for a view that opens)
    void take_proll(std::vector<std::string>& out);    // the piano roll's messages ({"t":"proll"}, {"t":"proll_pos"})

    std::atomic<int> fx_pos{0};                         // MASTER EFFECT TYPE 0..7
    std::atomic<bool> pickup{false};                    // MIDI CC Pickup (the toolbar)
    std::atomic<bool> proll_on{false};                  // the Piano Roll is on (the editor's menu item): a state, not an event,
                                                        // so a machine that starts or restarts later still gets it
    std::atomic<bool> naming{false};                    // the OS shows a naming page (the letter keys are alphabetical)
    std::atomic<double> master_vol{0.8}, rec_vol{0.5};

    // ---- the audio thread ----
    using LcdSource = std::function<bool(std::vector<uint8_t>& bits)>;     // 240 x 64, 1 = dark
    // Applies the events, publishes the panel.  `on_pickup` / `on_turn` are told about those events.
    // `other` gets the events the panel does not handle (Proll, ProllEdit, ProllClose, Midi) and, after it is applied,
    // every key (Sw: the piano roll opens with EDIT).
    void service(rs7000lcd::Panel& panel, uint64_t now_ms, const LcdSource& lcd,
                 const std::function<void(bool)>& on_pickup, const std::function<void(unsigned slot)>& on_turn,
                 const std::function<void(const PanelEvent&)>& other = {});
    void proll_message(const std::string& m);          // a piano roll message for the view
    void send_pot(unsigned slot, uint8_t raw);          // the emulator moved a knob (knob sync): the view follows
    void set_pots(const uint8_t v[kSlots]);             // knob positions before the machine runs (a project's)
    void reset_view_state();                            // a new machine: the LCD and LEDs start blank

private:
    mutable std::mutex m_;
    std::vector<PanelEvent> events_;
    uint16_t leds_[kLedGroups] = {};
    bool card_ = false;
    std::vector<uint8_t> lcd_ = std::vector<uint8_t>(240 * 64, 0);
    uint32_t lcd_seq_ = 1;
    std::vector<std::pair<unsigned, uint8_t>> moves_;
    std::vector<std::string> proll_;
    uint8_t pots_[kSlots] = {};
    uint8_t seen_[kSlots] = {};
    int fx_applied_ = -1;
    uint64_t last_lcd_ms_ = 0;
};

}  // namespace rs7007
