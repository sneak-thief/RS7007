// The editor: the front panel (PanelView) filling the window, and the Setup page over it (ROM images, the card
// folder, host MIDI clock, MIDI OUT to the host).
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>

#include "PanelView.h"
#include "PianoRollView.h"

namespace rs7007 {

class Processor;

class SetupPanel : public juce::Component, private juce::Timer {
public:
    explicit SetupPanel(Processor& p);
    void paint(juce::Graphics&) override;
    void resized() override;
    void refresh();                                   // from the processor's settings
    std::function<void()> on_close;

private:
    struct Row { juce::Label name, path; juce::TextButton choose{"Choose..."}, clear{"Clear"}; };
    void timerCallback() override;
    void choose(int row);
    void choose_sram(const juce::File& f);
    void update_paths();

    Processor& proc;
    juce::String paths[5];                            // flash, style, wave, card, SRAM file (being edited)
    Row rows[5];
    juce::ToggleButton wave_le{"The wave image is little-endian (--swp-wave-le)"};
    juce::ToggleButton clock{"Send the host's tempo and transport to MIDI IN as MIDI clock"};
    juce::Label out_label{{}, "MIDI OUT to the host"};
    juce::ComboBox out_ports;
    juce::Label speed_label{{}, "CPU speed"};
    juce::ComboBox speed;
    juce::ToggleButton idle{"Lower CPU use (skip the OS's idle time between interrupts)"};
    juce::ToggleButton tight{"Tighter timing (wake the sequencer on every tick)"};
    juce::ToggleButton dac{"Model the output DACs (the AK4393's filter, the analogue stage and the output mute)"};
    juce::ToggleButton second_core{"Run the sound chip on a second processor core (same sound; compare the counts)"};
    juce::Label drop_seen, drop_meant;                // Processor::dropouts()
    juce::TextButton drop_reset{"Reset counts"};
    juce::TextButton apply{"Apply and reboot"}, close{"Close"};
    juce::Label status, note;
    std::unique_ptr<juce::FileChooser> chooser;
};

class Editor : public juce::AudioProcessorEditor {
public:
    explicit Editor(Processor& p);
    ~Editor() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    PianoRollView& piano_roll() { return proll; }    // (for the tests)
    PanelView& panel_view() { return panel; }
    juce::DocumentWindow* piano_roll_window() { return proll_win.get(); }

private:
    void proll_show(bool on);
    void proll_keep_geometry();
    void proll_keep_settings();
    void proll_rescale();                             // the panel's scale (its width / 1100) times the Size menu
    Processor& proc;
    PanelView panel;
    SetupPanel setup;
    juce::LookAndFeel_V4 lnf;
    PianoRollView proll;                              // the Piano Roll (the menu's item), in a window of its own
    PianoRollHolder proll_holder{proll};
    bool proll_rescaling = false;                     // (the window's size changes then: not the user's)
    std::unique_ptr<PianoRollWindow> proll_win;
};

}  // namespace rs7007
