// The RS7000 for an Apple audio callback: one Machine, the browser front panel served on loopback, and MIDI IN from
// any thread.  Shared by the standalone app and (later) the AUv3.
//
// Threads: everything that touches the Machine runs on the thread that calls render() -- the audio callback.  The
// panel's sockets are serviced from there too (non-blocking, every ~4 ms of audio), as rs7000_boot services them
// from its emulation loop, so there is no lock and no second owner.  midi_in() is the one call for other threads: a
// lock-free single-producer ring that render() drains at the start of each block.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rs7k {

struct EngineStats {
    std::atomic<uint64_t> callbacks{0}, over_budget{0}, midi_bytes{0}, midi_dropped{0};
    std::atomic<uint32_t> worst_us{0}, worst_service_us{0}, last_us{0};
};

class Engine {
public:
    Engine();
    ~Engine();

    // ROM images (flash 4 MB, style 2 MB, wave 16 MB), SRAM from an earlier run (or empty), the panel page's HTML.
    // `card_folder` (optional): a SmartMedia card is built from it and sits in the slot from power-on.
    bool init(std::vector<uint8_t> flash, std::vector<uint8_t> style, std::vector<uint8_t> wave, std::vector<uint8_t> sram,
              std::string panel_html, const std::string& card_folder, std::string* err);
    std::string card_report() const;
    // Runs the first `seconds` of the boot before the audio device starts (its first blocks are the slow ones).
    void preroll(double seconds);
    uint16_t panel_port() const;
    // Seconds from render() to the speaker (the session's output latency + I/O buffer): the piano roll's play head
    // is drawn that much behind the sequencer, so it lines up with what is heard.  Any thread.
    void set_output_latency(double s) { out_latency_us_.store(int64_t(s * 1e6)); }

    // The audio callback: `frames` at 44.1 kHz into two float channels.
    void render(float* left, float* right, uint32_t frames);
    // Any thread, one producer at a time (CoreMIDI's thread).
    void midi_in(const uint8_t* bytes, size_t n);

    // Saving: request on any thread; the next render() copies, then has_snapshot() turns true.  Call snapshot_now()
    // instead while the audio is stopped.
    void request_snapshot() { snap_req_.store(true); }
    // take_snapshot: also writes what the OS saved to the card back into the card folder (only when it changed).
    bool take_snapshot(std::vector<uint8_t>& sram, std::vector<uint8_t>& flash, std::string* card_note = nullptr);
    void snapshot_now();

    EngineStats stats;

private:
    struct Impl;
    std::unique_ptr<Impl> m_;
    std::atomic<bool> snap_req_{false}, snap_ready_{false};
    std::atomic<int64_t> out_latency_us_{0};
    void service_piano_roll();
};

}  // namespace rs7k
