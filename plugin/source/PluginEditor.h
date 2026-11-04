// The editor: the front panel (PanelView) filling the window, and the Setup page over it (ROM images, the card
// folder, host MIDI clock, MIDI OUT to the host).
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>

#include "PanelView.h"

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
    void update_paths();

    Processor& proc;
    juce::String paths[4];                            // flash, style, wave, card (being edited)
    Row rows[4];
    juce::ToggleButton wave_le{"The wave image is little-endian (--swp-wave-le)"};
    juce::ToggleButton clock{"Send the host's tempo and transport to MIDI IN as MIDI clock"};
    juce::Label out_label{{}, "MIDI OUT to the host"};
    juce::ComboBox out_ports;
    juce::TextButton apply{"Apply and boot"}, restart{"Cold boot"}, card_now{"Write card back"}, close{"Close"};
    juce::Label status, note;
    std::unique_ptr<juce::FileChooser> chooser;
};

class Editor : public juce::AudioProcessorEditor {
public:
    explicit Editor(Processor& p);
    ~Editor() override;
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    Processor& proc;
    PanelView panel;
    SetupPanel setup;
    juce::LookAndFeel_V4 lnf;
};

}  // namespace rs7007
