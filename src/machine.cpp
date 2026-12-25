#include "rs7000lcd/machine.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

#include "rs7000lcd/fast_io.hpp"
#include "rs7000lcd/flash.hpp"
#include "rs7000lcd/onchip.hpp"
#include "rs7000lcd/panel.hpp"
#include "rs7000lcd/rs7000_lcd.hpp"
#include "rs7000lcd/rs7000_lcd_port.hpp"
#include "rs7000lcd/scsi.hpp"
#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/sh3_cpu.hpp"
#include "rs7000lcd/state_io.hpp"
#include "rs7000sm/host_card.hpp"
#include "rs7000sm/nand_chip.hpp"
#include "rs7000swp/ssi.hpp"
#include "rs7000swp/swp30_port.hpp"

namespace rs7000lcd {

namespace {

// The CS5 / CS6 catch-alls: devices with no model read back what was written (as rs7000_boot's Latches, without the
// logging).
class Latches : public BusDevice {
public:
    uint32_t read(uint32_t off, unsigned size) override {
        auto it = mem_.find(off);
        return it == mem_.end() ? 0 : (it->second & (size == 4 ? 0xFFFFFFFFu : (1u << (8 * size)) - 1));
    }
    void write(uint32_t off, unsigned, uint32_t v) override { mem_[off] = v; }
    void state(StateIO& s) { s.tag("latch"); s.map(mem_); }
private:
    std::map<uint32_t, uint32_t> mem_;
};

// The smallest instruction count at which the chip has rendered `frames` frames: the sample grid is
// floor(ns * 44100 / 1e9) (Swp30Port::due_of), 25 ns per instruction.  1e9 / 44100 = 10^7 / 441.
// FNV-1a over 64-bit words (a card image or the flash: is it the same one?)
uint64_t hash64(const uint8_t* p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) { uint64_t w; std::memcpy(&w, p + i, 8); h = (h ^ w) * 0x100000001b3ull; }
    for (; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
    return h ^ n;
}
// hash64 of two blocks one after the other, without joining them (the first a multiple of 8 bytes long)
uint64_t hash64_joined(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (const std::vector<uint8_t>* v : {&a, &b}) {
        size_t i = 0;
        for (; i + 8 <= v->size(); i += 8) { uint64_t w; std::memcpy(&w, v->data() + i, 8); h = (h ^ w) * 0x100000001b3ull; }
        for (; i < v->size(); ++i) h = (h ^ (*v)[i]) * 0x100000001b3ull;
    }
    return h ^ (a.size() + b.size());
}

uint64_t insn_for_frames(uint64_t frames) {
    const uint64_t ns = (frames * 10000000ull + 440) / 441;              // ceil(frames * 10^7 / 441)
    return (ns + Machine::kNsPerInsn - 1) / Machine::kNsPerInsn;
}

}  // namespace

struct Machine::Impl {
    unsigned speed = 1;                  // CPU instructions per 25 ns of machine time
    uint64_t base_t = 0, base_c = 0;     // machine time = base_t + (CPU count - base_c) / speed
    uint64_t time_of(uint64_t c) const { return base_t + (c - base_c) / speed; }
    Flash ic37, ic79;
    std::vector<uint8_t> style;
    Sh3Bus bus;
    Rs7000Lcd lcd;
    Rs7000LcdPort lcd_port{lcd, 80e6};
    OnChip onchip;
    Panel panel;
    rs7000swp::Swp30Port swp;
    std::unique_ptr<rs7000swp::SmiPort> smi;
    Latches cs5, cs6a, cs6b;
    Spc spc;
    std::unique_ptr<rs7000swp::Ssi> ssi;
    rs7000sm::NandChip chip;
    std::unique_ptr<rs7000sm::SmartMediaPorts> sm_ports;
    std::unique_ptr<rs7000sm::NandImage> card;
    std::unique_ptr<Sh3Cpu> cpu;
    FastIo fast_io;
    uint64_t chip_insn = 0, lcd_insn = 0;
    std::vector<int16_t> pending;            // frames the chip rendered beyond the last block (normally none)
    // set_output_mutes: the gains of the AK4393's soft mute and of the shunt transistors (0 = muted; power-on: muted), run by
    // on_frame on the thread that renders the chip
    struct OutputMute { std::atomic<bool> on{true}; double dac = 0, shunt = 0; } mute;
    // The A/D converter's input: a single-producer ring (audio_input, the host's thread) and the consumer (on_input, on whichever
    // thread renders the chip).  The producer never touches the consumer's position: when more than kMax frames are waiting it
    // asks for a skip, which the consumer applies before its next read.
    struct AdIn {
        static constexpr uint64_t kCap = 32768, kMax = 8192, kLead = 64;   // frames
        std::vector<int16_t> buf = std::vector<int16_t>(2 * kCap);
        std::atomic<uint64_t> head{0}, skip{0}, tail_pub{0};
        std::atomic<bool> monitor{true};
        uint64_t tail = 0;               // (consumer)
        bool open = false;               // (consumer) the A/D input was open at the last frame
        int16_t l = 0, r = 0;            // (consumer) the last frame
    } adin;
};

Machine::Machine() : m_(new Impl) {}
Machine::~Machine() { if (m_) m_->swp.set_threaded(false); }

Panel& Machine::panel() { return m_->panel; }
Sh3Bus& Machine::bus() { return m_->bus; }
Rs7000Lcd& Machine::lcd() { return m_->lcd; }
Sh3Cpu& Machine::cpu() { return *m_->cpu; }
uint64_t Machine::instructions() const { return m_->cpu ? m_->time_of(m_->cpu->instructions()) : 0; }
uint64_t Machine::cpu_instructions() const { return m_->cpu ? m_->cpu->instructions() : 0; }
uint64_t Machine::idle_skipped() const { return m_->fast_io.stats().idle_insns; }
void Machine::audio_input(const int16_t* lr, size_t frames) {
    Impl::AdIn& a = m_->adin;
    if (!lr || !frames) return;
    if (frames > Impl::AdIn::kMax) { lr += 2 * (frames - Impl::AdIn::kMax); frames = Impl::AdIn::kMax; }
    const uint64_t head = a.head.load(std::memory_order_relaxed), tail = a.tail_pub.load(std::memory_order_acquire);
    // keep at most kMax frames waiting: ask the consumer to skip the oldest before they are overwritten
    if (head + frames > tail + Impl::AdIn::kMax) a.skip.store(head + frames - Impl::AdIn::kMax, std::memory_order_release);
    for (size_t i = 0; i < frames; i++) {
        const size_t k = size_t((head + i) % Impl::AdIn::kCap) * 2;
        a.buf[k] = lr[2 * i]; a.buf[k + 1] = lr[2 * i + 1];
    }
    a.head.store(head + frames, std::memory_order_release);
}
void Machine::set_audio_monitor(bool on) { m_->adin.monitor.store(on, std::memory_order_relaxed); }
void Machine::set_idle_skip(bool on) { m_->fast_io.idle_on = on; }
void Machine::set_output_mutes(bool on) { m_->mute.on = on; }
bool Machine::idle_skip() const { return m_->fast_io.idle_on; }
void Machine::set_tick_wake(bool on) { m_->fast_io.tick_wake_on = on; }
bool Machine::tick_wake() const { return m_->fast_io.tick_wake_on; }
unsigned Machine::cpu_speed() const { return m_->speed; }
void Machine::set_cpu_speed(unsigned speed) {
    speed = std::max(1u, std::min(4u, speed));
    if (speed == m_->speed) return;
    if (m_->cpu) { m_->base_t = instructions(); m_->base_c = m_->cpu->instructions(); }
    m_->speed = speed;
}
uint64_t Machine::storage_bytes() const {
    const auto& cs = m_->chip.stats();
    const auto& ps = m_->spc.stats();
    uint64_t b = (cs.page_reads + cs.programs) * 512 + ps.bytes_in + ps.bytes_out;
    if (m_->ssi) b += (m_->ssi->stats().words_written + m_->ssi->stats().words_read) * 2;
    return b;
}
const std::string& Machine::console() const { return m_->onchip.console; }
bool Machine::has_card() const { return m_->card != nullptr; }
bool Machine::card_dirty() const { return m_->card && m_->chip.dirty(); }
std::unique_ptr<rs7000sm::NandImage> Machine::take_card() {
    if (!m_->card) return nullptr;
    m_->chip.clear_dirty();
    return std::make_unique<rs7000sm::NandImage>(*m_->card);
}
uint64_t Machine::card_writes() const { return m_->chip.stats().programs + m_->chip.stats().erases; }
const rs7000sm::NandImage* Machine::card_image() const { return m_->card ? &*m_->card : nullptr; }
void Machine::card_written_back() { m_->chip.clear_dirty(); }
std::vector<uint8_t> Machine::sram() const { return *m_->bus.memory_view("sram"); }
std::vector<uint8_t> Machine::flash_image() const {
    std::vector<uint8_t> v = m_->ic37.data();
    v.insert(v.end(), m_->ic79.data().begin(), m_->ic79.data().end());
    return v;
}

bool Machine::init(const MachineConfig& cfg, std::string* err) {
    auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
    Impl& m = *m_;
    if (cfg.flash.size() != 0x400000) return fail("the flash image must be 4 MB (IC37 + IC79)");
    if (!cfg.style.empty() && cfg.style.size() != 0x200000) return fail("the style ROM (IC93) must be 2 MB");
    if (cfg.wave.empty() || cfg.wave.size() % 4) return fail("the wave image must be a whole number of 32-bit words");
    if (!cfg.sram.empty() && cfg.sram.size() != 0x20000) return fail("the SRAM image must be 128 KB");

    // Program flash and the style ROM behind CS0, SDRAM, battery SRAM.
    m.ic37.load(std::vector<uint8_t>(cfg.flash.begin(), cfg.flash.begin() + 0x200000));
    m.ic79.load(std::vector<uint8_t>(cfg.flash.begin() + 0x200000, cfg.flash.end()));
    m.style = cfg.style;
    const uint32_t cs0_mirror = m.style.empty() ? 0x03C00000u : 0x03800000u;
    m.bus.map_device("ic37", 0x00000000, 0x200000, 2, m.ic37, cs0_mirror);
    m.bus.map_device("ic79", 0x00200000, 0x200000, 2, m.ic79, cs0_mirror);
    if (!m.style.empty()) m.bus.map_rom("ic93", 0x00400000, 0x200000, m.style, cs0_mirror, 2);
    m.bus.map_ram("sdram", 0x0C000000, 0x800000);
    m.bus.map_ram("sram", 0x18000000, 0x20000);
    if (!cfg.sram.empty()) *m.bus.memory("sram") = cfg.sram;

    attach_lcd(m.bus, m.lcd_port);

    // On-chip peripherals, then the front panel in front of the SWP30 window and the CS5 / CS6 catch-alls.
    m.bus.map_device("onchip", 0x04000000, 0x01000000, 4, m.onchip);
    m.bus.set_p4_handler(&m.onchip);
    m.panel.battery_volts = cfg.battery_volts;
    m.panel.attach(m.bus);
    m.onchip.add_pins(0xA4000126, 0x01, [&m] { return m.panel.ptd_pins(); });        // PTD0: EFFECT switch
    m.onchip.add_pins(0xA4000124, 0x01, [&m] { return m.panel.ptc_pins(); });        // PTC0: card detect
    m.onchip.add_pins(0xA400012A, 0xFF, [&m] { return m.panel.ptf_pins(); });        // PTF: encoders
    m.onchip.add_pins(0xA400012E, 0x18, [&m] { return m.panel.pth_pins(); });        // PTH3 / PTH4: pads
    m.onchip.periph.adc.analog_in = [&m](unsigned ch) { return uint16_t(m.panel.adc(ch) << 2); };
    m.onchip.reg_written = [&m](uint32_t k, uint8_t v) {
        if (k == 0xA4000124) m.panel.on_pcdr_write(v);
        else if (k == 0xA4000128) m.panel.on_pedr_write(v);
    };
    m.onchip.sci.on_tx = [&m](uint8_t b) { m.onchip.console += char(b); };
    for (unsigned p = 0; p < 2; ++p)
        m.onchip.scif[p].on_tx = [this, p](uint8_t b) { if (on_midi_out) on_midi_out(p, b, m_->onchip.scif[p].time_ns()); };

    // SWP30B and IC63.
    if (cfg.wave_little_endian) m.swp.set_wave_rom(cfg.wave);
    else m.swp.set_wave_image_be(cfg.wave);
    m.swp.use_standin_sintab();
    m.swp.set_sample_memory(4, cfg.simm_mb);
    m.swp.set_exact_ops(true);                              // rare ops at the clock: output independent of the block size
    m.swp.set_clock_ns([this] { return instructions() * kNsPerInsn; });
    attach_swp30(m.bus, m.swp);
    m.smi = std::make_unique<rs7000swp::SmiPort>(m.swp);
    attach_smi(m.bus, *m.smi);
    m.swp.set_reset_line(false);                            // power-up: PEDR = 0, PE6 low: running (default polarity)
    m.onchip.swp_res_level = [&m](bool high) { m.swp.set_reset_line(high); };

    // CS5: SCSI controller, IC57, catch-all; CS6: catch-alls around the SmartMedia window.
    m.bus.map_device("spc", Spc::kRegBase, Spc::kRegSize, 2, m.spc);
    m.bus.map_device("spc-dma", Spc::kDmaBase, Spc::kDmaSize, 2, m.spc.dma_port);
    m.ssi = std::make_unique<rs7000swp::Ssi>(m.swp);
    m.bus.map_device("ssi", rs7000swp::Ssi::kPhysBase, rs7000swp::Ssi::kSize, 2, *m.ssi);
    m.bus.map_device("cs5", 0x14000000, 0x04000000, 2, m.cs5);
    m.bus.map_device("cs6a", 0x18020000, 0x00060000, 1, m.cs6a);
    {                                                       // the A/D converter: serial input MELI 0/1 (docs/AUDIO_INPUT.md)
        rs7000swp::Ssi* ssi = m.ssi.get();
        Impl::AdIn* ad = &m.adin;
        // The A/D's 16 bits sit on the serial line as MELO's do: x << 5 comes back as x after an unattenuated route.  Only while the
        // A/D input is open (the OS opens it on the record page with SOURCE = A/D INPUT); it starts from the newest frames then.
        m.swp.on_input = [ssi, ad](int32_t* meli) {
            const bool open = ssi->ad_input();
            const uint64_t head = ad->head.load(std::memory_order_acquire);
            if (open && !ad->open) ad->tail = std::max(ad->tail, head > Impl::AdIn::kLead ? head - Impl::AdIn::kLead : 0);
            ad->open = open;
            if (!open) { ad->l = ad->r = 0; return; }
            const uint64_t skip = ad->skip.load(std::memory_order_acquire);
            if (skip > ad->tail) ad->tail = skip;
            if (ad->tail < head) {
                const size_t i = size_t(ad->tail % Impl::AdIn::kCap) * 2;
                ad->l = ad->buf[i]; ad->r = ad->buf[i + 1];
                ad->tail++;
                ad->tail_pub.store(ad->tail, std::memory_order_release);
            } else { ad->l = int16_t(ad->l * 7 / 8); ad->r = int16_t(ad->r * 7 / 8); }   // nothing arrived: it dies away, no click
            meli[0] = int32_t(ad->l) << 5;
            meli[1] = int32_t(ad->r) << 5;
        };
    }
    {                                                       // IC57 records MELO 0/1 (resampling or the A/D input)
        rs7000swp::Ssi* ssi = m.ssi.get();
        Impl::AdIn* ad = &m.adin;
        rs7000swp::Swp30Port* swp = &m.swp;
        // As rs7000_boot: the recorder always takes MELO 0/1 (with the DAC mix here, the OS's power-on wiring test
        // fails and Mono L records the silent side, docs/AUDIO_INPUT.md "Channels"); the frame is on the resampling
        // scale, unclamped (Swp30Port::on_frame).
        Impl::OutputMute* mute = &m.mute;
        m.swp.on_frame = [ssi, swp, mute, ad](int32_t& l, int32_t& r) {
            const int32_t w0 = swp->melo(0) >> 5, w1 = swp->melo(1) >> 5;
            const auto sat = [](int32_t v) { return int16_t(std::clamp<int32_t>(v, -32768, 32767)); };
            if (ssi->resampling()) { l = w0; r = w1; }
            else if (ad->monitor.load(std::memory_order_relaxed) && ssi->ad_input()) { l += w0; r += w1; }   // the input as the OS routed it [?]
            ssi->record_frame(sat(w0), sat(w1));       // (the recorder is ahead of the DAC: not muted)
            // MUTEN (Ssi::muten, set_output_mutes): the AK4393's soft mute and the shunt transistors at the jacks
            if (mute->on.load(std::memory_order_relaxed)) {
                const bool m = ssi->muten();
                mute->dac = m ? std::max(0.0, mute->dac - 1.0 / 1024) : std::min(1.0, mute->dac + 1.0 / 1024);
                mute->shunt += ((m ? 0.0 : 1.0) - mute->shunt) * 0.0444;   // (tau ~0.5 ms)
                if (mute->shunt > 0.99999) mute->shunt = 1;
                else if (mute->shunt < 1e-5) mute->shunt = 0;
                const double g = mute->dac * mute->shunt;
                if (g < 1) { l = int32_t(std::lround(l * g)); r = int32_t(std::lround(r * g)); }
            } else mute->dac = mute->shunt = 1;
        };
    }
    m.bus.map_device("cs6b", 0x18100000, 0x03F00000, 1, m.cs6b);

    // SmartMedia ports (no card yet).
    m.sm_ports = std::make_unique<rs7000sm::SmartMediaPorts>(m.chip);
    rs7000sm::attach_smartmedia(m.bus, *m.sm_ports);
    if (!cfg.card_folder.empty()) {
        m.card = std::make_unique<rs7000sm::NandImage>(rs7000sm::Geometry{});
        rs7000sm::ImportReport rep;
        std::string e;
        if (!rs7000sm::build_card(cfg.card_folder, cfg.card_mb, rs7000sm::Layout::Mbr, m.card.get(), &rep, &e)) {
            if (err) *err = "card: " + e;
            return false;
        }
        card_report_ = std::to_string(rep.files) + " files, " + std::to_string(rep.bytes) + " bytes on a " + std::to_string(cfg.card_mb) + " MB card";
        for (const auto& k : rep.skipped) card_report_ += "; skipped " + k;
        m.chip.insert(m.card.get());
        card_hash_ = hash64(m.card->bytes().data(), m.card->bytes().size());
    }
    m.panel.set_card(m.card != nullptr);
    m.panel.on_card = [&m](bool inserted) {                 // the page's card slot
        if (inserted && m.card) m.chip.insert(m.card.get());
        else { m.chip.eject(); if (inserted) m.panel.set_card(false); }
    };
    m.onchip.pcdr_mask = 0x0E;
    m.onchip.pcdr_pins = [&m] { m.chip.sync(); return m.chip.pcdr_bits(); };
    m.chip.set_sync([this] {
        const uint64_t n = instructions();
        m_->chip.tick((n - m_->chip_insn) * kNsPerInsn);
        m_->chip_insn = n;
    });

    // The CPU: a cold boot from the reset vector; the kernel in flash handles exceptions and interrupts.
    m.cpu = std::make_unique<Sh3Cpu>(m.bus);
    m.speed = std::max(1u, std::min(4u, cfg.cpu_speed)); m.base_t = m.base_c = 0;
    Sh3Cpu& cpu = *m.cpu;
    if (!cfg.jit) cpu.set_jit(false);
    cpu.reset(true);
    m.onchip.insn = [this] { return instructions(); };
    m.onchip.scif_sync = true;
    m.onchip.sci_sync = true;
    m.spc.insn = [this] { return instructions(); };
    m.spc.pc = [this] { return m_->cpu->state().pc; };
    m.spc.dreq = [&m] {
        auto& dmac = m.onchip.periph.dmac;
        const uint64_t u = dmac.units;
        dmac.request(0);
        return dmac.units != u;
    };
    m.onchip.dma_read = [&m](uint32_t a, unsigned n) { return n == 1 ? uint32_t(m.bus.read8(a)) : n == 2 ? uint32_t(m.bus.read16(a)) : m.bus.read32(a); };
    m.onchip.dma_write = [&m](uint32_t a, unsigned n, uint32_t v) { if (n == 1) m.bus.write8(a, uint8_t(v)); else if (n == 2) m.bus.write16(a, uint16_t(v)); else m.bus.write32(a, v); };
    m.onchip.irq = [&cpu](IntSrc src, bool level) { cpu.intc().set_line(src, level); };
    m.spc.irq = [&cpu](IntSrc src, bool level) { cpu.intc().set_line(src, level); };
    if (cfg.swp_thread) {
        m.swp.set_threaded(true);
    }
    if (cfg.fast_io) {
        m.fast_io.install(cpu, m.bus, [&m] { m.chip.sync(); m.chip.finish_busy(); }, [&m](uint64_t n) { m.spc.skip_ahead(n); });
        m.fast_io.counter_free = [&m] { return m.swp.counter_free_running(); };
        m.fast_io.ns_at = [&m](uint64_t c) { return m.time_of(c) * kNsPerInsn; };
    }
    m.fast_io.install_idle(cpu, m.bus);
    m.fast_io.idle_on = cfg.idle_skip;
    m.fast_io.install_tick_wake(cpu, m.bus);
    m.fast_io.tick_wake_on = cfg.tick_wake;
    return true;
}

// Runs the CPU and the devices up to machine time `insn` (25 ns units), in the same steps as rs7000_boot's main loop:
// at most 10000 units, cut at the next peripheral event, then the devices catch up.  The CPU runs `speed`
// instructions per unit (cpu speed 1: one, as before).
void Machine::run_until(uint64_t insn) {
    Impl& m = *m_;
    Sh3Cpu& cpu = *m.cpu;
    while (instructions() < insn) {
        const uint64_t now = instructions();
        uint64_t chunk = std::min<uint64_t>(10000, insn - now);
        const uint64_t ev = std::min(m.onchip.next_event(), m.spc.next_event());
        if (ev > now && ev - now < chunk) chunk = ev - now;
        else if (ev <= now) chunk = 1;
        // the CPU count at which machine time reaches now + chunk
        const uint64_t target = m.base_c + (now + chunk - m.base_t) * m.speed;
        const uint64_t steps = target > cpu.instructions() ? target - cpu.instructions() : 1;
        if (stopped_) cpu.stall(steps);                      // a stopped CPU still lets time (and the chip) run on
        else {
            const StopReason why = cpu.run(steps);
            if (why != StopReason::None && why != StopReason::MaxInstructions) {
                stopped_ = true;
                stop_msg_ = cpu.stop_message();
            }
        }
        const uint64_t n = instructions();
        m.lcd_port.advance_cycles((n - m.lcd_insn) * 2); m.lcd_insn = n;   // ~2 cycles per instruction, rough
        m.chip.tick((n - m.chip_insn) * kNsPerInsn); m.chip_insn = n;
        for (auto& sc : m.onchip.scif) sc.advance_to_ns(n * kNsPerInsn);
        m.onchip.sci_advance_to_ns(n * kNsPerInsn);
        m.onchip.advance();
        m.spc.advance();
        m.swp.advance_to_ns(n * kNsPerInsn);
    }
}

void Machine::render(int16_t* out_lr, size_t frames, const MidiIn* midi, size_t n_midi) {
    Impl& m = *m_;
    if (reinsert_at_ && instructions() >= reinsert_at_ && m.card) {   // (load_state: another card than the saved one)
        reinsert_at_ = 0;
        m.chip.insert(m.card.get());
        m.panel.set_card(true);
    }
    const uint64_t first = frames_;
    for (size_t i = 0; i < n_midi; ++i) {                   // each message at the start of its frame
        run_until(insn_for_frames(first + std::min<uint64_t>(midi[i].frame, frames ? frames - 1 : 0)));
        m.onchip.scif[0].feed_rx(std::vector<uint8_t>(midi[i].bytes, midi[i].bytes + midi[i].len));
    }
    run_until(insn_for_frames(first + frames));
    m.swp.advance_to_ns(instructions() * kNsPerInsn);
    m.swp.sync();                                           // threaded: the worker's last frames of this block
    size_t got = 0;
    if (!m.pending.empty()) {
        const size_t n = std::min(frames, m.pending.size() / 2);
        std::memcpy(out_lr, m.pending.data(), n * 4);
        m.pending.erase(m.pending.begin(), m.pending.begin() + long(n * 2));
        got = n;
    }
    while (got < frames) {
        const size_t n = m.swp.take(out_lr + got * 2, frames - got);
        if (!n) break;
        got += n;
    }
    int16_t extra[1024];
    while (size_t n = m.swp.take(extra, 512)) m.pending.insert(m.pending.end(), extra, extra + n * 2);
    if (got < frames) std::memset(out_lr + got * 2, 0, (frames - got) * 4);   // (should not happen: the grid is exact)
    frames_ += frames;
}

// ---- the whole machine's state -------------------------------------------------------------------------------------
namespace {
constexpr char kStateMagic[8] = {'R', 'S', '7', 'K', 'S', 'T', 'A', 'T'};
constexpr uint32_t kStateVersion = 4;              // 2: the SWP30's state at its version 17 (the filter glides)
                                                   // 3: + the CPU speed and its clock base
                                                   // 4: the SWP30's state at its version 18 (the volume glide)
}  // namespace

void Machine::save_state(std::vector<uint8_t>& out) { save_into(out, nullptr); }

void Machine::capture_state(StateCapture& out) {
    out.release();
    save_into(out.head, &out);
}

size_t Machine::sync_state_copy(size_t max_pages) { return m_->swp.sync_sample_copy(max_pages); }
void Machine::set_swp_thread(bool on) { m_->swp.set_threaded(on); }
bool Machine::swp_thread() const { return m_->swp.threaded(); }

// Room for what a capture holds: SDRAM, SRAM and the devices' registers (about 9 MB).
static constexpr size_t kCaptureReserve = 0x800000 + 0x20000 + 0x200000;

void StateCapture::prepare() {
    head.resize(kCaptureReserve);   // (writes zeros: the pages are mapped now, not while the audio waits)
    head.clear();
}

void StateCapture::release() {
    if (samples) samples->held.store(false, std::memory_order_release);
    samples.reset();
    at = 0;
}

void StateCapture::assemble(std::vector<uint8_t>& out) {
    out.clear();
    if (!samples) { out = head; return; }
    out.reserve(head.size() + samples->bytes);
    out.insert(out.end(), head.begin(), head.begin() + std::ptrdiff_t(at));
    out.insert(out.end(), samples->data, samples->data + samples->bytes);
    out.insert(out.end(), head.begin() + std::ptrdiff_t(at), head.end());
    release();
}

void Machine::save_into(std::vector<uint8_t>& out, StateCapture* capture) {
    out.clear();
    Impl& m = *m_;
    out.reserve(capture ? kCaptureReserve : m.swp.sample_ram_bytes() + 0x800000 + 0x20000 + 0x100000);   // (one allocation)
    StateIO s(out);
    m.swp.sync();
    char magic[8];
    std::memcpy(magic, kStateMagic, 8);
    s.v(magic);
    uint32_t version = kStateVersion;
    s.v(version);
    // what the state belongs to: the flash (checked on load), the card (the same one, unchanged by the OS?)
    uint64_t flash_hash = hash64_joined(m.ic37.data(), m.ic79.data());
    s.v(flash_hash);
    bool card_in = m.chip.present();
    const auto& cs = m.chip.stats();
    bool card_same = m.card && cs.programs == 0 && cs.erases == 0 && reinsert_at_ == 0;   // as init() built it
    uint64_t card_hash = card_hash_;
    s.v(card_in); s.v(card_same); s.v(card_hash);
    s.v(frames_); s.v(stopped_); s.str(stop_msg_);
    s.v(m.chip_insn); s.v(m.lcd_insn); s.vec(m.pending);
    s.v(reinsert_at_);
    s.v(m.speed); s.v(m.base_t); s.v(m.base_c);
    m.cpu->state(s);
    m.onchip.state(s);
    m.panel.state(s);
    m.lcd.state(s);
    m.lcd_port.state(s);
    m.ic37.state(s); m.ic79.state(s);
    m.spc.state(s);
    m.ssi->state(s);
    m.smi->state(s);
    m.cs5.state(s); m.cs6a.state(s); m.cs6b.state(s);
    m.chip.state(s);
    m.swp.state(s, capture ? &capture->samples : nullptr, capture ? &capture->at : nullptr);
    s.tag("sdram");
    s.fixed(*m.bus.memory("sdram"), "SDRAM");
    s.tag("sram");
    s.fixed(*m.bus.memory("sram"), "SRAM");
    s.tag("end");
}

bool Machine::load_state(const uint8_t* data, size_t size, std::string* err) {
    auto fail = [&](const std::string& why) { if (err) *err = why; return false; };
    Impl& m = *m_;
    if (!m.cpu) return fail("the machine is not initialised");
    StateIO s(data, size);
    char magic[8] = {};
    s.v(magic);
    if (!s.ok() || std::memcmp(magic, kStateMagic, 8) != 0) return fail("not a saved RS7007 machine state");
    uint32_t version = 0;
    s.v(version);
    if (version != kStateVersion && version != 2 && version != 3) return fail("a machine state of another version (" + std::to_string(version) + ")");
    uint64_t flash_hash = 0;
    s.v(flash_hash);
    const std::vector<uint8_t> flash = flash_image();
    if (flash_hash != hash64(flash.data(), flash.size())) return fail("the state was saved with another flash");
    bool card_in = false, card_same = false;
    uint64_t card_hash = 0;
    s.v(card_in); s.v(card_same); s.v(card_hash);
    s.v(frames_); s.v(stopped_); s.str(stop_msg_);
    s.v(m.chip_insn); s.v(m.lcd_insn); s.vec(m.pending, 1u << 20);
    s.v(reinsert_at_);
    // the saved clock (version 3; 2: speed 1); the host's speed setting is applied again after the load
    const unsigned want = m.speed;
    if (version >= 3) { s.v(m.speed); s.v(m.base_t); s.v(m.base_c); }
    else { m.speed = 1; m.base_t = m.base_c = 0; }
    m.cpu->state(s);
    m.onchip.state(s);
    m.panel.state(s);
    m.lcd.state(s);
    m.lcd_port.state(s);
    m.ic37.state(s); m.ic79.state(s);
    m.spc.state(s);
    m.ssi->state(s);
    m.smi->state(s);
    m.cs5.state(s); m.cs6a.state(s); m.cs6b.state(s);
    m.chip.state(s);
    m.swp.load_chip_version = version >= 4 ? 18 : 17;
    m.swp.state(s);
    m.swp.load_chip_version = 18;
    s.tag("sdram");
    s.fixed(*m.bus.memory("sdram"), "SDRAM");
    s.tag("sram");
    s.fixed(*m.bus.memory("sram"), "SRAM");
    s.tag("end");
    if (!s.ok()) return fail(s.error());
    m.bus.contents_replaced();
    set_cpu_speed(want);
    m.mute.dac = m.mute.shunt = m.ssi->muten() ? 0.0 : 1.0;   // (the mutes as the restored IC57 has them: no fade-in on loading)
    // The card: the same image as when the state was saved -> it simply stays in.  Otherwise (the OS had written to it,
    // its files went back to the folder and init() built a new image, or the folder changed) the OS is shown the card
    // taken out, and put back in a second later, so it reads the new one.
    if (card_in && m.card && card_same && card_hash == card_hash_) {
        m.chip.attach_image(m.card.get());
    } else {
        m.chip.eject();
        m.panel.set_card(false);
        if (card_in && m.card) reinsert_at_ = instructions() + 40000000ull;      // 1 s
        else if (!card_in) reinsert_at_ = 0;
    }
    return true;
}

}  // namespace rs7000lcd
