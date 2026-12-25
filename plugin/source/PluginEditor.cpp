#include "PluginEditor.h"

#include "PluginProcessor.h"

#include <cstdio>

namespace rs7007 {

namespace {
constexpr double kProllBase = 2.0;                    // Size 100 % = twice the native window's Piano Roll
const char* kRowNames[5] = {"Flash (IC37 + IC79, 4 MB)", "Style ROM (IC93 or IC43, 2 MB, optional)", "Wave ROM (IC65 + IC68, 16 MB)",
                            "SmartMedia card folder (optional)",
                            "Battery SRAM file (optional, takes effect at once): new instances start from it"};
bool has_clear(int row) { return row == 1 || row == 3 || row == 4; }
const juce::Colour kBg(0xff1f2125), kLine(0xff34373d), kInk(0xffe8e9ec), kDim(0xff9a9ea7), kAcc(0xffff9d1a);
}  // namespace

// ================================================================================================ Setup
SetupPanel::SetupPanel(Processor& p) : proc(p) {
    for (int i = 0; i < 5; ++i) {
        Row& r = rows[i];
        r.name.setText(kRowNames[i], juce::dontSendNotification);
        r.name.setColour(juce::Label::textColourId, kInk);
        r.path.setColour(juce::Label::textColourId, kDim);
        r.path.setColour(juce::Label::outlineColourId, kLine);
        r.path.setMinimumHorizontalScale(0.6f);
        r.choose.onClick = [this, i] { choose(i); };
        r.clear.onClick = [this, i] {
            paths[i] = {};
            update_paths();
            if (i == 4) proc.set_sram_file({}, false);      // (the SRAM row needs no Apply)
        };
        addAndMakeVisible(r.name); addAndMakeVisible(r.path); addAndMakeVisible(r.choose);
        if (has_clear(i)) addAndMakeVisible(r.clear);
    }
    for (juce::ToggleButton* t : {&wave_le, &clock, &idle, &tight, &dac, &second_core}) { t->setColour(juce::ToggleButton::textColourId, kInk); addAndMakeVisible(*t); }
    clock.onClick = [this] { proc.host_clock = clock.getToggleState(); };
    idle.onClick = [this] { proc.idle_skip = idle.getToggleState(); };
    tight.onClick = [this] { proc.tick_wake = tight.getToggleState(); };
    dac.onClick = [this] { proc.dac_model = dac.getToggleState(); };
    dac.setTooltip("On: the sound reaches the host's rate as the RS7000's DAC and output stage shape it (no aliasing, the unit's slight "
                   "lift around 10 kHz and roll-off above 18 kHz, its own 0.6 ms filter delay), and the outputs mute when the OS mutes "
                   "them. Off: a plain resampler, no mutes");
    second_core.onClick = [this] { proc.set_swp_thread(second_core.getToggleState()); };
    drop_seen.setComponentID("drop_seen");
    drop_seen.setColour(juce::Label::textColourId, kInk);
    drop_meant.setColour(juce::Label::textColourId, kDim);
    drop_reset.onClick = [this] { proc.reset_dropouts(); timerCallback(); };
    addAndMakeVisible(drop_seen); addAndMakeVisible(drop_meant); addAndMakeVisible(drop_reset);
    out_label.setColour(juce::Label::textColourId, kInk);
    addAndMakeVisible(out_label);
    out_ports.addItem("Off", 1); out_ports.addItem("OUT A", 2); out_ports.addItem("OUT B", 3); out_ports.addItem("OUT A + B", 4);
    out_ports.onChange = [this] { proc.midi_out_ports = out_ports.getSelectedId() - 1; };
    addAndMakeVisible(out_ports);
    // CPU speed: 1x is the RS7000's own speed; 2x / 4x give the OS more time, so style changes stall less.  At once.
    addAndMakeVisible(speed_label);
    speed.addItem("1x (original)", 1); speed.addItem("2x", 2); speed.addItem("4x", 4);
    speed.onChange = [this] { proc.cpu_speed = Processor::valid_cpu_speed(speed.getSelectedId()); };
    addAndMakeVisible(speed);
    apply.onClick = [this] {
        auto reboot = [this] {
            RomPaths r;
            r.flash = paths[0]; r.style = paths[1]; r.wave = paths[2]; r.card = paths[3]; r.sram = paths[4];
            r.wave_le = wave_le.getToggleState();
            proc.set_rom_paths(r);
        };
        if (proc.status() != Processor::Status::Running) { reboot(); return; }
        juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::QuestionIcon, "Reboot the RS7007?",
            "Patterns, songs and settings are kept. Samples that are only in sample memory, not saved to the card, are lost.",
            "Reboot", "Cancel", this, juce::ModalCallbackFunction::create(
                [panel = juce::Component::SafePointer<SetupPanel>(this), reboot](int ok) { if (ok && panel != nullptr) reboot(); }));
    };
    close.onClick = [this] { if (on_close) on_close(); };
    for (juce::TextButton* b : {&apply, &close}) addAndMakeVisible(*b);
    for (juce::Label* l : {&status, &note}) { l->setColour(juce::Label::textColourId, kDim); addAndMakeVisible(*l); }
    status.setColour(juce::Label::textColourId, kAcc);
    refresh();
    startTimerHz(4);
}

