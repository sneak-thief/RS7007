#include "PluginProcessor.h"

#include "PluginEditor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "rs7000lcd/knob_sync.hpp"
#include "rs7000lcd/machine.hpp"
#include "rs7000lcd/mfx_restore.hpp"
#include "rs7000lcd/midi_pickup.hpp"
#include "rs7000lcd/panel.hpp"
#include "rs7000lcd/panel_bridge.hpp"
#include "rs7000lcd/piano_roll.hpp"
#include "rs7000lcd/sh3_cpu.hpp"
#include "rs7000lcd/rs7000_lcd.hpp"
#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/virtual_lcd.hpp"
#include "rs7000sm/host_card.hpp"
#include "rs7000sm/ssfdc.hpp"
#include "rs7000swp/audio_out.hpp"

namespace rs7007 {

using namespace rs7000lcd;

namespace {
uint64_t now_ms() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
constexpr double kRate = Machine::kSampleRate;
constexpr int kStateVersion = 2;                         // 2: + "machine" (the whole machine; README_VST3.md "Saving")

// MIDI OUT bytes -> whole messages (running status written out, real-time bytes on their own, SysEx collected).
struct MidiParser {
    uint8_t running = 0, buf[3] = {};
    int n = 0;
    bool in_sysex = false;
    std::vector<uint8_t> sysex;
    static int data_len(uint8_t s) {
        if (s < 0xF0) return (s & 0xE0) == 0xC0 ? 1 : 2;               // Cn / Dn: one data byte
        return s == 0xF2 ? 2 : (s == 0xF1 || s == 0xF3) ? 1 : 0;
    }
    template <typename F> void feed(uint8_t b, F&& emit) {
        if (b >= 0xF8) { emit(&b, 1); return; }                      // real time: anywhere, even inside SysEx
        if (b == 0xF0) { in_sysex = true; sysex.assign(1, b); return; }
        if (in_sysex) {
            if (b == 0xF7) { sysex.push_back(b); emit(sysex.data(), int(sysex.size())); in_sysex = false; return; }
            if (!(b & 0x80)) { if (sysex.size() < 65536) sysex.push_back(b); return; }
            in_sysex = false;                                          // a status byte ends it (unterminated)
        }
        if (b & 0x80) {
            buf[0] = b; n = 1;
            running = b < 0xF0 ? b : 0;
            if (data_len(b) == 0) { emit(buf, 1); n = 0; }
            return;
        }
        if (n == 0) { if (!running) return; buf[0] = running; n = 1; }
        buf[n++] = b;
        if (n == data_len(buf[0]) + 1) { emit(buf, n); n = 0; }
    }
};
}  // namespace

// (a whole image, or the raw bytes copied a piece at a time with the geometry they belong to)
struct Processor::CardCopy {
    std::unique_ptr<rs7000sm::NandImage> img;
    std::string folder;
    std::vector<uint8_t> raw{};
    rs7000sm::Geometry geometry{};
};

struct Processor::Engine {
    Machine machine;
    std::unique_ptr<KnobSync> knob_sync;
    std::unique_ptr<MidiPickup> pickup;
    std::unique_ptr<MfxRestore> mfx;
    std::vector<uint8_t> flash0;                         // the flash as the ROM file has it (saved only when it differs)
    std::string card_folder;
    std::vector<uint8_t> card_raw;                       // card_step's copy so far
    uint64_t card_writes = 0, card_since = 0;            // card_step: the writes seen, and when
    uint64_t knob_next = 0, mfx_next = 0, naming_next = 0, frames_since_service = 0;
    // 44.1 kHz -> the host's rate
    juce::LagrangeInterpolator rs[2];
    std::vector<float> fifo[2];
    size_t fifo_n = 0;
    std::vector<int16_t> pcm;
    adcin::AdcIn adc;                                    // the host's audio input -> the A/D converter's 44.1 kHz
    std::vector<int16_t> in_pcm;
    std::vector<MidiIn> midi_in;
    std::vector<uint8_t> msg, filtered;
    // MIDI OUT (both ports), with the emulated time of each byte
    struct OutByte { unsigned port; uint8_t b; double ns; };
    std::vector<OutByte> out;
    MidiParser parser[2];
    // the host's tempo as MIDI clock
    bool was_playing = false;
    double expect_ppq = 0;
    int64_t next_tick = 0;
    std::vector<std::pair<int, std::vector<uint8_t>>> clock_msgs;
    // the piano roll (docs/PIANO_ROLL.md), wired as rs7000_boot and the iPad app wire it; its window is the editor's
    PianoRoll proll;
    uint64_t proll_next = 0, proll_pos_next = 0, exit_up_at = 0;   // instruction counts
    std::vector<uint8_t> pending_midi;                   // the Piano Roll's keyboard -> MIDI IN at the next block
    double out_delay_s = 0;                              // sound queued after the machine (the resampler, the host's buffer)
    // I/O turbo: storage traffic in the last 0.25 s of emulated time, and 64 KB of it since the burst began, means
    // the OS is loading or saving (the rule rs7000_boot uses)
    uint64_t io_bytes = 0, io_last = 0, io_burst = 0;
    double sram_s = 0;                                   // seconds since the SRAM was last copied for its file
    bool io_busy() {
        const uint64_t b = machine.storage_bytes(), n = machine.instructions();
        if (b != io_bytes) {
            if (n - io_last > 10000000ull) io_burst = 0;   // a new burst
            io_burst += b - io_bytes;
            io_bytes = b;
            io_last = n;
        }
        return io_burst >= 65536 && n - io_last <= 10000000ull;
    }

