// AIEB2: the RS7000's optional I/O expansion board (CN2, 40-pin header).
//
// What the board does (owner's block diagram): the SWP30B's serial outputs MEL0..MEL2 go through a gate array (GAW,
// "MEL->DAC converter") to three 24-bit stereo DACs = ASSIGNABLE OUT AS1..AS6; MEL3 goes to a DIT2 (S/PDIF
// transmitter) = DIGITAL OUT (coaxial) and OPTICAL OUT.  A DIR2 receiver takes DIGITAL IN / OPTICAL IN.  MASTER VOLUME
// does not act on any of these.  The CPU talks to the board through one write-only control latch.
//
// Measured / decoded on the real firmware:
//   * control latch at physical 0x18140000 (CS6, byte; the OS keeps its address at RAM 0x8C53820C).  Bit 0 = serial
//     clock, bit 4 = serial data, bits 1 / 3 = the two serial chip selects (DIR2 / DIT2), bit 5 = drives CN2 pin 29
//     ("IO") through a transistor [I for the bit roles other than 5].
//   * presence test (firmware 0x8C114D98, called at boot from 0x8C0FBE98 = "AIEB1 exist / is not exist"): write the
//     latch with bit 5 set, then clear, reading PG2 (port G bit 2 = CN2 pin 29) each time.  The board is present only
//     if PG2 reads the INVERSE of bit 5 (0 then 1); without a board PG2 does not follow.  Only then does the OS offer
//     DIGITAL / OPTICAL as sampling sources and drive the DIR2/DIT2.
//   * OUTPUT SEL (MIXER, Volume/Pan/Out) AS1..AS6 = MELO 8..13, AS1&2 / AS3&4 / AS5&6 = MELO 8+9 / 10+11 / 12+13;
//     L&R also feeds MELO 14/15, the stereo mix that MEL3 carries to the digital outputs (a note played at L&R gives
//     MELO 14/15 = 1/32 of the main DAC value at the serial core's scale, i.e. the serial words are aligned 5 bits
//     lower than the core's 1<<26 full scale: 16-bit sample = MELO >> 6, which made DIGITAL OUT equal to the main
//     output, 15232 vs 15236 on the test note; both are now 6 dB higher, MELO >> 5, to match the owner's resampling).
// Not modelled: the digital inputs (DI-DATA into the main board; the sampling path through IC57 is not emulated yet),
// so recording from DIGITAL / OPTICAL gives silence.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "rs7000lcd/sh3_bus.hpp"

namespace rs7000swp {

class Aieb2 : public rs7000lcd::BusDevice {
public:
    static constexpr uint32_t kPhysBase = 0x18140000;
    static constexpr uint32_t kSize = 0x40000;             // decode window (only the byte at +0 is used)
    static constexpr int kChannels = 8;                   // AS1..AS6, DIGITAL L, DIGITAL R
    static const char* const kChannelNames[kChannels];

    ~Aieb2() override;

    // ---- CPU side ------------------------------------------------------------------------------------------
    uint32_t read(uint32_t offset, unsigned size) override;   // write-only latch: reads float high [I]
    void write(uint32_t offset, unsigned size, uint32_t value) override;
    uint8_t control() const { return ctrl_; }
    // Port G pin levels the board drives (bit 2 = CN2 pin 29 "IO", low while control bit 5 is high).
    uint8_t pg_pins() const { return (ctrl_ & 0x20) ? 0x00 : 0x04; }

    // ---- audio ---------------------------------------------------------------------------------------------
    // Once per sample period with the SWP30's 16 MELO outputs (27-bit core scale).  Fills `out` with AS1..AS6,
    // DIGITAL L/R as 16-bit samples, records them if a WAV is open, and returns them.
    void sample(const int32_t melo[16], int16_t out[kChannels]);
    static int16_t to16(int32_t melo) {
        const int32_t v = melo >> 5;                       // see the header comment (>> 5 since the 6 dB level fix)
        return int16_t(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    // Monitor: also add AS1..AS6 to the main stereo output (odd outputs left, even right) so they can be heard
    // through the one live audio device.  Off by default (on the unit they are separate jacks).
    bool monitor = false;
    // 8-channel 16-bit 44.1 kHz WAV of AS1..AS6, DIGITAL L, DIGITAL R, written as the run goes.
    bool open_wav(const std::string& path, std::string* err);
    void close_wav();

    struct Stats {
        uint64_t control_writes = 0;
        uint64_t serial_words = 0;                         // completed transfers on the serial control bus
        uint64_t frames = 0;
        int peak[kChannels] = {};
    };
    const Stats& stats() const { return stats_; }
    // The last serial words: (chip-select bits at the end of the word, bit count, value), for logs / tests.
    struct Word { uint8_t cs; uint8_t bits; uint32_t value; };
    const std::vector<Word>& words() const { return words_; }

private:
    void flush_wav_header();
    uint8_t ctrl_ = 0;
    uint32_t shift_ = 0;
    uint8_t nbits_ = 0;
    std::vector<Word> words_;
    std::FILE* wav_ = nullptr;
    uint64_t wav_frames_ = 0;
    std::vector<int16_t> wav_buf_;
    Stats stats_;
};

}  // namespace rs7000swp
