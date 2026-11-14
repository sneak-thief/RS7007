// rs7007_editor_shot: the plug-in's processor and editor in one program, without a host: boots the machine, plays it
// from a thread as an audio callback would, presses a few panel keys through the editor's PanelLink and writes
// pictures of the editor (a test, README_VST3.md).  With RS7007_PROLL_TEST set it also turns the Piano Roll on from the
// menu, selects track 16 and presses EDIT, adds a note with a double click and closes the window (docs/PIANO_ROLL.md).
//
//   rs7007_editor_shot OUT_PREFIX [width=1100] [seconds=14]
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <thread>

#include "PluginEditor.h"
#include "PluginProcessor.h"

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: rs7007_editor_shot OUT_PREFIX [width] [seconds]\n"); return 2; }
    juce::ScopedJuceInitialiser_GUI init;
    const juce::String prefix(argv[1]);
    const int width = argc > 2 ? std::atoi(argv[2]) : 1100;
    const double seconds = argc > 3 ? std::atof(argv[3]) : 14;
    if (const juce::String sf = juce::SystemStats::getEnvironmentVariable("RS7007_SRAM_SETUP_TEST", {}); sf.isNotEmpty()) {
        // Setup's SRAM row: set it as Apply does, drop the plug-in, make a new one: does Setup show the file?
        {
            std::unique_ptr<juce::AudioProcessor> p1(createPluginFilter());
            auto* r1 = dynamic_cast<rs7007::Processor*>(p1.get());
            std::printf("sram setup test: before \"%s\"\n", r1->rom_paths().sram.toRawUTF8());
            r1->set_sram_file(sf, false);                   // as Setup's Choose... does now (no Apply)
            std::printf("sram setup test: set \"%s\"\n", r1->rom_paths().sram.toRawUTF8());
        }
        std::unique_ptr<juce::AudioProcessor> p2(createPluginFilter());
        std::printf("sram setup test: a new instance has \"%s\"\n", dynamic_cast<rs7007::Processor*>(p2.get())->rom_paths().sram.toRawUTF8());
        std::printf("settings: %s\n%s\n", rs7007::Processor::settings_file().getFullPathName().toRawUTF8(),
                    rs7007::Processor::settings_file().loadFileAsString().toRawUTF8());
        return 0;
    }
    std::unique_ptr<juce::AudioProcessor> proc(createPluginFilter());
    auto* rp = dynamic_cast<rs7007::Processor*>(proc.get());
    const double rate = 44100;
    const int block = 441;
    proc->setPlayConfigDetails(0, 2, rate, block);
    proc->prepareToPlay(rate, block);
    std::atomic<bool> stop{false};
    // a host transport for the MIDI clock check: plays at 120 BPM from beat 8 while `playing`
    struct Head : juce::AudioPlayHead {
        std::atomic<bool> playing{false};
        double ppq = 8;
        juce::Optional<PositionInfo> getPosition() const override {
            PositionInfo p;
            p.setIsPlaying(playing.load());
            p.setBpm(120.0);
            p.setPpqPosition(ppq);
            return p;
        }
    } head;
    std::atomic<int> clock_ticks{0}, clock_other{0};
    proc->setPlayHead(&head);
    std::atomic<double> played{0};
    std::atomic<float> peak_now{0};                           // the loudest sample since the test last cleared it
    std::thread audio([&] {                                   // the audio callback, at real time once the machine runs
        juce::AudioBuffer<float> buf(2, block);
        juce::MidiBuffer midi;
        auto next = std::chrono::steady_clock::now();
        while (!stop) {
            midi.clear();
            proc->processBlock(buf, midi);
            for (const auto m : midi) { if (m.data[0] == 0xF8) ++clock_ticks; else if (m.data[0] >= 0xF0) ++clock_other; }
            if (head.playing) head.ppq += double(block) / rate * 2.0;
            if (rp->status() == rs7007::Processor::Status::Running) played = played + double(block) / rate;
            peak_now = std::max(peak_now.load(), buf.getMagnitude(0, block));
            next += std::chrono::microseconds(10000);
            std::this_thread::sleep_until(next);
            if (std::chrono::steady_clock::now() > next + std::chrono::milliseconds(200)) next = std::chrono::steady_clock::now();
        }
    });
    std::unique_ptr<juce::AudioProcessorEditor> ed;
    // the test runs on a thread of its own; the editor lives on the message thread (this one)
    auto on_ui = [](std::function<void()> f) {
        juce::WaitableEvent done;
        juce::MessageManager::callAsync([&] { f(); done.signal(); });
        done.wait();
    };
    auto sleep_ms = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
    double seconds_left = seconds;
    std::thread test([&] {
        // RS7007_PROLL_PRESET: a project that had the Piano Roll on, its editor opened while the machine still boots
        const bool proll_preset = juce::SystemStats::getEnvironmentVariable("RS7007_PROLL_PRESET", {}).isNotEmpty();
        on_ui([&] {
            if (proll_preset) rp->view.proll_on = true;
            ed.reset(proc->createEditor());
            if (juce::SystemStats::getEnvironmentVariable("RS7007_TWO_EDITORS", {}).isNotEmpty()) {
                // as some hosts open the plug-in's window: a second editor made before the first one goes
                std::unique_ptr<juce::AudioProcessorEditor> second(proc->createEditor());
                ed = std::move(second);
            }
            ed->setSize(width, int(width * 481.95 / 652.0));
        });
        auto shot = [&](const char* name) {
            sleep_ms(400);
            on_ui([&] {
                const juce::Image img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 2.0f);
                juce::File f(prefix + name + ".png");
                f.deleteFile();
                juce::PNGImageFormat png;
                if (auto os = f.createOutputStream()) png.writeImageToStream(img, *os);
                std::printf("%s: %s, status %d, played %.1f s\n", name, f.getFullPathName().toRawUTF8(), int(rp->status()), played.load());
            });
        };
        shot("boot");
        if (rp->status() == rs7007::Processor::Status::NeedRoms) seconds_left = 0;
        const auto t0 = std::chrono::steady_clock::now();
        while (seconds_left > 0 && played.load() < seconds && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(240)) sleep_ms(50);
        shot("ready");
        std::printf("card: %s\n", rp->card_note().toRawUTF8());
        if (const juce::String mode = juce::SystemStats::getEnvironmentVariable("RS7007_SYNC_TEST", {}); mode.isNotEmpty()) {
            // MIDI sync from the host's transport: UTILITY twice, F1 one step clockwise (MIDI SYNC: MIDI), EXIT; then
            // the host plays and stops.  "on": with Setup's host clock ticked, "off": without.
            auto sw = [&](int code) { rp->link.push({rs7007::PanelEvent::Sw, code, 1}); sleep_ms(150); rp->link.push({rs7007::PanelEvent::Sw, code, 0}); sleep_ms(700); };
            sw(0x3F); sw(0x3F);
            rp->link.push({rs7007::PanelEvent::Enc, 0, 1});
            sleep_ms(800);
            shot("sync_page");
            sw(0x23);
            rp->host_clock = mode == "on";
            peak_now = 0; sleep_ms(3000);
            std::printf("sync test (host clock %s): host stopped: peak %.3f\n", mode.toRawUTF8(), peak_now.load());
            head.ppq = 0;
            head.playing = true;
            peak_now = 0; sleep_ms(4000);
            std::printf("sync test: host playing 4 s: peak %.3f\n", peak_now.load());
            shot("sync_playing");
            head.playing = false;
            sleep_ms(1500);
            peak_now = 0; sleep_ms(3000);
            std::printf("sync test: host stopped again: peak %.3f\n", peak_now.load());
            rp->host_clock = false;
        }
        if (juce::SystemStats::getEnvironmentVariable("RS7007_SRAM_TEST", {}).isNotEmpty()) {
            // the MASTER EFFECT knobs as this run found them (from the settings, for a new instance), then new values
            // that the next run should find; the SRAM file is written when the processor goes
            uint8_t p[rs7007::PanelLink::kSlots];
            rp->link.pots(p);
            std::printf("sram test: MASTER EFFECT knobs at start %d %d %d %d, type %d\n", p[6], p[14], p[22], p[7], rp->link.fx_pos.load());
            if (const juce::String nf = juce::SystemStats::getEnvironmentVariable("RS7007_SRAM_NEW", {}); nf.isNotEmpty()) {
                juce::File(nf).deleteFile();
                rp->set_sram_file(nf, false);                   // a new name, chosen while it runs: made at once
                std::printf("sram test: chose a new SRAM file: %s, %lld bytes\n", juce::File(nf).existsAsFile() ? "made" : "not made",
                            (long long)juce::File(nf).getSize());
            }
            const int want = std::atoi(juce::SystemStats::getEnvironmentVariable("RS7007_SRAM_TEST", "0").toRawUTF8());
            if (want > 0) {
                for (int s : {6, 14, 22, 7}) { rp->link.push({rs7007::PanelEvent::Pot, s, want}); sleep_ms(100); }
                if (const char* m = std::getenv("RS7007_MFX_PROJECT_TEST")) {   // other values for the project than for the settings
                    const int v = std::atoi(m);
                    for (int s : {6, 14, 22, 7}) { rp->link.push({rs7007::PanelEvent::Pot, s, v}); sleep_ms(100); }
                }
                rp->link.fx_pos = 3;
                sleep_ms(1000);
                rp->link.pots(p);
                std::printf("sram test: set to %d %d %d %d, type %d\n", p[6], p[14], p[22], p[7], rp->link.fx_pos.load());
            }
        }
        // RS7007_SPEED_TEST=2|4: choose the CPU speed in Setup's menu, play on, and check it is saved with the project
        if (const int sp = std::atoi(juce::SystemStats::getEnvironmentVariable("RS7007_SPEED_TEST", "0").toRawUTF8()); sp > 0) {
            int found = 0;
            on_ui([&] {
                    if (auto* su = ed->findChildWithID("setup"))
                        for (auto* c : su->getChildren())
                            if (auto* cb = dynamic_cast<juce::ComboBox*>(c); cb && cb->getItemText(0).startsWith("1x")) {
                                found = cb->getSelectedId() == 1 ? 1 : 2;     // 1: the default was 1x
                                cb->setSelectedId(sp, juce::sendNotificationSync);
                            }
            });
            sleep_ms(3000);
            juce::MemoryBlock pj; proc->getStateInformation(pj);
            const juce::ValueTree t = juce::ValueTree::readFromData(pj.getData(), pj.getSize());
            std::unique_ptr<juce::AudioProcessor> p3(createPluginFilter());
            p3->setStateInformation(pj.getData(), int(pj.getSize()));
            std::printf("speed test: menu found %s, default 1x %s; processor %d; saved %d; restored %d; still %s\n",
                        found ? "yes" : "no", found == 1 ? "yes" : "no", rp->cpu_speed.load(), int(t.getProperty("cpu_speed", -1)),
                        dynamic_cast<rs7007::Processor*>(p3.get())->cpu_speed.load(), rp->status_text().toRawUTF8());
        }
        // UTILITY (0x3F): the LCD and LEDs follow
        rp->link.push({rs7007::PanelEvent::Sw, 0x3F, 1});
        sleep_ms(150);
        rp->link.push({rs7007::PanelEvent::Sw, 0x3F, 0});
        sleep_ms(1500);
        shot("utility");
        // the menu: a click on the icon left of MASTER EFFECT (panel units 78.44..86.41 x 227.2..235.72; view x 58, y 211.15, 652 wide)
        on_ui([&] {
            juce::Component* pv = ed->getChildComponent(0);
            const float u = float(pv->getWidth()) / 652.0f;
            const juce::Point<float> at((82.42f - 58.f) * u, (231.46f - 211.15f) * u);
            juce::MouseInputSource src = juce::Desktop::getInstance().getMainMouseSource();
            const auto now = juce::Time::getCurrentTime();
            juce::MouseEvent e(src, at, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 0.f, 0.f, 0.f, 0.f, 0.f, pv, pv, now, at, now, 1, false);
            pv->mouseDown(e);
            pv->mouseUp(e.withNewPosition(at));
        });
        shot("menu");
        if (juce::SystemStats::getEnvironmentVariable("RS7007_PROLL_TEST", {}).isNotEmpty()) {
            auto* edp = dynamic_cast<rs7007::Editor*>(ed.get());
            auto click = [&](juce::Component* c, juce::Point<float> at, int clicks = 1) {
                juce::MouseInputSource src = juce::Desktop::getInstance().getMainMouseSource();
                const auto now = juce::Time::getCurrentTime();
                juce::MouseEvent e(src, at, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 0.f, 0.f, 0.f, 0.f, 0.f, c, c, now, at, now, clicks, false);
                c->mouseDown(e);
                c->mouseUp(e.withNewPosition(at));
            };
            // the menu's first item, Piano Roll (below the icon: panel units y 237.22 + 6 px, 30 px high)
            if (!proll_preset)                                   // (preset: already on, as the project left it)
                on_ui([&] {
                    juce::Component* pv = ed->getChildComponent(0);
                    const float u = float(pv->getWidth()) / 652.0f;
                    click(pv, {std::round((78.44f - 58.f) * u) + 6 + 30, std::round((237.22f - 211.15f) * u) + 6 + 15});
                });
            sleep_ms(300);
            std::printf("piano roll: menu item %s\n", edp->piano_roll().enabled ? "on" : "off");
            // TRACK SELECT + 16, then EDIT: the machine opens the phrase and the window shows it
            auto sw = [&](int code, int down) { rp->link.push({rs7007::PanelEvent::Sw, code, down}); sleep_ms(250); };
            sw(0x23, 1); sw(0x23, 0); sleep_ms(800);          // EXIT: from the UTILITY page back to the pattern
            sw(0x04, 1); sw(0x17, 1); sw(0x17, 0); sw(0x04, 0);
            sleep_ms(800);
            sw(0x27, 1); sw(0x27, 0);
            bool shown = false;
            for (int i = 0; i < 100 && !shown; ++i) { sleep_ms(100); on_ui([&] { shown = edp->piano_roll().shown(); }); }
            std::string title;
            on_ui([&] { if (auto* w = edp->piano_roll_window()) title = w->getName().toStdString(); });
            std::printf("piano roll: window %s, title \"%s\"\n", shown ? "shown" : "not shown", title.c_str());
            auto proll_shot = [&](const char* name) {
                sleep_ms(500);
                on_ui([&] {
                    auto* w = edp->piano_roll_window();
                    juce::Component* c = w ? w->getContentComponent() : nullptr;
                    if (!c || c->getWidth() <= 0 || c->getHeight() <= 0) { std::printf("%s: no window\n", name); return; }
                    auto& v = *c;
                    const juce::Image img = v.createComponentSnapshot(v.getLocalBounds(), true, 1.0f);
                    juce::File f(prefix + name + ".png");
                    f.deleteFile();
                    juce::PNGImageFormat png;
                    if (auto os = f.createOutputStream()) png.writeImageToStream(img, *os);
                    std::printf("%s: %s (%d x %d)\n", name, f.getFullPathName().toRawUTF8(), v.getWidth(), v.getHeight());
                });
            };
            proll_shot("proll");
            if (shown) {
                // a double click high in the grid (above the phrase's notes): a note is added, sent, written and confirmed
                on_ui([&] { auto& v = edp->piano_roll(); click(&v, {float(v.getWidth()) * 0.45f, 36.f + 18.f + 20.f}, 2); });
                sleep_ms(1500);
                proll_shot("proll_edit");
                // the toolbar's Size menu: 125 % of the panel's scale
                on_ui([&] { auto& v = edp->piano_roll(); v.size_pct = 125; if (v.on_size) v.on_size(); });
                proll_shot("proll_size125");
                on_ui([&] { if (auto* w = edp->piano_roll_window()) w->closeButtonPressed(); });
                sleep_ms(300);
                bool vis = true;
                on_ui([&] { auto* w = edp->piano_roll_window(); vis = w && w->isVisible(); });
                std::printf("piano roll: after the close box the window is %s, the menu item %s, view proll_on %d\n", vis ? "visible" : "hidden",
                            edp->piano_roll().enabled ? "on" : "off", int(rp->view.proll_on));
                // the item stays on: the next EDIT opens the window again
                sleep_ms(1000);
                sw(0x27, 1); sw(0x27, 0);
                bool again = false;
                for (int i = 0; i < 60 && !again; ++i) { sleep_ms(100); on_ui([&] { again = edp->piano_roll().shown(); }); }
                std::printf("piano roll: EDIT after the close box: window %s\n", again ? "shown again" : "not shown");
            }
        }
        on_ui([&] { if (auto* c = ed->findChildWithID("setup")) c->setVisible(true); });
        shot("setup");
        clock_ticks = 0; clock_other = 0;
        sleep_ms(2000);
        const int idle_ticks = clock_ticks.load(), idle_other = clock_other.load();
        rp->host_clock = true;
        clock_ticks = 0; clock_other = 0;
        head.playing = true;
        sleep_ms(2000);
        head.playing = false;
        sleep_ms(100);
        std::printf("MIDI OUT A system messages in 2 s: transport stopped %d clock / %d other; host playing 120 BPM with host clock on "
                    "%d clock / %d other (the host sends 96 ticks)\n", idle_ticks, idle_other, clock_ticks.load(), clock_other.load());
        juce::MemoryBlock project;
        on_ui([&] {
            proc->getStateInformation(project);
            std::printf("state %zu bytes\n", project.getSize());
            ed.reset();
        });
        if (juce::SystemStats::getEnvironmentVariable("RS7007_MFX_PROJECT_TEST", {}).isNotEmpty()) {
            // The MASTER EFFECT knobs through a project: turned in the first instance (as the panel turns them), the
            // project saved, then a second instance whose editor is open while it restores, as a DAW reopening a
            // project does.  The panel must show the knobs where the project left them.
            uint8_t p[rs7007::PanelLink::kSlots];
            rp->link.pots(p);
            std::printf("mfx project test: saved with MASTER EFFECT knobs %d %d %d %d\n", p[6], p[14], p[22], p[7]);
            std::unique_ptr<juce::AudioProcessor> p2(createPluginFilter());
            auto* r2 = dynamic_cast<rs7007::Processor*>(p2.get());
            std::unique_ptr<juce::AudioProcessorEditor> ed2;
            on_ui([&] {
                p2->setStateInformation(project.getData(), int(project.getSize()));
                p2->setPlayConfigDetails(0, 2, rate, block);
                p2->prepareToPlay(rate, block);
                ed2.reset(p2->createEditor());
                ed2->setSize(width, int(width * 481.95 / 652.0));
            });
            std::atomic<bool> stop2{false};
            std::thread audio2([&] {
                juce::AudioBuffer<float> buf(2, block);
                juce::MidiBuffer midi;
                while (!stop2) { midi.clear(); p2->processBlock(buf, midi); std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
            });
            for (int i = 0; i < 300 && r2->status() != rs7007::Processor::Status::Running; ++i) sleep_ms(100);
            sleep_ms(2000);
            on_ui([&] {
                auto& pv = dynamic_cast<rs7007::Editor*>(ed2.get())->panel_view();
                uint8_t q[rs7007::PanelLink::kSlots];
                r2->link.pots(q);
                std::printf("mfx project test: reopened: the machine has %d %d %d %d, the panel shows %d %d %d %d\n", q[6], q[14], q[22], q[7],
                            pv.shown_pot(6), pv.shown_pot(14), pv.shown_pot(22), pv.shown_pot(7));
                ed2.reset();
            });
            stop2 = true;
            audio2.join();
            p2->releaseResources();
        }
        juce::MessageManager::callAsync([] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
    });
    juce::MessageManager::getInstance()->runDispatchLoop();
    test.join();
    stop = true;
    audio.join();
    proc->releaseResources();
    proc.reset();
    return 0;
}