    void services(PanelLink& link) {
        const uint64_t now = machine.instructions();
        if (knob_sync && now >= knob_next) {
            knob_next = now + 1000000;
            for (unsigned s : knob_sync->step(now)) link.send_pot(s, uint8_t(knob_sync->shown(s)));
        }
        if (mfx && now >= mfx_next) { mfx_next = now + 1000000; mfx->step(now); }
        if (now >= naming_next) {
            naming_next = now + 2000000;
            link.naming = PanelBridge::is_naming_page(machine.bus().read8(0x8C507803));
        }
        if (frames_since_service >= 176) {                // ~4 ms of audio
            frames_since_service = 0;
            link.service(machine.panel(), now_ms(),
                [this](std::vector<uint8_t>& bits) { bits = machine.lcd().refresh().on_bitmap(); return bits.size() == 240 * 64; },
                [this](bool on) { if (pickup) pickup->set_enabled(on); },
                [this](unsigned slot) { if (mfx) mfx->turned(slot); },
                [this, &link](const PanelEvent& e) {
                    switch (e.kind) {
                    case PanelEvent::Sw: proll.key(unsigned(e.a), e.b != 0); break;      // EDIT opens the Piano Roll
                    case PanelEvent::Proll: break;                                       // (link.proll_on, below)
                    case PanelEvent::ProllEdit: { Json j; if (Json::parse(e.s, &j)) link.proll_message(proll.apply(j)); break; }
                    case PanelEvent::ProllClose: proll.close(); break;
                    case PanelEvent::Midi: if (pending_midi.size() < 4096) pending_midi.insert(pending_midi.end(), e.s.begin(), e.s.end()); break;
                    default: break;
                    }
                });
        }
        if (exit_up_at && now >= exit_up_at) { machine.panel().set_switch(0x23, false); exit_up_at = 0; }
        if (const bool want = link.proll_on.load(); want != proll.enabled) {   // the menu item, whenever this machine started
            proll.enabled = want;
            if (want) link.proll_message(proll.poll(true));
        }
        if (proll.enabled) {
            if (now >= proll_pos_next) { proll_pos_next = now + 1000000; link.proll_message(proll.position(out_delay_s)); }   // the play head, 25 ms
            if (now >= proll_next) { proll_next = now + 2000000; link.proll_message(proll.poll(false)); }                  // the phrase, 50 ms
        }
    }
};

// ================================================================================================ settings
juce::File Processor::settings_file() {
    juce::PropertiesFile::Options o;
    o.applicationName = "RS7007";
    o.folderName = "RS7007";
    o.filenameSuffix = ".settings";
    o.osxLibrarySubFolder = "Application Support";
    return o.getDefaultFile();
}

void Processor::load_settings() {
    juce::PropertiesFile::Options o;
    o.applicationName = "RS7007"; o.folderName = "RS7007"; o.filenameSuffix = ".settings"; o.osxLibrarySubFolder = "Application Support";
    std::lock_guard<std::mutex> sg(settings_m_);
    juce::PropertiesFile f(o);
    std::lock_guard<std::mutex> g(roms_m_);
    roms_.flash = f.getValue("flash");
    roms_.sram = f.getValue("sram");
    roms_.style = f.getValue("style");
    roms_.wave = f.getValue("wave");
    roms_.card = f.getValue("card");
    roms_.wave_le = f.getBoolValue("wave_le", false);
    // tests and first runs: a folder with real.bin / ic93_style.bin / wave.bin (README_VST3.md)
    const juce::String dir = juce::SystemStats::getEnvironmentVariable("RS7007_ROMS", {});
    if (roms_.flash.isEmpty() && dir.isNotEmpty()) {
        const juce::File d(dir);
        auto pick = [&d](const char* name) { const juce::File x = d.getChildFile(name); return x.existsAsFile() ? x.getFullPathName() : juce::String(); };
        roms_.flash = pick("real.bin"); roms_.style = pick("ic93_style.bin"); roms_.wave = pick("wave.bin");
    }
    if (roms_.card.isEmpty()) roms_.card = juce::SystemStats::getEnvironmentVariable("RS7007_CARD", {});
    if (roms_.sram.isEmpty()) roms_.sram = juce::SystemStats::getEnvironmentVariable("RS7007_SRAM", {});
    swp_thread_ = f.getBoolValue("swp_thread", false);
}

void Processor::save_settings() {
    juce::PropertiesFile::Options o;
    o.applicationName = "RS7007"; o.folderName = "RS7007"; o.filenameSuffix = ".settings"; o.osxLibrarySubFolder = "Application Support";
    std::lock_guard<std::mutex> sg(settings_m_);
    juce::PropertiesFile f(o);
    RomPaths r = rom_paths();
    f.setValue("flash", r.flash); f.setValue("style", r.style); f.setValue("wave", r.wave); f.setValue("card", r.card);
    f.setValue("sram", r.sram);
    f.setValue("wave_le", r.wave_le);
    f.setValue("swp_thread", swp_thread_.load());
    f.saveIfNeeded();
}

RomPaths Processor::rom_paths() const { std::lock_guard<std::mutex> g(roms_m_); return roms_; }

void Processor::set_rom_paths(const RomPaths& p) {
    juce::String old_sram;
    { std::lock_guard<std::mutex> g(roms_m_); old_sram = roms_.sram; roms_ = p; }
    save_settings();
    // a newly chosen SRAM file that exists is loaded (the running machine's SRAM goes to the old file first); a new
    // file name is created from the running machine's SRAM
    const juce::File sf(p.sram);
    restart(p.sram.isNotEmpty() && p.sram != old_sram && sf.existsAsFile() && sf.getSize() == 0x20000);
}

void Processor::set_sram_file(const juce::String& path, bool load) {
    { std::lock_guard<std::mutex> g(roms_m_); roms_.sram = path; }
    save_settings();
    if (load) { restart(true); return; }           // (the running machine's SRAM goes to the old target first)
    {
        std::lock_guard<std::mutex> g(sram_file_m_);
        sram_target_ = path;
        sram_written_.clear();
    }
    juce::MemoryBlock s, f;
    bool changed = false;
    snapshot(s, f, changed);                        // writes the file now (keep_sram)
}

void Processor::read_mfx_settings(int mfx[4], int& fx) {
    juce::PropertiesFile::Options o;
    o.applicationName = "RS7007"; o.folderName = "RS7007"; o.filenameSuffix = ".settings"; o.osxLibrarySubFolder = "Application Support";
    std::lock_guard<std::mutex> sg(settings_m_);
    juce::PropertiesFile f(o);
    for (int i = 0; i < 4; ++i) mfx[i] = f.containsKey("mfx" + juce::String(i + 1)) ? std::clamp(f.getIntValue("mfx" + juce::String(i + 1)), 0, 255) : -1;
    fx = f.containsKey("fx") ? std::clamp(f.getIntValue("fx"), 0, 7) : -1;
}

void Processor::keep_sram(const std::vector<uint8_t>& sram) {
    // the MASTER EFFECT knobs and the effect type: the OS does not keep them in the SRAM (MfxRestore puts them back)
    uint8_t p[PanelLink::kSlots];
    link.pots(p);
    const int now[5] = {p[MfxRestore::kSlots[0]], p[MfxRestore::kSlots[1]], p[MfxRestore::kSlots[2]], p[MfxRestore::kSlots[3]], link.fx_pos.load()};
    std::lock_guard<std::mutex> g(sram_file_m_);
    if (std::memcmp(now, mfx_written_, sizeof now) != 0) {
        juce::PropertiesFile::Options o;
        o.applicationName = "RS7007"; o.folderName = "RS7007"; o.filenameSuffix = ".settings"; o.osxLibrarySubFolder = "Application Support";
        std::lock_guard<std::mutex> sg(settings_m_);
        juce::PropertiesFile f(o);
        for (int i = 0; i < 4; ++i) f.setValue("mfx" + juce::String(i + 1), now[i]);
        f.setValue("fx", now[4]);
        if (f.saveIfNeeded()) std::memcpy(mfx_written_, now, sizeof now);
    }
    if (sram_target_.isEmpty() || sram.size() != 0x20000 || sram == sram_written_) return;
    const juce::File target(sram_target_);
    juce::TemporaryFile tmp(target);                     // (written whole, then put in place)
    const bool ok = tmp.getFile().replaceWithData(sram.data(), sram.size()) && tmp.overwriteTargetFileWithTemporary();
    if (ok) sram_written_ = sram;
    else { std::lock_guard<std::mutex> s(status_m_); card_note_ = "SRAM: cannot write " + target.getFullPathName(); }
}

juce::String Processor::status_text() const { std::lock_guard<std::mutex> g(status_m_); return status_msg_; }
void Processor::card_step(Engine& e, int samples) {
    Machine& m = e.machine;
    const rs7000sm::NandImage* img = m.card_dirty() && !e.card_folder.empty() ? m.card_image() : nullptr;
    const uint64_t writes = img ? m.card_writes() : 0, now = m.instructions();
    if (!img || writes != e.card_writes) {             // nothing to copy, or written again: start over
        e.card_writes = writes;
        e.card_since = now;
        e.card_raw.clear();
        return;
    }
    if (now - e.card_since < 40000000ull) return;      // (1 s of the machine's time without a write: the OS is done)
    const std::vector<uint8_t>& raw = img->bytes();
    e.card_raw.reserve(raw.size());                    // (no pages touched yet)
    const size_t at = e.card_raw.size(), n = std::min(raw.size() - at, size_t(std::max(samples, 32)) * 2048);
    e.card_raw.insert(e.card_raw.end(), raw.begin() + std::ptrdiff_t(at), raw.begin() + std::ptrdiff_t(at + n));
    if (e.card_raw.size() < raw.size()) return;
    std::unique_lock<std::mutex> g(snap_m_, std::try_to_lock);
    if (!g.owns_lock()) return;                        // (next block)
    snap_card_.reset(new CardCopy{nullptr, e.card_folder, std::move(e.card_raw), img->geometry()});
    e.card_raw = {};
    m.card_written_back();
    card_pending_ = true;
}

void Processor::export_pending_card() {
    std::lock_guard<std::mutex> one(export_m_);
    std::unique_ptr<CardCopy> card;
    {
        std::lock_guard<std::mutex> s(snap_m_);
        card = std::move(snap_card_);
    }
    if (!card || card->folder.empty()) return;
    if (!card->img && !card->raw.empty()) {
        card->img = std::make_unique<rs7000sm::NandImage>(card->geometry);
        card->img->bytes() = std::move(card->raw);
    }
    if (!card->img) return;
    rs7000sm::ExportReport rep;                        // what the OS wrote to the card, back into its folder
    std::string err;
    const bool ok = rs7000sm::export_card(*card->img, card->folder, {}, &rep, &err);
    std::lock_guard<std::mutex> g(status_m_);
    card_note_ = ok ? "card: " + juce::String(int(rep.written)) + " files written back" : "card: export failed: " + juce::String(err);
}

juce::String Processor::card_note() const { std::lock_guard<std::mutex> g(status_m_); return card_note_; }

// ================================================================================================ life cycle
Processor::Processor()
    // "Audio In": the sampling input (the A/D converter), off until the host routes something in (a sidechain / aux input)
    : AudioProcessor(BusesProperties().withInput("Audio In", juce::AudioChannelSet::stereo(), false)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {
    load_settings();
    turbo_allowed_ = juce::SystemStats::getEnvironmentVariable("RS7007_NO_IO_TURBO", {}).isEmpty();
    turbo_log_ = juce::SystemStats::getEnvironmentVariable("RS7007_TURBO_LOG", {}).isNotEmpty();
    turbo_ = std::thread([this] { turbo_main(); });
}

Processor::~Processor() {
    // what the OS wrote to the card goes back to the folder
    juce::MemoryBlock s, f; bool fc = false;
    if (status_ == Status::Running) snapshot(s, f, fc);
    turbo_quit_ = true;
    if (turbo_.joinable()) turbo_.join();
    stop_engine();
    export_pending_card();
}

// ================================================================================ second core, saves, dropout counts
void Processor::set_swp_thread(bool on) {
    if (swp_thread_.exchange(on) == on) return;
    save_settings();
    SaveHold hold(*this);
    std::lock_guard<std::mutex> g(eng_m_);
    if (eng_) eng_->machine.set_swp_thread(on);
}

Processor::SaveHold::SaveHold(Processor& p) : proc(p), one(p.save_m_) {
    // wait for the end of an audio block (if the host is running audio): what is done then runs in the time the audio
    // thread would be idle
    const double block_ms = proc.block_us_.load() / 1000.0;
    const uint64_t last = proc.last_block_ms_.load();
    if (last && double(now_ms() - last) < std::max(250.0, 4 * block_ms)) {
        const uint32_t done = proc.blocks_done_.load(std::memory_order_acquire);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::microseconds(int64_t(1000 * std::max(20.0, 2 * block_ms)));
        while (proc.blocks_done_.load(std::memory_order_acquire) == done && std::chrono::steady_clock::now() < deadline)
            std::this_thread::yield();                  // (a sleep can last 15 ms on Windows: longer than a block)
    }
    proc.save_seq_.fetch_add(1, std::memory_order_acq_rel);
}

Processor::SaveHold::~SaveHold() { proc.save_seq_.fetch_add(1, std::memory_order_acq_rel); }

Processor::Dropouts Processor::dropouts() const {
    return {drop_late_.load(), drop_busy_.load(), drop_loading_.load(), drop_worst_.load()};
}

void Processor::reset_dropouts() {
    drop_late_ = 0; drop_busy_ = 0; drop_loading_ = 0; drop_worst_ = 0;
}

// The I/O turbo's worker: while turbo_on_ is set it owns the machine, in slices of about 20 ms (between them the
// message thread can take a snapshot or stop the engine), and runs it unpaced with the sound muted, as rs7000_boot
// does.  The panel, its LCD and the Piano Roll keep being served.  It hands back when the OS's storage traffic stops
// (or after 10 minutes of it, so a stuck burst cannot keep the sound off).
void Processor::turbo_main() {
    using clk = std::chrono::steady_clock;
    std::vector<int16_t> pcm(2 * 512);
    clk::time_point began{};
    bool running = false;
    uint64_t insn0 = 0;
    while (!turbo_quit_.load()) {
        if (!turbo_on_.load()) {
            running = false;
            if (sram_dirty_.exchange(false)) {               // the SRAM file, off the audio thread
                std::vector<uint8_t> s;
                { std::lock_guard<std::mutex> sl(sram_m_); s.swap(sram_pending_); }
                keep_sram(s);
            }
            if (card_pending_.exchange(false)) export_pending_card();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        if (!running) { running = true; began = clk::now(); }
        {
            std::lock_guard<std::mutex> g(eng_m_);
            if (!eng_ || status_ != Status::Running) { turbo_on_ = false; continue; }
            Engine& e = *eng_;
            const auto t0 = clk::now();
            bool busy = true;
            while (busy && clk::now() - t0 < std::chrono::milliseconds(20)) {
                if (const unsigned s = unsigned(valid_cpu_speed(cpu_speed.load())); e.machine.cpu_speed() != s) e.machine.set_cpu_speed(s);
                e.machine.set_idle_skip(idle_skip.load()); e.machine.set_tick_wake(tick_wake.load());
                e.machine.set_output_mutes(dac_model.load());
                e.machine.render(pcm.data(), 512);
                e.out.clear();                             // (MIDI OUT during a load is not sent on)
                e.frames_since_service += 512;
                e.services(link);
                busy = e.io_busy() && !e.machine.stopped();
            }
            e.machine.sync_state_copy(256);                // (4 MB at most: what a save will not have to copy)
            serve_snapshot(e);
            if (insn0 == 0) insn0 = e.machine.instructions();
            if (!busy || clk::now() - began > std::chrono::minutes(10)) {
                if (turbo_log_)
                    std::fprintf(stderr, "I/O turbo: %.1f s of emulated time in %.1f s\n", double(e.machine.instructions() - insn0) * 25e-9,
                                 std::chrono::duration<double>(clk::now() - began).count());
                insn0 = 0;
                for (auto& r : e.rs) r.reset();
                e.fifo_n = 0;
                turbo_on_ = false;
            }
        }
        std::this_thread::yield();
    }
}

// The whole machine for the project.  The engine is held only for Machine::capture_state (a few ms: the sample memory
// comes from the machine's running copy of it), right after an audio block; the audio thread waits if it comes early.
// Put together and compressed outside it (most of the memory is empty).
bool Processor::machine_state(juce::MemoryBlock& out) {
    if (status_ != Status::Running) return false;
    // (a second save meanwhile would find the sample copy taken, and copy 64 MB itself while the audio waits)
    std::lock_guard<std::mutex> one(capture_m_);
    rs7000lcd::StateCapture cap;
    cap.prepare();
    {
        SaveHold hold(*this);
        std::lock_guard<std::mutex> g(eng_m_);
        if (!eng_ || eng_->machine.stopped()) return false;
        eng_->machine.capture_state(cap);
    }
    std::vector<uint8_t> raw;
    cap.assemble(raw);
    juce::MemoryOutputStream mo(out, false);
    {
        juce::GZIPCompressorOutputStream gz(mo, 1);   // zlib, the fastest level
        gz.write(raw.data(), raw.size());
        gz.flush();
    }
    mo.flush();
    return out.getSize() > 0;
}

void Processor::serve_snapshot(Engine& e) {
    if (!snap_req_.exchange(false)) return;
    std::lock_guard<std::mutex> g(snap_m_);
    snap_sram_ = e.machine.sram();
    std::vector<uint8_t> f = e.machine.flash_image();
    snap_flash_changed_ = f != e.flash0;
    snap_flash_ = snap_flash_changed_ ? std::move(f) : std::vector<uint8_t>();
    if (e.machine.has_card() && e.machine.card_dirty()) snap_card_.reset(new CardCopy{e.machine.take_card(), e.card_folder});
    snap_done_ = true;
    snap_cv_.notify_all();
}

bool Processor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    const auto in = layouts.getMainInputChannelSet();
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
        && (in.isDisabled() || in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo());
}

void Processor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    {
        std::lock_guard<std::mutex> g(eng_m_);
        host_rate_ = sampleRate > 0 ? sampleRate : 44100;
        max_block_ = std::max(64, samplesPerBlock);
        if (eng_) { for (auto& r : eng_->rs) r.reset(); eng_->fifo_n = 0; }
        dac_.prepare(dacmodel::ak4393_rs7000(), kRate, host_rate_, 2);   // (once per rate: ~0.1 s)
        dac_.reset();
    }
    prepared_ = true;
    if (status_ == Status::Idle) start_boot(false);
}

void Processor::releaseResources() {}

void Processor::start_boot(bool) {
    stop_engine();
    const RomPaths r = rom_paths();
    if (r.flash.isEmpty() || r.wave.isEmpty()) {
        status_ = Status::NeedRoms;
        std::lock_guard<std::mutex> g(status_m_);
        status_msg_ = "Choose the ROM images: Setup";
        return;
    }
    status_ = Status::Booting;
    { std::lock_guard<std::mutex> g(status_m_); status_msg_ = "Booting ..."; }
    const uint64_t gen = ++gen_;
    boot_ = std::thread([this, s = saved_, r, gen]() mutable { boot_main(std::move(s), r, gen); });
}

void Processor::stop_engine() {
    boot_abort_ = true;
    if (boot_.joinable()) boot_.join();
    boot_abort_ = false;
    std::lock_guard<std::mutex> g(eng_m_);
    eng_.reset();
}

void Processor::restart(bool from_sram_file) {
    if (status_ == Status::Running) {               // keep what the OS has saved so far
        juce::MemoryBlock s, f; bool changed = false;
        if (snapshot(s, f, changed)) {
            saved_.sram = s;
            if (changed) saved_.flash = f; else saved_.flash.reset();
            uint8_t p[PanelLink::kSlots]; link.pots(p);
            std::memcpy(saved_.pots, p, sizeof p); saved_.have_pots = true;
        }
    }
    if (from_sram_file) saved_.sram.reset();         // boot_main loads the SRAM file instead
    saved_.machine.reset();                          // a cold boot is a boot
    status_ = Status::Idle;
    start_boot(true);
}

void Processor::boot_main(Saved saved, RomPaths roms, uint64_t gen) {
    const auto t_boot = std::chrono::steady_clock::now();
    auto fail = [this](const juce::String& m) {
        std::lock_guard<std::mutex> g(status_m_);
        status_msg_ = m;
        status_ = Status::Failed;
    };
    auto load = [](const juce::String& path, std::vector<uint8_t>& out, juce::String& err) {
        if (path.isEmpty()) return true;
        juce::MemoryBlock mb;
        const juce::File f(path);
        if (!f.existsAsFile() || !f.loadFileAsData(mb)) { err = "cannot read " + path; return false; }
        out.assign(static_cast<const uint8_t*>(mb.getData()), static_cast<const uint8_t*>(mb.getData()) + mb.getSize());
        return true;
    };
    export_pending_card();                             // before the card is built from its folder again
    auto e = std::make_unique<Engine>();
    MachineConfig cfg;
    juce::String err;
    if (!load(roms.flash, e->flash0, err) || !load(roms.style, cfg.style, err) || !load(roms.wave, cfg.wave, err)) { fail(err); return; }
    if (saved.flash.getSize() == e->flash0.size() && saved.flash.getSize() > 0)
        cfg.flash.assign(static_cast<const uint8_t*>(saved.flash.getData()), static_cast<const uint8_t*>(saved.flash.getData()) + saved.flash.getSize());
    else
        cfg.flash = e->flash0;
    cfg.wave_little_endian = roms.wave_le;
    if (saved.sram.getSize() > 0)
        cfg.sram.assign(static_cast<const uint8_t*>(saved.sram.getData()), static_cast<const uint8_t*>(saved.sram.getData()) + saved.sram.getSize());
    // No project (a new instance, or a newly chosen SRAM file): the SRAM file and the MASTER EFFECT knobs from the
    // settings.  The running machine's SRAM goes to this file from now on.
    const bool fresh = saved.sram.getSize() == 0;
    std::vector<uint8_t> from_file;
    if (roms.sram.isNotEmpty()) {
        juce::MemoryBlock mb;
        const juce::File sf(roms.sram);
        if (fresh && sf.existsAsFile() && sf.getSize() == 0x20000 && sf.loadFileAsData(mb) && mb.getSize() == 0x20000) {
            from_file.assign(static_cast<const uint8_t*>(mb.getData()), static_cast<const uint8_t*>(mb.getData()) + mb.getSize());
            cfg.sram = from_file;
        }
    }
    {
        std::lock_guard<std::mutex> g(sram_file_m_);
        sram_target_ = roms.sram;
        sram_written_ = from_file;
    }
    int mfx_file[4] = {-1, -1, -1, -1}, fx_file = -1;
    if (fresh && !saved.have_pots) read_mfx_settings(mfx_file, fx_file);
    if (roms.card.isNotEmpty() && juce::File(roms.card).isDirectory()) cfg.card_folder = roms.card.toStdString();
    e->card_folder = cfg.card_folder;
    cfg.jit = true;
    cfg.swp_thread = false;
    cfg.cpu_speed = unsigned(valid_cpu_speed(cpu_speed.load()));
    cfg.idle_skip = idle_skip.load();
    cfg.tick_wake = tick_wake.load();
    // The card is made as big as the folder needs: 64 MB, else 128 MB (the largest SmartMedia).  A folder that does
    // not fit even then leaves the slot empty, and Setup says so.
    juce::String card_msg;
    for (int mb : {64, 128, 0}) {
        if (mb == 0) {
            if (cfg.card_folder.empty()) break;
            card_msg = "card: the folder holds more than a 128 MB card takes; no card inserted";
            cfg.card_folder.clear();
            e->card_folder.clear();
        } else cfg.card_mb = mb;
        std::string ierr;
        if (e->machine.init(cfg, &ierr)) {
            if (!cfg.card_folder.empty()) card_msg = "card: " + juce::String(e->machine.card_report());
            break;
        }
        const bool full = ierr.find("card full") != std::string::npos;
        if (!full || mb == 0) { fail("cannot start: " + juce::String(ierr)); return; }
        auto fresh = std::make_unique<Engine>();                 // (a machine is initialised once)
        fresh->flash0 = std::move(e->flash0);
        fresh->card_folder = e->card_folder;
        e = std::move(fresh);
    }
    if (card_msg.isNotEmpty()) { std::lock_guard<std::mutex> g(status_m_); card_note_ = card_msg; }
    if (boot_abort_) return;

    Machine& m = e->machine;
    Panel& panel = m.panel();
    if (saved.have_pots)
        for (unsigned s = 0; s < Panel::kSlots; ++s) if (s != Panel::kPadVelocitySlot) panel.set_pot(s, saved.pots[s]);
    panel.set_pot(Panel::kPadVelocitySlot, 200);
    for (int i = 0; i < 4; ++i) if (mfx_file[i] >= 0) panel.set_pot(MfxRestore::kSlots[i], uint8_t(mfx_file[i]));
    if (fx_file >= 0) link.fx_pos = fx_file;
    {
        uint8_t p[PanelLink::kSlots];
        for (unsigned s = 0; s < Panel::kSlots; ++s) p[s] = panel.pot(s);
        link.set_pots(p);
    }
    link.reset_view_state();
    if (auto* ram = m.bus().memory("sdram")) {
        auto rd = [ram](uint32_t a) { const uint32_t o = a & 0x00FFFFFF; return o < ram->size() ? (*ram)[o] : uint8_t(0); };
        e->knob_sync = std::make_unique<KnobSync>(rd, [&panel](unsigned s) { return panel.pot(s); });
        e->pickup = std::make_unique<MidiPickup>(rd);
        e->pickup->set_enabled(link.pickup.load());
    }
    e->mfx = std::make_unique<MfxRestore>([&panel](unsigned s) { return panel.pot(s); }, [&panel](unsigned s, uint8_t v) { panel.set_pot(s, v); });
    if (saved.have_pots) for (unsigned s : MfxRestore::kSlots) e->mfx->request(s, saved.pots[s], 0);
    else for (int i = 0; i < 4; ++i) if (mfx_file[i] >= 0) e->mfx->request(MfxRestore::kSlots[i], uint8_t(mfx_file[i]), 0);
    e->out.reserve(8192);
    m.on_midi_out = [eng = e.get()](unsigned port, uint8_t b, double ns) {
        if (eng->out.size() < 65536) eng->out.push_back({port, b, ns});
    };
    e->pcm.resize(8192 * 2);
    {
        Engine* eng = e.get();
        Sh3Bus& bus = m.bus();
        eng->proll.rd8 = [&bus](uint32_t a) { return bus.read8(a); };
        eng->proll.wr8 = [&bus](uint32_t a, uint8_t v) { bus.write8(a, v); };
        eng->proll.now_ = [eng] { return eng->machine.instructions(); };
        eng->proll.lcd_bits = [eng] { return eng->machine.lcd().refresh().on_bitmap(); };
        eng->proll.press_exit = [eng] {                      // EXIT (0x23) down now, up 3 M instructions later
            eng->machine.panel().set_switch(0x23, true);
            eng->exit_up_at = eng->machine.instructions() + 3000000;
        };
        m.cpu().add_native(PianoRoll::kSeqTick, [eng](Sh3Cpu&) { eng->proll.on_tick(); return false; });
    }

    // A project with the whole machine: it goes on where it was saved (no boot, no load from the card).  If that
    // state does not fit this machine (another flash, another sample memory size, a damaged project), boot as before
    // from the project's SRAM.
    if (saved.machine.getSize() > 0) {
        juce::MemoryInputStream mi(saved.machine, false);
        juce::GZIPDecompressorInputStream gz(&mi, false, juce::GZIPDecompressorInputStream::zlibFormat);
        juce::MemoryBlock raw;
        gz.readIntoMemoryBlock(raw);
        std::string lerr;
        const bool restored = raw.getSize() > 0 && m.load_state(static_cast<const uint8_t*>(raw.getData()), raw.getSize(), &lerr);
        if (turbo_log_)
            std::fprintf(stderr, "machine state: %s (%zu bytes), %.2f s after the boot thread started\n", restored ? "restored" : lerr.c_str(),
                         size_t(raw.getSize()), std::chrono::duration<double>(std::chrono::steady_clock::now() - t_boot).count());
        if (restored) {
            uint8_t p[PanelLink::kSlots];
            for (unsigned s = 0; s < Panel::kSlots; ++s) p[s] = panel.pot(s);
            link.set_pots(p);
            if (e->mfx) e->mfx = std::make_unique<MfxRestore>([&panel](unsigned s) { return panel.pot(s); },
                                                              [&panel](unsigned s, uint8_t v) { panel.set_pot(s, v); });   // (nothing to put back)
            e->io_bytes = m.storage_bytes();
            {
                std::lock_guard<std::mutex> g(eng_m_);
                e->machine.set_swp_thread(swp_thread_.load());
                eng_ = std::move(e);
            }
            { std::lock_guard<std::mutex> g(status_m_); status_msg_ = {}; }
            status_ = Status::Running;
            return;
        }
        { std::lock_guard<std::mutex> g(status_m_); card_note_ = "the project's machine state was not used (" + juce::String(lerr.empty() ? "unreadable" : lerr) + "); booted from its SRAM"; }
        saved.machine.reset();
        boot_main(std::move(saved), roms, gen);              // (a machine that failed to load is not used again)
        return;
    }

    // the first two seconds of the boot here (they are the slow ones: the JIT translates the OS's code)
    const uint64_t total = uint64_t(2.0 * kRate);
    for (uint64_t done = 0; done < total && !boot_abort_;) {
        const uint32_t n = uint32_t(std::min<uint64_t>(512, total - done));
        if (const unsigned s = unsigned(valid_cpu_speed(cpu_speed.load())); m.cpu_speed() != s) m.set_cpu_speed(s);
        m.set_idle_skip(idle_skip.load()); m.set_tick_wake(tick_wake.load());
        m.set_output_mutes(dac_model.load());
        m.render(e->pcm.data(), n);
        e->out.clear();
        done += n;
        e->frames_since_service += n;
        e->services(link);
    }
    if (boot_abort_ || gen != gen_.load()) return;
    e->io_bytes = m.storage_bytes();
    m.sync_state_copy(SIZE_MAX);
    {
        std::lock_guard<std::mutex> g(eng_m_);
        e->machine.set_swp_thread(swp_thread_.load());
        eng_ = std::move(e);
    }
    {
        std::lock_guard<std::mutex> g(status_m_);
        status_msg_ = {};
    }
    status_ = Status::Running;
}

// ================================================================================================ audio
void Processor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    juce::ScopedNoDenormals nd;
    // at every return: how long the block took (Setup's dropout counts), and a waiting SaveHold may start
    struct BlockEnd {
        Processor& p;
        std::chrono::steady_clock::time_point t0;
        double seconds;                                    // what the block plays for (a splinter counts as 32 samples)
        bool timed;
        ~BlockEnd() {
            p.blocks_done_.fetch_add(1, std::memory_order_release);
            if (!timed || p.status_.load() != Status::Running) return;
            const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            if (took > seconds) p.drop_late_.fetch_add(1);
            const int pct = int(std::min(9999.0, 100.0 * took / seconds));
            if (pct > p.drop_worst_.load()) p.drop_worst_.store(pct);
        }
    } block_end{*this, std::chrono::steady_clock::now(), std::max(buffer.getNumSamples(), 32) / std::max(1.0, host_rate_),
                !isNonRealtime() && buffer.getNumSamples() > 0};
    last_block_ms_ = now_ms();
    block_us_ = uint32_t(1e6 * block_end.seconds);

