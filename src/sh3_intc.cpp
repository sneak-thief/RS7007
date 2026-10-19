#include "rs7000lcd/sh3_intc.hpp"

#include <cstddef>

namespace rs7000lcd {

namespace {
struct Info { const char* name; uint16_t code; uint32_t ipr_key; uint8_t shift; };

constexpr uint32_t IPRA = 0xFFFFFEE2, IPRB = 0xFFFFFEE4, IPRC = 0xA4000016, IPRD = 0xA4000018, IPRE = 0xA400001A;

// Order = default priority among equal levels (earlier wins).
constexpr Info kInfo[] = {
    {"TUNI0", 0x400, IPRA, 12}, {"TUNI1", 0x420, IPRA, 8}, {"TUNI2", 0x440, IPRA, 4}, {"TICPI2", 0x460, IPRA, 4},
    {"ATI", 0x480, IPRA, 0}, {"PRI", 0x4A0, IPRA, 0}, {"CUI", 0x4C0, IPRA, 0},
    {"ERI", 0x4E0, IPRB, 4}, {"RXI", 0x500, IPRB, 4}, {"TXI", 0x520, IPRB, 4}, {"TEI", 0x540, IPRB, 4},
    {"ITI", 0x560, IPRB, 12},
    {"RCMI", 0x580, IPRB, 8}, {"ROVI", 0x5A0, IPRB, 8},
    {"IRQ0", 0x600, IPRC, 0}, {"IRQ1", 0x620, IPRC, 4}, {"IRQ2", 0x640, IPRC, 8}, {"IRQ3", 0x660, IPRC, 12},
    {"IRQ4", 0x680, IPRD, 0}, {"IRQ5", 0x6A0, IPRD, 4},
    {"PINT0-7", 0x700, IPRD, 12}, {"PINT8-15", 0x720, IPRD, 8},
    {"DEI0", 0x800, IPRE, 12}, {"DEI1", 0x820, IPRE, 12}, {"DEI2", 0x840, IPRE, 12}, {"DEI3", 0x860, IPRE, 12},
    {"SCIFA_ERI", 0x880, IPRE, 4}, {"SCIFA_RXI", 0x8A0, IPRE, 4}, {"SCIFA_BRI", 0x8C0, IPRE, 4}, {"SCIFA_TXI", 0x8E0, IPRE, 4},
    {"SCIFB_ERI", 0x900, IPRE, 8}, {"SCIFB_RXI", 0x920, IPRE, 8}, {"SCIFB_BRI", 0x940, IPRE, 8}, {"SCIFB_TXI", 0x960, IPRE, 8},
    {"ADI", 0x980, IPRE, 0},
};
static_assert(sizeof(kInfo) / sizeof(kInfo[0]) == std::size_t(IntSrc::Count), "source table size");

constexpr uint32_t kOnchipBase = 0xA4000000;
}  // namespace

Sh3Intc::Sh3Intc() { reset(); }

void Sh3Intc::reset() {
    for (auto& a : asserted_) a = false;
    count_ = 0; irl_ = 0; nmi_pending_ = false;
    for (auto& b : regs_) b = 0;
    for (auto& b : fregs_) b = 0;
    ++gen_;
}

void Sh3Intc::set_line(IntSrc s, bool a) {
    bool& cur = asserted_[int(s)];
    if (cur == a) return;
    cur = a;
    count_ += a ? 1 : -1;
    ++gen_;
}

uint32_t Sh3Intc::event_code(IntSrc s) { return kInfo[int(s)].code; }
const char* Sh3Intc::name(IntSrc s) { return kInfo[int(s)].name; }

unsigned Sh3Intc::priority(IntSrc s) const {
    const Info& i = kInfo[int(s)];
    const uint32_t hi = read(i.ipr_key, 2);
    return (hi >> i.shift) & 0xF;
}

bool Sh3Intc::poll(unsigned imask, uint32_t* code, bool* is_nmi) {
    if (is_nmi) *is_nmi = false;
    if (nmi_pending_) { *code = 0x1C0; if (is_nmi) *is_nmi = true; return true; }
    if (cache_gen_ == gen_ && cache_imask_ == imask) {
        if (cache_found_) *code = cache_code_;
        return cache_found_;
    }
    unsigned best_level = 0;
    uint32_t best_code = 0;
    bool found = false;
    // IRL: priority equals its level, and it beats on-chip sources of the same level.
    if (irl_ && irl_ > imask) { best_level = irl_; best_code = 0x200 + (15 - irl_) * 0x20; found = true; }
    if (count_) {
        for (int i = 0; i < kSources; ++i) {
            if (!asserted_[i]) continue;
            const unsigned p = priority(IntSrc(i));
            if (p == 0 || p <= imask) continue;
            if (!found || p > best_level) { best_level = p; best_code = kInfo[i].code; found = true; }
        }
    }
    if (found) *code = best_code;
    cache_gen_ = gen_; cache_imask_ = imask; cache_found_ = found; cache_code_ = best_code;
    return found;
}

void Sh3Intc::acknowledge(uint32_t code) {
    if (code == 0x1C0) { nmi_pending_ = false; ++gen_; }
}

// ---- registers -----------------------------------------------------------

bool Sh3Intc::handles(uint32_t k) {
    if (k >= 0xFFFFFEE0 && k < 0xFFFFFEE6) return true;                 // ICR0, IPRA, IPRB
    if (k >= kOnchipBase + 0x04 && k < kOnchipBase + 0x1C) return true; // IRR0-2, ICR1/2, PINTER, IPRC-E
    return false;
}

uint8_t& Sh3Intc::byte(uint32_t k) {
    return k >= 0xFFFF0000 ? fregs_[k & 0xF] : regs_[k & 0x3F];
}
uint8_t Sh3Intc::byte_const(uint32_t k) const {
    // IRR1 (0xA4000006), bits 3..0 = DEI3..DEI0 request flags [I]: the one thing known is that the RS7000 boot loader
    // starts DMAC channel 0 with its interrupt enable set and then polls bit 0 of this byte until the transfer is done.
    if (k == kOnchipBase + 0x06)
        return uint8_t(regs_[0x06] | (asserted_[int(IntSrc::DEI0)] ? 1 : 0) | (asserted_[int(IntSrc::DEI1)] ? 2 : 0) |
                       (asserted_[int(IntSrc::DEI2)] ? 4 : 0) | (asserted_[int(IntSrc::DEI3)] ? 8 : 0));
    return k >= 0xFFFF0000 ? fregs_[k & 0xF] : regs_[k & 0x3F];
}

uint32_t Sh3Intc::read(uint32_t key, unsigned size) const {
    uint32_t v = 0;
    for (unsigned i = 0; i < size; ++i) v = (v << 8) | byte_const(key + i);
    return v;
}

void Sh3Intc::write(uint32_t key, unsigned size, uint32_t v) {
    for (unsigned i = 0; i < size; ++i) byte(key + i) = uint8_t(v >> (8 * (size - 1 - i)));
    ++gen_;
}

}  // namespace rs7000lcd
