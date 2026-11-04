#include "PluginProcessor.h"

#include "PluginEditor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "rs7000lcd/knob_sync.hpp"
#include "rs7000lcd/machine.hpp"
#include "rs7000lcd/mfx_restore.hpp"
#include "rs7000lcd/midi_pickup.hpp"
#include "rs7000lcd/panel.hpp"
#include "rs7000lcd/panel_bridge.hpp"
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
constexpr int kStateVersion = 1;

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

struct Processor::CardCopy { std::unique_ptr<rs7000sm::NandImage> img; std::string folder; };

struct Processor::Engine {
    Machine machine;
    std::unique_ptr<KnobSync> knob_sync;
    std::unique_ptr<MidiPickup> pickup;
    std::unique_ptr<MfxRestore> mfx;
    std::vector<uint8_t> flash0;                         // the flash as the ROM file has it (saved only when it differs)
    std::string card_folder;
    uint64_t knob_next = 0, mfx_next = 0, naming_next = 0, frames_since_service = 0;
    // 44.1 kHz -> the host's rate
    juce::LagrangeInterpolator rs[2];
    std::vector<float> fifo[2];
    size_t fifo_n = 0;
    std::vector<int16_t> pcm;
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
                [this](unsigned slot) { if (mfx) mfx->turned(slot); });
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
    juce::PropertiesFile f(o);
    std::lock_guard<std::mutex> g(roms_m_);
    roms_.flash = f.getValue("flash");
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
}

void Processor::save_settings() {
    juce::PropertiesFile::Options o;
    o.applicationName = "RS7007"; o.folderName = "RS7007"; o.filenameSuffix = ".settings"; o.osxLibrarySubFolder = "Application Support";
    juce::PropertiesFile f(o);
    RomPaths r = rom_paths();
    f.setValue("flash", r.flash); f.setValue("style", r.style); f.setValue("wave", r.wave); f.setValue("card", r.card);
    f.setValue("wave_le", r.wave_le);
    f.saveIfNeeded();
}

RomPaths Processor::rom_paths() const { std::lock_guard<std::mutex> g(roms_m_); return roms_; }

void Processor::set_rom_paths(const RomPaths& p) {
    { std::lock_guard<std::mutex> g(roms_m_); roms_ = p; }
    save_settings();
    restart();
}

juce::String Processor::status_text() const { std::lock_guard<std::mutex> g(status_m_); return status_msg_; }
void Processor::write_card_back() {
    juce::MemoryBlock s, f;
    bool changed = false;
    { std::lock_guard<std::mutex> g(status_m_); card_note_ = {}; }
    if (!snapshot(s, f, changed)) return;
    std::lock_guard<std::mutex> g(status_m_);
    if (card_note_.isEmpty()) card_note_ = "card: nothing to write back";
}

juce::String Processor::card_note() const { std::lock_guard<std::mutex> g(status_m_); return card_note_; }

// ================================================================================================ life cycle
Processor::Processor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)) {
    load_settings();
}

Processor::~Processor() {
    // what the OS wrote to the card goes back to the folder
    juce::MemoryBlock s, f; bool fc = false;
    if (status_ == Status::Running) snapshot(s, f, fc);
    stop_engine();
}