    const uint32_t save_before = save_seq_.load(std::memory_order_acquire);
    std::unique_lock<std::mutex> lk(eng_m_, std::try_to_lock);
    if (!lk.owns_lock() && !turbo_on_.load()) {
        // a save is taking the machine (a few ms): waiting beats a silent block
        const uint32_t save_now = save_seq_.load(std::memory_order_acquire);
        if ((save_now & 1u) || save_now != save_before) lk.lock();
    }
    if (!lk.owns_lock() || !eng_ || turbo_on_.load()) {    // (turbo: the worker runs the machine; silence here)
        if (status_.load() == Status::Running) {
            if (turbo_on_.load()) drop_loading_.fetch_add(1);
            else if (!lk.owns_lock()) drop_busy_.fetch_add(1);
        }
        buffer.clear();
        midi.clear();
        return;
    }
    Engine& e = *eng_;
    // AUDIO IN: the host's input to the A/D converter at 44.1 kHz.  Read first: input and output share the buffer.
    if (getBusCount(true) > 0 && getBus(true, 0)->isEnabled()) {
        const int ic = getChannelCountOfBus(true, 0);
        const int n = buffer.getNumSamples();
        if (ic > 0 && ic <= buffer.getNumChannels() && n > 0) {
            auto ib = getBusBuffer(buffer, true, 0);
            if (std::fabs(e.adc.rate() - host_rate_) > 1e-6) e.adc.prepare(host_rate_);
            const float* l = ib.getReadPointer(0);
            const float* r = ic > 1 ? ib.getReadPointer(1) : l;
            e.in_pcm.clear();
            e.adc.process(l, r, n, 1.0f, e.in_pcm);
            if (!e.in_pcm.empty()) e.machine.audio_input(e.in_pcm.data(), e.in_pcm.size() / 2);
        }
    } else if (e.adc.rate() > 0) e.adc.reset();           // (off: starts clean when it is routed again)
    render_engine(e, buffer, midi);
    e.machine.sync_state_copy(16);                         // (256 KB at most, usually nothing)
    card_step(e, buffer.getNumSamples());
    serve_snapshot(e);
    e.sram_s += double(buffer.getNumSamples()) / host_rate_;
    if (e.sram_s >= 10) {                                 // every 10 s: the SRAM for its file (the worker writes it)
        std::unique_lock<std::mutex> sl(sram_m_, std::try_to_lock);
        if (sl.owns_lock()) { e.sram_s = 0; sram_pending_ = e.machine.sram(); sram_dirty_ = true; }
    }
    // (not while the host renders offline: it already runs the machine as fast as it goes, and wants every block)
    if (e.io_busy() && turbo_allowed_ && !isNonRealtime() && !e.machine.stopped()) turbo_on_ = true;   // the OS loads or saves: the worker takes over
}