void SetupPanel::refresh() {
    const RomPaths r = proc.rom_paths();
    paths[0] = r.flash; paths[1] = r.style; paths[2] = r.wave; paths[3] = r.card; paths[4] = r.sram;
    wave_le.setToggleState(r.wave_le, juce::dontSendNotification);
    clock.setToggleState(proc.host_clock.load(), juce::dontSendNotification);
    out_ports.setSelectedId(proc.midi_out_ports.load() + 1, juce::dontSendNotification);
    speed.setSelectedId(Processor::valid_cpu_speed(proc.cpu_speed.load()), juce::dontSendNotification);
    idle.setToggleState(proc.idle_skip.load(), juce::dontSendNotification);
    tight.setToggleState(proc.tick_wake.load(), juce::dontSendNotification);
    dac.setToggleState(proc.dac_model.load(), juce::dontSendNotification);
    second_core.setToggleState(proc.swp_thread(), juce::dontSendNotification);
    update_paths();
}

void SetupPanel::update_paths() {
    for (int i = 0; i < 5; ++i) rows[i].path.setText(paths[i].isEmpty() ? juce::String("(none)") : paths[i], juce::dontSendNotification);
    apply.setEnabled(paths[0].isNotEmpty() && paths[2].isNotEmpty());
}

void SetupPanel::choose(int row) {
    const juce::File start = paths[row].isNotEmpty() ? juce::File(paths[row]) : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    const bool dir = row == 3, save = row == 4;       // (the SRAM file may not exist yet: it is made)
    chooser = std::make_unique<juce::FileChooser>(save ? "Battery SRAM file (an existing one is loaded)" : kRowNames[row],
                                                  save && paths[row].isEmpty() ? start.getChildFile("rs7007_sram.bin") : start,
                                                  dir ? juce::String() : juce::String("*.bin;*.rom;*.img;*"));
    const int flags = (save ? juce::FileBrowserComponent::saveMode : juce::FileBrowserComponent::openMode) |
                      (dir ? juce::FileBrowserComponent::canSelectDirectories : juce::FileBrowserComponent::canSelectFiles);
    chooser->launchAsync(flags, [this, row](const juce::FileChooser& fc) {
        const juce::File f = fc.getResult();
        if (f == juce::File()) return;
        if (row == 4) { choose_sram(f); return; }
        paths[row] = f.getFullPathName();
        update_paths();
    });
}

// The SRAM row takes effect at once.  An existing file holds an RS7000's memory: loading it restarts the machine from
// it, so ask first (and never write over it unasked).  A new name is made from the running machine's SRAM.
void SetupPanel::choose_sram(const juce::File& f) {
    const juce::String path = f.getFullPathName();
    if (path == proc.rom_paths().sram) { paths[4] = path; update_paths(); return; }
    if (f.existsAsFile()) {
        if (f.getSize() != 0x20000) {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "SRAM file",
                f.getFileName() + " is not an RS7000 SRAM image (128 KB). Choose another file or a new name.", "OK", this);
            return;
        }
        juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::QuestionIcon, "Load this SRAM file?",
            f.getFileName() + " holds an RS7000's patterns, songs and settings. The machine restarts from it; what it holds "
            "now is written to the SRAM file you had before (if any).", "Load and restart", "Cancel", this,
            juce::ModalCallbackFunction::create([this, path](int ok) {
                if (!ok) return;
                paths[4] = path;
                update_paths();
                proc.set_sram_file(path, true);
            }));
        return;
    }
    paths[4] = path;
    update_paths();
    proc.set_sram_file(path, false);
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
    const Processor::Dropouts d = proc.dropouts();
    drop_seen.setText("Late blocks: " + juce::String(d.late) + "    Silent, machine busy: " + juce::String(d.busy) +
                          "    Longest block: " + juce::String(d.worst_pct) + "% of its time", juce::dontSendNotification);
    drop_meant.setText("Muted on purpose while loading or saving: " + juce::String(d.loading) + " blocks", juce::dontSendNotification);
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
    g.drawText("Your own dumps of the unit's ROMs, remembered for every project. The SRAM is saved with the project and in the SRAM file.",
               16, 36, getWidth() - 32, 18, juce::Justification::centredLeft);
}

