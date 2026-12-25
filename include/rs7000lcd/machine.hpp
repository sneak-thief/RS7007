// The RS7000 as one object a host can drive block by block: the SH-3 with its on-chip peripherals, the front panel,
// the SWP30B, IC57, the SCSI controller, the SmartMedia ports, flash and battery SRAM, wired as rs7000_boot wires them
// for a cold boot.  It has no clock of its own: render() runs the machine for exactly the frames a host asks for, so a
// plug-in's or a device's audio callback drives it and adds no buffering of its own (the S-MU2000 model).
//
// MIDI IN bytes are delivered at their sample within the block, which also makes the output independent of the
// block size the host uses.  Everything else a host needs (front-panel input, the LCD, LEDs, MIDI OUT, the SRAM and
// flash to save) is reached through the accessors below.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace rs7000sm { class NandImage; }
namespace rs7000swp { struct SampleCopy; }

namespace rs7000lcd {

class Panel;
class Rs7000Lcd;
class Sh3Bus;
class Sh3Cpu;

struct MachineConfig {
    std::vector<uint8_t> flash;          // 4 MB: IC37 + IC79, as dumped (or as saved by flash_image())
    std::vector<uint8_t> style;          // 2 MB: IC93 style / data ROM (optional)
    std::vector<uint8_t> wave;           // wave ROM image, as rs7kdump writes it (32-bit words, big-endian)
    bool wave_little_endian = false;     // the image is already little-endian words (--swp-wave-le)
    std::vector<uint8_t> sram;           // 128 KB battery SRAM from an earlier run (optional; empty = factory reset)
    bool jit = true;                     // ignored where there is no JIT (iOS)
    bool swp_thread = false;             // render the SWP30 on a worker thread (bit-identical; see Swp30Port)
    bool fast_io = true;                 // native card / wave-memory loops and the delay fast-forward (src/fast_io.cpp)
    bool idle_skip = false;              // the idle fast-forward: skip the OS's idle rounds between interrupts (docs/IDLE.md)
    bool tick_wake = false;              // wake the sequencer task on every sequencer tick (docs/TIMING.md): tighter notes
    std::string card_folder;             // a SmartMedia card built from this host folder, in the slot from reset (optional)
    int card_mb = 64;
    double battery_volts = 3.1;
    unsigned simm_mb = 64;               // sample memory beyond the soldered 4 MB
    // CPU speed: the emulated SH-3 runs this many instructions per 25 ns of machine time (1 = the RS7000's own speed).
    // Timers, MIDI, the SWP30, the card and the display keep real time, so the OS simply has more CPU time: busy
    // spells such as a style change finish sooner.  1, 2, 3 or 4 (set_cpu_speed() changes it while running).
    unsigned cpu_speed = 1;
};

// A MIDI IN message (or any run of bytes) for the RS7000's MIDI IN, at a frame of the block being rendered.
struct MidiIn {
    uint32_t frame = 0;                  // 0 .. frames - 1
    uint8_t bytes[3] = {};
    uint8_t len = 0;
};

// What capture_state() took: everything but the sample memory, and the machine's running copy of that.
struct StateCapture {
    std::vector<uint8_t> head;
    std::shared_ptr<rs7000swp::SampleCopy> samples;   // held until assemble() or release()
    size_t at = 0;                                    // where the samples belong in head
    StateCapture() = default;
    StateCapture(const StateCapture&) = delete;
    StateCapture& operator=(const StateCapture&) = delete;
    ~StateCapture() { release(); }
    void prepare();                                   // maps head's memory, before the machine is held
    void assemble(std::vector<uint8_t>& out);         // the bytes save_state() would have written (any thread)
    void release();
};

class Machine {
public:
    static constexpr unsigned kSampleRate = 44100;
    static constexpr uint32_t kNsPerInsn = 25;          // the emulator's clock: 25 ns per SH-3 instruction (40 MIPS)

    Machine();
    ~Machine();
    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;

    // Builds and wires the machine and puts the CPU at the reset vector.  Returns false (and says why) on a bad image.
    bool init(const MachineConfig& cfg, std::string* err);

    // Runs the machine for exactly `frames` stereo frames and writes them to `out_lr` (interleaved int16).  `midi`
    // must be ordered by frame; each message reaches MIDI IN at the start of its frame.
    void render(int16_t* out_lr, size_t frames, const MidiIn* midi = nullptr, size_t n_midi = 0);

    // MIDI OUT A (port 0) / B (port 1), one byte at a time as the OS sends it, with its emulated time.
    std::function<void(unsigned port, uint8_t byte, double emu_ns)> on_midi_out;

    Panel& panel();                      // switches, pots, encoders, pads, LED words
    Rs7000Lcd& lcd();                    // the 240 x 64 display (refresh() for the current picture)
    Sh3Cpu& cpu();
    Sh3Bus& bus();                       // the CPU's view of memory (OS state for the piano roll, knob sync, ...)

