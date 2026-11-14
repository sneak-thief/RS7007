#include "rs7k_engine.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>

#include "rs7000lcd/machine.hpp"
#include "rs7000lcd/panel.hpp"
#include "rs7000lcd/knob_sync.hpp"
#include "rs7000lcd/panel_bridge.hpp"
#include "rs7000lcd/piano_roll.hpp"
#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/sh3_cpu.hpp"
#include "rs7000lcd/rs7000_lcd.hpp"
#include "rs7000lcd/virtual_lcd.hpp"
#include "rs7000lcd/ws_server.hpp"
#include "rs7000sm/host_card.hpp"
#include "rs7000sm/ssfdc.hpp"
#include "rs7000swp/audio_out.hpp"

namespace rs7k {

using namespace rs7000lcd;

namespace {
constexpr size_t kMidiRing = 1 << 14;
constexpr uint32_t kMaxBlock = 4096;
uint64_t now_us() {
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
}  // namespace

struct Engine::Impl {
    Machine machine;
    WsServer ws;
    std::unique_ptr<PanelBridge> bridge;
    std::vector<int16_t> pcm = std::vector<int16_t>(kMaxBlock * 2);
    // MIDI IN ring: bytes, one producer (midi_in), one consumer (render).
    uint8_t ring[kMidiRing];
    std::atomic<size_t> head{0}, tail{0};
    std::vector<uint8_t> page_midi;                         // MIDI from the page, applied on the audio thread
    std::vector<MidiIn> block_midi;
    uint64_t frames_since_service = 0;
    std::vector<uint8_t> snap_sram, snap_flash;
    std::unique_ptr<rs7000sm::NandImage> snap_card;      // a copy of the card when the OS had written to it
    std::string card_folder;
    // The piano roll (docs/PIANO_ROLL.md), wired as rs7000_boot wires it: it reads and edits the OS's phrase data,
    // applies edits at a sequencer tick, and presses EXIT itself when the OS must leave its edit page first.
    PianoRoll proll;
    uint64_t proll_next = 0, proll_pos_next = 0, exit_up_at = 0;   // instruction counts
    // Knob sync (docs/KNOB_SYNC.md): the page draws each knob at the OS's value for the current track and knob mode.
    std::unique_ptr<KnobSync> knob_sync;
    uint64_t knob_next = 0;
};

Engine::Engine() : m_(std::make_unique<Impl>()) {}
Engine::~Engine() = default;

bool Engine::init(std::vector<uint8_t> flash, std::vector<uint8_t> style, std::vector<uint8_t> wave, std::vector<uint8_t> sram,
                  std::string panel_html, const std::string& card_folder, std::string* err) {
    Impl& m = *m_;
    MachineConfig cfg;
    cfg.flash = std::move(flash);
    cfg.style = std::move(style);
    cfg.wave = std::move(wave);
    cfg.sram = std::move(sram);
    cfg.card_folder = card_folder;
    cfg.idle_skip = true;            // interpreted here: the idle fast-forward about halves the CPU time (docs/IDLE.md)
    cfg.tick_wake = true;            // the sequencer is woken on every tick: tighter notes (docs/TIMING.md)
    m.card_folder = card_folder;
    cfg.swp_thread = false;                                 // one thread: the only configuration that met every deadline
    if (!m.machine.init(cfg, err)) return false;

    m.bridge = std::make_unique<PanelBridge>(m.machine.panel(), m.ws);
    m.ws.set_page(std::move(panel_html));
    std::string e;
    // A fixed port keeps the page's origin, and with it what the page remembers (knobs, volume), across launches.
    if (!m.ws.listen(8765, &e, "127.0.0.1") && !m.ws.listen(0, &e, "127.0.0.1")) { if (err) *err = "panel server: " + e; return false; }
    m.bridge->set_lcd_source([this](std::vector<uint8_t>& packed, int& w, int& h) {
        const VirtualLcd& v = m_->machine.lcd().refresh();
        w = v.width(); h = v.height();
        packed = PanelBridge::pack_1bpp(v.on_bitmap(), w, h);
        return true;
    });
    m.bridge->on_midi_in = [this](const std::vector<uint8_t>& b) { m_->page_midi.insert(m_->page_midi.end(), b.begin(), b.end()); };
    m.machine.on_midi_out = [this](unsigned port, uint8_t b, double ns) { m_->bridge->midi_out(port, b, ns); };

    Sh3Bus& bus = m.machine.bus();
    m.proll.rd8 = [&bus](uint32_t a) { return bus.read8(a); };
    m.proll.wr8 = [&bus](uint32_t a, uint8_t v) { bus.write8(a, v); };
    m.proll.now_ = [this] { return m_->machine.instructions(); };
    m.proll.lcd_bits = [this] { return m_->machine.lcd().refresh().on_bitmap(); };
    m.proll.press_exit = [this] {                          // EXIT (0x23) down now, up 3 M instructions later
        m_->machine.panel().set_switch(0x23, true);
        m_->exit_up_at = m_->machine.instructions() + 3000000;
    };
    if (auto* ram = bus.memory("sdram")) {                 // read the OS's values straight from SDRAM, as rs7000_boot does
        Panel& panel = m.machine.panel();
        m.knob_sync = std::make_unique<KnobSync>(
            [ram](uint32_t a) { const uint32_t o = a & 0x00FFFFFF; return o < ram->size() ? (*ram)[o] : uint8_t(0); },
            [&panel](unsigned s) { return panel.pot(s); });
        m.bridge->pot_view = [this](unsigned s) { return uint8_t(m_->knob_sync->shown(s)); };
    }
    m.machine.cpu().add_native(PianoRoll::kSeqTick, [this](Sh3Cpu&) { m_->proll.on_tick(); return false; });
    auto send = [this](const std::string& msg) { if (!msg.empty()) m_->bridge->send_text(msg); };
    m.bridge->on_proll = [this, send](bool on) { m_->proll.enabled = on; if (on) send(m_->proll.poll(true)); };
    m.bridge->on_proll_edit = [this, send](const Json& j) { send(m_->proll.apply(j)); };
    m.bridge->on_proll_close = [this] { m_->proll.close(); };
    m.bridge->on_switch = [this](unsigned code, bool down) { m_->proll.key(code, down); };
    return true;
}

uint16_t Engine::panel_port() const { return uint16_t(m_->ws.port()); }

void Engine::preroll(double seconds) {
    Impl& m = *m_;
    const uint64_t total = uint64_t(seconds * Machine::kSampleRate);
    for (uint64_t done = 0; done < total;) {
        const uint32_t n = uint32_t(std::min<uint64_t>(512, total - done));
        m.machine.render(m.pcm.data(), n);
        done += n;
        if ((done & 2047) < 512) m.bridge->service();
    }
}

void Engine::midi_in(const uint8_t* bytes, size_t n) {
    Impl& m = *m_;
    size_t h = m.head.load(std::memory_order_relaxed);
    const size_t t = m.tail.load(std::memory_order_acquire);
    for (size_t i = 0; i < n; ++i) {
        if (h - t >= kMidiRing) { stats.midi_dropped.fetch_add(n - i); break; }
        m.ring[h & (kMidiRing - 1)] = bytes[i];
        ++h;
    }
    m.head.store(h, std::memory_order_release);
}

void Engine::render(float* left, float* right, uint32_t frames) {
    Impl& m = *m_;
    const uint64_t t0 = now_us();
    uint32_t done = 0;
    while (done < frames) {
        const uint32_t n = std::min(frames - done, kMaxBlock);
        m.block_midi.clear();                               // MIDI that arrived since the last block, at frame 0
        auto add = [&m](const uint8_t* b, size_t len) {
            for (size_t k = 0; k < len; k += 3) {
                MidiIn mi;
                mi.len = uint8_t(std::min<size_t>(3, len - k));
                std::memcpy(mi.bytes, b + k, mi.len);
                m.block_midi.push_back(mi);
            }
        };
        if (!m.page_midi.empty()) { add(m.page_midi.data(), m.page_midi.size()); m.page_midi.clear(); }
        const size_t h = m.head.load(std::memory_order_acquire);
        size_t t = m.tail.load(std::memory_order_relaxed);
        if (h != t) {
            uint8_t tmp[256];
            while (t != h) {
                size_t k = 0;
                while (t != h && k < sizeof tmp) tmp[k++] = m.ring[t++ & (kMidiRing - 1)];
                add(tmp, k);
                stats.midi_bytes.fetch_add(k, std::memory_order_relaxed);
            }
            m.tail.store(t, std::memory_order_release);
        }
        m.machine.render(m.pcm.data(), n, m.block_midi.data(), m.block_midi.size());

        const double knob = m.bridge->master_volume_x1000 >= 0 ? m.bridge->master_volume_x1000 / 1000.0 : 1.0;
        const float g = rs7000swp::volume_to_gain(knob) * (1.0f / 32768.0f);
        for (uint32_t i = 0; i < n; ++i) {
            left[done + i] = float(m.pcm[2 * i]) * g;
            right[done + i] = float(m.pcm[2 * i + 1]) * g;
        }
        done += n;
        m.frames_since_service += n;
    }
    service_panel();
    if (m.frames_since_service >= 176) {                     // ~4 ms of audio
        m.frames_since_service = 0;
        const uint64_t s0 = now_us();
        m.bridge->service();
        const uint32_t su = uint32_t(now_us() - s0);
        if (su > stats.worst_service_us.load(std::memory_order_relaxed)) stats.worst_service_us.store(su, std::memory_order_relaxed);
    }
    if (snap_req_.exchange(false)) snapshot_now();
    const uint32_t us = uint32_t(now_us() - t0);
    stats.last_us.store(us, std::memory_order_relaxed);
    if (us > stats.worst_us.load(std::memory_order_relaxed)) stats.worst_us.store(us, std::memory_order_relaxed);
    if (double(us) > 1e6 * double(frames) / Machine::kSampleRate) stats.over_budget.fetch_add(1, std::memory_order_relaxed);
    stats.callbacks.fetch_add(1, std::memory_order_relaxed);
}

// After each block, on the audio thread, at rs7000_boot's rates: knob sync and the play head every 1 M instructions
// (25 ms), the OS's phrase every 2 M (50 ms), and the release of an EXIT the piano roll pressed.
void Engine::service_panel() {
    Impl& m = *m_;
    const uint64_t now = m.machine.instructions();
    if (m.knob_sync && now >= m.knob_next) {               // knob sync, every 1 M instructions (25 ms)
        m.knob_next = now + 1000000;
        for (unsigned s : m.knob_sync->step(now)) m.bridge->send_pot(s, uint8_t(m.knob_sync->shown(s)));
    }
    if (m.exit_up_at && now >= m.exit_up_at) { m.machine.panel().set_switch(0x23, false); m.exit_up_at = 0; }
    if (!m.proll.enabled) return;
    if (now >= m.proll_pos_next) {
        m.proll_pos_next = now + 1000000;
        const std::string msg = m.proll.position(double(out_latency_us_.load(std::memory_order_relaxed)) / 1e6);
        if (!msg.empty()) m.bridge->send_text(msg);
    }
    if (now >= m.proll_next) {
        m.proll_next = now + 2000000;
        const std::string msg = m.proll.poll(false);
        if (!msg.empty()) m.bridge->send_text(msg);
    }
}

void Engine::snapshot_now() {
    m_->snap_sram = m_->machine.sram();
    m_->snap_flash = m_->machine.flash_image();
    if (m_->machine.card_dirty()) m_->snap_card = m_->machine.take_card();
    snap_ready_.store(true);
}

bool Engine::take_snapshot(std::vector<uint8_t>& sram, std::vector<uint8_t>& flash, std::string* card_note) {
    if (!snap_ready_.exchange(false)) return false;
    sram = std::move(m_->snap_sram);
    flash = std::move(m_->snap_flash);
    if (auto card = std::move(m_->snap_card)) {            // off the audio thread: the export is file I/O
        rs7000sm::ExportReport rep;
        std::string err;
        const bool ok = rs7000sm::export_card(*card, m_->card_folder, {}, &rep, &err);
        if (card_note) *card_note = ok ? "card: " + std::to_string(rep.written) + " files written back" : "card: export failed: " + err;
    }
    return true;
}

std::string Engine::card_report() const { return m_->machine.card_report(); }

}  // namespace rs7k
