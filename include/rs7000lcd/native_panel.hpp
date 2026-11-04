// Native front panel: the RS7000 panel in its own window (SDL2), no browser.  rs7000_boot --panel-native.
//
// The artwork is the browser panel's, drawn once by ui/native_assets.py into src/native_panel_assets.cpp (a base
// image plus, for every LED / 7-segment segment / key, a patch of the pixels that change).  The window draws the base,
// the lit LEDs and pressed keys as patches, the knob pointers and encoder marks as anti-aliased sprites, and the LCD
// as the 240 x 64 dot matrix.  Mouse and keyboard work as on the page (ui/README.md): click / hold keys, right-click
// or Alt+click latches, drag / scroll knobs, double-click resets one, encoders drag in any direction (the pointer is
// captured), press-and-hold spins, scroll = one detent, click = F1..F4; pads take the velocity from the click height.
//
// Threads: the window has its own thread (all SDL calls happen there); on macOS, where windows can only be made on
// the main thread, that is the main thread and the program runs on a thread of its own (run_with_window_thread).  The emulator thread calls service(), which
// applies what the user did to the Panel device and publishes the LEDs, the LCD, the card state and knob moves made by
// the emulator (KnobSync) for the window.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "rs7000lcd/panel.hpp"

namespace rs7000lcd {

// Runs fn(argc, argv), the program, and returns what it returns.  macOS lets only the main thread make windows, so
// there fn runs on a thread of its own and the main thread waits to open the panel window for NativePanel::start;
// elsewhere fn simply runs here.
int run_with_window_thread(int (*fn)(int, char**), int argc, char** argv);

class NativePanel {
public:
    explicit NativePanel(Panel& panel);
    ~NativePanel();

    // Opens the window (on its own thread).  False + *err if there is no display / SDL fails.
    bool start(std::string* err);
    void stop();
    bool quit_requested() const { return quit_.load(); }     // the user closed the window

    // ---- emulation thread ------------------------------------------------------------------------------------
    // Packed 1bpp frame source, as PanelBridge::LcdSource.
    using LcdSource = std::function<bool(std::vector<uint8_t>& packed, int& w, int& h)>;
    void set_lcd_source(LcdSource s) { lcd_ = std::move(s); }
    void service();                                           // apply input, publish state (cheap; call every few ms)
    void send_pot(unsigned slot, uint8_t raw);                // the emulator moved a knob (knob sync)
    std::function<void(bool)> on_pickup;                      // the MIDI CC Pickup button
    std::function<void(bool)> on_limiter;                     // the Limiter button (docs/LIMITER.md)
    bool limiter() const { return limiter_.load(); }
    void set_limiter(bool on) { limiter_ = on; }             // reflect --limiter on the button
    std::function<void(unsigned slot, uint8_t v)> on_mfx_restore;   // MASTER EFFECT knobs from the settings file (MfxRestore)
    std::function<void(const std::string&)> log;              // one line per input, when set (--panel-log)
    // MASTER / REC VOLUME knobs, 0..1 (not analog inputs of the OS; MASTER scales the live audio).
    double master_volume() const { return master_vol_.load(); }
    double rec_volume() const { return rec_vol_.load(); }
    bool pickup() const { return pickup_.load(); }
    void set_pickup(bool on) { pickup_ = on; }               // reflect --midi-pickup on the button
    // A naming page is shown (PanelBridge::is_naming_page): the letter keys are alphabetical (docs/PANEL_KEYS.md).
    void set_naming(bool on) { naming_ = on; }
    void set_status(const std::string& s);                    // shown in the toolbar (MIDI ports etc.)
    // The Piano Roll (docs/PIANO_ROLL.md): the toolbar's Piano Roll button opens the page's Piano Roll as a window of
    // its own.  It speaks the page's messages: the harness hands it {"t":"proll"} / {"t":"proll_pos"} (proll_message)
    // and gets {"t":"proll_edit"} back (on_proll_edit), the button's state (on_proll) and the keys it plays (on_midi_in).
    std::function<void(bool)> on_proll;
    std::function<void(const std::string&)> on_proll_edit;
    std::function<void(const std::vector<uint8_t>&)> on_midi_in;
    std::function<void(unsigned code, bool down)> on_switch;  // every panel key the window presses or releases
    void proll_message(const std::string& json);
    // The emulator setup (the menu's ROM files, audio output, MIDI ports; emu_setup.hpp): the emulator thread hands the
    // window {"t":"setup",...} (setup_info) and the result of an Apply (setup_result); the window's Apply comes back as
    // on_setup({"t":"setup_apply",...}).
    void setup_info(const std::string& json);
    void setup_result(const std::string& json);
    std::function<void(const std::string&)> on_setup;
    bool proll_on() const { return proll_on_.load(); }

    std::string settings_file = "rs7000_panel.ini";          // window size, volume knobs, pickup, effect type, LCD look

    struct Event { enum Kind { Sw, Pot, Enc, Pad, Card, Pickup, Restore, Limiter, Info, Proll, ProllEdit, Midi, Setup } kind; int a = 0, b = 0, c = 0; std::string s = {}; };   // Info: s is logged; ProllEdit: s = JSON; Midi: s = bytes

private:
    struct Gui;
    void gui_main();
    void push(const Event& e);

    Panel& panel_;
    LcdSource lcd_;
    std::thread thread_;
    std::atomic<bool> quit_{false}, stop_{false}, started_{false}, failed_{false};
    std::atomic<bool> on_main_{false}, gui_done_{false};     // macOS: the window runs on the main thread (run_with_window_thread)
    std::string start_error_;
    std::atomic<double> master_vol_{0.8}, rec_vol_{0.5};
    std::atomic<bool> pickup_{false}, naming_{false}, limiter_{false}, proll_on_{false};

    // shared between the threads (mutex_)
    std::mutex mutex_;
    std::vector<Event> events_;                               // window -> emulator
    std::vector<std::string> proll_in_;                       // emulator -> window: piano roll messages
    std::string setup_info_, setup_result_;                   // emulator -> window: the setup and the last Apply's result
    uint32_t setup_seq_ = 0;
    uint16_t leds_[Panel::kLedGroups] = {};                   // emulator -> window
    bool card_ = false;
    std::vector<uint8_t> lcd_bits_;                           // 240 x 64, 1 = dark
    uint32_t lcd_seq_ = 0;
    std::vector<std::pair<unsigned, uint8_t>> pot_moves_;
    uint8_t pots_[Panel::kSlots] = {};
    bool pots_valid_ = false;
    std::string status_;
    uint64_t last_lcd_ms_ = 0;
    uint8_t seen_pots_[Panel::kSlots] = {};                   // the knob values the window knows (others' moves are sent to it)
};

}  // namespace rs7000lcd
