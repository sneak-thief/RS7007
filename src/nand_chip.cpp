#include "rs7000sm/nand_chip.hpp"
#include "rs7000lcd/state_io.hpp"

#include <algorithm>
#include <cstring>

namespace rs7000sm {

void NandChip::reset_state() {
    mode_ = Mode::Idle;
    area_ = 0;
    addr_n_ = 0;
    fail_ = false;
}

uint32_t NandChip::page_from_addr(int first) const {
    uint32_t p = 0;
    for (int i = first, s = 0; i < img_->geometry().addr_cycles; ++i, s += 8) p |= uint32_t(addr_[i]) << s;
    return p;
}

void NandChip::data_write(uint8_t v) {
    if (sync_) sync_();
    if (!img_ || (ctrl_ & 0x02)) return;          // no card, or /CE high
    if (ctrl_ & 0x08) command(v);
    else if (ctrl_ & 0x04) address(v);
    else if (mode_ == Mode::ProgData && pos_ < buf_.size()) buf_[pos_++] = v;
}

uint8_t NandChip::data_read() {
    if (sync_) sync_();
    if (!img_ || (ctrl_ & 0x02)) return 0xFF;
    const Geometry& g = img_->geometry();
    switch (mode_) {
    case Mode::Status:
        return uint8_t((fail_ ? 0x01 : 0) | (busy() ? 0x00 : 0x40) | (wp_ ? 0x00 : 0x80));
    case Mode::ReadId:
        if (id_pos_ == 0) { ++id_pos_; if (trace_) trace_("rdid", g.maker); return g.maker; }
        if (id_pos_ == 1) { ++id_pos_; if (trace_) trace_("rdid", g.device); return g.device; }
        return 0xFF;
    case Mode::ReadData: {
        const uint32_t end = g.page + g.spare;
        if (page_ >= g.pages() || pos_ >= end) return 0xFF;
        const uint8_t b = img_->page_raw(page_)[pos_++];
        if (trace_) trace_("rd", b);
        return b;
    }
    default:
        return 0xFF;
    }
}

void NandChip::command(uint8_t c) {
    if (trace_) trace_("cmd", c);
    const Geometry& g = img_->geometry();
    addr_n_ = 0;
    switch (c) {
    case 0xFF:
        ++stats_.resets;
        reset_state();
        busy_ns_ = timing_.reset;
        break;
    case 0x90:
        mode_ = Mode::ReadId; id_pos_ = 0; ++stats_.id_reads;
        break;
    case 0x00: area_ = 0; mode_ = Mode::ReadAddr; break;
    case 0x01: area_ = g.page == 512 ? 1 : 0; mode_ = Mode::ReadAddr; break;
    case 0x50: area_ = 2; mode_ = Mode::ReadAddr; break;
    case 0x80: mode_ = Mode::ProgAddr; break;
    case 0x10:
        if (mode_ == Mode::ProgData) commit_program();
        else ++stats_.bad_commands;
        break;
    case 0x60: mode_ = Mode::EraseAddr; break;
    case 0xD0:
        if (mode_ == Mode::EraseAddr) commit_erase();
        else ++stats_.bad_commands;
        break;
    case 0x70: mode_ = Mode::Status; break;
    default:
        ++stats_.bad_commands;
        break;
    }
}

void NandChip::address(uint8_t a) {
    if (trace_) trace_("addr", a);
    const Geometry& g = img_->geometry();
    if (mode_ == Mode::ReadId) return;
    const int need = mode_ == Mode::EraseAddr ? g.addr_cycles - 1 : g.addr_cycles;
    if (addr_n_ < 4) addr_[addr_n_++] = a;
    if (addr_n_ < need) return;
    if (mode_ == Mode::ReadAddr) {
        page_ = page_from_addr(1);
        pos_ = (area_ == 2 ? g.page : area_ == 1 ? 256 : 0) + addr_[0];
        if (area_ == 2) pos_ = g.page + (addr_[0] & (g.spare - 1));
        load_read_page();
    } else if (mode_ == Mode::ProgAddr) {
        page_ = page_from_addr(1);
        pos_ = (area_ == 2 ? g.page : area_ == 1 ? 256 : 0) + addr_[0];
        if (area_ == 2) pos_ = g.page + (addr_[0] & (g.spare - 1));
        buf_.assign(g.page + g.spare, 0xFF);
        mode_ = Mode::ProgData;
    } else if (mode_ == Mode::EraseAddr) {
        // erase address is the page address only (no column cycle)
        page_ = 0;
        for (int i = 0, s = 0; i < addr_n_; ++i, s += 8) page_ |= uint32_t(addr_[i]) << s;
    }
}

void NandChip::load_read_page() {
    ++stats_.page_reads;
    busy_ns_ = timing_.read;
    mode_ = Mode::ReadData;
}

void NandChip::commit_program() {
    const Geometry& g = img_->geometry();
    fail_ = false;
    busy_ns_ = timing_.program;
    if (wp_ || page_ >= g.pages()) { fail_ = true; ++stats_.rejected; mode_ = Mode::Status; area_ = 0; return; }
    uint8_t* dst = img_->page_raw(page_);
    for (uint32_t i = 0; i < g.page + g.spare; ++i) dst[i] &= buf_[i];      // programming only clears bits
    ++stats_.programs;
    dirty_ = true;
    last_change_ns_ = now_ns_;

    // Compare the ECC the OS wrote with what the model computes for the same data (diagnostic only).
    if (g.page == 512 && g.spare == 16) {
        const uint8_t* sp = &buf_[g.page];
        bool wrote_ecc = false;
        for (int i = SP_ECC1; i < SP_ECC1 + 3; ++i) wrote_ecc |= sp[i] != 0xFF;
        if (wrote_ecc) {
            uint8_t e1[3], e2[3];
            ecc256(buf_.data(), e1);
            ecc256(buf_.data() + 256, e2);
            (std::memcmp(e1, sp + SP_ECC1, 3) == 0 && std::memcmp(e2, sp + SP_ECC2, 3) == 0 ? stats_.ecc_match : stats_.ecc_mismatch)++;
        }
    }
    mode_ = Mode::Status;
    area_ = 0;
}

void NandChip::commit_erase() {
    const Geometry& g = img_->geometry();
    fail_ = false;
    busy_ns_ = timing_.erase;
    const uint32_t block = page_ / g.ppb;
    if (wp_ || block >= g.blocks) { fail_ = true; ++stats_.rejected; mode_ = Mode::Status; return; }
    img_->erase_block(block);
    ++stats_.erases;
    dirty_ = true;
    last_change_ns_ = now_ns_;
    mode_ = Mode::Status;
}

// The card's contents are not here (Machine keeps the card image): the chip's command state and its clock.
void NandChip::state(rs7000lcd::StateIO& s) {
    s.tag("nand");
    bool present = img_ != nullptr;
    s.v(present);
    s.v(wp_); s.v(dirty_); s.v(ctrl_); s.v(mode_); s.v(area_); s.v(addr_); s.v(addr_n_); s.v(page_); s.v(pos_); s.v(id_pos_);
    s.vec(buf_, 4096); s.v(fail_); s.v(busy_ns_); s.v(now_ns_); s.v(last_change_ns_);
}

}  // namespace rs7000sm
