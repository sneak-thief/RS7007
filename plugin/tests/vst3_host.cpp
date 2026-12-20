// rs7007_vst3_host: loads RS7007.vst3 as a host would and plays it without a sound card (a test, README_VST3.md).
//
//   rs7007_vst3_host PLUGIN.vst3 OUT.wav [seconds=24] [rate=48000] [block=480] [wait=25]
//
// Waits `wait` seconds (wall time) while calling processBlock with silence-sized blocks so the plug-in can boot, then
// renders `seconds` of audio to OUT.wav, sending notes on MIDI channel 1 from 10 s on, and prints the MIDI the plug-in
// sent back (the RS7000's ECHO BACK sends MIDI IN to OUT A).  Then it saves the state, loads it into a second instance
// and prints the sizes.
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <thread>

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: rs7007_vst3_host PLUGIN.vst3 OUT.wav [seconds] [rate] [block] [wait]\n"); return 2; }
    juce::ScopedJuceInitialiser_GUI init;
    const double seconds = argc > 3 ? std::atof(argv[3]) : 24, rate = argc > 4 ? std::atof(argv[4]) : 48000;
    const int block = argc > 5 ? std::atoi(argv[5]) : 480;
    const double wait = argc > 6 ? std::atof(argv[6]) : 25;

    juce::VST3PluginFormat fmt;
    juce::OwnedArray<juce::PluginDescription> descs;
    fmt.findAllTypesForFile(descs, juce::String(argv[1]));
    if (descs.isEmpty()) { std::fprintf(stderr, "no plug-in found in %s\n", argv[1]); return 1; }
    const auto& d = *descs[0];
    std::printf("plug-in: %s by %s, %s, instrument %d, inputs %d outputs %d\n", d.name.toRawUTF8(), d.manufacturerName.toRawUTF8(),
                d.pluginFormatName.toRawUTF8(), d.isInstrument ? 1 : 0, d.numInputChannels, d.numOutputChannels);
    juce::String err;
    std::unique_ptr<juce::AudioPluginInstance> p = fmt.createInstanceFromDescription(d, rate, block, err);
    if (!p) { std::fprintf(stderr, "cannot create: %s\n", err.toRawUTF8()); return 1; }
    p->enableAllBuses();
    // RS7007_TEST_INPUT=1: the "Audio In" bus switched on and fed a 1 kHz sine (the sampling input; the OS only listens to it
    // while its record page has SOURCE = A/D INPUT, so the sound must be unchanged here)
    const bool with_in = std::getenv("RS7007_TEST_INPUT") != nullptr;
    std::printf("input buses %d (main input: %s), output buses %d\n", p->getBusCount(true), p->getBusCount(true) > 0 ? p->getBus(true, 0)->getName().toRawUTF8() : "-", p->getBusCount(false));
    if (with_in && p->getBusCount(true) > 0) {
        auto lay = p->getBusesLayout();
        lay.getChannelSet(true, 0) = juce::AudioChannelSet::stereo();
        std::printf("audio in stereo: %s\n", p->setBusesLayout(lay) ? "accepted" : "refused");
        if (auto* b = p->getBus(true, 0)) b->enable(true);
    }
    p->setPlayConfigDetails(with_in ? 2 : 0, 2, rate, block);
    p->prepareToPlay(rate, block);
    std::printf("accepts midi %d, produces midi %d, latency %d\n", p->acceptsMidi() ? 1 : 0, p->producesMidi() ? 1 : 0, p->getLatencySamples());

    juce::AudioBuffer<float> buf(2, block);
    juce::MidiBuffer midi;
    const auto t0 = std::chrono::steady_clock::now();
    auto wall = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    while (wall() < wait) {                                         // booting: the plug-in plays silence meanwhile
        midi.clear();
        p->processBlock(buf, midi);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(5);
    }
    juce::AudioBuffer<float> out(2, int(seconds * rate) + block);
    const int total = int(seconds * rate);
    int midi_out = 0;
    std::string seen;
    const double t_render = wall();
    double peak = 0;
    for (int pos = 0; pos < total; pos += block) {
        midi.clear();
        // notes from 10 s on: C3 E3 G3 C4, 0.5 s each, then a chord
        for (int k = 0; k < 8; ++k) {
            static const int notes[] = {48, 52, 55, 60, 48, 52, 55, 60};
            const int on = int((10.0 + k * 0.6) * rate), off = on + int(0.45 * rate);
            if (on >= pos && on < pos + block) midi.addEvent(juce::MidiMessage::noteOn(1, notes[k], uint8_t(100)), on - pos);
            if (off >= pos && off < pos + block) midi.addEvent(juce::MidiMessage::noteOff(1, notes[k]), off - pos);
        }
        buf.clear();
        if (with_in) for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i) buf.setSample(c, i, 0.25f * std::sin(6.2831853f * 1000.0f * float(pos + i) / float(rate)));
        p->processBlock(buf, midi);
        for (const auto m : midi) {
            ++midi_out;
            if (seen.size() < 600) { seen += m.getMessage().getDescription().toStdString(); seen += " | "; }
        }
        for (int c = 0; c < 2; ++c) out.copyFrom(c, pos, buf, c, 0, std::min(block, total - pos));
        peak = std::max(peak, double(buf.getMagnitude(0, block)));
    }
    const double took = wall() - t_render;
    std::printf("rendered %.1f s in %.1f s (%.2fx real time), peak %.3f, MIDI out %d: %s\n", seconds, took, seconds / took, peak, midi_out, seen.c_str());

    juce::File f = juce::File::getCurrentWorkingDirectory().getChildFile(argv[2]);
    f.deleteFile();
    juce::WavAudioFormat wav;
    if (auto* os = f.createOutputStream().release()) {
        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os, rate, 2, 16, {}, 0));
        if (w) w->writeFromAudioSampleBuffer(out, 0, total);
    }

    if (argc > 7) {                                                 // a second instance next to the first, both playing
        std::unique_ptr<juce::AudioPluginInstance> b = fmt.createInstanceFromDescription(d, rate, block, err);
        b->setPlayConfigDetails(0, 2, rate, block);
        b->prepareToPlay(rate, block);
        juce::AudioBuffer<float> b2(2, block);
        const double t1 = wall();
        double pa = 0, pb = 0;
        for (long n = 0; wall() - t1 < wait + 12; ++n) {
            const double sec = double(n) * block / rate;
            juce::MidiBuffer ma, mb;
            if (wall() - t1 > wait + 8 && (n % 100) == 0) { ma.addEvent(juce::MidiMessage::noteOn(1, 60, uint8_t(100)), 0); mb.addEvent(juce::MidiMessage::noteOn(1, 67, uint8_t(100)), 0); }
            if (wall() - t1 > wait + 8 && (n % 100) == 50) { ma.addEvent(juce::MidiMessage::noteOff(1, 60), 0); mb.addEvent(juce::MidiMessage::noteOff(1, 67), 0); }
            buf.clear(); b2.clear();
            p->processBlock(buf, ma); b->processBlock(b2, mb);
            if (wall() - t1 > wait + 8) { pa = std::max(pa, double(buf.getMagnitude(0, block))); pb = std::max(pb, double(b2.getMagnitude(0, block))); }
            (void)sec;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::printf("two instances: peaks %.3f %.3f\n", pa, pb);
        b.reset();
    }

    juce::MemoryBlock state;
    const double ts = wall();
    p->getStateInformation(state);
    std::printf("state: %zu bytes (%.0f ms)\n", state.getSize(), (wall() - ts) * 1000);
    f.withFileExtension("state").replaceWithData(state.getData(), state.getSize());
    // the same 4 s with the same notes, from the first instance going on and from a second one loading the state:
    // with the whole machine in the project they are the same (at 44.1 kHz, where no resampler is in the way)
    auto continue_run = [&](juce::AudioPluginInstance& inst, juce::AudioBuffer<float>& rec) {
        const int n = int(4 * rate);
        rec.setSize(2, n + block);
        rec.clear();
        for (int pos = 0; pos < n; pos += block) {
            midi.clear();
            const int k = pos / int(0.5 * rate);
            if (pos % int(0.5 * rate) < block) midi.addEvent(juce::MidiMessage::noteOn(1, 50 + k, uint8_t(100)), 0);
            if ((pos + int(0.25 * rate)) % int(0.5 * rate) < block) midi.addEvent(juce::MidiMessage::noteOff(1, 50 + k), 0);
            buf.clear();
            inst.processBlock(buf, midi);
            for (int c = 0; c < 2; ++c) rec.copyFrom(c, pos, buf, c, 0, std::min(block, n - pos));
        }
    };
    juce::AudioBuffer<float> ra, rb;
    continue_run(*p, ra);
    p->releaseResources();
    std::unique_ptr<juce::AudioPluginInstance> q = fmt.createInstanceFromDescription(d, rate, block, err);
    if (q) {
        const double tl = wall();
        q->setStateInformation(state.getData(), int(state.getSize()));
        q->setPlayConfigDetails(0, 2, rate, block);
        q->prepareToPlay(rate, block);
        const double tset = wall() - tl;
        // (no blocks while it restores: a running machine would move on with every one)
        for (int i = 0; i < 1500; ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil(10);   // 15 s
        continue_run(*q, rb);
        int differ = 0; double peak_b = 0;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < int(4 * rate); ++i) { differ += ra.getSample(c, i) != rb.getSample(c, i); peak_b = std::max(peak_b, double(std::abs(rb.getSample(c, i)))); }
        std::printf("second instance: loaded in %.0f ms (+ the restore on its boot thread); the next 4 s %s the first instance's "
                    "(%d samples differ, peak %.3f)\n", tset * 1000, differ == 0 ? "are identical to" : "differ from", differ, peak_b);
        for (auto [buf2, ext] : {std::pair<juce::AudioBuffer<float>*, const char*>{&ra, "a.wav"}, {&rb, "b.wav"}}) {
            const juce::File g = f.withFileExtension(ext);
            g.deleteFile();
            if (auto* os = g.createOutputStream().release()) {
                std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os, rate, 2, 16, {}, 0));
                if (w) w->writeFromAudioSampleBuffer(*buf2, 0, int(4 * rate));
            }
        }
        juce::MemoryBlock s2;
        q->getStateInformation(s2);
        std::printf("second instance: state %zu bytes after loading\n", s2.getSize());
    }
    q.reset();
    p.reset();
    return 0;
}
