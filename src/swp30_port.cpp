#include "rs7000swp/swp30_port.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>

#include "mame/sound/swp30.h"

namespace rs7000swp {

struct Swp30Port::Impl {
    swp30_device chip;
    std::vector<uint8_t> wave;          // interleaved wave ROM, little-endian 32-bit words
    std::vector<uint8_t> sample_ram;
    uint32_t sample_ram_base = 0;
    std::vector<uint8_t> alias_ram;     // scratch view shown under a mismatched SMI geometry
    Swp30Port::DramView view = Swp30Port::DramView::Flat;
    std::vector<uint16_t> sintab;
};

namespace {
constexpr size_t kQueueMaxFrames = 44100;       // about one second

bool slurp(const std::string& path, std::vector<uint8_t>* out, std::string* err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { if (err) *err = "cannot open " + path; return false; }
    out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}
}  // namespace

Swp30Port::Swp30Port() : impl_(new Impl) {
    use_standin_sintab();
    impl_->chip.reset();
    set_sample_memory(4, 64);                            // 4 MB soldered + 2 x 32 MB SIMM
}
Swp30Port::~Swp30Port() = default;

// ---- memories -----------------------------------------------------------------

bool Swp30Port::load_wave_rom(const std::string& wave_l, const std::string& wave_h, std::string* err) {
    std::vector<uint8_t> l, h;
    if (!slurp(wave_l, &l, err) || !slurp(wave_h, &h, err)) return false;
    if (l.size() != h.size() || l.empty() || (l.size() & 1)) {
        if (err) *err = "wave ROM halves must be the same (even) size";
        return false;
    }
    if (l.size() != 0x800000) {
        if (err) *err = "expected two 8 MB wave ROM images, got " + std::to_string(l.size()) + " bytes each";
        return false;
    }
    std::vector<uint8_t> img(l.size() * 2);
    for (size_t i = 0; i < l.size() / 2; ++i) {
        std::memcpy(&img[i * 4], &l[i * 2], 2);
        std::memcpy(&img[i * 4 + 2], &h[i * 2], 2);
    }
    set_wave_rom(std::move(img));
    return true;
}

void Swp30Port::set_wave_rom(std::vector<uint8_t> image) {
    impl_->wave = std::move(image);
    impl_->chip.set_wave_rom(impl_->wave.data(), impl_->wave.size());
}

void Swp30Port::set_wave_image_be(std::vector<uint8_t> image) {
    for (size_t i = 0; i + 3 < image.size(); i += 4) {
        std::swap(image[i], image[i + 3]);
        std::swap(image[i + 1], image[i + 2]);
    }
    set_wave_rom(std::move(image));
}

bool Swp30Port::has_wave_rom() const { return !impl_->wave.empty(); }

void Swp30Port::set_sample_ram(size_t bytes) { set_sample_ram(bytes, kDramWindowEnd - uint32_t(bytes >> 2)); }

void Swp30Port::set_sample_memory(unsigned builtin_mb, unsigned simm_mb) {
    const unsigned mb = simm_mb >= 64 ? simm_mb : builtin_mb + simm_mb;   // 64 MB of SIMMs replaces the soldered RAM
    set_sample_ram(size_t(mb) << 20);
    total_mb_ = dram_cfg_for_total_mb(mb) >= 0 ? mb : 0;
    apply_dram_view();
}

int Swp30Port::dram_cfg_from_smi(uint8_t reg1) {
    switch (reg1) {
    case 0x10: return 0;
    case 0x11: return 4;
    case 0x12: return 8;
    case 0x14: return 16;
    case 0x18: return 32;
    default: return -1;
    }
}

int Swp30Port::dram_cfg_for_total_mb(unsigned total_mb) {
    switch (total_mb) {
    case 4: return 0;
    case 12: return 4;
    case 20: return 8;
    case 36: return 16;
    case 64: return 32;
    default: return -1;
    }
}

void Swp30Port::set_dram_cfg(int code) {
    dram_cfg_ = code;
    apply_dram_view();
}

Swp30Port::DramView Swp30Port::dram_view() const { return impl_->view; }
int Swp30Port::dram_cfg() const { return dram_cfg_; }

// What the SWP30 sees at the DRAM window for the (installed RAM, SMI geometry) pair; see the header.
void Swp30Port::apply_dram_view() {
    auto& im = *impl_;
    DramView v = DramView::Flat;
    uint32_t alias_at = 0;
    if (total_mb_ && dram_cfg_ != -2) {
        if (dram_cfg_ == dram_cfg_for_total_mb(total_mb_)) v = DramView::Flat;
        else if (total_mb_ == 20 && dram_cfg_ == 32) { v = DramView::Alias; alias_at = 0x01000000; }
        else if (total_mb_ == 12 && dram_cfg_ == 16) { v = DramView::Alias; alias_at = 0x01800000; }
        else v = DramView::Hidden;
    }
    im.view = v;
    switch (v) {
    case DramView::Flat:
        im.chip.set_sample_ram_at(im.sample_ram.empty() ? nullptr : im.sample_ram.data(), im.sample_ram_base, im.sample_ram.size());
        break;
    case DramView::Alias:
        im.alias_ram.assign(0x800 * 4, 0);                  // 0x800 words: bit 10 selects the half that aliases
        im.chip.set_sample_ram_view(im.alias_ram.data(), alias_at, 0x800, ~uint32_t(0x400));
        break;
    case DramView::Hidden:
        im.chip.set_sample_ram_at(nullptr, 0, 0);
        break;
    }
}

uint32_t SmiPort::read(uint32_t off, unsigned) { return regs_[off & 7]; }

void SmiPort::write(uint32_t off, unsigned, uint32_t v) {
    const unsigned i = off & 7;
    regs_[i] = uint8_t(v);
    ++writes_;
    if (i == 1) swp_.set_dram_cfg(Swp30Port::dram_cfg_from_smi(uint8_t(v)));
}

void Swp30Port::dump_meg(const std::string& path) const { impl_->chip.dump_meg(path.c_str()); }

uint16_t Swp30Port::wave_read16(uint32_t h) const {
    const uint32_t w = impl_->chip.wave_dword_r(offs_t((h >> 1) & 0x1FFFFFF));
    return uint16_t((h & 1) ? w >> 16 : w);
}

void Swp30Port::wave_write16(uint32_t h, uint16_t v) {
    const offs_t a = offs_t((h >> 1) & 0x1FFFFFF);
    uint32_t w = impl_->chip.wave_dword_r(a);
    w = (h & 1) ? (w & 0x0000FFFFu) | (uint32_t(v) << 16) : (w & 0xFFFF0000u) | v;
    impl_->chip.wave_dword_w(a, w);
}

size_t Swp30Port::sample_ram_bytes() const { return impl_->sample_ram.size(); }
uint32_t Swp30Port::sample_ram_word_base() const { return impl_->sample_ram_base; }

void Swp30Port::set_sample_ram(size_t bytes, uint32_t word_base) {
    impl_->sample_ram.assign(bytes, 0);
    impl_->sample_ram_base = word_base;
    total_mb_ = 0;                                       // a custom RAM: the SMI does not gate it
    apply_dram_view();
}

void Swp30Port::use_standin_sintab() {
    constexpr size_t N = 0x8000;                         // quarter wave
    impl_->sintab.resize(N);
    for (size_t i = 0; i < N; ++i) {
        const double v = 0x8000 + std::sin((double(i) + 0.5) / double(N) * 3.14159265358979323846 / 2.0) * 0x7fff;
        impl_->sintab[i] = uint16_t(std::min(65535.0, std::round(v)));
    }
    impl_->chip.set_sintab(impl_->sintab.data(), impl_->sintab.size());
}

bool Swp30Port::load_sintab(const std::string& path, std::string* err) {
    std::vector<uint8_t> b;
    if (!slurp(path, &b, err)) return false;
    if (b.size() != 0x10000) { if (err) *err = "sine table must be 64 KB"; return false; }
    impl_->sintab.resize(0x8000);
    std::memcpy(impl_->sintab.data(), b.data(), b.size());
    impl_->chip.set_sintab(impl_->sintab.data(), impl_->sintab.size());
    return true;
}

// ---- bus ------------------------------------------------------------------------

bool Swp30Port::write_waits(uint32_t idx) {
    const uint32_t slot = idx & 0x3f, chan = (idx >> 6) & 0x3f;
    const bool control = slot == 0x0e || slot == 0x0f;
    const bool data = chan == 0x11 || chan == 0x12 || chan == 0x26;
    return !control || data;
}

void Swp30Port::catch_up() {
    if (!sync_on_access_ || !clock_ns_) return;
    const uint64_t before = stats_.samples;
    advance_to_ns(clock_ns_());
    if (stats_.samples != before) ++stats_.catchups;
}

uint32_t Swp30Port::read(uint32_t off, unsigned size) {
    if (off >= kRegBytes) return 0;
    catch_up();
    const uint32_t idx = (off >> 1) & 0xFFF;
    ++stats_.reg_reads;
    if (in_reset_) return 0;
    uint16_t v = impl_->chip.read16(offs_t(idx));
    if (idx == 0x30F && !recording_)
        v = uint16_t(clock_ns_ ? uint64_t(double(clock_ns_()) / (1e9 / kSampleRate)) : stats_.samples);
    if (trace_) trace_(false, idx, v);
    if (size == 2) return v;
    ++stats_.byte_accesses;
    return (off & 1) ? (v & 0xFF) : (v >> 8);            // big-endian: even address = high byte
}

void Swp30Port::write(uint32_t off, unsigned size, uint32_t val) {
    if (off >= kRegBytes) return;
    catch_up();
    const uint32_t idx = (off >> 1) & 0xFFF;
    if (in_reset_) {
        ++stats_.reg_writes; ++stats_.writes_in_reset;
        if (trace_) trace_(true, idx, uint16_t(val));       // visible in the trace, but the chip never sees it
        return;
    }
    uint16_t v = uint16_t(val);
    if (size == 1) {
        ++stats_.byte_accesses;
        const uint16_t cur = impl_->chip.read16(offs_t(idx));
        v = (off & 1) ? uint16_t((cur & 0xFF00) | (val & 0xFF)) : uint16_t((cur & 0x00FF) | ((val & 0xFF) << 8));
    }
    ++stats_.reg_writes;
    if (idx == 0x20E) {
        ++stats_.keyons;
        if (on_keyon) {
            const uint64_t m = (uint64_t(impl_->chip.read16(0x18E)) << 48) | (uint64_t(impl_->chip.read16(0x18F)) << 32)
                             | (uint64_t(impl_->chip.read16(0x1CE)) << 16) | impl_->chip.read16(0x1CF);
            on_keyon(m);
        }
    }
    if (idx == 0x10E) recording_ = (v == 0x7000);
    if (trace_) trace_(true, idx, v);
    impl_->chip.write16(offs_t(idx), v);
    if (write_wait_ns_ && write_waits(idx)) {
        stats_.wait_ns += write_wait_ns_;
        if (on_write_wait) on_write_wait(write_wait_ns_);
    }
}

// ---- time and audio ----------------------------------------------------------------

void Swp30Port::reset() {
    impl_->chip.reset();
    recording_ = false;
    ++stats_.resets;                                      // the sample grid keeps running: time does not restart
}

void Swp30Port::set_reset_line(bool asserted) {
    if (asserted && !in_reset_) reset();
    in_reset_ = asserted;
}

void Swp30Port::push_frame(int16_t l, int16_t r) {
    if ((queue_.size() - queue_head_) / 2 >= kQueueMaxFrames) {
        queue_head_ += 2;
        ++stats_.dropped_frames;
    }
    if (queue_head_ > 65536 && queue_head_ * 2 > queue_.size()) {
        queue_.erase(queue_.begin(), queue_.begin() + std::ptrdiff_t(queue_head_));
        queue_head_ = 0;
    }
    queue_.push_back(l);
    queue_.push_back(r);
}

void Swp30Port::run_one() {
    s32 l = 0, r = 0;
    if (in_reset_) { ++stats_.samples; push_frame(0, 0); return; }
    impl_->chip.run_sample(l, r);                         // DAC scale: +-0x20000 (18 bit)
    // RS7000 patch: 16-bit output = DAC value >> 1 (it was >> 2).  The owner's resamplings of the same pattern on the
    // unit and the emulator (TriSineA C2 / C3 / C5, filter, effects and EQ off) differ by exactly 6.0 dB at every note;
    // the gain belongs after the voices' filters (their 24-bit clip already matches the unit's against the output),
    // so it is applied where the core's output becomes 16-bit: here, MELO -> 16 bit (resampling) and the AIEB2.
    const auto cv = [](s32 v) { return int16_t(std::clamp<s32>(v >> 1, -32768, 32767)); };
    int16_t a = cv(l), b = cv(r);
    stats_.peak = std::max<uint64_t>(stats_.peak, std::max(std::abs(int(a)), std::abs(int(b))));
    if (on_frame) on_frame(a, b);
    for (int i = 0; i < 16; ++i) { const int32_t m = std::abs(impl_->chip.melo(i)); if (m > stats_.melo_peak[i]) stats_.melo_peak[i] = m; }
    ++stats_.samples;
    push_frame(a, b);
    if (on_sample) on_sample();
}

void Swp30Port::advance_ns(uint64_t ns) { advance_to_ns(chip_ns_ + ns); }

void Swp30Port::advance_to_ns(uint64_t now_ns) {
    if (now_ns <= chip_ns_) return;
    chip_ns_ = now_ns;
    // floor(t * rate / 1e9) without overflow for any realistic t (u64 ns covers 584 years; the product would not)
    constexpr uint64_t kRate = 44100;
    static_assert(kSampleRate == double(kRate), "sample grid");
    const uint64_t due = (chip_ns_ / 1000000000ull) * kRate + (chip_ns_ % 1000000000ull) * kRate / 1000000000ull;
    if (due <= rendered_) return;
    const auto t0 = std::chrono::steady_clock::now();
    while (rendered_ < due) { run_one(); ++rendered_; }
    stats_.render_s += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

void Swp30Port::run_samples(size_t n) {
    for (size_t i = 0; i < n; ++i) run_one();
    offline_ += n;
}

size_t Swp30Port::frames_available() const { return (queue_.size() - queue_head_) / 2; }

size_t Swp30Port::take(int16_t* out, size_t frames) {
    const size_t n = std::min(frames, frames_available());
    std::memcpy(out, queue_.data() + queue_head_, n * 2 * sizeof(int16_t));
    queue_head_ += n * 2;
    if (queue_head_ == queue_.size()) { queue_.clear(); queue_head_ = 0; }
    return n;
}

int Swp30Port::sounding_voices() const { return impl_->chip.sounding_voices(); }
int32_t Swp30Port::melo(int i) const { return impl_->chip.melo(i & 15); }

}  // namespace rs7000swp
