// SWP30B tone generator on the RS7000 bus (IC59).
//
// The chip model itself (AWM2 sample player, filters, envelopes, LFOs, mixer and
// the MEG effects DSP) is the MAME swp30 core as adapted by S-MU2000; see
// third_party/s-mu2000/NOTICE.md.  This file is the RS7000 side:
//
//   * the register window: physical 0x14000000, 8 KB, 16-bit registers in a
//     64 x 64 grid (halfword index = channel * 64 + slot), on CS5 (16-bit area);
//   * the memories the chip sees: wave ROM (IC65 WAVE-L + IC68 WAVE-H, 8 MB each,
//     interleaved into 4M 32-bit words), sample DRAM, the MEG's sine table;
//   * time: the chip makes one stereo sample every 768 cycles of its 33.8688 MHz
//     clock (44100 Hz); advance_ns() runs the right number of samples and
//     queues the DAC output.
//
// The vendored sources need C++20; they are hidden behind a pimpl so nothing that
// includes this header has to be built as C++20.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <vector>

#include "rs7000lcd/sh3_bus.hpp"

namespace rs7000lcd { class StateIO; }
namespace rs7000swp {

// A second copy of the sample memory, brought up to date from the pages the chip writes (Swp30Port::sync_sample_copy).
// A project save reads it after letting the machine go, instead of copying all of the sample memory while the audio
// waits.  Zero pages are never written, so they take no memory.
struct SampleCopy {
    explicit SampleCopy(size_t n) : data(static_cast<uint8_t*>(std::calloc(n ? n : 1, 1))), bytes(n) {
        if (!data) throw std::bad_alloc();
    }
    ~SampleCopy() { std::free(data); }
    SampleCopy(const SampleCopy&) = delete;
    SampleCopy& operator=(const SampleCopy&) = delete;
    uint8_t* const data;
    const size_t bytes;
    std::atomic<bool> held{false};             // a save is reading it: nothing is copied into it meanwhile
};

class Swp30Port : public rs7000lcd::BusDevice {
public:
    // The chip's state layout a load expects: 18 (the volume glide); 17 for machine states of version 2 and 3.
    uint32_t load_chip_version = 18;
    // save / restore (state_io.hpp).  Writing with `leave_out`: the sample memory's bytes are not written; *leave_out
    // gets the up-to-date copy of them (held, the caller releases it) and *at the place in the output where they
    // belong.  If an earlier save still holds the copy, they are written as usual and *leave_out stays empty.
    void state(rs7000lcd::StateIO& s, std::shared_ptr<SampleCopy>* leave_out = nullptr, size_t* at = nullptr);
    // Copies up to max_pages (16 KiB each) written pages to the copy; returns how many.  Called by the thread that
    // renders, between renders.
    size_t sync_sample_copy(size_t max_pages);
    static constexpr uint32_t kPhysBase = 0x14000000;
    static constexpr uint32_t kSlotSize = 0x40000;      // CS5 A20:A18 decode
    static constexpr uint32_t kRegBytes = 0x2000;
    static constexpr double   kSampleRate = 44100.0;
    static constexpr size_t   kWaveRomWords = 0x400000; // 16 MB: 25-bit word space, ROM at the bottom

    Swp30Port();
    ~Swp30Port() override;

    // ---- memories -----------------------------------------------------------
    // IC65 (WAVE-L) goes in the low 16 bits of each 32-bit word, IC68 (WAVE-H) in
    // the high 16 bits (MU-100 style, [I] for the RS7000: confirm with a dump).
    // Files are read as little-endian 16-bit words.
    bool load_wave_rom(const std::string& wave_l, const std::string& wave_h, std::string* err);
    // Or give the chip an already interleaved image (little-endian 32-bit words).
    void set_wave_rom(std::vector<uint8_t> image);
    // A console wave dump as rs7kdump writes it (wave_words_lo_hi.bin): one 32-bit word per 4 bytes,
    // stored BIG-endian (high halfword first; "lo_hi" in the name is the console's print order, not the
    // file's byte order).  Each word is byte-swapped into the core's little-endian layout.  Passing such a
    // file to set_wave_rom() unswapped scrambles every 16/12-bit sample into white noise.
    void set_wave_image_be(std::vector<uint8_t> image);
    bool has_wave_rom() const;
    // Sample DRAM (chip word addresses, 4 bytes per word).
    // The RS7000 firmware treats chip word addresses 0x1000000..0x1FFFFFF as the DRAM window and
    // puts its sample RAM at the TOP of it (start = 0x2000000 - size/4; docs/SWP30_MEMORY.md).
    static constexpr uint32_t kDramWindowEnd = 0x2000000;

