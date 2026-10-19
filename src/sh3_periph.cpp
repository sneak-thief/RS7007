#include "rs7000lcd/sh3_periph.hpp"

#include <algorithm>
#include <ctime>
#include <limits>
#include "rs7000lcd/portable_time.hpp"

namespace rs7000lcd {

namespace {
constexpr uint64_t kNever = std::numeric_limits<uint64_t>::max();
inline uint64_t min_ev(uint64_t a, uint64_t b) { return a < b ? a : b; }
int bcd(int v) { return ((v / 10) << 4) | (v % 10); }
int unbcd(int v) { return ((v >> 4) & 15) * 10 + (v & 15); }
}  // namespace

// ================================================================================================ RegBus
void RegBus::add(uint32_t base, unsigned width, std::function<uint32_t()> rd, std::function<void(uint32_t)> wr) {
    regs_[base] = RegIO{width, std::move(rd), std::move(wr)};
}

void RegBus::add_window(uint32_t base, uint32_t size, std::function<uint32_t(uint32_t, unsigned)> rd,
                        std::function<void(uint32_t, unsigned, uint32_t)> wr) {
    windows_.push_back(Window{base, size, std::move(rd), std::move(wr)});
}

uint32_t* RegBus::add_plain(uint32_t base, unsigned width, uint32_t reset, uint32_t wmask) {
    store_.push_back(reset);
    uint32_t* p = &store_.back();
    add(base, width, [p] { return *p; }, [p, wmask](uint32_t v) { *p = v & wmask; });
    return p;
}

const RegIO* RegBus::find(uint32_t a, uint32_t* base) const {
    auto it = regs_.upper_bound(a);
    if (it == regs_.begin()) return nullptr;
    --it;
    if (a - it->first >= it->second.width) return nullptr;
    *base = it->first;
    return &it->second;
}

bool RegBus::handles(uint32_t key) const { uint32_t b; return window(key) || find(key, &b) != nullptr; }

uint32_t RegBus::read(uint32_t key, unsigned size) {
    if (const Window* w = window(key)) return w->rd(key - w->base, size);
    uint32_t out = 0;
    for (unsigned i = 0; i < size;) {
        const uint32_t a = key + i;
        uint32_t base = 0;
        if (const RegIO* r = find(a, &base)) {
            const unsigned off = a - base;
            const unsigned n = std::min(size - i, r->width - off);
            const uint32_t v = r->rd();
            for (unsigned k = 0; k < n; ++k) out = (out << 8) | ((v >> (8 * (r->width - 1 - off - k))) & 0xFF);
            i += n;
        } else {
            auto it = loose_.find(a);
            out = (out << 8) | (it == loose_.end() ? 0 : it->second);
            ++unmapped_reads;
            ++i;
        }
    }
    return out;
}

void RegBus::write(uint32_t key, unsigned size, uint32_t value) {
    if (const Window* w = window(key)) { w->wr(key - w->base, size, value); return; }
    for (unsigned i = 0; i < size;) {
        const uint32_t a = key + i;
        uint32_t base = 0;
        if (const RegIO* r = find(a, &base)) {
            const unsigned off = a - base;
            const unsigned n = std::min(size - i, r->width - off);
            uint32_t v = (off == 0 && n == r->width) ? 0 : r->rd();
            for (unsigned k = 0; k < n; ++k) {
                const unsigned sh = 8 * (r->width - 1 - off - k);
                const uint32_t b = (value >> (8 * (size - 1 - i - k))) & 0xFF;
                v = (v & ~(0xFFu << sh)) | (b << sh);
            }
            r->wr(v);
            i += n;
        } else {
            loose_[a] = uint8_t(value >> (8 * (size - 1 - i)));
            ++unmapped_writes;
            ++i;
        }
    }
}

// ================================================================================================ TMU
uint64_t Tmu::divisor(int ch) const {
    static const unsigned pclk[5] = {4, 16, 64, 256, 1024};
    const unsigned tpsc = c_[ch].tcr & 7;
    if (tpsc < 5) return pclk[tpsc] * e_->insn_per_pclk();
    if (tpsc == 5) return 1000000000ull / 16384 / e_->ns_per_insn;          // RTC output clock, 16384 Hz [I]
    return 0;                                                               // external clock: nothing arrives
}

void Tmu::sync(int ch) {
    Ch& c = c_[ch];
    const uint64_t now = e_->insn();
    const uint64_t d = divisor(ch);
    if (!running(ch) || d == 0) { c.base = now; return; }
    const uint64_t ticks = (now - c.base) / d;
    if (!ticks) return;
    c.base += ticks * d;
    if (ticks <= c.tcnt) { c.tcnt -= uint32_t(ticks); return; }
    const uint64_t rest = ticks - (uint64_t(c.tcnt) + 1);                   // ticks after the underflow tick
    const uint64_t period = uint64_t(c.tcor) + 1;
    c.tcnt = uint32_t(c.tcor - rest % period);
    c.unf = true;
    underflows[ch] += 1 + rest / period;
    update_irq(ch);
}

void Tmu::update_irq(int ch) {
    const bool level = c_[ch].unf && (c_[ch].tcr & 0x20);
    if (level == c_[ch].line) return;
    c_[ch].line = level;
    e_->set_irq(ch == 0 ? IntSrc::TUNI0 : ch == 1 ? IntSrc::TUNI1 : IntSrc::TUNI2, level);
}

uint32_t Tmu::tcnt(int ch) { sync(ch); return c_[ch].tcnt; }

void Tmu::write_tcr(int ch, uint32_t v) {
    sync(ch);
    Ch& c = c_[ch];
    const uint16_t keep = ch == 2 ? 0x00FF : 0x003F;
    if (!(v & 0x100)) c.unf = false;                                        // UNF: only 0 can be written
    c.tcr = uint16_t(v) & keep;
    c.base = e_->insn();
    update_irq(ch);
}

void Tmu::write_tcnt(int ch, uint32_t v) {
    sync(ch);
    c_[ch].tcnt = v;
    c_[ch].base = e_->insn();
}

void Tmu::write_tstr(uint32_t v) {
    for (int ch = 0; ch < 3; ++ch) sync(ch);
    const uint64_t now = e_->insn();
    for (int ch = 0; ch < 3; ++ch)
        if (((v >> ch) & 1) && !running(ch)) c_[ch].base = now;
    tstr_ = uint8_t(v & 7);
}

void Tmu::map(RegBus& b) {
    b.add(0xFFFFFE90, 1, [this] { return uint32_t(tocr_); }, [this](uint32_t v) { tocr_ = uint8_t(v & 1); });
    b.add(0xFFFFFE92, 1, [this] { for (int i = 0; i < 3; ++i) sync(i); return uint32_t(tstr_); }, [this](uint32_t v) { write_tstr(v); });
    for (int ch = 0; ch < 3; ++ch) {
        const uint32_t cor = 0xFFFFFE94 + 12 * ch;                          // ch1 FEA0, ch2 FEAC
        b.add(cor, 4, [this, ch] { return c_[ch].tcor; }, [this, ch](uint32_t v) { sync(ch); c_[ch].tcor = v; });
        b.add(cor + 4, 4, [this, ch] { return tcnt(ch); }, [this, ch](uint32_t v) { write_tcnt(ch, v); });
        b.add(cor + 8, 2, [this, ch] { sync(ch); return uint32_t(c_[ch].tcr | (c_[ch].unf ? 0x100 : 0)); }, [this, ch](uint32_t v) { write_tcr(ch, v); });
    }
    b.add(0xFFFFFEB8, 4, [this] { return tcpr2_; }, [this](uint32_t v) { tcpr2_ = v; });
}

void Tmu::advance() { for (int ch = 0; ch < 3; ++ch) { sync(ch); update_irq(ch); } }

uint64_t Tmu::next_event() {
    uint64_t t = kNever;
    for (int ch = 0; ch < 3; ++ch) {
        sync(ch);
        const uint64_t d = divisor(ch);
        if (running(ch) && d && (c_[ch].tcr & 0x20) && !c_[ch].unf) t = min_ev(t, c_[ch].base + (uint64_t(c_[ch].tcnt) + 1) * d);
    }
    return t;
}

// ================================================================================================ WDT
uint64_t Wdt::divisor() const {
    static const unsigned div[8] = {32, 64, 128, 256, 512, 1024, 2048, 4096};   // [I]
    return div[csr_ & 7] * e_->insn_per_pclk();
}

void Wdt::sync() {
    const uint64_t now = e_->insn();
    if (!(csr_ & 0x20)) { base_ = now; return; }
    const uint64_t d = divisor();
    const uint64_t ticks = (now - base_) / d;
    if (!ticks) return;
    base_ += ticks * d;
    const uint64_t total = uint64_t(cnt_) + ticks;
    cnt_ = uint8_t(total & 0xFF);
    if (total >= 256) {
        overflows += total >> 8;
        csr_ |= 0x80;
        if (csr_ & 0x40) { watchdog_resets += total >> 8; if (on_reset) on_reset(); }
        update_irq();
    }
}

void Wdt::update_irq() {
    const bool level = (csr_ & 0x80) && !(csr_ & 0x40);
    if (level == line_) return;
    line_ = level;
    e_->set_irq(IntSrc::ITI, level);
}

void Wdt::map(RegBus& b) {
    b.add(0xFFFFFF84, 2, [this] { sync(); return uint32_t(cnt_) << 8; },
          [this](uint32_t v) { if ((v >> 8) != 0x5A) { ++bad_keys; return; } sync(); cnt_ = uint8_t(v); base_ = e_->insn(); });
    b.add(0xFFFFFF86, 2, [this] { sync(); return uint32_t(csr_) << 8; },
          [this](uint32_t v) {
              if ((v >> 8) != 0xA5) { ++bad_keys; return; }
              sync();
              const uint8_t old = csr_;
              csr_ = uint8_t((v & 0x67) | ((old & 0x80) & (v & 0x80)));         // OVF can only be cleared
              if ((csr_ & 0x20) && !(old & 0x20)) base_ = e_->insn();
              update_irq();
          });
}

void Wdt::advance() { sync(); update_irq(); }

uint64_t Wdt::next_event() {
    sync();
    if (!(csr_ & 0x20)) return kNever;
    return base_ + (256 - uint64_t(cnt_)) * divisor();
}

// ================================================================================================ RTC
int Rtc::days_in_month(int yr, int mon) {
    static const int d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return mon == 2 && yr % 4 == 0 ? 29 : d[(mon - 1) % 12];
}

int Rtc::weekday(int year, int mon, int day) {                              // 0 = Sunday
    static const int t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (mon < 3) --year;
    return (year + year / 4 - year / 100 + year / 400 + t[mon - 1] + day) % 7;
}

uint64_t Rtc::unit_insns() const { return 1000000000ull / 256 / e_->ns_per_insn; }

void Rtc::set_time(int year, int mon, int day, int hour, int min, int sec) {
    yr_ = year % 100; mon_ = mon; day_ = day; hr_ = hour; min_ = min; sec_ = sec;
    wk_ = weekday(year, mon, day);
    frac_ = 0;
    base_ = e_->insn();
}

void Rtc::set_from_host() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    set_time(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
}

void Rtc::tick_seconds(uint64_t n) {
    for (uint64_t i = 0; i < n; ++i) {
        if (++sec_ < 60) { rcr1_ |= 0x80; check_alarm(); continue; }
        sec_ = 0;
        if (++min_ >= 60) {
            min_ = 0;
            if (++hr_ >= 24) {
                hr_ = 0;
                wk_ = (wk_ + 1) % 7;
                if (++day_ > days_in_month(yr_, mon_)) {
                    day_ = 1;
                    if (++mon_ > 12) { mon_ = 1; yr_ = (yr_ + 1) % 100; }
                }
            }
        }
        rcr1_ |= 0x80;
        check_alarm();
    }
}

void Rtc::check_alarm() {
    const bool m = (!(alarm_[0] & 0x80) || unbcd(alarm_[0] & 0x7F) == sec_) && (!(alarm_[1] & 0x80) || unbcd(alarm_[1] & 0x7F) == min_) &&
                   (!(alarm_[2] & 0x80) || unbcd(alarm_[2] & 0x7F) == hr_) && (!(alarm_[3] & 0x80) || (alarm_[3] & 7) == wk_) &&
                   (!(alarm_[4] & 0x80) || unbcd(alarm_[4] & 0x7F) == day_) && (!(mon_ar_ & 0x80) || unbcd(mon_ar_ & 0x7F) == mon_);
    const bool any = (alarm_[0] | alarm_[1] | alarm_[2] | alarm_[3] | alarm_[4] | mon_ar_) & 0x80;
    if (m && any) rcr1_ |= 0x01;
}

void Rtc::sync() {
    const uint64_t now = e_->insn();
    const uint64_t u = unit_insns();
    const uint64_t units = (now - base_) / u;
    if (!units) return;
    base_ += units * u;
    if (!(rcr2_ & 1)) return;                                               // stopped: time does not advance
    static const unsigned period[8] = {0, 1, 4, 16, 64, 128, 256, 512};    // periodic interrupt, in 1/256 s [I]
    const unsigned p = period[(rcr2_ >> 4) & 7];
    if (p && (units_total_ + units) / p != units_total_ / p) rcr2_ |= 0x80;
    units_total_ += units;
    const uint64_t total = frac_ + units;
    frac_ = unsigned(total % 256);
    tick_seconds(total / 256);
    update_irq();
}

void Rtc::update_irq() {
    const bool lv[3] = {(rcr1_ & 0x80) && (rcr1_ & 0x10), (rcr1_ & 0x01) && (rcr1_ & 0x08), (rcr2_ & 0x80) && ((rcr2_ >> 4) & 7) != 0};
    static const IntSrc src[3] = {IntSrc::CUI, IntSrc::ATI, IntSrc::PRI};
    for (int i = 0; i < 3; ++i)
        if (lv[i] != line_[i]) { line_[i] = lv[i]; e_->set_irq(src[i], lv[i]); }
}

Rtc::Time Rtc::now() { sync(); return Time{2000 + yr_, mon_, day_, hr_, min_, sec_, wk_}; }

void Rtc::map(RegBus& b) {
    auto cnt = [&](uint32_t a, int* v, int lo, int hi, bool bcd_form = true) {
        b.add(a, 1, [this, v, bcd_form] { sync(); return uint32_t(bcd_form ? bcd(*v) : *v); },
              [this, v, lo, hi, bcd_form](uint32_t x) { sync(); const int n = bcd_form ? unbcd(int(x & 0xFF)) : int(x & 7); if (n >= lo && n <= hi) *v = n; });
    };
    b.add(0xFFFFFEC0, 1, [this] { sync(); return uint32_t(frac_ / 4); }, [](uint32_t) {});           // R64CNT: read only
    cnt(0xFFFFFEC2, &sec_, 0, 59);
    cnt(0xFFFFFEC4, &min_, 0, 59);
    cnt(0xFFFFFEC6, &hr_, 0, 23);
    cnt(0xFFFFFEC8, &wk_, 0, 6, false);
    cnt(0xFFFFFECA, &day_, 1, 31);
    cnt(0xFFFFFECC, &mon_, 1, 12);
    cnt(0xFFFFFECE, &yr_, 0, 99);
    for (int i = 0; i < 5; ++i)
        b.add(0xFFFFFED0 + 2 * i, 1, [this, i] { return uint32_t(alarm_[i]); }, [this, i](uint32_t v) { alarm_[i] = uint8_t(v & (i == 3 ? 0x87 : 0xFF)); });
    b.add(0xFFFFFEDA, 1, [this] { return uint32_t(mon_ar_); }, [this](uint32_t v) { mon_ar_ = uint8_t(v); });
    b.add(0xFFFFFEDC, 1, [this] { sync(); return uint32_t(rcr1_); },
          [this](uint32_t v) {                                              // CF and AF: write 0 to clear; CIE, AIE kept
              sync();
              rcr1_ = uint8_t((v & 0x18) | (rcr1_ & v & 0x81));
              update_irq();
          });
    b.add(0xFFFFFEDE, 1, [this] { sync(); return uint32_t(rcr2_); },
          [this](uint32_t v) {
              sync();
              if (v & 2) { frac_ = 0; base_ = e_->insn(); }                 // RESET: clear the 64 Hz counter, self-clearing
              if (v & 4) {                                                  // ADJ: round to the nearest minute [I]
                  const uint8_t keep = rcr1_;
                  if (sec_ >= 30) tick_seconds(60 - sec_);
                  sec_ = 0; frac_ = 0; base_ = e_->insn();
                  rcr1_ = keep;
              }
              const bool was = rcr2_ & 1;
              rcr2_ = uint8_t((v & 0x79) | (rcr2_ & v & 0x80));             // PEF can only be cleared; RESET and ADJ are self-clearing
              if ((rcr2_ & 1) && !was) base_ = e_->insn();
              update_irq();
          });
}

void Rtc::advance() { sync(); update_irq(); }

uint64_t Rtc::next_event() {
    sync();
    if (!(rcr2_ & 1)) return kNever;
    const uint64_t u = unit_insns();
    uint64_t t = kNever;
    if ((rcr1_ & 0x10) || (rcr1_ & 0x08)) t = base_ + (256 - frac_) * u;      // next second
    const unsigned p = (rcr2_ >> 4) & 7;
    if (p && !(rcr2_ & 0x80)) {
        static const unsigned period[8] = {0, 1, 4, 16, 64, 128, 256, 512};
        t = min_ev(t, base_ + (period[p] - units_total_ % period[p]) * u);
    }
    return t;
}

// ================================================================================================ ADC
uint64_t Adc::round_insns() const {
    unsigned first;
    const unsigned n = channels(&first);
    return uint64_t(n) * ((csr_ & 8) ? 134 : 266) * e_->insn_per_pclk();
}

unsigned Adc::channels(unsigned* first) const {
    const unsigned ch = csr_ & 7;
    if (csr_ & 0x10) { *first = ch & 4; return (ch & 3) + 1; }              // scan: AN0..AN(ch) or AN4..AN(4 + ch & 3)
    *first = ch;
    return 1;
}

void Adc::sync() {
    if (!running_) return;
    const uint64_t now = e_->insn();
    if (now < end_) return;
    const uint64_t len = round_insns();
    unsigned first;
    const unsigned n = channels(&first);
    const bool scan = csr_ & 0x10;
    // Every round ends with the analog levels as they are now (they only change through sync() calls before the change).
    for (unsigned i = 0; i < n; ++i) {
        const uint16_t v = analog_in ? uint16_t(analog_in(first + i) & 0x3FF) : 0;
        data_[scan ? i : (csr_ & 3)] = v;
    }
    csr_ |= 0x80;
    if (scan) {
        const uint64_t done = (now - end_) / len + 1;
        rounds += done;
        end_ += done * len;
    } else {
        ++rounds;
        running_ = false;
        csr_ &= ~0x20;
    }
    update_irq();
}

void Adc::update_irq() {
    const bool level = (csr_ & 0x80) && (csr_ & 0x40);
    if (level == line_) return;
    line_ = level;
    e_->set_irq(IntSrc::ADI, level);
}

void Adc::write_csr(uint32_t v) {
    sync();
    const uint8_t old = csr_;
    csr_ = uint8_t((v & 0x7F) | (old & v & 0x80));                          // ADF can only be cleared
    if ((csr_ & 0x20) && !(old & 0x20)) { running_ = true; end_ = e_->insn() + round_insns(); }
    if (!(csr_ & 0x20)) running_ = false;
    update_irq();
}

void Adc::map(RegBus& b) {
    for (unsigned i = 0; i < 4; ++i) {
        b.add(0xA4000080 + 4 * i, 1, [this, i] { sync(); return uint32_t(data_[i] >> 2); }, [](uint32_t) {});
        b.add(0xA4000082 + 4 * i, 1, [this, i] { sync(); return uint32_t((data_[i] & 3) << 6); }, [](uint32_t) {});
    }
    b.add(0xA4000090, 1, [this] { sync(); return uint32_t(csr_); }, [this](uint32_t v) { write_csr(v); });
    b.add(0xA4000092, 1, [this] { return uint32_t(cr_); }, [this](uint32_t v) { cr_ = uint8_t(v); });
}

void Adc::advance() { sync(); }

uint64_t Adc::next_event() {
    sync();
    return running_ && (csr_ & 0x40) && !(csr_ & 0x80) ? end_ : kNever;
}

// ================================================================================================ ports
void Ports::map(RegBus& b) {
    for (int i = 0; i < 12; ++i) {
        b.add(0xA4000100 + 2 * i, 2, [this, i] { return uint32_t(p_[i].cr); }, [this, i](uint32_t v) { p_[i].cr = uint16_t(v); });
        b.add(0xA4000120 + 2 * i, 1, [this, i] { return uint32_t(read_dr(i)); },
              [this, i](uint32_t v) { p_[i].dr = uint8_t(v); ++writes; if (on_write) on_write(0xA4000120 + 2 * i, uint8_t(v)); });
    }
}

void Ports::add_input(uint32_t key, uint8_t mask, std::function<uint8_t()> fn) {
    const int i = index_of_dr(key);
    if (i >= 0 && i < 12) p_[i].in.push_back({mask, std::move(fn)});
}

uint8_t Ports::read_dr(int i) {
    Port& p = p_[i];
    uint8_t v = p.dr;
    for (auto& s : p.in) {
        uint8_t m = s.first;
        for (int bit = 0; bit < 8; ++bit)
            if (((p.cr >> (2 * bit)) & 3) == 1) m &= uint8_t(~(1u << bit));  // an output pin reads its latch
        if (m) v = uint8_t((v & ~m) | (s.second() & m));
    }
    return v;
}

uint8_t Ports::latch(uint32_t key) const { const int i = index_of_dr(key); return i >= 0 && i < 12 ? p_[i].dr : 0; }
uint16_t Ports::control(uint32_t key) const { return key >= 0xA4000100 && key < 0xA4000118 ? p_[(key - 0xA4000100) / 2].cr : 0; }

// ================================================================================================ BSC
uint64_t Bsc::divisor() const {
    static const unsigned div[8] = {0, 4, 16, 64, 256, 1024, 2048, 4096};    // [I]: counted in Pphi cycles here
    return div[(rtcsr_ >> 3) & 7] * e_->insn_per_pclk();
}

void Bsc::sync() {
    const uint64_t now = e_->insn();
    const uint64_t d = divisor();
    if (!d) { base_ = now; return; }
    uint64_t ticks = (now - base_) / d;
    if (!ticks) return;
    base_ += ticks * d;
    uint64_t to = uint8_t(rtcor_ - rtcnt_);                                 // ticks until RTCNT == RTCOR
    if (!to) to = 256;
    if (ticks < to) { rtcnt_ = uint8_t(rtcnt_ + ticks); return; }
    ticks -= to;
    const uint64_t per = rtcor_ ? rtcor_ : 256;
    const uint64_t matches = 1 + ticks / per;
    rtcnt_ = uint8_t(ticks % per);
    rtcsr_ |= 0x80;                                                         // CMF
    compare_matches += matches;
    const uint64_t limit = (rtcsr_ & 1) ? 512 : 1024;
    const uint64_t total = rfcr_ + matches;
    if (total >= limit) rtcsr_ |= 0x04;                                     // OVF
    rfcr_ = uint16_t(total % limit);
    update_irq();
}

void Bsc::update_irq() {
    const bool lv[2] = {(rtcsr_ & 0x80) && (rtcsr_ & 0x40), (rtcsr_ & 0x04) && (rtcsr_ & 0x02)};
    static const IntSrc src[2] = {IntSrc::RCMI, IntSrc::ROVI};
    for (int i = 0; i < 2; ++i)
        if (lv[i] != line_[i]) { line_[i] = lv[i]; e_->set_irq(src[i], lv[i]); }
}

void Bsc::map(RegBus& b) {
    bcr1_ = b.add_plain(0xFFFFFF60, 2, 0x0000, 0xFFFF);
    bcr2_ = b.add_plain(0xFFFFFF62, 2, 0x3FF0, 0xFFFF);
    wcr1_ = b.add_plain(0xFFFFFF64, 2, 0x3FFF, 0xFFFF);
    wcr2_ = b.add_plain(0xFFFFFF66, 2, 0xFFFF, 0xFFFF);
    mcr_ = b.add_plain(0xFFFFFF68, 2, 0x0000, 0xFFFF);
    b.add_plain(0xFFFFFF6A, 2, 0x0000, 0xFFFF);                              // DCR
    b.add_plain(0xFFFFFF6C, 2, 0x0000, 0xFFFF);                              // PCR
    for (int i = 0; i < 8; ++i) b.add_plain(0xFFFFFF50 + 2 * i, 2, 0, 0xFFFF);   // MCSCR0..7
    auto keyed = [&](uint32_t a, uint8_t key, std::function<uint32_t()> rd, std::function<void(uint8_t)> wr) {
        b.add(a, 2, std::move(rd), [this, key, wr](uint32_t v) { if ((v >> 8) != key) { ++bad_keys; return; } sync(); wr(uint8_t(v)); });
    };
    keyed(0xFFFFFF6E, 0xA5, [this] { sync(); return uint32_t(rtcsr_); },
          [this](uint8_t v) { rtcsr_ = uint8_t((v & 0x7B) | (rtcsr_ & v & 0x84)); base_ = e_->insn(); update_irq(); });   // CMF, OVF: write 0 to clear
    keyed(0xFFFFFF70, 0xA5, [this] { sync(); return uint32_t(rtcnt_); }, [this](uint8_t v) { rtcnt_ = v; base_ = e_->insn(); });
    keyed(0xFFFFFF72, 0xA5, [this] { return uint32_t(rtcor_); }, [this](uint8_t v) { rtcor_ = v; });
    b.add(0xFFFFFF74, 2, [this] { sync(); return uint32_t(rfcr_); },        // RFCR: 10 bits, key 101001 in bits 15:10 [I]
          [this](uint32_t v) { if ((v >> 10) != 0x29) { ++bad_keys; return; } sync(); rfcr_ = uint16_t(v & 0x3FF); });
    // SDRAM mode register: the mode is the ADDRESS written (area 2 at 0xFFFFD000, area 3 at 0xFFFFE000); the value is ignored.
    b.add_window(0xFFFFD000, 0x2000, [](uint32_t, unsigned) { return uint32_t(0); },
                 [this](uint32_t, unsigned, uint32_t) { ++sdram_mode_writes; });
}

void Bsc::advance() { sync(); update_irq(); }

uint64_t Bsc::next_event() {
    sync();
    const uint64_t d = divisor();
    if (!d || !(rtcsr_ & 0x42)) return kNever;                              // needs CMIE or OVIE
    uint64_t to = uint8_t(rtcor_ - rtcnt_);
    if (!to) to = 256;
    const uint64_t per = rtcor_ ? rtcor_ : 256;
    const uint64_t limit = (rtcsr_ & 1) ? 512 : 1024;
    uint64_t t = kNever;
    if ((rtcsr_ & 0x40) && !(rtcsr_ & 0x80)) t = base_ + to * d;
    if ((rtcsr_ & 0x02) && !(rtcsr_ & 0x04)) t = min_ev(t, base_ + (to + (limit - rfcr_ - 1) * per) * d);
    return t;
}

// ================================================================================================ DMAC
void Dmac::update_irq(int ch) {
    const bool level = (ch_[ch].chcr & 2) && (ch_[ch].chcr & 4);
    if (level == line_[ch]) return;
    line_[ch] = level;
    e_->set_irq(ch == 0 ? IntSrc::DEI0 : ch == 1 ? IntSrc::DEI1 : ch == 2 ? IntSrc::DEI2 : IntSrc::DEI3, level);
}

void Dmac::unit(int ch) {
    Ch& c = ch_[ch];
    const unsigned ts = (c.chcr >> 3) & 3;                                  // [I]
    const unsigned sz = ts == 0 ? 1 : ts == 1 ? 2 : ts == 2 ? 4 : 16;
    const unsigned acc = sz == 16 ? 4 : sz;
    if (e_->bus_read && e_->bus_write)
        for (unsigned o = 0; o < sz; o += acc) e_->bus_write(c.dar + o, acc, e_->bus_read(c.sar + o, acc));
    const unsigned sm = (c.chcr >> 12) & 3, dm = (c.chcr >> 14) & 3;
    if (sm == 1) c.sar += sz; else if (sm == 2) c.sar -= sz;
    if (dm == 1) c.dar += sz; else if (dm == 2) c.dar -= sz;
    --c.tcr;
    ++units;
    if (c.tcr == 0) { c.chcr |= 2; update_irq(ch); }
}

void Dmac::run(int ch) {
    ++transfers_started;
    while (enabled(ch)) unit(ch);
}

void Dmac::kick() {
    for (int ch = 0; ch < 4; ++ch)
        if (enabled(ch) && ((ch_[ch].chcr >> 8) & 15) == 4) run(ch);       // auto request
}

void Dmac::request(unsigned rs) {
    for (int ch = 0; ch < 4; ++ch)
        if (enabled(ch) && ((ch_[ch].chcr >> 8) & 15) == (rs & 15) && (rs & 15) != 4) unit(ch);
}

void Dmac::map(RegBus& b) {
    for (int ch = 0; ch < 4; ++ch) {
        const uint32_t a = 0xA4000020 + 0x10 * ch;
        b.add(a, 4, [this, ch] { return ch_[ch].sar; }, [this, ch](uint32_t v) { ch_[ch].sar = v; });
        b.add(a + 4, 4, [this, ch] { return ch_[ch].dar; }, [this, ch](uint32_t v) { ch_[ch].dar = v; });
        b.add(a + 8, 4, [this, ch] { return ch_[ch].tcr; }, [this, ch](uint32_t v) { ch_[ch].tcr = v & 0xFFFFFF; });
        b.add(a + 12, 4, [this, ch] { return ch_[ch].chcr; },
              [this, ch](uint32_t v) {
                  Ch& c = ch_[ch];
                  c.chcr = (v & 0xFFFD) | (c.chcr & v & 2);                 // TE: only 0 can be written
                  update_irq(ch);
                  kick();
              });
    }
    b.add(0xA4000060, 2, [this] { return uint32_t(dmaor_); },
          [this](uint32_t v) {
              dmaor_ = uint16_t((v & 0x0301) | (dmaor_ & v & 6));           // AE, NMIF: only 0 can be written
              kick();
          });
}

// ================================================================================================ everything
Sh3Periph::Sh3Periph(PeriphEnv e) : env(std::move(e)) {
    tmu.map(bus_);
    wdt.map(bus_);
    rtc.map(bus_);
    adc.map(bus_);
    ports.map(bus_);
    bsc.map(bus_);
    dmac.map(bus_);
    // CPG: FRQCR, STBCR, STBCR2
    bus_.add_plain(0xFFFFFF80, 2, 0x0102, 0xFFFF);
    bus_.add_plain(0xFFFFFF82, 1, 0x00, 0xFF);
    bus_.add_plain(0xFFFFFF88, 1, 0x00, 0xFF);
    // UBC
    bus_.add_plain(0xFFFFFFB0, 4, 0, 0xFFFFFFFF);   // BARA
    bus_.add_plain(0xFFFFFFB4, 1, 0, 0xFF);         // BAMRA
    bus_.add_plain(0xFFFFFFB8, 2, 0, 0xFFFF);       // BBRA
    bus_.add_plain(0xFFFFFFA0, 4, 0, 0xFFFFFFFF);   // BARB
    bus_.add_plain(0xFFFFFFA4, 1, 0, 0xFF);         // BAMRB
    bus_.add_plain(0xFFFFFFA8, 2, 0, 0xFFFF);       // BBRB
    bus_.add_plain(0xFFFFFFE0, 4, 0, 0xFFFFFFFF);   // BDRB
    bus_.add_plain(0xFFFFFFE4, 4, 0, 0xFFFFFFFF);   // BDMRB
    bus_.add_plain(0xFFFFFF98, 2, 0, 0xFFFF);       // BRCR
    bus_.add_plain(0xFFFFFF9C, 2, 0, 0xFFFF);       // BETR
    bus_.add_plain(0xFFFFFFAC, 4, 0, 0xFFFFFFFF);   // BRSR
    bus_.add_plain(0xFFFFFFBC, 4, 0, 0xFFFFFFFF);   // BRDR
    // CMT (not modelled beyond storage), DAC, UDI
    for (uint32_t a = 0xA4000070; a < 0xA4000078; a += 2) bus_.add_plain(a, 2, 0, 0xFFFF);
    for (uint32_t a = 0xA40000A0; a < 0xA40000A6; a += 2) bus_.add_plain(a, 1, 0, 0xFF);
    bus_.add_plain(0xA4000200, 2, 0, 0xFFFF);
}

void Sh3Periph::advance() {
    tmu.advance();
    wdt.advance();
    rtc.advance();
    adc.advance();
    bsc.advance();
}

uint64_t Sh3Periph::next_event() {
    uint64_t t = tmu.next_event();
    t = min_ev(t, wdt.next_event());
    t = min_ev(t, rtc.next_event());
    t = min_ev(t, adc.next_event());
    t = min_ev(t, bsc.next_event());
    return t;
}

}  // namespace rs7000lcd
