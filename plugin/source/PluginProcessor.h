// The RS7007 VST3 instrument: one emulated RS7000 per plug-in instance (README_VST3.md).
//
// Threads.  The machine runs on the host's audio thread, in processBlock(), at its own 44.1 kHz; the output is
// resampled to the host's rate.  A boot thread builds the machine (reads the ROM files, cold boot, the first two seconds
// prerendered) and hands it over; until then the plug-in plays silence.  The editor talks to the machine only through
// PanelLink.  Saving (getStateInformation) asks the audio thread for a copy of the SRAM / flash between two blocks, or
// takes it itself when the host is not running audio.
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef HAS_CLAP_JUCE_EXTENSIONS
#include <clap-juce-extensions/clap-juce-extensions.h>
#endif
#include "AdcIn.h"
#include "DacModel.h"
#include "PanelLink.h"

namespace rs7007 {

// Where the ROM images are, for every instance and project (a settings file in the user's application data folder).
struct RomPaths {
    juce::String flash, style, wave, card;
    juce::String sram;                                // the battery SRAM file (optional; README_VST3.md)
    bool wave_le = false;
};

// The editor's look, saved with the project.
struct ViewState {
    int lcd_contrast = 50, lcd_hue = 0;
    bool lcd_inv = false;
    int width = 0, height = 0;
    // the Piano Roll window (docs/PIANO_ROLL.md): on, where, and its view settings
    bool proll_on = false;
    int proll_x = -1, proll_y = -1, proll_w = 640, proll_h = 400, proll_snap = 120;   // (w, h: unscaled)
    int proll_size = 100;                             // the Piano Roll's Size menu, % of the panel's scale
    double proll_split = 0.66;
    juce::String proll_lanes;                         // visible lanes, comma-separated ("vel,c74")
};

class Processor : public juce::AudioProcessor,
                  private juce::VST3ClientExtensions
#ifdef HAS_CLAP_JUCE_EXTENSIONS
                , public clap_juce_extensions::clap_juce_audio_processor_capabilities
#endif
{
public:
    Processor();
    ~Processor() override;

    // ---- juce::AudioProcessor ----
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "RS7007"; }
    juce::VST3ClientExtensions* getVST3ClientExtensions() override { return this; }
    bool getPluginHasMainInput() const override { return false; }   // VST3: the audio input is an aux (sidechain) input: this is an instrument
#ifdef HAS_CLAP_JUCE_EXTENSIONS
    bool isInputMain(int) override { return false; }                // CLAP: likewise
#endif
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // ---- for the editor ----
    PanelLink link;
    ViewState view;                                   // (message thread)
    enum class Status { Idle, NeedRoms, Booting, Running, Failed };
    Status status() const { return status_.load(); }
    juce::String status_text() const;                 // what the panel shows over the LCD while not running
    RomPaths rom_paths() const;
    void set_rom_paths(const RomPaths& p);           // saved; the machine is built again from them
    // Setup's SRAM row, at once (no Apply): kept in the settings now.  load = the file exists and is loaded (the
    // machine restarts from it; its own SRAM goes to the previous file first); otherwise the running machine's SRAM
    // is written to it from now on (made now if it does not exist).  An empty path stops the writing.
    void set_sram_file(const juce::String& path, bool load);
    void restart(bool from_sram_file = false);         // reboot (keeps the SRAM, or loads the SRAM file)
    std::atomic<bool> host_clock{false};               // send the host's tempo as MIDI clock to MIDI IN
    // Setup's CPU speed: the emulated SH-3 runs 1, 2 or 4 instructions per 25 ns (MachineConfig::cpu_speed).  1 = the
    // RS7000's own speed; faster makes busy spells such as a style change finish sooner.  Saved with the project;
    // the audio thread applies it before each block (Machine::set_cpu_speed keeps time continuous).
    std::atomic<int> cpu_speed{4};                     // 4x by default: with the two options below, the tightest and cheap (docs/TIMING.md)
    static int valid_cpu_speed(int s) { return s >= 4 ? 4 : s >= 2 ? 2 : 1; }
    // Setup's "Lower CPU use": the idle fast-forward (MachineConfig::idle_skip, docs/IDLE.md).  On by default; saved
    // with the project; applied before each block like the CPU speed.
    std::atomic<bool> idle_skip{true};
    // Setup's "Tighter timing": the sequencer task is woken on every sequencer tick (MachineConfig::tick_wake,
    // docs/TIMING.md).  On by default; saved with the project; applied before each block.
    std::atomic<bool> tick_wake{true};
    // Setup's "Model the output DACs" (DacModel.h): the AK4393's filter and the analogue stage take the sound to the host's
    // rate (at 44.1 kHz too), and IC57's MUTEN mutes the outputs (Machine::set_output_mutes).  On by default; saved with the
    // project; applied before each block.  Off: the plain resampler (none at 44.1 kHz), no mutes.
    std::atomic<bool> dac_model{true};
    // Setup's "Use a second processor core": the SWP30 on a thread of its own (Machine::set_swp_thread; the same sound).
    // Off by default.  A setting of this computer (the settings file), not of the project.
    bool swp_thread() const { return swp_thread_.load(); }
    void set_swp_thread(bool on);                      // (message thread; takes effect at once)
    // Setup's dropout counts, since the start or the last reset.  late: blocks that took longer than they play for;
    // busy: silent because something else held the machine; loading: silent while the OS loads or saves (on purpose).
    struct Dropouts { uint32_t late = 0, busy = 0, loading = 0; int worst_pct = 0; };
    Dropouts dropouts() const;
    void reset_dropouts();
    std::atomic<int> midi_out_ports{1};
    std::atomic<int> open_editors{0};                  // (some hosts make a second editor before they delete the first)                // MIDI OUT to the host: 1 = A, 2 = B, 3 = A + B
    juce::String card_note() const;                    // the last card write-back