void Processor::render_engine(Engine& e, juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    const int N = buffer.getNumSamples();
    const bool dac = dac_model.load();                     // the output DAC model: through its filter at every rate
    const bool same_rate = std::fabs(host_rate_ - kRate) < 0.5;
    const bool direct = !dac && same_rate;
    const double ratio = same_rate ? 1.0 : kRate / host_rate_;   // 44.1 kHz frames per host frame
    const size_t have = e.fifo_n;
    // (at 44.1 kHz the DAC filter takes exactly a frame per frame: no frames ahead, no latency beyond the DAC's own)
    size_t M = direct || (dac && same_rate) ? size_t(N) : size_t(std::max<long>(1, long(std::ceil(N * ratio)) + 4 - long(have)));
    if (e.pcm.size() < 2 * M) e.pcm.resize(2 * M);          // (only for a host block over 8192 frames)
    auto frame_of = [&](int pos) -> uint32_t {
        if (direct) return uint32_t(std::clamp(pos, 0, int(M) - 1));
        return uint32_t(std::clamp(long(std::floor(pos * ratio)) - long(have), 0L, long(M) - 1));
    };

    // ---- MIDI to the RS7000's MIDI IN: the host's (through MIDI CC Pickup) and the host's tempo as clock ----
    e.midi_in.clear();
    auto add = [&](uint32_t f, const uint8_t* b, size_t len) {
        for (size_t k = 0; k < len; k += 3) {
            MidiIn mi;
            mi.frame = f;
            mi.len = uint8_t(std::min<size_t>(3, len - k));
            std::memcpy(mi.bytes, b + k, mi.len);
            e.midi_in.push_back(mi);
        }
    };
    e.clock_msgs.clear();
    if (host_clock.load()) {
        auto* ph = getPlayHead();
        auto pos = ph ? ph->getPosition() : juce::Optional<juce::AudioPlayHead::PositionInfo>();
        const bool playing = pos && pos->getIsPlaying() && pos->getPpqPosition() && pos->getBpm() && *pos->getBpm() > 0;
        if (playing) {
            const double ppq0 = std::max(0.0, *pos->getPpqPosition()), per_sample = *pos->getBpm() / 60.0 / host_rate_;
            auto locate = [&](bool stop_first) {
                if (stop_first) e.clock_msgs.push_back({0, {0xFC}});
                const int six = int(std::floor(ppq0 * 4 + 1e-6));
                if (six == 0) e.clock_msgs.push_back({0, {0xFA}});
                else { e.clock_msgs.push_back({0, {0xF2, uint8_t(six & 0x7F), uint8_t((six >> 7) & 0x7F)}}); e.clock_msgs.push_back({0, {0xFB}}); }
                e.next_tick = int64_t(std::ceil(ppq0 * 24 - 1e-6));
            };
            if (!e.was_playing) locate(false);
            else if (std::fabs(ppq0 - e.expect_ppq) > 0.05) locate(true);     // the host jumped (a loop, a locate)
            const double end = ppq0 + N * per_sample;
            for (; double(e.next_tick) / 24.0 < end; ++e.next_tick) {
                const int p = std::clamp(int((double(e.next_tick) / 24.0 - ppq0) / per_sample), 0, N - 1);
                e.clock_msgs.push_back({p, {0xF8}});
            }
            e.expect_ppq = end;
        } else if (e.was_playing) e.clock_msgs.push_back({0, {0xFC}});
        e.was_playing = playing;
    } else e.was_playing = false;

    size_t ci = 0;
    const uint64_t insn = e.machine.instructions();
    auto add_clock_until = [&](int pos) {
        for (; ci < e.clock_msgs.size() && e.clock_msgs[ci].first <= pos; ++ci)
            add(frame_of(e.clock_msgs[ci].first), e.clock_msgs[ci].second.data(), e.clock_msgs[ci].second.size());
    };
    for (const auto meta : midi) {
        add_clock_until(meta.samplePosition);
        const uint8_t* b = meta.data;
        e.msg.assign(b, b + meta.numBytes);
        if (e.pickup && e.pickup->enabled()) {
            e.filtered = e.pickup->filter(e.msg, insn);
            add(frame_of(meta.samplePosition), e.filtered.data(), e.filtered.size());
        } else add(frame_of(meta.samplePosition), e.msg.data(), e.msg.size());
    }
    add_clock_until(N);
    if (!e.pending_midi.empty()) {                         // the Piano Roll's keyboard: at the start of this block
        add(0, e.pending_midi.data(), e.pending_midi.size());
        e.pending_midi.clear();
    }
    e.out_delay_s = (double(e.fifo_n) / kRate) + double(N) / host_rate_;
    midi.clear();

    // ---- the machine ----
    e.out.clear();
    if (const unsigned s = unsigned(valid_cpu_speed(cpu_speed.load())); e.machine.cpu_speed() != s) e.machine.set_cpu_speed(s);
    e.machine.set_idle_skip(idle_skip.load()); e.machine.set_tick_wake(tick_wake.load());
    e.machine.set_output_mutes(dac);
    const double ns0 = double(e.machine.instructions()) * Machine::kNsPerInsn;
    e.machine.render(e.pcm.data(), M, e.midi_in.data(), e.midi_in.size());
    e.frames_since_service += M;
    const float g = rs7000swp::volume_to_gain(link.master_vol.load()) * (1.0f / 32768.0f);
    const int nch = buffer.getNumChannels();
    if (direct) {
        for (int c = 0; c < std::min(nch, 2); ++c) {
            float* d = buffer.getWritePointer(c);
            for (int i = 0; i < N; ++i) d[i] = float(e.pcm[size_t(2 * i + c)]) * g;
        }
    } else {
        for (int c = 0; c < 2; ++c) {
            auto& f = e.fifo[c];
            if (f.size() < have + M) f.resize(have + M + 4096);
            for (size_t i = 0; i < M; ++i) f[have + i] = float(e.pcm[2 * i + size_t(c)]) * g;
        }
        e.fifo_n = have + M;
        int used = 0;
        if (dac) {
            if (!dac_.ready() || std::fabs(dac_.ratio() - ratio) > 1e-9) dac_.prepare(dacmodel::ak4393_rs7000(), kRate, host_rate_, 2);
            if (!dac_was_on_ || dac_eng_ != &e) { dac_.reset(); dac_eng_ = &e; }
            const float* in[2] = {e.fifo[0].data(), e.fifo[1].data()};
            float* out[2] = {nch > 0 ? buffer.getWritePointer(0) : nullptr, nch > 1 ? buffer.getWritePointer(1) : nullptr};
            used = dac_.process(in, int(e.fifo_n), out, N);
            for (auto& r : e.rs) r.reset();                // (ready for a switch back)
        } else
            for (int c = 0; c < std::min(nch, 2); ++c) used = e.rs[c].process(ratio, e.fifo[c].data(), buffer.getWritePointer(c), N);
        const size_t u = std::min<size_t>(size_t(used), e.fifo_n);
        for (int c = 0; c < 2; ++c) std::memmove(e.fifo[c].data(), e.fifo[c].data() + u, (e.fifo_n - u) * sizeof(float));
        e.fifo_n -= u;
    }
    dac_was_on_ = dac;
    for (int c = 2; c < nch; ++c) buffer.clear(c, 0, N);

    // ---- MIDI OUT A / B to the host ----
    const int ports = midi_out_ports.load();
    for (const auto& o : e.out) {
        if (!((ports >> o.port) & 1)) continue;
        const double off44 = (o.ns - ns0) * kRate / 1e9;
        const int pos = std::clamp(int(direct ? off44 : (off44 + double(have)) / ratio), 0, N - 1);
        e.parser[o.port].feed(o.b, [&](const uint8_t* m, int len) { midi.addEvent(m, len, pos); });
    }
    e.out.clear();
    e.services(link);
}

