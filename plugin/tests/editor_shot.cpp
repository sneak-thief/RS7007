// rs7007_editor_shot: the plug-in's processor and editor in one program, without a host: boots the machine, plays it
// from a thread as an audio callback would, presses a few panel keys through the editor's PanelLink and writes
// pictures of the editor (a test, README_VST3.md).
//
//   rs7007_editor_shot OUT_PREFIX [width=1100] [seconds=14]
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <thread>

#include "PluginProcessor.h"

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: rs7007_editor_shot OUT_PREFIX [width] [seconds]\n"); return 2; }
    juce::ScopedJuceInitialiser_GUI init;
    const juce::String prefix(argv[1]);
    const int width = argc > 2 ? std::atoi(argv[2]) : 1100;
    const double seconds = argc > 3 ? std::atof(argv[3]) : 14;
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
        on_ui([&] { ed.reset(proc->createEditor()); ed->setSize(width, int(width * 481.95 / 652.0)); });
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
        on_ui([&] {
            juce::MemoryBlock st;
            proc->getStateInformation(st);
            std::printf("state %zu bytes\n", st.getSize());
            ed.reset();
        });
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
