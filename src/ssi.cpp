#include "rs7000swp/ssi.hpp"

#include <cstdlib>

namespace rs7000swp {

uint16_t Ssi::status() const {
    uint16_t s = 0xFFFF;
    if (cmd_ & 0x0100) s &= uint16_t(~0x2200);    // write session: neither FIFO full (finished bits stay set)
    if (cmd_ & 0x1000) s &= uint16_t(~0x0011);    // read session: data waiting on both streams
    return s;
}

uint32_t Ssi::read(uint32_t off, unsigned size) {
    Swp30Port::Hold hold(swp_);                      // record_frame() runs on the tone generator's render thread
    const uint32_t r = off & 0x7FE;
    uint32_t v = 0xFFFF;
    if (r == 0x7FE) v = status();
    else if (rec_latched_ && (r == 0x33C || r == 0x33E || r == 0x37C || r == 0x37E)) {   // current record address
        const uint32_t a = r < 0x37C ? rec_a0_ + rec_pos_a_ : rec_b0_ + rec_pos_b_;
        v = (r & 2) ? (a & 0xFFFF) : (a >> 16);
    }
    else if (r >= 0x3E0 && r <= 0x3E4) {                // peak since the last read: left, right, mono
        const int i = (r - 0x3E0) >> 1;
        v = uint16_t(peak_[i]);
        peak_[i] = 0;
    }
    else if ((cmd_ & 0x1000) && (r == 0x63C || r == 0x63E)) {
        uint32_t& a = r == 0x63C ? ra_ : rb_;
        v = swp_.wave_read16(kDramHalf + (a++ & 0x1FFFFFF));
        ++stats_.words_read;
    }
    if (size == 1) return (off & 1) ? (v & 0xFF) : (v >> 8);
    return size == 4 ? 0xFFFFFFFFu : v;
}

void Ssi::write(uint32_t off, unsigned size, uint32_t val) {
    Swp30Port::Hold hold(swp_);
    const uint32_t r = off & 0x7FE;
    if (size != 2) return;
    const uint16_t v = uint16_t(val);
    static const bool wlog = std::getenv("SSI_WLOG") != nullptr;   // debugging: every register write but the data ports
    if (wlog && r != 0x61C && r != 0x61E) std::printf("  ssi w %03X = %04X\n", r, v);
    reg_[r >> 1] = v;
    if (r == 0x206) { command(v); return; }
    if ((cmd_ & 0x0100) && (r == 0x61C || r == 0x61E)) {
        uint32_t& a = r == 0x61C ? wa_ : wb_;
        if (!drop_writes) swp_.wave_write16(kDramHalf + (a & 0x1FFFFFF), v);
        ++a;
        ++stats_.words_written;
    }
}

void Ssi::record_frame(int16_t l, int16_t r) {
    const int16_t m = int16_t((int32_t(l) + r) / 2);
    const int16_t in[3] = {l, r, m};
    for (int i = 0; i < 3; ++i) if (std::abs(int(in[i])) > std::abs(int(peak_[i]))) peak_[i] = in[i];
    if (!rec_on_) return;
    ++rec_stats_.frames;
    auto put = [&](uint32_t base, uint32_t len, uint32_t& pos, int16_t v) {
        if (!len || pos >= len) return;                 // stopped at the end (one-shot)
        if (!drop_writes) swp_.wave_write16(kDramHalf + ((base + pos) & 0x1FFFFFF), uint16_t(v));
        if (++pos >= len && rec_loop_) pos = 0;
    };
    if (rec_streams_ & 1) put(rec_a0_, rec_len_a_, rec_pos_a_, rec_streams_ == 1 ? m : l);
    if (rec_streams_ & 2) put(rec_b0_, rec_len_b_, rec_pos_b_, r);
}

void Ssi::command(uint16_t v) {
    const bool run = (v & 0x0001) != 0;
    if (run && !(cmd_ & 0x0001)) {                     // start: latch the streams
        rec_a0_ = pair(0x33C) & 0x1FFFFFF; rec_len_a_ = 2 * (pair(0x35C) & 0xFFFFFF);
        rec_b0_ = pair(0x37C) & 0x1FFFFFF; rec_len_b_ = 2 * (pair(0x39C) & 0xFFFFFF);
        rec_pos_a_ = rec_pos_b_ = 0;
        rec_latched_ = true;
        const uint16_t mode = reg_[0x204 >> 1] & 3;      // OS 0x8C185D34: bit 1 = stereo (A + B), bit 0 = B only
        rec_streams_ = (mode & 2) ? 3 : (mode & 1) ? 2 : 1;
        ++rec_stats_.sessions;
        if (trace > 0) { --trace; std::printf("  ssi: record start, A at %08X x %u words, B at %08X x %u words, streams %u%s\n", rec_a0_, rec_len_a_ / 2, rec_b0_, rec_len_b_ / 2, rec_streams_, (v & 2) ? ", loop" : ""); }
    }
    if (!run && (cmd_ & 0x0001) && trace > 0) { --trace; std::printf("  ssi: record stop, A at %08X + %u, B at %08X + %u samples\n", rec_a0_, rec_pos_a_, rec_b0_, rec_pos_b_); }
    rec_on_ = run;
    rec_loop_ = (v & 0x0002) != 0;
    cmd_ = v;
    if (v & 0x0100) {
        wa_ = pair(0x23C); wb_ = pair(0x27C);
        ++stats_.write_sessions;
        if (trace > 0) { --trace; std::printf("  ssi: write session, A at %08X x %u words, B at %08X x %u words (mode bits %04X)\n", wa_, pair(0x25C), wb_, pair(0x29C), reg_[0x204 >> 1]); }
    }
    if (v & 0x1000) {
        ra_ = pair(0x2BC); rb_ = pair(0x2FC);
        ++stats_.read_sessions;
        if (trace > 0) { --trace; std::printf("  ssi: read session, A at %08X x %u words, B at %08X x %u words (mode bits %04X)\n", ra_, pair(0x2DC), rb_, pair(0x31C), reg_[0x204 >> 1]); }
    }
}

}  // namespace rs7000swp
