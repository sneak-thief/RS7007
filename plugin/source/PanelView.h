// PanelView: the RS7000 front panel in the plug-in's editor, drawn with JUCE as the native panel window draws it with
// SDL (src/native_panel.cpp, README_NATIVE_PANEL.md): the same artwork (lunasvg, built in), LED / key patches drawn by a
// worker thread, knob pointers, encoder marks, the LCD dot matrix with its contrast and hue, the toolbar, and the same
// mouse and keyboard gestures.  It talks to the machine only through PanelLink.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

#include "PanelLink.h"

namespace rs7007 {

class Processor;

class PanelView : public juce::Component, private juce::Timer {
public:
    explicit PanelView(Processor& p);
    ~PanelView() override;

    bool loaded() const;
    int ref_width() const;                            // the panel's reference size (its aspect ratio)
    int ref_height() const;
    std::function<void()> on_setup;                   // the menu's Setup item
    std::function<void()> on_proll;                   // the menu's Piano Roll item (PianoRollView)
    std::function<bool()> proll_on;                   // (its check mark)
    juce::Typeface::Ptr typeface() const;             // the panel's font (DejaVu Sans, built in)
    int shown_pot(unsigned slot) const;               // where the panel shows a knob (0..255; tests)

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed(const juce::KeyPress&) override;
    bool keyStateChanged(bool isKeyDown) override;
    void modifierKeysChanged(const juce::ModifierKeys&) override;
    void focusLost(FocusChangeType) override;

private:
    void timerCallback() override;
    struct Impl;
    std::unique_ptr<Impl> m_;
};

}  // namespace rs7007