    // The unit's real configuration: 4 MB soldered on (IC74 + IC77) and two SIMM slots.  With
    // 2 x 32 MB (64 MB) installed the soldered RAM is ignored; smaller SIMM sets add to it
    // (4 + 8 / 16 / 32 MB = the firmware's 12 / 20 / 36 MB outcomes, inferred).  The default
    // is 64 MB of SIMMs, as on the user's unit.
    void set_sample_memory(unsigned builtin_mb, unsigned simm_mb);
    size_t sample_ram_bytes() const;
    // One 16-bit sample of the wave memory, by sample (halfword) address: word = addr >> 1, the even sample in the
    // low 16 bits (the order in which the chip's 16-bit voices read them).  Writes reach only the sample RAM (the
    // DRAM view decides what is visible); this is the path IC57 (the "SSI") gives the CPU.
    uint16_t wave_read16(uint32_t half_addr) const;
    void wave_write16(uint32_t half_addr, uint16_t v);
    uint32_t sample_ram_word_base() const;
    // Lower level: any size, at the top of the window or at an explicit word address.  (These leave the
    // SMI behaviour below out: the whole RAM is always visible.)
    void set_sample_ram(size_t bytes);
    void set_sample_ram(size_t bytes, uint32_t word_base);

    // ---- the sample-DRAM controller ("SMI", IC63, 8 write-only byte registers at CS6 + 0x40000) ----------------
    // The OS sizes the RAM by programming the SMI for one geometry after another and testing what the SWP30 can
    // read back (docs/RS7000_sample_RAM_probe.md; the OS's own routine is at flash 0x193C48).  Register 1 holds
    // 0x10 | a one-hot size bit: 0x10 / 0x11 / 0x12 / 0x14 / 0x18 for geometry codes 0 / 4 / 8 / 16 / 32.
    // What the chip does inside is not known; the BEHAVIOUR below is the one the probe needs, from the owner's
    // analysis (tools/ram_probe_model.py), and holds for the installed totals set_sample_memory() produces:
    //   * the geometry that matches the installed RAM (4 MB: 0, 12: 4, 20: 8, 36: 16, 64: 32) shows the whole
    //     RAM, flat, at the top of the window;
    //   * 20 MB under geometry 32 and 12 MB under geometry 16 show a small scratch view at 0x01000000 /
    //     0x01800000 in which word address bit 10 is not decoded (0x400 words apart alias);
    //   * everything else shows nothing: writes are dropped and reads come from whatever is behind (wave ROM
    //     image or zeros).
    // Until a geometry has been programmed the RAM is flat, as it was before this existed.
    static int dram_cfg_from_smi(uint8_t reg1);          // -1 if reg1 is not a valid code
    static int dram_cfg_for_total_mb(unsigned total_mb); // -1 if not one of 4 / 12 / 20 / 36 / 64
    void set_dram_cfg(int code);                         // code 0/4/8/16/32 (or -1 = invalid: nothing visible)
    enum class DramView { Flat, Alias, Hidden };
    DramView dram_view() const;
    int dram_cfg() const;                                // -2 = not programmed yet
    // The MEG's sine table (64 KB).  Not in any dump we have: use_standin_sintab()
    // computes an approximation (LFO shapes are slightly off); load_sintab() takes
    // the real table if one is ever read out of the chip.
    void use_standin_sintab();
    // Write the MEG (effect DSP) program, constants, offsets, LFOs and the mixer routing to a text file (debugging).
    void dump_meg(const std::string& path) const;
    bool load_sintab(const std::string& path, std::string* err);

    // ---- bus (BusDevice) ----------------------------------------------------
    // Halfword registers; byte accesses are read-modify-write on the halfword
    // (counted in stats().byte_accesses, the hardware path is not known).
    uint32_t read(uint32_t off, unsigned size) override;
    void write(uint32_t off, unsigned size, uint32_t v) override;

    // ---- time and audio -----------------------------------------------------
    void reset();                                 // pulse: reset the chip's registers and DSP state
    // The SWP-RES net: CPU port E bit 6 (CAS2L/PTE6) -> SWP30B pin 234 (the reset input, "ICN"),
    // also to IC57 (the "SSI") pin 45.  While asserted the chip is held in reset: register writes are
    // ignored, reads return 0 and it outputs silence.  Asserting also resets it (as a falling edge would).
    void set_reset_line(bool asserted);
    bool in_reset() const { return in_reset_; }
    void advance_ns(uint64_t ns);                 // run the chip for this much more emulated time
    // Absolute form: run the chip up to `now_ns` of emulated time (nothing happens if it is already there).  Samples
    // are due at floor(t * 44100 / 1e9), integer arithmetic, so the sample grid never drifts.
    void advance_to_ns(uint64_t now_ns);
    uint64_t chip_time_ns() const { return chip_ns_; }

