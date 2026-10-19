#include "rs7000lcd/flash.hpp"

#include <algorithm>

namespace rs7000lcd {

Flash::Flash(size_t bytes) : mem_(bytes, 0xFF) {}

void Flash::load(const std::vector<uint8_t>& image) {
    std::fill(mem_.begin(), mem_.end(), 0xFF);
    std::copy(image.begin(), image.begin() + std::min(image.size(), mem_.size()), mem_.begin());
    state_ = State::Read; seq_ = 0; erase_seq_ = false; busy_left_ = 0;
    generation_ = 0;
    stats_ = Stats{};
}

// 16K + 8K + 8K + 32K + 31 x 64K (bottom boot)
unsigned Flash::sector_of(uint32_t off, uint32_t* start, uint32_t* len) {
    uint32_t s, l; unsigned n;
    if (off < 0x4000) { s = 0; l = 0x4000; n = 0; }
    else if (off < 0x6000) { s = 0x4000; l = 0x2000; n = 1; }
    else if (off < 0x8000) { s = 0x6000; l = 0x2000; n = 2; }
    else if (off < 0x10000) { s = 0x8000; l = 0x8000; n = 3; }
    else { s = off & ~0xFFFFu; l = 0x10000; n = 4 + ((off - 0x10000) >> 16); }
    if (start) *start = s;
    if (len) *len = l;
    return n;
}

uint32_t Flash::busy_status(unsigned size, uint32_t off) {
    toggle_ = !toggle_;
    uint8_t st = 0;
    if (erase_busy_) st = 0x08;                                   // DQ7 = 0 while erasing, DQ3 = 1 (erase timer expired)
    else st = uint8_t(~prog_data_ & 0x80);                        // DQ7 = complement of the data being programmed
    if (toggle_) st |= 0x40;                                      // DQ6 toggles on every read
    if (--busy_left_ == 0) state_ = State::Read;                  // the operation completes after this read
    if (size == 1) return (off & 1) ? st : 0;                     // low byte is the odd address on this big-endian bus
    return st;
}

uint32_t Flash::read(uint32_t off, unsigned size) {
    off %= uint32_t(mem_.size());
    if (state_ == State::Program || state_ == State::Erase) return busy_status(size, off);
    if (state_ == State::Autoselect) {
        uint16_t w = 0;
        switch ((off >> 1) & 3) { case 0: w = mfr_; break; case 1: w = dev_; break; default: w = 0; break; }
        if (size == 1) return (off & 1) ? (w & 0xFF) : (w >> 8);
        return w;
    }
    if (size == 1) return mem_[off];
    return word_at(off);
}

void Flash::start_program(uint32_t off, unsigned size, uint32_t v) {
    uint16_t old = word_at(off), nw;
    if (size == 1) {                                              // one lane: the other half is not driven, nothing changes there
        nw = (off & 1) ? uint16_t((old & 0xFF00) | ((old & 0xFF) & (v & 0xFF))) : uint16_t(((old >> 8) & v & 0xFF) << 8 | (old & 0xFF));
    } else {
        nw = uint16_t(old & v);
    }
    if (nw != old) {
        mem_[off & ~1u] = uint8_t(nw >> 8); mem_[(off & ~1u) + 1] = uint8_t(nw);
        ++generation_;
    }
    prog_data_ = uint16_t(size == 1 ? ((off & 1) ? (v & 0xFF) : (v << 8)) : v);
    erase_busy_ = false;
    busy_left_ = std::max(1u, busy_reads_program);
    state_ = State::Program;
    ++stats_.programs;
}

void Flash::start_erase(uint32_t off, uint32_t len, bool chip) {
    bool changed = false;
    for (uint32_t i = off; i < off + len && i < mem_.size(); ++i)
        if (mem_[i] != 0xFF) { mem_[i] = 0xFF; changed = true; }
    if (changed) ++generation_;
    erase_busy_ = true;
    busy_left_ = std::max(1u, busy_reads_erase * (chip ? 8u : 1u));
    state_ = State::Erase;
    ++(chip ? stats_.chip_erases : stats_.sector_erases);
}

void Flash::command_cycle(uint32_t off, uint16_t data) {
    const uint32_t wa = (off >> 1) & 0x7FF;                       // the unlock addresses decode the low 11 word-address bits
    auto bad = [&] { seq_ = 0; erase_seq_ = false; ++stats_.bad_sequences; };
    if ((data & 0xFF) == 0xF0 && seq_ != 1 && seq_ != 4) {        // reset, any time between cycles
        state_ = State::Read; seq_ = 0; erase_seq_ = false; return;
    }
    switch (seq_) {
    case 0: case 3:
        if ((data & 0xFF) == 0xAA && wa == 0x555) ++seq_; else bad();
        break;
    case 1: case 4:
        if ((data & 0xFF) == 0x55 && wa == 0x2AA) ++seq_; else bad();
        break;
    case 2:
        if (wa != 0x555) { bad(); break; }
        switch (data & 0xFF) {
        case 0x90: state_ = State::Autoselect; seq_ = 0; break;
        case 0xA0: state_ = State::ProgramData; seq_ = 0; break;
        case 0x80: erase_seq_ = true; seq_ = 3; break;
        default: bad();
        }
        break;
    case 5: {                                                      // third cycle of the erase sequence
        const bool ok_chip = (data & 0xFF) == 0x10 && wa == 0x555;
        const bool ok_sec = (data & 0xFF) == 0x30;
        seq_ = 0; erase_seq_ = false;
        if (ok_chip) start_erase(0, uint32_t(mem_.size()), true);
        else if (ok_sec) { uint32_t s, l; sector_of(off, &s, &l); start_erase(s, l, false); }
        else ++stats_.bad_sequences;
        break;
    }
    default: bad();
    }
}

void Flash::write(uint32_t off, unsigned size, uint32_t v) {
    off %= uint32_t(mem_.size());
    if (state_ == State::Program || state_ == State::Erase) { ++stats_.writes_while_busy; return; }   // ignored while busy
    if (state_ == State::ProgramData) { start_program(off, size, v); return; }
    // byte accesses on the 16-bit bus: the command byte can arrive in either lane
    const uint16_t data = size == 1 ? uint16_t(v & 0xFF) : uint16_t(v);
    command_cycle(off, data);
}

}  // namespace rs7000lcd
