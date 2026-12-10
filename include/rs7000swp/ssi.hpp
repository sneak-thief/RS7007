// IC57, the "SSI" gate array at CS5 + 0x40000 (docs/SSI_IC57.md): here, its wave-memory port, which is how the OS
// moves sample data between its own RAM and the SWP30B's wave memory (loading and saving samples, patterns and ALL
// files that contain samples).
//
// From the OS's routines (RAM 0x8C1859D0 write, 0x8C185780 read; all [I]):
//   * two streams, A and B.  A write session is set up with A = (address 0x23C/E, count 0x25C/E) and/or
//     B = (0x27C/E, 0x29C/E), started with 0x0100 to the command register 0x206; the data goes in 16 bits at a time
//     to 0x61C (A) / 0x61E (B).  A read session uses A = (0x2BC/E, 0x2DC/E), B = (0x2FC/E, 0x31C/E), is started with
//     0x1000, and the data comes out of 0x63C (A) / 0x63E (B).  0 to 0x206 ends a session.  32-bit values are
//     written high half first.
//   * addresses count 16-bit samples, 25 bits = the 64 MB DRAM window, so sample address h is chip word
//     0x1000000 + h / 2 (the even sample in the low half); counts are 32-bit words.  A stereo sample goes as two
//     blocks: A at the address, B at the address plus the length.  (Seen: loading an ALL file with samples writes
//     B blocks from address 0 upwards, 108 words at 0, then 7296 words at 0xD8, ...)
//   * status 0x7FE: b13 / b9 = A / B write FIFO full (the OS waits while set), b12 / b8 = A / B write finished (waits
//     until set), b4 / b0 = A / B read FIFO empty (waits while set).
//   * resampling source: see resampling() below (0x004 bit 11 -> MELO 0/1 to the outputs and the recorder).
//   * recording (resampling; OS routines RAM 0x8C185D34 start, 0x8C185F48 stop, 0x8C185EA4 poll; [I]): stream
//     A = (address 0x33C/E, count 0x35C/E), B = (0x37C/E, 0x39C/E), same units as above.  0x204 bit 1 = stereo (A
//     left, B right), bit 0 = B only, neither = A only (mono; see record_frame for the channels).  0x206 bit 0 runs the recording (the addresses are
//     taken when it is set), bit 1 makes it loop (the OS keeps a ring while it waits for the trigger and notices the
//     wrap); without bit 1 it stops at the end, which the OS polls for (address >= start + 2 x count; boot-time check
//     0x8C16F0F8).  Each sample period of MELO 0 / 1 (the A/D input or the tone generator, as the
//     OS routed them) goes to sample memory.  Reading 0x33C/E /
//     0x37C/E gives the current A / B address.  0x3E0 / 0x3E2 / 0x3E4 give the left / right / mono sample of the
//     largest size since the last read (signed); the OS takes their size for the level meters and the trigger.
// The FIFOs never fill or run dry here: every word moves at once.  Everything else in the window reads as all ones,
// as the open bus did before (the OS's boot-time position wait at 0x33C..0x3E4 needs that).
#pragma once

#include <cstdint>
#include <cstdio>

#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000swp/swp30_port.hpp"

namespace rs7000lcd { class StateIO; }
namespace rs7000swp {

class Ssi : public rs7000lcd::BusDevice {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    static constexpr uint32_t kPhysBase = 0x14040000, kSize = 0x40000;
    static constexpr uint32_t kDramHalf = 0x2000000;    // sample address 0 = chip word 0x1000000, the DRAM window
    explicit Ssi(Swp30Port& swp) : swp_(swp) {}
    uint32_t read(uint32_t off, unsigned size) override;
    void write(uint32_t off, unsigned size, uint32_t v) override;
    int trace = 0;                                 // print the first N sessions
    bool drop_writes = false;                      // debugging: take the data but do not store it (--ssi-drop)
    struct Stats { uint64_t write_sessions = 0, read_sessions = 0, words_written = 0, words_read = 0; };
    const Stats& stats() const { return stats_; }
    uint16_t status() const;
    // One sample period of the recorder's input, the SWP30B's MELO 0 / 1 (16-bit): the A/D input or the tone
    // generator, as the OS routed them (see record_frame in ssi.cpp).
    void record_frame(int16_t melo0, int16_t melo1);
    bool recording() const { return rec_on_; }
    // 0x004 bit 11: resampling.  The OS sets 0x0A6E on the record page with SOURCE = STEREO OUT RESAMPLING (0x006E with
    // A/D INPUT, 0x002E otherwise) and then mixes the whole tone generator to serial outputs MELO 0/1 instead of the
    // DAC pair; IC57 records that pair and passes it to the outputs, so the pattern stays audible while it records.
    bool resampling() const { return (reg_[0x004 >> 1] & 0x0800) != 0; }
    // 0x004 = 0x006E: the record page with SOURCE = A/D INPUT (bit 6 without bit 11).  The A/D input is listened to
    // (and, with --audio-in-monitor, heard on the outputs) while this is set.
    bool ad_input() const { return (reg_[0x004 >> 1] & 0x0840) == 0x0040; }
    // MUTEN (pin 195, active low -> OPMUTE: the AK4393's SMUTE and the shunt transistors TR6 / TR7, TR14 / TR15): 0x004 bit 4 set.
    // The OS sets it around every change of the routing (flash 0x1943B0: bit 4, ~10 ms, the new 0x01C, ~10 ms, bit 4 off) and when
    // a recording starts (0x196160), and its first write (0x002E, IC57's init) leaves it off.  Before that write (0x004 still 0:
    // IC57 held in reset by SWP-RES / not yet set up) the outputs count as muted [I: the pin's level in reset is not known].
    bool muten() const { const uint16_t r = reg_[0x004 >> 1]; return r == 0 || (r & 0x0010) != 0; }
    struct RecStats { uint64_t frames = 0, sessions = 0; };
    const RecStats& rec_stats() const { return rec_stats_; }

private:
    uint32_t pair(uint32_t hi_off) const { return (uint32_t(reg_[hi_off >> 1]) << 16) | reg_[(hi_off >> 1) + 1]; }
    void command(uint16_t v);
    Swp30Port& swp_;
    uint16_t reg_[0x400] = {};
    uint16_t cmd_ = 0;
    uint32_t wa_ = 0, wb_ = 0, ra_ = 0, rb_ = 0;  // next sample address of each stream
    Stats stats_;
    // recording
    bool rec_on_ = false, rec_loop_ = false, rec_latched_ = false;
    unsigned rec_streams_ = 1;                   // bit 0 = A, bit 1 = B
    uint32_t rec_a0_ = 0, rec_b0_ = 0, rec_len_a_ = 0, rec_len_b_ = 0, rec_pos_a_ = 0, rec_pos_b_ = 0;   // samples
    int16_t peak_[3] = {};
    RecStats rec_stats_;
};

}  // namespace rs7000swp