    // Sample-accurate register timing (S-MU2000 runs its SH-2 and SWP30s in lock-step, one sample at a time; this
    // gets the same ordering without giving up batching).  With a clock set (set_clock_ns) and this on (the default),
    // every register read or write first runs the chip up to the CPU's current time, so a key-on or an envelope write
    // lands in the sample period it was made in, not at the end of the CPU's time slice.  Off = the old behaviour:
    // writes made during a slice all take effect before that slice's samples are rendered.
    void set_sync_on_access(bool on) { sync_on_access_ = on; }
    bool sync_on_access() const { return sync_on_access_; }

    // Bus wait states for register writes.  S-MU2000 measured on a real MU2000 that the firmware's CPU is held 440
    // cycles at 28 MHz (15.7 us) per write to its master SWP30 (layer onsets then match the unit to 0.3 samples), with
    // the rule: every write waits except the control slots 0x0E/0x0F, which wait only in the channels that carry data
    // (MEG program 0x11/0x12, reverb RAM 0x26).  Whether the RS7000's SWP30B holds its bus the same way is NOT measured,
    // so this is off (0) by default.  When set, each waiting write calls on_write_wait(ns); the harness stalls the CPU.
    void set_write_wait_ns(uint32_t ns) { write_wait_ns_ = ns; }
    uint32_t write_wait_ns() const { return write_wait_ns_; }
    std::function<void(uint32_t ns)> on_write_wait;
    static bool write_waits(uint32_t idx);        // the S-MU2000 rule above, for halfword register index idx
    size_t frames_available() const;
    // Interleaved stereo 16-bit; returns frames written.  The queue holds about one
    // second; older frames are dropped (stats().dropped_frames) if nobody drains it.
    size_t take(int16_t* out, size_t frames);
    // Run exactly n sample periods now (offline rendering) and append them to the queue.
    void run_samples(size_t n);

    // ---- observation --------------------------------------------------------
    struct Stats {
        uint64_t reg_reads = 0, reg_writes = 0, byte_accesses = 0;
        uint64_t keyons = 0;             // writes to the key-on trigger
        uint64_t samples = 0;            // sample periods run
        uint64_t dropped_frames = 0;
        uint64_t resets = 0;             // assertions of the reset line (reset() calls included)
        uint64_t writes_in_reset = 0;    // register writes ignored because the chip was in reset
        uint64_t peak = 0;               // largest |DAC sample| seen (16-bit scale)
        uint64_t catchups = 0;           // register accesses that first rendered samples (sync on access)
        uint64_t wait_ns = 0;            // bus wait charged to the CPU (set_write_wait_ns)
        double render_s = 0;             // host time spent rendering samples
        int32_t melo_peak[16] = {};      // largest |MELO n| seen (27-bit wire scale): which serial outputs carry sound
    };
    const Stats& stats() const;                   // (threaded: call sync() first)
    int sounding_voices() const;
    // MELO serial outputs 0..15 (8 stereo pairs), 27-bit scale clamped as on the wire. Output 0/1 is
    // what a voice routed to "mixer output 0" produces, before the effects DSP.
    int32_t melo(int i) const;
    // Called after every rendered sample period (tests, scopes); keep it cheap.
    std::function<void()> on_sample;
    // Called before every rendered frame: the serial inputs MELI 0..15 for it (27-bit wire scale; zeroed before the
    // call).  The RS7000's A/D converter (SAMPLING INPUT) is MELI 0 / 1 (left / right), which the OS routes through the
    // mixer to MELO 0 / 1 for IC57 to record (docs/AUDIO_INPUT.md).
    std::function<void(int32_t* meli)> on_input;
    // Called for every rendered frame before it is queued; may change it (AIEB2 monitor, IC57 pass-through).  The frame
    // is at the scale of a resampled sample (kResampleScale: 16-bit full scale = what IC57 records, DAC >> 1), not
    // clamped: the chip's DAC reaches twice that.  What is queued for the outputs is half of it (kOutputShift): the
    // RS7000's analog outputs have those 6 dB more room than its resampling (owner's CLIPTEST recordings 2026-11-02:
    // resampling flat-tops at 0 dBFS where the outputs stay clean up to +5 dB; below that the two agree within 0.1 dB).
    std::function<void(int32_t& l, int32_t& r)> on_frame;
    static constexpr int kOutputShift = 1;                // output = frame >> 1 = DAC >> 2: the chip's full range in 16 bits
    // (is_write, halfword index, value) for every register access.
    void set_trace(std::function<void(bool, uint32_t, uint16_t)> f) { trace_ = std::move(f); }
    // A key-on (a write to the trigger, register 0x20E): the voices keyed on (bit n = voice n), after the chip has
    // been brought up to the CPU's time, so the call is at the exact sample (timing profiles, docs/TIMING.md).
    std::function<void(uint64_t voices)> on_keyon;
    // Register 0x30F (bus offset 0x61E) is the recording position while a recording runs (wave access 0x7000).  The RS7000's
    // delay routine (flash 0x193A66, called with a count of sample periods) also reads it with no recording running, as a
    // free-running 16-bit counter that ticks once per sample period [I].  Give the port a clock (nanoseconds) and it returns
    // that counter, computed at the time of the read so that a busy-wait sees it advance; without one it counts the
    // sample periods that advance_ns() has run.
    void set_clock_ns(std::function<uint64_t()> f) { clock_ns_ = std::move(f); }
    // True while 0x30F reads as that free-running counter (a clock is set and no recording runs).
    bool counter_free_running() const { return clock_ns_ && !recording_; }