void SetupPanel::resized() {
    const int pad = 16, w = getWidth() - 2 * pad;
    int y = 64;
    for (int i = 0; i < 5; ++i) {
        Row& r = rows[i];
        r.name.setBounds(pad, y, w, 20);
        y += 22;
        const int bw = 90;
        const int pw = w - bw - 6 - (has_clear(i) ? 70 : 0);
        r.path.setBounds(pad, y, pw, 26);
        r.choose.setBounds(pad + pw + 6, y, bw, 26);
        if (has_clear(i)) r.clear.setBounds(pad + pw + 6 + bw + 6, y, 64, 26);
        y += 34;
        if (i == 2) { wave_le.setBounds(pad, y - 4, w, 24); y += 26; }
    }
    y += 6;
    clock.setBounds(pad, y, w, 24); y += 30;
    out_label.setBounds(pad, y, 170, 26);
    out_ports.setBounds(pad + 176, y, 150, 26);
    speed_label.setBounds(pad + 350, y, 90, 26);
    speed.setBounds(pad + 440, y, 130, 26); y += 32;
    idle.setBounds(pad, y, w, 24); y += 26;
    tight.setBounds(pad, y, w, 24); y += 26;
    dac.setBounds(pad, y, w, 24); y += 26;
    second_core.setBounds(pad, y, w, 24); y += 30;
    drop_seen.setBounds(pad, y, w - 116, 24);
    drop_reset.setBounds(getWidth() - pad - 110, y, 110, 26); y += 24;
    drop_meant.setBounds(pad, y, w - 116, 20); y += 28;
    apply.setBounds(pad, y, 160, 30);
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

    // the Piano Roll (docs/PIANO_ROLL.md): the menu turns it on; the machine opens it when EDIT enters the phrase pages
    proll.typeface = panel.typeface();
    proll.split = proc.view.proll_split;
    proll.snap = proc.view.proll_snap;
    proll.size_pct = std::clamp(proc.view.proll_size, 50, 300);
    proll.on_size = [this] { proc.view.proll_size = proll.size_pct; proll_rescale(); };
    proll.lanes.clear();
    for (const auto& s : juce::StringArray::fromTokens(proc.view.proll_lanes, ",", "")) if (s.isNotEmpty()) proll.lanes.push_back(s.toStdString());
    proll.pull = [this](std::vector<std::string>& v) { proc.link.take_proll(v); };
    proll.send_on = [this](bool on) { proc.view.proll_on = on; proc.link.proll_on = on; panel.repaint(); };
    proll.send_edit = [this](const std::string& j) { proc.link.push({PanelEvent::ProllEdit, 0, 0, 0, j}); };
    proll.send_close = [this] { proc.link.push({PanelEvent::ProllClose}); };
    proll.send_midi = [this](const std::vector<uint8_t>& b) { proc.link.push({PanelEvent::Midi, 0, 0, 0, std::string(b.begin(), b.end())}); };
    proll.show_window = [this](bool on) { proll_show(on); };
    proll.set_window_title = [this](const std::string& t) { if (proll_win) proll_win->setName(juce::String(t)); };
    proll.pass_key = [this](const juce::KeyPress& k) { return panel.keyPressed(k); };
    proll.pass_key_state = [this] { panel.keyStateChanged(false); };
    proll.on_settings = [this] { proll_keep_settings(); };
    if (juce::SystemStats::getEnvironmentVariable("RS7007_PROLL_LOG", {}).isNotEmpty())
        proll.log = [](const std::string& l) { std::printf("%s\n", l.c_str()); std::fflush(stdout); };
    panel.on_proll = [this] { proll.set_enabled(!proll.enabled); };
    panel.proll_on = [this] { return proll.enabled; };
    ++proc.open_editors;
    if (proc.view.proll_on) proll.set_enabled(true);       // (the machine answers with the phrase, if one is open)
}

