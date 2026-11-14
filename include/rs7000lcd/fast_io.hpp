// Faster LOAD / SAVE: native versions of the OS's own inner loops for the SmartMedia card and the wave memory
// (docs/FAST_IO.md).
//
// Profiled on a card LOAD of an ALL file with samples (OS V1.22), these loops took most of the time:
//   * the card driver's ready wait (RAM 0x8C1303D6): before every look at the card's ready line the OS waits one
//     timer tick (about 0.1 ms of emulated time), twice per 512-byte page, whether or not the card is still busy;
//   * the sample upload loop (RAM 0x8C185BAE..): about 24 instructions per 16-bit sample into IC57's wave port;
//   * the page read / write loops (RAM 0x8C130AE0 / 0x8C130B30): about 5 instructions per byte of the card's data port.
// On a SCSI LOAD, a third of the time went into the SCSI driver's fixed waits (RAM 0x8C10120E: 4 or 10 timer
// units, about 0.4 ms each time, five per 2 KB cluster read).
// On a card SAVE, once those are native, the OS's ECC routine (RAM 0x8C12F954, about 13 instructions per byte; two
// per page) takes almost half of what is left; on a LOAD it takes no measurable time (it is not run on file data).
//
// Each routine is replaced by C++ that makes the same device accesses in the same order and leaves the same
// registers and memory behind, in no emulated time.  The ready wait becomes "end the card's busy time now, count
// one tick of the time-out"; the SCSI wait becomes "let the SCSI controller finish what it would have finished by
// the end of the wait".  Before every call the code in RAM is compared with V1.22's bytes; any other code
// (another OS version, a patched OS) runs as usual.  tools/fast_io_probe checks each routine against the OS's own
// code run in the interpreter.
#pragma once

#include <cstdint>
#include <functional>

namespace rs7000lcd {

class Sh3Cpu;
class Sh3Bus;

class FastIo {
public:
    struct Stats {
        uint64_t card_waits = 0;        // ready waits answered at once
        uint64_t pages_read = 0, pages_written = 0;
        uint64_t wave_calls = 0, wave_words = 0;
        uint64_t scsi_waits = 0;
        uint64_t ecc_blocks = 0;        // 256-byte ECC computations
        uint64_t delay_skips = 0;       // sample-counter delay loops fast-forwarded
        uint64_t idle_skips = 0;        // idle-task waits fast-forwarded (install_idle)
        uint64_t idle_insns = 0;        // instruction slots they skipped
        uint64_t tick_wakes = 0;        // sequencer ticks that woke the sequencer task (install_tick_wake)
        uint64_t declined = 0;          // calls left to the OS's code (other code in RAM, or a case not handled)
    };
    // card_ready: ends the card chip's busy time (the harness: NandChip::finish_busy after a sync).
    // scsi_wait(n): the SCSI controller completes whatever it would have completed in the next n instructions.
    void install(Sh3Cpu& cpu, Sh3Bus& bus, std::function<void()> card_ready, std::function<void(uint64_t)> scsi_wait);
    // The idle fast-forward (docs/IDLE.md): when the OS's idle task is all that can run and no interrupt has come
    // since it last woke the sequencer task, the time up to the next peripheral event passes without running it.
    void install_idle(Sh3Cpu& cpu, Sh3Bus& bus);
    bool idle_on = true;                 // installed but off: the idle loop runs as usual (Machine::set_idle_skip)
    // Tick wake (docs/TIMING.md, "The sequencer's wake-up"): the sequencer's timer interrupt wakes the sequencer task
    // on every sequencer tick, not only on every MIDI clock.  A change to what the OS does, so an option.
    void install_tick_wake(Sh3Cpu& cpu, Sh3Bus& bus);
    bool tick_wake_on = true;            // installed but off: the handler runs as usual (Machine::set_tick_wake)
    const Stats& stats() const { return stats_; }

    // RAM addresses of the routines (OS V1.22)
    static constexpr uint32_t kCardTick = 0x8C1303D6u, kPageRead = 0x8C130AE0u, kPageWrite = 0x8C130B30u, kWaveLoop = 0x8C185BAEu,
                              kScsiWait = 0x8C10120Eu, kEcc = 0x8C12F954u;
    static constexpr uint64_t kScsiUnit = 3850;   // instructions one unit of the SCSI wait lasts (500 TMU2 counts, measured)

    // The native routines themselves (also used by tools/fast_io_probe): each returns false, changing nothing, if the
    // code in RAM is not V1.22's or the case is one the OS's code should handle.
    bool card_tick(Sh3Cpu& c);
    bool page_read(Sh3Cpu& c);
    bool page_write(Sh3Cpu& c);
    bool wave_loop(Sh3Cpu& c);
    bool scsi_wait_native(Sh3Cpu& c);
    bool ecc(Sh3Cpu& c);

    Sh3Bus* bus = nullptr;
    std::function<void()> card_ready;
    std::function<void(uint64_t)> scsi_wait;
    // Set by the harness: true while SWP30 register 0x30F is the free-running sample counter (no recording).
    std::function<bool()> counter_free;
    // Machine time in ns that the CPU sees at instruction count n (the SWP30 clock): n x 25 at cpu speed 1.
    std::function<uint64_t(uint64_t)> ns_at = [](uint64_t n) { return n * 25; };

private:
    bool delay_wait(Sh3Cpu& c);
    bool idle_wait(Sh3Cpu& c);
    bool tick_wake(Sh3Cpu& c);
    uint64_t idle_seen_ = ~uint64_t(0);   // interrupts_taken() at the idle loop's last round run for real
    bool code_is(uint32_t ram, const uint8_t* bytes, uint32_t n) const;
    Stats stats_;
};

}  // namespace rs7000lcd