    // ---- rendering on a second thread ----------------------------------------
    // Off by default.  On, the chip runs on its own thread: register writes, wave-memory writes, the reset line and
    // "render up to sample n" become commands carried out in the order they were given, so every sample, register
    // value and callback is exactly what the single-threaded port produces.  Whatever needs the chip's current state
    // (a register read, a wave-memory read, the key-on callback, run_samples) first carries out the pending commands
    // itself, holding the chip; the render thread meanwhile waits.  on_frame / on_sample run on whichever thread is
    // rendering, never two at once.  Set the memories and callbacks up before switching it on; read stats() after
    // sync().  Not available while recording (RS7000_SWP_RECORD).
    void set_threaded(bool on);
    bool threaded() const { return threaded_; }
    void sync();                                  // carry out every pending command (no-op when not threaded)

    // Exact timing for the rare operations (off by default, which keeps rs7000_boot's output unchanged).  Register
    // accesses always bring the chip up to the CPU's clock first; with this on, so do reset pulses, the reset line,
    // wave-memory reads and writes, the DRAM configuration and every IC57 access (catch_up_for_op()).  Off, those act
    // wherever the chip was last brought up to date -- the last register access or the host's last advance_to_ns()
    // -- so where a host ends its slices of instructions moves them.  A host that renders in blocks of its own
    // choosing (rs7000lcd::Machine) turns it on, or its output depends on the block size.  Never from the rendering
    // side: the recorder's wave writes during a render are already at their sample.
    void set_exact_ops(bool on) { exact_ops_ = on; }
    bool exact_ops() const { return exact_ops_; }
    void catch_up_for_op();
    // Exclusive use of the chip for the length of a bus access of a device that shares state with it (the SSI).
    class Hold {
    public:
        explicit Hold(Swp30Port& p) : p_(p.threaded_ && !p.owned_here() ? &p : nullptr) { if (p_) p_->acquire(); }
        ~Hold() { if (p_) p_->release(); }
        Hold(const Hold&) = delete;
        Hold& operator=(const Hold&) = delete;
    private:
        Swp30Port* p_;
    };

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    mutable Stats stats_;
    uint64_t chip_ns_ = 0;                        // emulated time the chip has been run up to
    uint64_t requested_ = 0;                      // sample periods asked for on the time grid (front end)
    uint64_t rendered_ = 0;                       // sample periods run on the time grid (chip side)
    bool chip_in_reset_ = false;                  // the reset line as the chip side has seen it so far
    std::shared_ptr<SampleCopy> copy_;            // (sync_sample_copy)
    std::vector<uint8_t> dirty_;                  // a byte per 16 KiB of the sample memory, set by the chip's writes
    size_t dirty_next_ = 0;
    size_t copy_dirty_pages(size_t max_pages);    // (holding the chip and the copy)
    // commands (see set_threaded)
    enum : uint8_t { kRender, kWrite, kWaveWrite, kResetLine, kReset, kDramCfg };
    struct Cmd { uint8_t op; uint32_t a; uint64_t b; };
    void submit(const Cmd& c);                    // carry out now (not threaded, or this thread holds the chip) or queue
    void exec(const Cmd& c);
    void acquire();
    void release();
    void worker_loop();
    bool owned_here() const { return owner_.load(std::memory_order_relaxed) == std::this_thread::get_id(); }
    bool threaded_ = false;
    std::thread worker_;
    // Commands: a ring with one producer (the front end) and one consumer at a time (whoever holds the chip).
    static constexpr uint32_t kRing = 1u << 12;
    std::unique_ptr<Cmd[]> ring_{new Cmd[kRing]};
    alignas(64) std::atomic<uint32_t> head_{0};      // next free slot (front end)
    alignas(64) std::atomic<uint32_t> tail_{0};      // next command to carry out (the holder of the chip)
    alignas(64) std::atomic<bool> busy_{false};      // who holds the chip: taken by exchange (the render thread or the front end)
    alignas(64) std::atomic<bool> sleeping_{false};  // the render thread waits on work_cv_
    std::atomic<bool> main_waiting_{false};          // the front end waits on idle_cv_ for the render thread to let go
    std::mutex mu_;                                  // the two conditions, stop_
    std::condition_variable work_cv_, idle_cv_;
    bool stop_ = false;
    alignas(64) std::atomic<std::thread::id> owner_{};
    bool pending() const { return head_.load(std::memory_order_acquire) != tail_.load(std::memory_order_relaxed); }
    void drain();                                    // (holding the chip) carry out the queued commands
    // What the rendering side counts (kept apart from the front end's counters: they are written on another thread)
    struct alignas(64) RenderStats { uint64_t samples = 0, dropped_frames = 0, peak = 0; double render_s = 0; int32_t melo_peak[16] = {}; };
    RenderStats xs_;
    std::vector<int16_t> xframes_;                // frames rendered, not yet handed to queue_
    void flush_frames();
    int hold_depth_ = 0;
    mutable std::mutex frames_mu_;                // queue_ / queue_head_ (filled by the rendering side, drained by take())
    uint64_t offline_ = 0;                        // sample periods run by run_samples() (outside the grid)
    bool sync_on_access_ = true;
    bool exact_ops_ = false;
    uint32_t write_wait_ns_ = 0;
    void catch_up();
    bool in_reset_ = false;
    unsigned total_mb_ = 0;                       // set by set_sample_memory(); 0 = custom size, SMI behaviour off
    int dram_cfg_ = -2;                           // SMI geometry code, -1 invalid, -2 not programmed
    void apply_dram_view(int cfg);
    // RS7000_SWP_RECORD=FILE: every input the chip gets (register accesses, wave-memory writes, reset line, SMI geometry)
    // with the number of sample periods begun before it, for tools/swp30_replay (a benchmark of the chip alone).
    std::FILE* rec_ = nullptr;
    uint64_t frames_begun_ = 0;
    void rec(char type, uint32_t a, uint32_t b);
    void reset_chip();
    std::function<void(bool, uint32_t, uint16_t)> trace_;
    std::function<uint64_t()> clock_ns_;
    bool recording_ = false;                      // wave access register (0x10E) last written 0x7000
    std::vector<int16_t> queue_;                  // interleaved stereo, ring-free (drained from the front)
    size_t queue_head_ = 0;
    void push_frame(int16_t l, int16_t r);
    void run_one();
};

// IC63, the sample-DRAM controller: eight write-only byte registers at 0x18040000.  Reads give back what was written
// (the real chip's read behaviour is unknown, the OS never reads them).
class SmiPort : public rs7000lcd::BusDevice {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    static constexpr uint32_t kPhysBase = 0x18040000;
    explicit SmiPort(Swp30Port& swp) : swp_(swp) {}
    uint32_t read(uint32_t off, unsigned size) override;
    void write(uint32_t off, unsigned size, uint32_t v) override;
    uint8_t reg(unsigned i) const { return regs_[i & 7]; }
    uint64_t writes() const { return writes_; }
private:
    Swp30Port& swp_;
    uint8_t regs_[8] = {};
    uint64_t writes_ = 0;
};
inline void attach_smi(rs7000lcd::Sh3Bus& bus, SmiPort& p) {
    bus.map_device("SMI", SmiPort::kPhysBase, 8, 1, p);
}

// Maps the register window; also available at the uncached alias (0xB4000000) through the bus.
inline void attach_swp30(rs7000lcd::Sh3Bus& bus, Swp30Port& p, uint32_t mirror = 0) {
    bus.map_device("SWP30", Swp30Port::kPhysBase, Swp30Port::kSlotSize, 2, p, mirror);
}

}  // namespace rs7000swp
