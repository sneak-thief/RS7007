#include "PluginEditor.h"

#include "PluginProcessor.h"

namespace rs7007 {

namespace {
const char* kRowNames[4] = {"Flash (IC37 + IC79, 4 MB)", "Style ROM (IC93, 2 MB, optional)", "Wave ROM (IC65 + IC68, 16 MB)",
                            "SmartMedia card folder (optional)"};
const juce::Colour kBg(0xff1f2125), kLine(0xff34373d), kInk(0xffe8e9ec), kDim(0xff9a9ea7), kAcc(0xffff9d1a);
}  // namespace

// ================================================================================================ Setup
SetupPanel::SetupPanel(Processor& p) : proc(p) {
    for (int i = 0; i < 4; ++i) {
        Row& r = rows[i];
        r.name.setText(kRowNames[i], juce::dontSendNotification);
        r.name.setColour(juce::Label::textColourId, kInk);
        r.path.setColour(juce::Label::textColourId, kDim);
        r.path.setColour(juce::Label::outlineColourId, kLine);
        r.path.setMinimumHorizontalScale(0.6f);
        r.choose.onClick = [this, i] { choose(i); };
        r.clear.onClick = [this, i] { paths[i] = {}; update_paths(); };
        addAndMakeVisible(r.name); addAndMakeVisible(r.path); addAndMakeVisible(r.choose);
        if (i == 1 || i == 3) addAndMakeVisible(r.clear);
    }
    for (juce::ToggleButton* t : {&wave_le, &clock}) { t->setColour(juce::ToggleButton::textColourId, kInk); addAndMakeVisible(*t); }
    clock.onClick = [this] { proc.host_clock = clock.getToggleState(); };
    out_label.setColour(juce::Label::textColourId, kInk);
    addAndMakeVisible(out_label);
    out_ports.addItem("Off", 1); out_ports.addItem("OUT A", 2); out_ports.addItem("OUT B", 3); out_ports.addItem("OUT A + B", 4);
    out_ports.onChange = [this] { proc.midi_out_ports = out_ports.getSelectedId() - 1; };
    addAndMakeVisible(out_ports);
    apply.onClick = [this] {
        RomPaths r;
        r.flash = paths[0]; r.style = paths[1]; r.wave = paths[2]; r.card = paths[3];
        r.wave_le = wave_le.getToggleState();
        proc.set_rom_paths(r);
    };
    restart.onClick = [this] { proc.restart(); };
    card_now.onClick = [this] { proc.write_card_back(); };
    close.onClick = [this] { if (on_close) on_close(); };
    for (juce::TextButton* b : {&apply, &restart, &card_now, &close}) addAndMakeVisible(*b);
    for (juce::Label* l : {&status, &note}) { l->setColour(juce::Label::textColourId, kDim); addAndMakeVisible(*l); }
    status.setColour(juce::Label::textColourId, kAcc);
    refresh();
    startTimerHz(4);
}

void SetupPanel::refresh() {
    const RomPaths r = proc.rom_paths();
    paths[0] = r.flash; paths[1] = r.style; paths[2] = r.wave; paths[3] = r.card;
    wave_le.setToggleState(r.wave_le, juce::dontSendNotification);
    clock.setToggleState(proc.host_clock.load(), juce::dontSendNotification);
    out_ports.setSelectedId(proc.midi_out_ports.load() + 1, juce::dontSendNotification);
    update_paths();
}

void SetupPanel::update_paths() {
    for (int i = 0; i < 4; ++i) rows[i].path.setText(paths[i].isEmpty() ? juce::String("(none)") : paths[i], juce::dontSendNotification);
    apply.setEnabled(paths[0].isNotEmpty() && paths[2].isNotEmpty());
}

void SetupPanel::choose(int row) {
    const juce::File start = paths[row].isNotEmpty() ? juce::File(paths[row]) : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    const bool dir = row == 3;
    chooser = std::make_unique<juce::FileChooser>(kRowNames[row], start, dir ? juce::String() : juce::String("*.bin;*.rom;*.img;*"));
    const int flags = juce::FileBrowserComponent::openMode | (dir ? juce::FileBrowserComponent::canSelectDirectories : juce::FileBrowserComponent::canSelectFiles);
    chooser->launchAsync(flags, [this, row](const juce::FileChooser& fc) {
        const juce::File f = fc.getResult();
        if (f == juce::File()) return;
        paths[row] = f.getFullPathName();
        update_paths();
    });
}

void SetupPanel::timerCallback() {
    juce::String s;
    switch (proc.status()) {
    case Processor::Status::Idle: s = "Waiting for the host to start audio"; break;
    case Processor::Status::NeedRoms: s = "Choose the flash and wave ROM images, then Apply"; break;
    case Processor::Status::Booting: s = "Booting ..."; break;
    case Processor::Status::Running: s = "Running"; break;
    case Processor::Status::Failed: s = proc.status_text(); break;
    }
    status.setText(s, juce::dontSendNotification);
    juce::String n = proc.card_note();
    if (n.isEmpty()) n = "Settings: " + Processor::settings_file().getFullPathName();
    note.setText(n, juce::dontSendNotification);
}

void SetupPanel::paint(juce::Graphics& g) {
    g.setColour(juce::Colours::black.withAlpha(0.35f));
    g.fillRoundedRectangle(getLocalBounds().toFloat().translated(2, 6), 8);
    g.setColour(kBg);
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 8);
    g.setColour(kLine);
    g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 8, 1);
    g.setColour(kInk);
    g.setFont(juce::Font(18.0f, juce::Font::bold));
    g.drawText("RS7007 Setup", 16, 10, getWidth() - 32, 26, juce::Justification::centredLeft);
    g.setColour(kDim);
    g.setFont(juce::Font(12.5f));
    g.drawText("Your own dumps of the unit's ROMs. They are remembered for every project; the SRAM is saved with the project.",
               16, 36, getWidth() - 32, 18, juce::Justification::centredLeft);
}