// ================================================================================================ state
bool Processor::snapshot(juce::MemoryBlock& sram, juce::MemoryBlock& flash, bool& changed) {
    if (status_ != Status::Running) return false;
    {
        std::unique_lock<std::mutex> g(snap_m_);
        snap_done_ = false;
        snap_req_ = true;
        snap_cv_.wait_for(g, std::chrono::milliseconds(400), [this] { return snap_done_; });
    }
    if (!snap_done_) {                                   // the host is not running audio: take it here
        snap_req_ = false;
        SaveHold hold(*this);
        std::lock_guard<std::mutex> g(eng_m_);
        if (!eng_) return false;
        std::lock_guard<std::mutex> s(snap_m_);
        snap_sram_ = eng_->machine.sram();
        std::vector<uint8_t> f = eng_->machine.flash_image();
        snap_flash_changed_ = f != eng_->flash0;
        snap_flash_ = snap_flash_changed_ ? std::move(f) : std::vector<uint8_t>();
        if (eng_->machine.has_card() && eng_->machine.card_dirty()) snap_card_.reset(new CardCopy{eng_->machine.take_card(), eng_->card_folder});
        snap_done_ = true;
    }
    std::vector<uint8_t> sram_copy;
    {
        std::lock_guard<std::mutex> s(snap_m_);
        sram_copy = snap_sram_;
        sram = juce::MemoryBlock(snap_sram_.data(), snap_sram_.size());
        changed = snap_flash_changed_;
        flash = changed ? juce::MemoryBlock(snap_flash_.data(), snap_flash_.size()) : juce::MemoryBlock();
    }
    export_pending_card();
    keep_sram(sram_copy);                                // the SRAM file (Setup) and the MASTER EFFECT knobs
    return true;
}

