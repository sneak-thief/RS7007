// The RS7000's SAMPLING INPUT (the A/D converter) fed from the host: a sound card input, a program, a WAV file or a
// test tone.  docs/AUDIO_INPUT.md.
//
// Sources (AudioInput::open, rs7000_boot --audio-in SPEC):
//   "wav:FILE[,loop]"   a WAV file (PCM 8/16/24/32-bit or float, mono or stereo, any rate: converted to 44.1 kHz).
//                       It starts from the beginning every time the A/D input is opened (the record page with
//                       SOURCE = A/D INPUT) and then plays once (silence after the end) or loops.  Deterministic: one
//                       file frame per emulated sample, whatever the speed of the emulator.
//   "sine:HZ[,DB]"      a test tone on both channels (default 440 Hz at -12 dBFS); "sine:HZ,DB,L" / ",R" on one side only.
//   "pulse[:SOURCE]"    PulseAudio / PipeWire (Linux, WSL2) recording stream, default or named source (a
//                       "<sink>.monitor" source records what another program plays).
//   "cmd:COMMAND"       raw signed 16-bit little-endian stereo 44.1 kHz read from COMMAND's stdout, e.g.
//                       cmd:arecord -q -f S16_LE -r 44100 -c 2      cmd:ffmpeg -loglevel quiet -i song.mp3 -f s16le -ar 44100 -ac 2 -
//   "wasapi[:NAME]"     Windows: shared-mode WASAPI capture from the default (or the first matching) recording device.
//   "wasapi-loopback[:NAME]"  Windows: what the default (or matching) output device plays (other programs' sound).
//   "null"              silence.
//
// Live sources (pulse, cmd, wasapi) run on the host's clock: a capture thread fills a ring that the emulator takes one
// frame per emulated sample from, so they need the emulator to run in real time (a live --audio output, or
// --realtime).  When the ring runs dry the input reads as silence (counted as missing frames); when it fills (the
// emulator is behind, or nothing is reading) the oldest frames go.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "rs7000swp/audio_out.hpp"   // AudioRing

namespace rs7000swp {

class AudioInput {
public:
    static constexpr unsigned kRate = 44100;
    struct Stats {
        uint64_t frames_read = 0;       // taken by the emulator
        uint64_t frames_missing = 0;    // live: none had arrived (silence given instead)
        uint64_t frames_skipped = 0;    // live: dropped to keep the latency down (the emulator fell behind / restarts)
        uint64_t frames_captured = 0;   // live: delivered by the device
        uint64_t device_errors = 0;
    };

    // `latency_ms`: live sources keep about this much queued.  nullptr and *err when the source cannot be opened.
    static std::unique_ptr<AudioInput> open(const std::string& spec, unsigned latency_ms, std::string* err);
    virtual ~AudioInput();

    // Emulation (render) thread.  The next input frame (16-bit stereo).
    void next(int16_t* l, int16_t* r);
    // The input is being listened to again (the A/D input opened): a file or a tone starts from the beginning; a live
    // source drops what it had queued so that the latency starts small.
    void restart();

    bool live() const { return live_; }
    Stats stats() const;
    const std::string& description() const { return desc_; }
    std::string last_error() const;
    void close();                                   // stops a capture thread (also done by the destructor)

protected:
    AudioInput() = default;
    // ---- generated sources (file, tone): the frame at position pos_ (called on the emulation thread)
    virtual void generate(int16_t* l, int16_t* r) { *l = *r = 0; }
    virtual void rewind() {}
    // ---- live sources: start() runs pump() in a loop on a capture thread; pump() blocks until the device has data
    // and hands it to deliver().  Returns false on a device error (the thread then stops; the input reads silence).
    void start(size_t target_frames);
    virtual bool pump() { return false; }
    void deliver(const int16_t* lr, size_t frames);
    std::atomic<bool> stop_{false};

    bool live_ = false;
    std::string desc_;
    std::string error_;                             // written by the capture thread before failed_ is set

private:
    std::unique_ptr<AudioRing> ring_;
    size_t target_ = 0;
    bool primed_ = false;
    std::atomic<bool> failed_{false};
    std::atomic<uint64_t> captured_{0}, dropped_in_{0}, errors_{0};
    uint64_t read_ = 0, missing_ = 0, skipped_ = 0;
    struct Thread;
    std::unique_ptr<Thread> thread_;
};

// Reads a WAV file into 44.1 kHz 16-bit stereo (mono is duplicated, extra channels ignored, other rates converted
// linearly).  Also used by the tests.
bool read_wav_stereo(const std::string& path, std::vector<int16_t>* lr, std::string* err, unsigned* src_rate = nullptr,
                     unsigned* src_channels = nullptr);

}  // namespace rs7000swp