void SetupPanel::resized() {
    const int pad = 16, w = getWidth() - 2 * pad;
    int y = 64;
    for (int i = 0; i < 4; ++i) {
        Row& r = rows[i];
        r.name.setBounds(pad, y, w, 20);
        y += 22;
        const int bw = 90;
        const int pw = w - bw - 6 - ((i == 1 || i == 3) ? 70 : 0);
        r.path.setBounds(pad, y, pw, 26);
        r.choose.setBounds(pad + pw + 6, y, bw, 26);
        if (i == 1 || i == 3) r.clear.setBounds(pad + pw + 6 + bw + 6, y, 64, 26);
        y += 34;
        if (i == 2) { wave_le.setBounds(pad, y - 4, w, 24); y += 26; }
    }
    y += 6;
    clock.setBounds(pad, y, w, 24); y += 30;
    out_label.setBounds(pad, y, 170, 26);
    out_ports.setBounds(pad + 176, y, 150, 26); y += 40;
    apply.setBounds(pad, y, 140, 30);
    restart.setBounds(pad + 150, y, 110, 30);
    card_now.setBounds(pad + 270, y, 130, 30);
    close.setBounds(getWidth() - pad - 90, y, 90, 30);
    y += 40;
    status.setBounds(pad, y, w, 20); y += 22;
    note.setBounds(pad, y, w, 20);
}

// ================================================================================================ Editor
Editor::Editor(Processor& p) : AudioProcessorEditor(p), proc(p), panel(p), setup(p) {
    lnf.setColourScheme(juce::LookAndFeel_V4::getMidnightColourScheme());
    setLookAndFeel(&lnf);
    addAndMakeVisible(panel);
    addChildComponent(setup);
    setup.setComponentID("setup");
    panel.on_setup = [this] { setup.refresh(); setup.setVisible(!setup.isVisible()); if (setup.isVisible()) setup.toFront(true); };
    setup.on_close = [this] { setup.setVisible(false); panel.grabKeyboardFocus(); };
    const double aspect = double(panel.ref_width()) / panel.ref_height();
    setResizable(true, true);
    setResizeLimits(640, int(640 / aspect), 3000, int(3000 / aspect));
    if (auto* c = getConstrainer()) c->setFixedAspectRatio(aspect);
    int w = proc.view.width, h = proc.view.height;
    if (w < 640 || h < 400) {                         // first time: 1100 px wide, or what fits the screen
        w = 1100;
        if (auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()) w = std::min(w, int(d->userArea.getWidth() * 0.85));
        h = int(w / aspect);
    }
    setSize(w, h);
    const auto st = proc.status();
    if (st == Processor::Status::NeedRoms || st == Processor::Status::Failed) setup.setVisible(true);
}

Editor::~Editor() { setLookAndFeel(nullptr); }

void Editor::paint(juce::Graphics& g) { g.fillAll(juce::Colour(0xff16171a)); }

void Editor::resized() {
    panel.setBounds(getLocalBounds());
    const int sw = std::min(640, getWidth() - 20), sh = std::min(520, getHeight() - 20);
    setup.setBounds((getWidth() - sw) / 2, (getHeight() - sh) / 2, sw, sh);
    proc.view.width = getWidth();
    proc.view.height = getHeight();
}

}  // namespace rs7007
