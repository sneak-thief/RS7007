// Bridge between the Panel device and the browser UI (ui/dist/rs7000_panel.html): JSON text frames over WebSocket.
// The protocol is documented in ui/README.md.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "rs7000lcd/panel.hpp"
#include "rs7000lcd/ws_server.hpp"

namespace rs7000lcd {

// A deliberately small JSON reader: enough for the UI protocol, with a nesting limit and no exceptions.
struct Json {
    enum class Type { Null, Bool, Number, String, Array, Object } type = Type::Null;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<Json> arr;
    std::vector<std::pair<std::string, Json>> obj;

    const Json* get(const std::string& key) const;
    bool is_num() const { return type == Type::Number; }
    // Number as an integer in [lo, hi]; false if it is not a number, not whole, or out of range.
    bool as_int(long lo, long hi, long* out) const;
    static bool parse(const std::string& text, Json* out);
};

class PanelBridge {
public:
    PanelBridge(Panel& panel, WsServer& ws);

    // Packed 1bpp frame source: rows padded to whole bytes, MSB = leftmost pixel, 1 = dark.  Returns false if there
    // is no frame (yet).
    using LcdSource = std::function<bool(std::vector<uint8_t>& packed, int& w, int& h)>;
    void set_lcd_source(LcdSource s) { lcd_ = std::move(s); }
    std::function<void(const std::string&)> log;           // one line per applied UI message, when set
    unsigned lcd_interval_ms = 50;                         // minimum time between LCD frames

    // Call from the emulation loop.  Polls the sockets, applies UI input to the Panel, and pushes changed LED words and
    // LCD frames.  Cheap when nothing is connected.
    void service();

    // Tell every connected page what the card state is now (after the emulator changed it on its own).
    void send_card_state();
    // Tell every page that the emulator moved a knob itself ({"t":"pot","slot":S,"v":RAW}; the page redraws it and
    // does not send it back).  A page that connects gets all 24 positions ({"t":"pots","v":[...]}).
    void send_pot(unsigned slot, uint8_t raw);

    // ---- MIDI to and from the page (the page's Web MIDI ports) ----------------------------------------------------
    // {"t":"midi","b":[...]} from a page = bytes for MIDI IN (on_midi_in); {"t":"pickup","on":B} = the page's
    // MIDI CC Pickup button (on_pickup).  midi_out() queues what the OS sends on OUT A (port 0) / OUT B (port 1);
    // service() sends it as {"t":"midi","port":"A","b":[...],"m":[[N,E],...]}: whole messages (running status written
    // out, real-time bytes on their own), and for each message its length N and the emulated time E (ms) its last byte
    // left the RS7000, so the page can play them at a steady delay with Web MIDI time stamps (docs/TIMING.md).
    std::function<void(const std::vector<uint8_t>&)> on_midi_in;
    std::function<void(bool)> on_pickup;
    std::function<void(bool)> on_limiter;                  // {"t":"limiter","on":B}: the page's Limiter button (docs/LIMITER.md)
    // ---- emulator setup (the page's menu: ROM files, audio output, MIDI ports; README_NATIVE_PANEL.md) ----------
    // setup_message() (when set) is sent to every page that connects ({"t":"setup",...}).  {"t":"setup_apply",...} and
    // {"t":"ls","dir":D} go to on_setup with the sender's client id; reply with send_to().
    std::function<std::string()> setup_message;
    std::function<void(const Json&, int client)> on_setup;
    bool send_to(int client, const std::string& m) { return ws_.send_text(client, m); }
    void midi_out(unsigned port, uint8_t b, double emu_ns = -1);
    // Each batch of MIDI OUT bytes as it is sent to the pages: port, bytes, emulated time of the last one (timing log).
    std::function<void(unsigned port, size_t n, double emu_ns)> on_midi_sent;

    // ---- piano roll (docs/PIANO_ROLL.md) -------------------------------------------------------------------------
    // {"t":"proll","on":B} = the page's Piano Roll button (on_proll); {"t":"proll_edit",...} = an edit (on_proll_edit,
    // the whole message).  send_text() sends a message to every page.
    std::function<void(bool)> on_proll;
    std::function<void(const Json&)> on_proll_edit;
    std::function<void()> on_proll_close;                  // {"t":"proll_close"}: the user closed the window
    std::function<void(unsigned code, bool down)> on_switch;   // every key the page presses or releases
    std::function<uint8_t(unsigned slot)> pot_view;
    // The MASTER EFFECT knobs (slots 6, 14, 22, 7) of a "state" report, which the page sends when it connects: the
    // positions it remembers from the last session (MfxRestore, docs/MASTER_EFFECT_RESTORE.md).  The other knobs of
    // a state report are still not applied (see handle_message).
    std::function<void(unsigned slot, uint8_t v)> on_mfx_restore;        // where to draw each knob ({"t":"pots"}); unset = the pots
    void send_text(const std::string& m) { if (ws_.clients()) ws_.broadcast_text(m); }