    // Machine time in 25 ns units (the time base of everything but the CPU core); at cpu speed 1 it is the CPU's
    // instruction count, as before.  cpu_instructions(): the instructions the CPU has run.
    uint64_t instructions() const;
    uint64_t cpu_instructions() const;
    uint64_t idle_skipped() const;       // CPU instruction slots the idle fast-forward skipped (idle_skip)
    unsigned cpu_speed() const;
    // The idle fast-forward (MachineConfig::idle_skip) on or off while running.
    void set_idle_skip(bool on);
    void set_tick_wake(bool on);         // MachineConfig::tick_wake on or off while running
    bool tick_wake() const;
    bool idle_skip() const;
    void set_cpu_speed(unsigned speed);  // 1..4; takes effect at once, time stays continuous
    // The output mutes (on by default): IC57's MUTEN (0x004 bit 4, Ssi::muten) mutes the AK4393 (its soft mute: 1024 frames from
    // 0 dB to -inf and back) and shorts the outputs through the shunt transistors (at once: ~0.5 ms).  Off: never muted.
    void set_output_mutes(bool on);
    uint64_t frames_rendered() const { return frames_; }
    // The SAMPLING INPUT (the A/D converter): `frames` stereo frames (interleaved int16, 44.1 kHz) queued for the
    // converter, which takes one per machine frame while the OS has the A/D input open (the record page with SOURCE = A/D
    // INPUT).  Call it from the thread that calls render(), before it, with what the host delivered for the block.  With
    // nothing queued the input decays to silence; more than ~190 ms queued is trimmed from the oldest.  Not saved with the
    // machine state.  docs/AUDIO_INPUT.md.
    void audio_input(const int16_t* lr, size_t frames);
    // While the A/D input is open the OS also plays it on the outputs (rs7000_boot --audio-in-monitor): on by default.
    void set_audio_monitor(bool on);
    // Storage traffic so far, in bytes: card pages (512 each), SCSI bytes and wave-memory words (2 each).  A host
    // watches it to tell when the OS loads or saves, and can then run the machine unpaced (rs7000_boot's I/O turbo).
    uint64_t storage_bytes() const;

    // The whole machine (CPU, on-chip peripherals, SDRAM, SRAM, SWP30 with its sample RAM, LCD, panel, card chip) as
    // one block, and back: a host keeps it with a project and goes on exactly where it was, without a boot or a load
    // (README_VST3.md "Saving").  Call between render() calls, on the thread that renders.  load_state() wants a
    // machine just made by init() with the same flash, ROMs and sample memory; the card is the one init() built from
    // the folder: if it is not the card the state was saved with, the OS sees it taken out and put back (so it reads
    // it afresh) a second later.  false + *err if the state does not fit; the machine is then unusable (init a new one).
    void save_state(std::vector<uint8_t>& out);
    // save_state() in two steps, for a host that must not hold the machine long: capture_state() between render()
    // calls (a few ms), then StateCapture::assemble() at leisure.  sync_state_copy(), called now and then between
    // renders, keeps the sample memory's copy up to date (max_pages of 16 KiB), so a capture finds little to copy.
    void capture_state(StateCapture& out);
    size_t sync_state_copy(size_t max_pages);
    // render the SWP30 on a thread of its own (MachineConfig::swp_thread; bit-identical).  Between render() calls.
    void set_swp_thread(bool on);
    bool swp_thread() const;
    bool load_state(const uint8_t* data, size_t size, std::string* err);
    const std::string& console() const;  // the OS's debug console (SCI0) output so far
    std::vector<uint8_t> sram() const;   // 128 KB, for the host to save
    std::vector<uint8_t> flash_image() const;   // 4 MB, for the host to save after the OS programmed flash
    // The card (when there is one).  The page's card slot inserts and ejects it.  card_dirty(): the OS has written to
    // it since the last take_card(), which returns a copy for the host to export (rs7000sm::export_card) and clears
    // the flag.  The copy is the size of the card: take it from the thread that calls render().
    bool has_card() const;
    bool card_dirty() const;
    std::unique_ptr<rs7000sm::NandImage> take_card();
    // For a host that copies the card a piece at a time, between render() calls: card_writes() (pages programmed and
    // blocks erased) stays put while the card does; card_written_back() clears card_dirty() once the copy is whole.
    uint64_t card_writes() const;
    const rs7000sm::NandImage* card_image() const;   // nullptr without a card
    void card_written_back();
    const std::string& card_report() const { return card_report_; }
    bool stopped() const { return stopped_; }   // the CPU stopped (an unhandled exception); render() then plays silence
    const std::string& stop_message() const { return stop_msg_; }

private:
    struct Impl;
    std::unique_ptr<Impl> m_;
    uint64_t frames_ = 0;
    bool stopped_ = false;
    std::string stop_msg_;
    std::string card_report_;
    void run_until(uint64_t insn);
    void save_into(std::vector<uint8_t>& out, StateCapture* capture);
    uint64_t card_hash_ = 0;             // the card image as init() built it (load_state: is it the same card?)
    uint64_t reinsert_at_ = 0;           // a restored state with another card: put it back in at this instruction
};

}  // namespace rs7000lcd