bool Processor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void Processor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    {
        std::lock_guard<std::mutex> g(eng_m_);
        host_rate_ = sampleRate > 0 ? sampleRate : 44100;
        max_block_ = std::max(64, samplesPerBlock);
        if (eng_) { for (auto& r : eng_->rs) r.reset(); eng_->fifo_n = 0; }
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

void Processor::restart() {
    if (status_ == Status::Running) {               // keep what the OS has saved so far
        juce::MemoryBlock s, f; bool changed = false;
        if (snapshot(s, f, changed)) {
            saved_.sram = s;
            if (changed) saved_.flash = f; else saved_.flash.reset();
            uint8_t p[PanelLink::kSlots]; link.pots(p);
            std::memcpy(saved_.pots, p, sizeof p); saved_.have_pots = true;
        }
    }
    status_ = Status::Idle;
    start_boot(true);
}

void Processor::boot_main(Saved saved, RomPaths roms, uint64_t gen) {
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
    if (roms.card.isNotEmpty() && juce::File(roms.card).isDirectory()) cfg.card_folder = roms.card.toStdString();
    e->card_folder = cfg.card_folder;
    cfg.jit = true;
    cfg.swp_thread = false;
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
    e->out.reserve(8192);
    m.on_midi_out = [eng = e.get()](unsigned port, uint8_t b, double ns) {
        if (eng->out.size() < 65536) eng->out.push_back({port, b, ns});
    };
    e->pcm.resize(8192 * 2);

    // the first two seconds of the boot here (they are the slow ones: the JIT translates the OS's code)
    const uint64_t total = uint64_t(2.0 * kRate);
    for (uint64_t done = 0; done < total && !boot_abort_;) {
        const uint32_t n = uint32_t(std::min<uint64_t>(512, total - done));
        m.render(e->pcm.data(), n);
        e->out.clear();
        done += n;
        e->frames_since_service += n;
        e->services(link);
    }
    if (boot_abort_ || gen != gen_.load()) return;
    {
        std::lock_guard<std::mutex> g(eng_m_);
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
    std::unique_lock<std::mutex> lk(eng_m_, std::try_to_lock);
    if (!lk.owns_lock() || !eng_) {
        buffer.clear();
        midi.clear();
        return;
    }
    Engine& e = *eng_;
    render_engine(e, buffer, midi);
    if (snap_req_.exchange(false)) {
        std::lock_guard<std::mutex> g(snap_m_);
        snap_sram_ = e.machine.sram();
        std::vector<uint8_t> f = e.machine.flash_image();
        snap_flash_changed_ = f != e.flash0;
        snap_flash_ = snap_flash_changed_ ? std::move(f) : std::vector<uint8_t>();
        if (e.machine.has_card() && e.machine.card_dirty()) snap_card_.reset(new CardCopy{e.machine.take_card(), e.card_folder});
        snap_done_ = true;
        snap_cv_.notify_all();
    }
}

void Processor::render_engine(Engine& e, juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    const int N = buffer.getNumSamples();
    const bool direct = std::fabs(host_rate_ - kRate) < 0.5;
    const double ratio = kRate / host_rate_;               // 44.1 kHz frames per host frame
    const size_t have = e.fifo_n;
    size_t M = direct ? size_t(N) : size_t(std::max<long>(1, long(std::ceil(N * ratio)) + 4 - long(have)));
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
    midi.clear();

    // ---- the machine ----
    e.out.clear();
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
        for (int c = 0; c < std::min(nch, 2); ++c) used = e.rs[c].process(ratio, e.fifo[c].data(), buffer.getWritePointer(c), N);
        const size_t u = std::min<size_t>(size_t(used), e.fifo_n);
        for (int c = 0; c < 2; ++c) std::memmove(e.fifo[c].data(), e.fifo[c].data() + u, (e.fifo_n - u) * sizeof(float));
        e.fifo_n -= u;
    }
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
    std::unique_ptr<CardCopy> card;
    {
        std::lock_guard<std::mutex> s(snap_m_);
        sram = juce::MemoryBlock(snap_sram_.data(), snap_sram_.size());
        changed = snap_flash_changed_;
        flash = changed ? juce::MemoryBlock(snap_flash_.data(), snap_flash_.size()) : juce::MemoryBlock();
        card = std::move(snap_card_);
    }
    if (card && card->img && !card->folder.empty()) {    // what the OS wrote to the card, back into its folder
        rs7000sm::ExportReport rep;
        std::string err;
        const bool ok = rs7000sm::export_card(*card->img, card->folder, {}, &rep, &err);
        std::lock_guard<std::mutex> g(status_m_);
        card_note_ = ok ? "card: " + juce::String(int(rep.written)) + " files written back" : "card: export failed: " + juce::String(err);
    }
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
    if (saved_.sram.getSize()) t.setProperty("sram", saved_.sram, nullptr);
    if (saved_.flash.getSize()) t.setProperty("flash", saved_.flash, nullptr);
    if (saved_.have_pots) t.setProperty("pots", juce::MemoryBlock(saved_.pots, sizeof saved_.pots), nullptr);
    t.setProperty("fx", link.fx_pos.load(), nullptr);
    t.setProperty("pickup", link.pickup.load(), nullptr);
    t.setProperty("master_vol", link.master_vol.load(), nullptr);
    t.setProperty("rec_vol", link.rec_vol.load(), nullptr);
    t.setProperty("host_clock", host_clock.load(), nullptr);
    t.setProperty("midi_out", midi_out_ports.load(), nullptr);
    t.setProperty("lcd_contrast", view.lcd_contrast, nullptr);
    t.setProperty("lcd_hue", view.lcd_hue, nullptr);
    t.setProperty("lcd_inv", view.lcd_inv, nullptr);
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
    if (const auto* mb = t.getProperty("pots").getBinaryData(); mb && mb->getSize() == sizeof s.pots) {
        std::memcpy(s.pots, mb->getData(), sizeof s.pots);
        s.have_pots = true;
    }
    link.fx_pos = std::clamp(int(t.getProperty("fx", 0)), 0, 7);
    link.pickup = bool(t.getProperty("pickup", false));
    link.master_vol = std::clamp(double(t.getProperty("master_vol", 0.8)), 0.0, 1.0);
    link.rec_vol = std::clamp(double(t.getProperty("rec_vol", 0.5)), 0.0, 1.0);
    host_clock = bool(t.getProperty("host_clock", false));
    midi_out_ports = std::clamp(int(t.getProperty("midi_out", 1)), 0, 3);
    view.lcd_contrast = std::clamp(int(t.getProperty("lcd_contrast", 50)), 0, 100);
    view.lcd_hue = std::clamp(int(t.getProperty("lcd_hue", 0)), 0, 100);
    view.lcd_inv = bool(t.getProperty("lcd_inv", false));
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
