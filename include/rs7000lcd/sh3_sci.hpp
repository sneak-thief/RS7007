// SH7709S serial communication interface (SCI, channel 0): the RS7000 / Motif ES console port ("CNS").
//
// Register block 0xFFFFFE80 (all 8-bit):
//   +0 SCSMR  +2 SCBRR  +4 SCSCR  +6 SCTDR  +8 SCSSR  +A SCRDR
// Register layout, flag rules and the console driver's use of them come from the owner's SCI0 register
// model (docs/SCI0_register_model.md, docs/sci0_model.py); the firmware facts in it are read from the OS
// image, the rest is standard SH-3 SCI behaviour.  This class is the same model with time added:
//
//   * the bit rate is Pphi / (32 * 4^CKS * (SCBRR + 1)) and a frame is start + data + parity/MP + stop bits,
//     so a byte takes frame_bits / baud;  Pphi defaults to 20 MHz (CPU 80 MHz / 4), which gives about
//     39 062 baud for the console's SCBRR = 15 (nominal 38 400);
//   * TDRE, RDRF, ORER, FER, PER are latches: software clears one by reading SCSSR with the flag at 1 and then
//     writing 0 to it; writing 1 does nothing; hardware sets them.  TEND is read only;
//   * writing 0 over a read-as-1 TDRE hands SCTDR to the shifter if it is free (TDRE comes back at once and
//     TEND stays low until the frame is out); if the shifter is busy TDRE stays low until it frees up;
//   * TE = 0 holds TDRE and TEND at 1 and aborts a frame in progress;
//   * a byte arriving while RDRF is still set sets ORER and is lost; the new byte does not replace the old.
//
// Interrupt sources are exposed as levels (SCSCR enables applied); whoever owns the INTC maps them to
// ERI/RXI/TXI/TEI (INTEVT 0x4E0 / 0x500 / 0x520 / 0x540, priority IPRB[7:4]).
//
// Not modelled: clock-synchronous mode (C/A = 1) and the SCK pin, multiprocessor addressing (MPIE, MPB,
// MPBT are stored but do nothing), and the SCPT pin multiplexing.
// Unverified against the manual (the OS never exercises them): reset values of unused bits, whether a framing
// or parity error still copies the byte into SCRDR (this model drops it, as the owner's model does), and
// whether an error flag blocks further reception (it does not here).
#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

namespace rs7000lcd { class StateIO; }
namespace rs7000lcd {

class Sci {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    static constexpr uint32_t kBase = 0xFFFFFE80;
    // SCSCR
    static constexpr uint8_t TIE = 0x80, RIE = 0x40, TE = 0x20, RE = 0x10, MPIE = 0x08, TEIE = 0x04;
    // SCSSR
    static constexpr uint8_t TDRE = 0x80, RDRF = 0x40, ORER = 0x20, FER = 0x10, PER = 0x08, TEND = 0x04,
                             MPB = 0x02, MPBT = 0x01;

    explicit Sci(double pclk_hz = 20e6) : pclk_(pclk_hz) { reset(); }

    void reset();
    // Byte accesses; `off` is the offset from kBase (0, 2, 4, 6, 8, 0xA; odd offsets read 0).
    uint8_t read8(uint32_t off);
    void write8(uint32_t off, uint8_t v);

    // Emulated time.  A byte is delivered to on_tx when its last bit has been shifted out.
    void advance_ns(uint64_t ns);
    // Time to the next moment a frame starts or finishes (an interrupt level can change), < 0 = nothing pending.
    double next_event_ns() const;
    // Finish whatever is on the wire right now (end of a run: the last characters would otherwise be lost).
    void drain();
    std::function<void(uint8_t)> on_tx;

    // Characters arriving on RXD0, clocked in one per frame time while SCSCR.RE is set.
    void feed_rx(uint8_t b, bool framing_error = false, bool parity_error = false);
    void feed_rx(const std::vector<uint8_t>& bytes) { for (uint8_t b : bytes) feed_rx(b); }
    size_t rx_pending() const { return rx_.size(); }

    // Interrupt request levels.
    bool irq_eri() const { return (scr_ & RIE) && (ssr_ & (ORER | FER | PER)); }
    bool irq_rxi() const { return (scr_ & RIE) && (ssr_ & RDRF); }
    bool irq_txi() const { return (scr_ & TIE) && (ssr_ & TDRE); }
    bool irq_tei() const { return (scr_ & TEIE) && (ssr_ & TEND); }
    bool any_irq() const { return irq_eri() || irq_rxi() || irq_txi() || irq_tei(); }
    // Called after every change of an interrupt level with (ERI, RXI, TXI, TEI) as a bit mask 1, 2, 4, 8.
    std::function<void(unsigned)> on_irq;

    // Observation.
    double baud() const;
    double frame_ns() const;
    unsigned frame_bits() const;
    uint8_t smr() const { return smr_; }
    uint8_t brr() const { return brr_; }
    uint8_t scr() const { return scr_; }
    uint8_t ssr() const { return uint8_t((ssr_ & ~MPBT) | mpbt_); }     // no read side effect
    bool tx_busy() const { return tsr_busy_; }
    struct Stats { uint64_t tx_bytes = 0, rx_bytes = 0, overruns = 0, framing = 0, parity = 0, tx_aborted = 0; };
    const Stats& stats() const { return stats_; }

private:
    static constexpr uint8_t kClearable = TDRE | RDRF | ORER | FER | PER;
    void try_load_tsr();
    void finish_frame();
    void rx_frame_done();
    void notify();

    double pclk_;
    uint8_t smr_ = 0, brr_ = 0xFF, scr_ = 0, tdr_ = 0xFF, rdr_ = 0;
    uint8_t ssr_ = TDRE | TEND, ssr_read_ = 0, mpbt_ = 0;     // flags; flags seen as 1 at the last SCSSR read
    bool tdr_full_ = false;                                    // software cleared TDRE: SCTDR holds an unsent byte
    bool tsr_busy_ = false;
    uint8_t tsr_ = 0;
    double tsr_left_ns_ = 0;
    struct RxChar { uint8_t b; bool fe, pe; };
    std::deque<RxChar> rx_;
    double rx_left_ns_ = -1;                                   // time to the end of the frame being received, < 0 = none
    double carry_ns_ = 0;
    unsigned last_irq_ = 0;
    Stats stats_;
};

}  // namespace rs7000lcd
