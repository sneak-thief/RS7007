#include "rs7000lcd/sh3_scif.hpp"

namespace rs7000lcd {

void Scif::reset() {
    smr_ = 0; brr_ = 0xFF; scr_ = 0; fcr_ = 0;
    ssr_ = kTEND | kTDFE; ssr_read_ = 0; dr_left_ns_ = -1;
    txf_.clear(); rxf_.clear();
    shifting_ = false; shift_left_ns_ = 0; rx_wait_ns_ = 0;
}

unsigned Scif::frame_bits() const {
    return 1 + ((smr_ & 0x40) ? 7 : 8) + ((smr_ & 0x20) ? 1 : 0) + ((smr_ & 0x08) ? 2 : 1);
}

double Scif::baud() const {
    const unsigned n = smr_ & 3;
    double div = 32.0 * double(1u << (2 * n)) * (double(brr_) + 1.0);   // Pphi / (64 * 2^(2n-1) * (N+1))
    return pclk_ / div;
}

double Scif::byte_ns() const { return frame_bits() * 1e9 / baud(); }

void Scif::pump_tx() {
    if (shifting_ || !(scr_ & 0x20) || txf_.empty()) return;
    shift_byte_ = txf_.front(); txf_.pop_front();
    shifting_ = true;
    shift_left_ns_ = byte_ns();
    if (txf_.size() <= tx_trigger()) ssr_ |= kTDFE;
}

void Scif::push_rx(uint8_t b) {
    if (rxf_.size() >= kFifo) { ++stats_.rx_dropped; return; }
    rxf_.push_back(b);
    ++stats_.rx_bytes;
    if (rxf_.size() >= rx_trigger()) ssr_ |= kRDF;
    dr_left_ns_ = 15.0 * byte_ns() / frame_bits();                          // 15 bit times
}

void Scif::feed_rx(const std::vector<uint8_t>& bytes) { rx_pending_.insert(rx_pending_.end(), bytes.begin(), bytes.end()); }

double Scif::next_event_ns() const {
    double e = -1;
    auto take = [&](double t) { if (t >= 0 && (e < 0 || t < e)) e = t; };
    if (shifting_) take(shift_left_ns_);
    else if ((scr_ & 0x20) && !txf_.empty()) take(byte_ns());
    if ((scr_ & 0x10) && !rx_pending_.empty()) take(rx_wait_ns_ > 0 ? rx_wait_ns_ : byte_ns());
    if (dr_left_ns_ >= 0) take(dr_left_ns_);
    return e;
}

void Scif::advance_ns(uint64_t ns) {
    double left = double(ns) + carry_ns_;
    carry_ns_ = 0;
    now_ns_ = double(base_ns_);
    base_ns_ += ns;
    // The two directions are independent; step in slices of the shorter pending event.
    while (left > 0) {
        pump_tx();
        double slice = left;
        if (shifting_ && shift_left_ns_ < slice) slice = shift_left_ns_;
        const bool rx_active = (scr_ & 0x10) && !rx_pending_.empty();
        if (rx_active) {
            if (rx_wait_ns_ <= 0) rx_wait_ns_ = byte_ns();
            if (rx_wait_ns_ < slice) slice = rx_wait_ns_;
        }
        if (dr_left_ns_ >= 0 && dr_left_ns_ < slice) slice = dr_left_ns_;
        if (slice <= 0) slice = 1e-3;            // zero-length event due now
        left -= slice;
        now_ns_ += slice;
        if (dr_left_ns_ >= 0) {
            dr_left_ns_ -= slice;
            if (dr_left_ns_ <= 1e-6) {
                dr_left_ns_ = -1;
                if (!rxf_.empty() && rxf_.size() < rx_trigger()) ssr_ |= kDR;
            }
        }
        if (shifting_) {
            shift_left_ns_ -= slice;
            if (shift_left_ns_ <= 1e-6) {
                shifting_ = false;
                if (txf_.empty()) ssr_ |= kTEND;
                if (txf_.size() <= tx_trigger()) ssr_ |= kTDFE;   // the count has fallen to the trigger as a result of the transmission
                ++stats_.tx_bytes;
                if (on_tx) on_tx(shift_byte_);
                if ((fcr_ & 1) && (scr_ & 0x10)) push_rx(shift_byte_);   // LOOP
            }
        }
        if (rx_active) {
            rx_wait_ns_ -= slice;
            if (rx_wait_ns_ <= 1e-6) {
                push_rx(rx_pending_.front()); rx_pending_.pop_front();
                rx_wait_ns_ = 0;
            }
        }
        if (!shifting_ && txf_.empty() && dr_left_ns_ < 0 && !((scr_ & 0x10) && !rx_pending_.empty())) break;   // idle
    }
    // Idle time is simply dropped; a byte that starts later starts from zero.
    now_ns_ = double(base_ns_);
}

uint32_t Scif::read(uint32_t off, unsigned size) {
    switch (off & 0xF) {
    case 0x0: return smr_;
    case 0x2: return brr_;
    case 0x4: return scr_;
    case 0x8:                                    // SCSSR (16-bit; a byte read of the high half is 0)
        if (size == 1) return 0;
        ssr_read_ = ssr_ & kClearable;
        return ssr_;
    case 0x9:
        ssr_read_ = ssr_ & kClearable;
        return ssr_;
    case 0xA: {
        if (rxf_.empty()) return 0;
        const uint8_t b = rxf_.front(); rxf_.pop_front();
        return b;
    }
    case 0xC: return fcr_;
    case 0xE: return (uint32_t(txf_.size()) << 8) | uint32_t(rxf_.size());
    default: return 0;
    }
}

void Scif::write(uint32_t off, unsigned size, uint32_t v) {
    (void)size;
    switch (off & 0xF) {
    case 0x0: smr_ = uint8_t(v); break;
    case 0x2: brr_ = uint8_t(v); break;
    case 0x4: {
        const bool te_was = scr_ & 0x20;
        scr_ = uint8_t(v) & 0xF3;
        if (te_was && !(scr_ & 0x20)) ssr_ |= kTEND;
        if (!te_was && (scr_ & 0x20)) pump_tx();
        break;
    }
    case 0x6:
        if (txf_.size() >= kFifo) { ++stats_.tx_dropped; break; }
        txf_.push_back(uint8_t(v));
        ssr_ &= ~kTEND;
        pump_tx();
        break;
    case 0x8: case 0x9: {                        // a flag falls if it was read as 1 and 0 is written to it
        if (size == 1 && (off & 0xF) == 0x8) break;   // the reserved high byte
        uint16_t d = uint16_t(v);
        if (size == 1) d |= 0xFF00;              // the byte at +9 is the flag half
        const uint16_t clear = ssr_read_ & ~d & kClearable;
        ssr_ &= ~clear; ssr_read_ &= ~clear;
        break;
    }
    case 0xC:
        fcr_ = uint8_t(v);
        if (fcr_ & 0x04) txf_.clear();
        if (fcr_ & 0x02) rxf_.clear();
        break;
    default: break;
    }
}

}  // namespace rs7000lcd