void Processor::getStateInformation(juce::MemoryBlock& dest) {
    juce::ValueTree t("RS7007");
    t.setProperty("version", kStateVersion, nullptr);
    juce::MemoryBlock sram, flash;
    bool changed = false;
    if (snapshot(sram, flash, changed)) {
        saved_.sram = sram;
        if (changed) saved_.flash = flash; else saved_.flash.reset();
        uint8_t p[PanelLink::kSlots]; link.pots(p);
        std::memcpy(saved_.pots, p, sizeof p); saved_.have_pots = true;
    }
    {
        juce::MemoryBlock mb;
        if (machine_state(mb)) saved_.machine = mb;          // (else: what the project had, if it was not run since)
    }
    if (saved_.machine.getSize()) t.setProperty("machine", saved_.machine, nullptr);
    if (saved_.sram.getSize()) t.setProperty("sram", saved_.sram, nullptr);
    if (saved_.flash.getSize()) t.setProperty("flash", saved_.flash, nullptr);
    if (saved_.have_pots) t.setProperty("pots", juce::MemoryBlock(saved_.pots, sizeof saved_.pots), nullptr);
    t.setProperty("fx", link.fx_pos.load(), nullptr);
    t.setProperty("pickup", link.pickup.load(), nullptr);
    t.setProperty("master_vol", link.master_vol.load(), nullptr);
    t.setProperty("rec_vol", link.rec_vol.load(), nullptr);
    t.setProperty("host_clock", host_clock.load(), nullptr);
    t.setProperty("cpu_speed", cpu_speed.load(), nullptr);
    t.setProperty("idle_skip", idle_skip.load(), nullptr);
    t.setProperty("tick_wake", tick_wake.load(), nullptr);
    t.setProperty("dac_model", dac_model.load(), nullptr);
    t.setProperty("midi_out", midi_out_ports.load(), nullptr);
    t.setProperty("lcd_contrast", view.lcd_contrast, nullptr);
    t.setProperty("lcd_hue", view.lcd_hue, nullptr);
    t.setProperty("lcd_inv", view.lcd_inv, nullptr);
    t.setProperty("proll_on", view.proll_on, nullptr);
    t.setProperty("proll_x", view.proll_x, nullptr); t.setProperty("proll_y", view.proll_y, nullptr);
    t.setProperty("proll_w", view.proll_w, nullptr); t.setProperty("proll_h", view.proll_h, nullptr);
    t.setProperty("proll_snap", view.proll_snap, nullptr); t.setProperty("proll_size", view.proll_size, nullptr); t.setProperty("proll_split", view.proll_split, nullptr);
    t.setProperty("proll_lanes", view.proll_lanes, nullptr);
    t.setProperty("ed_w", view.width, nullptr);
    t.setProperty("ed_h", view.height, nullptr);
    juce::MemoryOutputStream os(dest, false);
    t.writeToStream(os);
}

