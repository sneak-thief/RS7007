#include "rs7000lcd/sh3_sci.hpp"

#include <cmath>

namespace rs7000lcd {

void Sci::reset() {
    smr_ = 0; brr_ = 0xFF; scr_ = 0; tdr_ = 0xFF; rdr_ = 0;
    ssr_ = TDRE | TEND; ssr_read_ = 0; mpbt_ = 0;
    tdr_full_ = false; tsr_busy_ = false; tsr_left_ns_ = 0;
    rx_.clear(); rx_left_ns_ = -1; carry_ns_ = 0;
    last_irq_ = 0;
}

unsigned Sci::frame_bits() const {
    // start + data (CHR: 7 or 8) + parity or multiprocessor bit + stop (STOP: 1 or 2)
    return 1 + ((smr_ & 0x40) ? 7 : 8) + (((smr_ & 0x20) || (smr_ & 0x04)) ? 1 : 0) + ((smr_ & 0x08) ? 2 : 1);
}

double Sci::baud() const {
    const unsigned n = smr_ & 3;
    return pclk_ / (32.0 * double(1u << (2 * n)) * (double(brr_) + 1.0));   // Pphi / (64 * 2^(2n-1) * (N+1))
}

double Sci::frame_ns() const { return frame_bits() * 1e9 / baud(); }

void Sci::notify() {
    const unsigned m = (irq_eri() ? 1u : 0u) | (irq_rxi() ? 2u : 0u) | (irq_txi() ? 4u : 0u) | (irq_tei() ? 8u : 0u);
    if (m == last_irq_) return;
    last_irq_ = m;
    if (on_irq) on_irq(m);
}

void Sci::try_load_tsr() {
    if (!tdr_full_ || tsr_busy_ || !(scr_ & TE)) return;
    tsr_ = tdr_;
    tsr_busy_ = true;
    tsr_left_ns_ = frame_ns();
    tdr_full_ = false;
    ssr_ |= TDRE;                                  // SCTDR can take the next byte
}

void Sci::finish_frame() {
    tsr_busy_ = false;
    ++stats_.tx_bytes;
    if (on_tx) on_tx(tsr_);
    if (tdr_full_) try_load_tsr();                 // a byte was queued behind this one
    else if (ssr_ & TDRE) ssr_ |= TEND;            // last bit out and nothing waiting
}

void Sci::rx_frame_done() {
    const RxChar c = rx_.front();
    rx_.pop_front();
    rx_left_ns_ = -1;
    if (c.fe) { ssr_ |= FER; ++stats_.framing; }
    else if (c.pe) { ssr_ |= PER; ++stats_.parity; }
    else if (ssr_ & RDRF) { ssr_ |= ORER; ++stats_.overruns; }      // SCRDR not read in time: the new byte is lost
    else { rdr_ = c.b; ssr_ |= RDRF; ++stats_.rx_bytes; }
}

void Sci::feed_rx(uint8_t b, bool framing_error, bool parity_error) { rx_.push_back({b, framing_error, parity_error}); }

void Sci::advance_ns(uint64_t ns) {
    double left = double(ns);
    while (left > 0) {
        if (rx_left_ns_ < 0 && (scr_ & RE) && !rx_.empty()) rx_left_ns_ = frame_ns();
        const bool rx_active = rx_left_ns_ >= 0 && (scr_ & RE);
        if (!tsr_busy_ && !rx_active) break;                        // idle: the rest of the time is dropped
        double slice = left;
        if (tsr_busy_ && tsr_left_ns_ < slice) slice = tsr_left_ns_;
        if (rx_active && rx_left_ns_ < slice) slice = rx_left_ns_;
        if (slice < 0) slice = 0;
        left -= slice;
        if (tsr_busy_) tsr_left_ns_ -= slice;
        if (rx_active) rx_left_ns_ -= slice;
        if (tsr_busy_ && tsr_left_ns_ <= 1e-6) finish_frame();
        if (rx_active && rx_left_ns_ <= 1e-6) rx_frame_done();
    }
    notify();
}

double Sci::next_event_ns() const {
    double e = -1;
    auto take = [&](double t) { if (t >= 0 && (e < 0 || t < e)) e = t; };
    if (tsr_busy_) take(tsr_left_ns_);
    if (scr_ & RE) {
        if (rx_left_ns_ >= 0) take(rx_left_ns_);
        else if (!rx_.empty()) take(frame_ns());
    }
    return e;
}

void Sci::drain() {
    for (int i = 0; i < 256 && tsr_busy_; ++i) advance_ns(uint64_t(std::ceil(tsr_left_ns_)) + 1);
    notify();
}

uint8_t Sci::read8(uint32_t off) {
    switch (off & 0xF) {
    case 0x0: return smr_;
    case 0x2: return brr_;
    case 0x4: return scr_;
    case 0x6: return tdr_;
    case 0x8: { const uint8_t v = ssr(); ssr_read_ = v & kClearable; return v; }
    case 0xA: return rdr_;
    default: return 0;
    }
}

void Sci::write8(uint32_t off, uint8_t v) {
    switch (off & 0xF) {
    case 0x0: smr_ = v; break;
    case 0x2: brr_ = v; break;
    case 0x4: {
        const uint8_t was = scr_;
        scr_ = v;
        if (!(scr_ & TE)) {                                         // transmitter off: TDRE and TEND read 1, frame aborted
            if (tsr_busy_) ++stats_.tx_aborted;
            tsr_busy_ = false; tdr_full_ = false;
            ssr_ |= TDRE | TEND;
        } else if (!(was & TE)) {
            try_load_tsr();
        }
        if (!(scr_ & RE)) rx_left_ns_ = -1;                            // a frame being received is lost; queued ones wait
        break;
    }
    case 0x6: tdr_ = v; break;
    case 0x8: {
        // A flag falls only if it was read as 1 and 0 is written to it; writing 1 changes nothing.  Any write
        // forgets what was read (the owner's model; the firmware always does read, and, write).
        uint8_t clear = ssr_read_ & uint8_t(~v) & kClearable;
        if (!(scr_ & TE)) clear &= uint8_t(~TDRE);                  // TDRE is held at 1 while TE = 0
        ssr_ &= uint8_t(~clear);
        mpbt_ = v & MPBT;
        ssr_read_ = 0;
        if (clear & TDRE) {                                         // software started a transmission
            tdr_full_ = true;
            ssr_ &= uint8_t(~TEND);
            try_load_tsr();
        }
        break;
    }
    default: break;                                                 // SCRDR is read only
    }
    notify();
}

}  // namespace rs7000lcd
