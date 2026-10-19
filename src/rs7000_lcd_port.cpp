#include "rs7000lcd/rs7000_lcd_port.hpp"

#include <algorithm>
#include <cstdio>
#include <ostream>

namespace rs7000lcd {

// ---------------------------------------------------------------- trace ---

void LcdTraceWriter::emit_pending() {
    if (bytes_.empty()) return;
    char buf[32];
    if (kind_ == 'D' && bytes_.size() >= 8 &&
        std::all_of(bytes_.begin(), bytes_.end(), [&](uint8_t b) { return b == bytes_[0]; })) {
        std::snprintf(buf, sizeof buf, "F %02X %zu\n", bytes_[0], bytes_.size());
        os_ << buf;
    } else {
        for (size_t i = 0; i < bytes_.size(); i += 16) {
            os_ << kind_;
            for (size_t j = i; j < std::min(bytes_.size(), i + 16); ++j) {
                std::snprintf(buf, sizeof buf, " %02X", bytes_[j]);
                os_ << buf;
            }
            os_ << '\n';
        }
    }
    bytes_.clear();
}

void LcdTraceWriter::advance_ns(uint64_t ns) { ns_acc_ += ns; }

// Elapsed time is written lazily, just before the next access, so idle
// stretches collapse into one "T n" line and never split a run of data.
void LcdTraceWriter::emit_time() {
    if (ns_acc_ >= 1000000ull) {
        emit_pending();
        os_ << "T " << ns_acc_ / 1000000ull << '\n';
        ns_acc_ %= 1000000ull;
    }
}

void LcdTraceWriter::command(uint8_t c) {
    emit_time();
    if (kind_ != 'C') { emit_pending(); kind_ = 'C'; }
    bytes_.push_back(c);
}

void LcdTraceWriter::data(uint8_t d) {
    emit_time();
    if (kind_ != 'D') { emit_pending(); kind_ = 'D'; }
    bytes_.push_back(d);
}

void LcdTraceWriter::flush() { emit_pending(); emit_time(); kind_ = 0; }

// ----------------------------------------------------------------- port ---

namespace {
inline bool a0(uint32_t off) { return (off >> 1) & 1; }   // A0 = MA[1]
}

uint32_t Rs7000LcdPort::read(uint32_t offset, unsigned size) {
    if (size == 1) return lcd_.read8(offset);
    if (size == 2) return lcd_.read16(offset);
    // Not reachable through Sh3Bus (width 2); two halfword cycles if a caller insists.
    return (lcd_.read16(offset) << 16) | lcd_.read16(offset + 2);
}

void Rs7000LcdPort::write(uint32_t offset, unsigned size, uint32_t value) {
    if (size == 4) {
        write(offset, 2, value >> 16);
        write(offset + 2, 2, value & 0xFFFF);
        return;
    }
    // Only the low byte lane is wired: odd byte address for 8-bit accesses,
    // low half of the halfword for 16-bit ones.
    if (size == 1 && !(offset & 1)) return;
    const uint8_t v = uint8_t(value);
    if (trace_) {
        if (a0(offset)) trace_->command(v); else trace_->data(v);
    }
    if (size == 1) lcd_.write8(offset, v); else lcd_.write16(offset, uint16_t(value));
}

void Rs7000LcdPort::advance_ns(uint64_t ns) {
    lcd_.tick(ns);
    if (trace_) trace_->advance_ns(ns);
}

void Rs7000LcdPort::advance_cycles(uint64_t cycles) {
    ns_frac_ += double(cycles) * 1e9 / cpu_hz_;
    const uint64_t whole = uint64_t(ns_frac_);
    ns_frac_ -= double(whole);
    if (whole) advance_ns(whole);
}

void Rs7000LcdPort::record_trace(std::ostream* os) {
    if (trace_) trace_->flush();
    trace_.reset(os ? new LcdTraceWriter(*os) : nullptr);
}

}  // namespace rs7000lcd