void Processor::setStateInformation(const void* data, int size) {
    const juce::ValueTree t = juce::ValueTree::readFromData(data, size_t(size));
    if (!t.hasType("RS7007")) return;
    Saved s;
    if (const auto* mb = t.getProperty("sram").getBinaryData()) s.sram = *mb;
    if (const auto* mb = t.getProperty("flash").getBinaryData()) s.flash = *mb;
    if (const auto* mb = t.getProperty("machine").getBinaryData()) s.machine = *mb;
    if (const auto* mb = t.getProperty("pots").getBinaryData(); mb && mb->getSize() == sizeof s.pots) {
        std::memcpy(s.pots, mb->getData(), sizeof s.pots);
        s.have_pots = true;
    }
    link.fx_pos = std::clamp(int(t.getProperty("fx", 0)), 0, 7);
    link.pickup = bool(t.getProperty("pickup", false));
    link.master_vol = std::clamp(double(t.getProperty("master_vol", 0.8)), 0.0, 1.0);
    link.rec_vol = std::clamp(double(t.getProperty("rec_vol", 0.5)), 0.0, 1.0);
    host_clock = bool(t.getProperty("host_clock", false));
    cpu_speed = valid_cpu_speed(int(t.getProperty("cpu_speed", 4)));
    idle_skip = bool(t.getProperty("idle_skip", true));
    tick_wake = bool(t.getProperty("tick_wake", true));
    dac_model = bool(t.getProperty("dac_model", true));
    midi_out_ports = std::clamp(int(t.getProperty("midi_out", 1)), 0, 3);
    view.lcd_contrast = std::clamp(int(t.getProperty("lcd_contrast", 50)), 0, 100);
    view.lcd_hue = std::clamp(int(t.getProperty("lcd_hue", 0)), 0, 100);
    view.lcd_inv = bool(t.getProperty("lcd_inv", false));
    view.proll_on = bool(t.getProperty("proll_on", false));
    view.proll_x = int(t.getProperty("proll_x", -1)); view.proll_y = int(t.getProperty("proll_y", -1));
    view.proll_w = int(t.getProperty("proll_w", 640)); view.proll_h = int(t.getProperty("proll_h", 400));
    view.proll_snap = int(t.getProperty("proll_snap", 120)); view.proll_size = int(t.getProperty("proll_size", 100)); view.proll_split = double(t.getProperty("proll_split", 0.66));
    view.proll_lanes = t.getProperty("proll_lanes", "").toString();
    view.width = int(t.getProperty("ed_w", 0));
    view.height = int(t.getProperty("ed_h", 0));
    saved_ = s;
    if (status_ != Status::Idle || prepared_) {          // a machine runs (or is booting) already: boot this project's
        status_ = Status::Idle;
        start_boot(true);
    }
}

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor(*this); }

}  // namespace rs7007

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new rs7007::Processor(); }