Editor::~Editor() {
    proll_keep_geometry();
    proll_keep_settings();
    // no window to show it in: off, unless another editor is open (a host that made the next one before deleting this
    // one); proc.view.proll_on stays for the next editor
    if (--proc.open_editors <= 0) { proc.open_editors = 0; proc.link.proll_on = false; }
    proll.show_window = nullptr;
    proll.pull = nullptr;
    proll.send_on = nullptr;
    proll_win.reset();
    setLookAndFeel(nullptr);
}

void Editor::proll_show(bool on) {
    if (!on) { proll_keep_geometry(); if (proll_win) proll_win->setVisible(false); return; }
    if (!proll_win) {
        proll_win = std::make_unique<PianoRollWindow>(proll_holder);
        proll_win->on_close = [this] { proll.close_window(); };         // the item stays on: the next EDIT opens it
        const float s = proll_holder.scale();
        proll_win->setResizeLimits(int(420 * s), int(300 * s), 16000, 12000);
        proll_win->setContentComponentSize(int(std::round(std::max(420, proc.view.proll_w) * s)), int(std::round(std::max(300, proc.view.proll_h) * s)));
        if (proc.view.proll_x >= 0 && proc.view.proll_y >= 0) proll_win->setTopLeftPosition(proc.view.proll_x, proc.view.proll_y);
        else proll_win->centreWithSize(proll_win->getWidth(), proll_win->getHeight());
        if (auto* d = juce::Desktop::getInstance().getDisplays().getDisplayForRect(proll_win->getBounds()))
            proll_win->setBounds(proll_win->getBounds().constrainedWithin(d->userArea));   // (a screen that is gone)
        proll_win->on_geometry = [this] { proll_keep_geometry(); };
    }
    proll_win->setVisible(true);
    proll_win->toFront(true);
    proll.grabKeyboardFocus();
}

void Editor::proll_keep_geometry() {
    if (!proll_win || !proll_win->isVisible() || proll_rescaling) return;
    const auto r = proll_win->getBounds();
    const float s = proll_holder.scale();                // (the size is kept in the view's units: it survives a rescale)
    proc.view.proll_x = r.getX(); proc.view.proll_y = r.getY();
    proc.view.proll_w = int(std::round(proll_holder.getWidth() / s)); proc.view.proll_h = int(std::round(proll_holder.getHeight() / s));
}

void Editor::proll_keep_settings() {
    proc.view.proll_split = proll.split;
    proc.view.proll_snap = proll.snap;
    proc.view.proll_size = proll.size_pct;
    juce::StringArray a;
    for (const auto& s : proll.lanes) a.add(juce::String(s));
    proc.view.proll_lanes = a.joinIntoString(",");
}

void Editor::paint(juce::Graphics& g) { g.fillAll(juce::Colour(0xff16171a)); }

void Editor::resized() {
    panel.setBounds(getLocalBounds());
    // Setup is laid out at its full size and scaled down to fit a smaller window, so no row falls off the bottom
    const int sw = 640, sh = 700;
    const float fit = std::min({1.0f, float(getWidth() - 20) / sw, float(getHeight() - 20) / sh});
    setup.setBounds(0, 0, sw, sh);
    setup.setTransform(juce::AffineTransform::scale(fit).translated((getWidth() - sw * fit) / 2, (getHeight() - sh * fit) / 2));
    proc.view.width = getWidth();
    proc.view.height = getHeight();
    proll_rescale();
}

// The Piano Roll follows the panel: at the editor's default width (1100) and Size 100 % it is drawn at twice the
// native window's size, at twice that width four times.  Its window keeps what it shows (its size in the view's units)
// and grows or shrinks around it, inside the screen.
void Editor::proll_rescale() {
    const float s = float(kProllBase * std::max(0.5, getWidth() / 1100.0) * std::clamp(proll.size_pct, 50, 300) / 100.0);
    if (std::fabs(s - proll_holder.scale()) < 1e-3f) return;
    proll_holder.set_scale(s);
    if (!proll_win) return;
    proll_rescaling = true;
    proll_win->setResizeLimits(int(420 * s), int(300 * s), 16000, 12000);
    proll_win->setContentComponentSize(int(std::round(std::max(420, proc.view.proll_w) * s)), int(std::round(std::max(300, proc.view.proll_h) * s)));
    if (auto* d = juce::Desktop::getInstance().getDisplays().getDisplayForRect(proll_win->getBounds()))
        proll_win->setBounds(proll_win->getBounds().constrainedWithin(d->userArea));
    proll_rescaling = false;
}

}  // namespace rs7007
