// SH7709S serial communication interface with FIFO (SCIF), one channel.
//
// The RS7000 uses two of them for MIDI (from the schematic, per the owner):
//   SCIF channel 1 at 0xA4000140: RXD1 (pin 172) = MIDI IN, TXD1 (pin 166) = MIDI OUT A
//   SCIF channel 2 at 0xA4000150: TXD2 (pin 168) = MIDI OUT B
// (both seen in the OS's init: SCSMR=0, SCBRR=0x13, SCFCR=0x36 then 0x30, SCSCR=0x20).
//
// Register layout (offsets from the channel base):
//   +0 SCSMR  8   +2 SCBRR 8   +4 SCSCR 8   +6 SCFTDR 8 (write)   +8 SCSSR 16
//   +A SCFRDR 8 (read)         +C SCFCR 8   +E SCFDR 16 (read: TX count << 8 | RX count)
//
// Behaviour modelled: 16-byte TX and RX FIFOs with triggers, byte-accurate timing from SCBRR/CKS
// and the peripheral clock, TFRST/RFRST resets, loop-back, and the status flags as latches the way
// the manual describes them: TDFE is set when a byte moves from the FIFO to the shifter and the FIFO
// then holds no more than the trigger number, and again when a frame finishes with the FIFO at or below the
// trigger (the RS7000 firmware relies on that: it clears TDFE after loading the FIFO and waits for TXI); RDF when a received byte brings the FIFO to the
// trigger number; DR when the line has been idle for 15 bit times with data below the trigger;
// TEND when the last byte has been shifted out (cleared by writing SCFTDR, set while TE=0).
// Software clears TDFE/RDF/DR (and ER/BRK/FER/PER) by reading the flag as 1 and then writing 0.
// (An earlier version of this model treated the flags as levels; that differs from the hardware when
// software clears a flag while the condition still holds.)
// Not modelled: error flags (ER/BRK/FER/PER are never set), RTS/CTS.
// The MAME device (mame/.../sh7709s_scif.cpp) is a port of this model and behaves the same.
//
// Interrupt outputs are exposed as levels; whoever owns the INTC maps them to the SCIF sources.
#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

namespace rs7000lcd { class StateIO; }
namespace rs7000lcd {

class Scif {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    static constexpr unsigned kFifo = 16;
    // Peripheral clock, 20 MHz: the CPU is 80 MHz (owner) and Pphi can be at most Iphi/4, and the OS's settings
    // (SCBRR=19 on the SCIFs, 15 on SCI0, CKS=0) then give 31250 baud exactly (MIDI) and ~39000 (console,
    // nominal 38400) with B = Pphi / (32 * 4^n * (N+1)).
    explicit Scif(double pclk_hz = 20e6) : pclk_(pclk_hz) { reset(); }

    void reset();
    uint32_t read(uint32_t off, unsigned size);
    void write(uint32_t off, unsigned size, uint32_t v);

    // Emulated time.  A byte is delivered to on_tx when its last bit has been shifted out.
    void advance_ns(uint64_t ns);
    std::function<void(uint8_t)> on_tx;
    // Advance to an absolute emulated time (ns since reset; earlier times are ignored).  With the owner syncing the
    // port to the CPU's clock before every register access (OnChip::scif_sync), a byte written to SCFTDR starts at the
    // instruction that wrote it rather than at the start of the caller's chunk of instructions (docs/TIMING.md).
    void advance_to_ns(uint64_t t) { if (t > base_ns_) advance_ns(t - base_ns_); }
    uint64_t clock_ns() const { return base_ns_; }   // all the time advanced so far
    // The emulated time inside advance_ns: during on_tx, the moment the byte's stop bit ended (exact to the ns).
    double time_ns() const { return now_ns_; }
    // Time from clock_ns() to the next change an interrupt may depend on (a frame shifted out, a received byte, the DR
    // time-out), or -1 if none is pending.  Lets the owner end its chunk of instructions there.
    double next_event_ns() const;

    // Bytes arriving on RXD: queued, then clocked in one per byte time while SCSCR.RE is set.
    void feed_rx(const std::vector<uint8_t>& bytes);
    void feed_rx(uint8_t b) { rx_pending_.push_back(b); }
    size_t rx_pending() const { return rx_pending_.size(); }

    // Interrupt request levels (SCSCR enables applied).
    bool irq_tx() const { return (scr_ & 0x80) && (ssr_ & kTDFE); }       // TXI
    bool irq_rx() const { return (scr_ & 0x40) && (ssr_ & (kRDF | kDR)); } // RXI
    // Observation.
    double baud() const;
    double byte_ns() const;
    unsigned tx_count() const { return unsigned(txf_.size()); }
    unsigned rx_count() const { return unsigned(rxf_.size()); }
    struct Stats { uint64_t tx_bytes = 0, rx_bytes = 0, rx_dropped = 0, tx_dropped = 0; };
    const Stats& stats() const { return stats_; }

private:
    static constexpr uint16_t kTEND = 0x40, kTDFE = 0x20, kRDF = 0x02, kDR = 0x01;
    static constexpr uint16_t kClearable = 0xBF;                          // everything but TEND
    unsigned tx_trigger() const { static const unsigned t[4] = {8, 4, 2, 1}; return t[(fcr_ >> 4) & 3]; }
    unsigned rx_trigger() const { static const unsigned t[4] = {1, 4, 8, 14}; return t[(fcr_ >> 6) & 3]; }
    void pump_tx();
    void push_rx(uint8_t b);
    unsigned frame_bits() const;

    double pclk_;
    uint8_t smr_ = 0, brr_ = 0xFF, scr_ = 0, fcr_ = 0;
    uint16_t ssr_ = kTEND | kTDFE, ssr_read_ = 0;                          // flags; flags seen as 1 at the last read
    double dr_left_ns_ = -1;                                               // DR time-out, < 0 when not running
    std::deque<uint8_t> txf_, rxf_;
    std::deque<uint8_t> rx_pending_;
    bool shifting_ = false;
    uint8_t shift_byte_ = 0;
    double shift_left_ns_ = 0, rx_wait_ns_ = 0;
    double carry_ns_ = 0;
    double now_ns_ = 0;
    uint64_t base_ns_ = 0;
    Stats stats_;
};

}  // namespace rs7000lcd
