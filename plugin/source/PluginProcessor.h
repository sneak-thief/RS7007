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

#include "PanelLink.h"

namespace rs7007 {

// Where the ROM images are, for every instance and project (a settings file in the user's application data folder).
struct RomPaths {
    juce::String flash, style, wave, card;
    bool wave_le = false;
};

// The editor's look, saved with the project.
struct ViewState {
    int lcd_contrast = 50, lcd_hue = 0;
    bool lcd_inv = false;
    int width = 0, height = 0;
};

class Processor : public juce::AudioProcessor {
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
    void restart();                                    // cold boot again (keeps the SRAM)
    std::atomic<bool> host_clock{false};               // send the host's tempo as MIDI clock to MIDI IN
    std::atomic<int> midi_out_ports{1};                // MIDI OUT to the host: 1 = A, 2 = B, 3 = A + B
    juce::String card_note() const;                    // the last card write-back
    void write_card_back();                            // what the OS wrote to the card, into its folder now (also on save)

    static juce::File settings_file();

private:
    struct Engine;
    struct Saved {                                     // what a project restores
        juce::MemoryBlock sram, flash;
        uint8_t pots[PanelLink::kSlots] = {};
        bool have_pots = false;
    };

    void start_boot(bool keep_sram);
    void stop_engine();                                // joins the boot thread, drops the machine
    void boot_main(Saved saved, RomPaths roms, uint64_t gen);
    bool snapshot(juce::MemoryBlock& sram, juce::MemoryBlock& flash, bool& flash_changed);
    void render_engine(Engine& e, juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi);
    void load_settings();
    void save_settings();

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
    int max_block_ = 512;

    // a copy for getStateInformation, made by the audio thread between two blocks
    std::atomic<bool> snap_req_{false};
    std::mutex snap_m_;
    std::condition_variable snap_cv_;
    bool snap_done_ = false;
    std::vector<uint8_t> snap_sram_, snap_flash_;
    bool snap_flash_changed_ = false;
    struct CardCopy;
    std::unique_ptr<CardCopy> snap_card_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Processor)
};

}  // namespace rs7007