    // ---- naming pages (docs/PANEL_KEYS.md) ----------------------------------------------------------------------
    // {"t":"naming","on":B}: whether the OS shows a page where letters are typed (JOB 26 PHRASE NAME, JOB 36 STYLE
    // NAME, the SAVE FILE NAME page).  The page's keyboard is alphabetical (A..P = the panel's letter keys) only then.
    // Sent when it changes and to every page that connects.  is_naming_page() reads the OS's page byte (0x8C507803).
    void set_naming(bool on);
    bool naming() const { return naming_; }
    static bool is_naming_page(uint8_t page) { return page == 0x4B || page == 0x55 || page == 0x1C; }

    // ---- live audio to the page --------------------------------------------------------------------------------
    // A page asks for audio with {"t":"audio","on":true} (after the user has allowed sound) and gets
    // {"t":"audio","on":true,"rate":44100,"ch":2,"fmt":"s16le"} back, then binary messages of 10 ms each:
    //   bytes 0..3 "RSA1", 4..7 sample rate (u32 LE), 8..9 channels (u16 LE), 10..11 0, 12..15 block number (u32 LE),
    //   then interleaved signed 16-bit little-endian samples.
    // A client whose socket backlog is above audio_backlog_limit bytes skips blocks instead of building up delay.
    bool audio_wanted() const { return !audio_clients_.empty(); }
    void send_audio(const int16_t* lr, size_t frames);      // any amount; sent in 10 ms blocks
    static std::string pack_audio_block(const int16_t* lr, size_t frames, uint32_t rate, uint32_t seq);
    size_t audio_backlog_limit = 64 * 1024;

    // One JSON message from the page (public for tests).
    void handle_message(const std::string& text);
    // The messages sent to a client that has just connected (full LED set and the LCD frame).
    std::string leds_message() const;
    static std::string pack_lcd_message(const std::vector<uint8_t>& packed, int w, int h);
    static std::vector<uint8_t> pack_1bpp(const std::vector<uint8_t>& on, int w, int h);   // on[] = 0/1 per pixel

    struct Stats {
        uint64_t messages = 0, bad = 0, unknown = 0;
        uint64_t sw = 0, pot = 0, enc = 0, pad = 0, card = 0, vol = 0, state = 0, hello = 0;
        uint64_t led_msgs = 0, lcd_msgs = 0;
        uint64_t audio = 0, audio_blocks = 0, audio_skipped = 0;
        uint64_t midi_in_msgs = 0, midi_in_bytes = 0, midi_out_msgs = 0, pickup = 0, proll = 0, limiter = 0;
    };
    const Stats& stats() const { return stats_; }
    long master_volume_x1000 = -1, rec_volume_x1000 = -1;   // last values reported by the page (not used by the CPU path)

private:
    uint64_t now_ms() const;
    std::string card_message() const;
    std::string pots_message() const;
    double midi_emu_ns_[2] = {-1, -1};
    std::string naming_message() const { return std::string("{\"t\":\"naming\",\"on\":") + (naming_ ? "true" : "false") + "}"; }
    bool naming_ = false;
    void say(const char* fmt, ...) __attribute__((format(printf, 2, 3)));
    void push_lcd(bool force, int only_client);

    Panel& panel_;
    WsServer& ws_;
    LcdSource lcd_;
    uint16_t dirty_ = 0;
    uint64_t last_lcd_ms_ = 0;
    std::vector<uint8_t> last_lcd_;
    std::vector<int> opened_;                              // clients that connected since the last service()
    std::vector<int> audio_clients_;                       // clients that asked for audio
    std::vector<int> proll_clients_;                       // clients whose Piano Roll is on
    int cur_client_ = 0;                                   // sender of the message being handled
    std::vector<int16_t> audio_pending_;                   // samples waiting for a full 10 ms block
    uint32_t audio_seq_ = 0;
    std::vector<uint8_t> midi_pending_[2];
    struct MidiAsm { std::vector<uint8_t> msg; unsigned need = 0; uint8_t running = 0; bool sysex = false; };
    MidiAsm midi_asm_[2];
    std::vector<std::pair<size_t, double>> midi_msgs_[2];   // (length, emulated ns) of each whole message queued
    Stats stats_;
};

}  // namespace rs7000lcd