    static juce::File settings_file();

private:
    struct Engine;
    struct Saved {                                     // what a project restores
        juce::MemoryBlock sram, flash;
        juce::MemoryBlock machine;                     // the whole machine, compressed (Machine::save_state)
        uint8_t pots[PanelLink::kSlots] = {};
        bool have_pots = false;
    };

    void start_boot(bool keep_sram);
    void stop_engine();                                // joins the boot thread, drops the machine
    void boot_main(Saved saved, RomPaths roms, uint64_t gen);
    bool snapshot(juce::MemoryBlock& sram, juce::MemoryBlock& flash, bool& flash_changed);
    bool machine_state(juce::MemoryBlock& out);       // the whole machine, compressed (for the project)
    void render_engine(Engine& e, juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi);
    void serve_snapshot(Engine& e);                    // (whoever holds eng_m_ and runs the machine)
    void turbo_main();
    void load_settings();
    void save_settings();
    // The SRAM file (Setup) and the MASTER EFFECT knobs: kept up to date while the machine runs (every 10 s, on a
    // project save, a restart and when the plug-in is removed); a new instance (no project) boots from
    // them.  Any thread.
    void keep_sram(const std::vector<uint8_t>& sram);
    void read_mfx_settings(int mfx[4], int& fx);

    // While one of these lives, a save (or a change from Setup) has the machine for a moment: it starts right after an
    // audio block, and the audio thread waits for it instead of playing a silent block.
    struct SaveHold {
        explicit SaveHold(Processor& p);
        ~SaveHold();
        SaveHold(const SaveHold&) = delete;
        SaveHold& operator=(const SaveHold&) = delete;
        Processor& proc;
        std::lock_guard<std::mutex> one;
    };
    std::mutex save_m_;                                // one SaveHold at a time
    std::mutex capture_m_;                             // one machine_state() at a time: the sample copy serves one
    std::atomic<uint32_t> save_seq_{0};                // odd while a SaveHold lives
    std::atomic<uint32_t> blocks_done_{0}, block_us_{11610};
    std::atomic<uint64_t> last_block_ms_{0};
    std::atomic<uint32_t> drop_late_{0}, drop_busy_{0}, drop_loading_{0};
    std::atomic<int> drop_worst_{0};
    std::atomic<bool> swp_thread_{false};

    RomPaths roms_;
    mutable std::mutex roms_m_;
    Saved saved_;                                      // (message thread) the project's state, for the next boot
    std::atomic<Status> status_{Status::Idle};
    juce::String status_msg_;
    mutable std::mutex status_m_;
    juce::String card_note_;

    std::unique_ptr<Engine> eng_;                      // guarded by eng_m_ (the audio thread try-locks it)
    std::mutex eng_m_;
    std::thread boot_;
    std::atomic<bool> boot_abort_{false};
    std::atomic<uint64_t> gen_{0};
    bool prepared_ = false;
    double host_rate_ = 44100;
    dacmodel::Resampler dac_;                          // (designed in prepareToPlay; run by render_engine)
    const void* dac_eng_ = nullptr;                    // the engine it last ran for (a new one: its history cleared)
    bool dac_was_on_ = false;
    int max_block_ = 512;

    // I/O turbo (as rs7000_boot's): while the OS loads or saves, a worker runs the machine as fast as it goes and
    // the audio thread plays silence; real-time blocks resume when the storage traffic stops.
    std::atomic<bool> turbo_on_{false}, turbo_quit_{false};
    // the SRAM file: where the running machine's SRAM goes (set when it boots), what was written last
    std::mutex sram_file_m_, settings_m_, sram_m_;
    juce::String sram_target_;
    std::vector<uint8_t> sram_written_, sram_pending_;
    int mfx_written_[5] = {-1, -1, -1, -1, -1};
    std::atomic<bool> sram_dirty_{false};
    bool turbo_allowed_ = true, turbo_log_ = false;   // (RS7007_NO_IO_TURBO / RS7007_TURBO_LOG: for tests)
    std::thread turbo_;

    // a copy for getStateInformation, made by the audio thread between two blocks
    std::atomic<bool> snap_req_{false};
    std::mutex snap_m_;
    std::condition_variable snap_cv_;
    bool snap_done_ = false;
    std::vector<uint8_t> snap_sram_, snap_flash_;
    bool snap_flash_changed_ = false;
    struct CardCopy;
    std::unique_ptr<CardCopy> snap_card_;
    // What the OS writes to the card goes back into its folder by itself: once no page has been written for a second,
    // the machine's thread copies the card a piece a block (card_step) and the worker writes the files out.
    void card_step(Engine& e, int samples);
    void export_pending_card();                        // writes snap_card_ out (any thread but the audio one)
    std::mutex export_m_;                              // one export at a time, in the order the copies were made
    std::atomic<bool> card_pending_{false};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Processor)
};

}  // namespace rs7007
