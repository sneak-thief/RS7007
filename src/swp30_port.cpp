#include "rs7000swp/swp30_port.hpp"
#include "rs7000lcd/state_io.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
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
    if (const char* f = std::getenv("RS7000_SWP_RECORD"); f && *f) rec_ = std::fopen(f, "wb");
    use_standin_sintab();
    impl_->chip.reset();
    set_sample_memory(4, 64);                            // 4 MB soldered + 2 x 32 MB SIMM
}
Swp30Port::~Swp30Port() {
    set_threaded(false);
    if (rec_) { rec('E', 0, 0); std::fclose(rec_); }
}

void Swp30Port::rec(char type, uint32_t a, uint32_t b) {
    struct { uint64_t frame; uint32_t type, a, b, pad; } e{frames_begun_, uint32_t(type), a, b, 0};
    std::fwrite(&e, sizeof e, 1, rec_);
}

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
    apply_dram_view(dram_cfg_);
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
    catch_up_for_op();
    if (rec_) rec('C', uint32_t(code), 0);
    dram_cfg_ = code;
    submit({kDramCfg, uint32_t(code), 0});
}

Swp30Port::DramView Swp30Port::dram_view() const { return impl_->view; }
int Swp30Port::dram_cfg() const { return dram_cfg_; }

// What the SWP30 sees at the DRAM window for the (installed RAM, SMI geometry) pair; see the header.
void Swp30Port::apply_dram_view(int dram_cfg) {
    auto& im = *impl_;
    DramView v = DramView::Flat;
    uint32_t alias_at = 0;
    if (total_mb_ && dram_cfg != -2) {
        if (dram_cfg == dram_cfg_for_total_mb(total_mb_)) v = DramView::Flat;
        else if (total_mb_ == 20 && dram_cfg == 32) { v = DramView::Alias; alias_at = 0x01000000; }
        else if (total_mb_ == 12 && dram_cfg == 16) { v = DramView::Alias; alias_at = 0x01800000; }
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

void Swp30Port::dump_meg(const std::string& path) const {
    Hold h(const_cast<Swp30Port&>(*this));
    impl_->chip.dump_meg(path.c_str());
}

uint16_t Swp30Port::wave_read16(uint32_t h) const {
    const_cast<Swp30Port*>(this)->catch_up_for_op();
    Hold hold(const_cast<Swp30Port&>(*this));
    const uint32_t w = impl_->chip.wave_dword_r(offs_t((h >> 1) & 0x1FFFFFF));
    return uint16_t((h & 1) ? w >> 16 : w);
}

void Swp30Port::wave_write16(uint32_t h, uint16_t v) {
    catch_up_for_op();
    if (rec_) rec('D', h, v);
    submit({kWaveWrite, h, v});
}

size_t Swp30Port::sample_ram_bytes() const { return impl_->sample_ram.size(); }
uint32_t Swp30Port::sample_ram_word_base() const { return impl_->sample_ram_base; }

void Swp30Port::set_sample_ram(size_t bytes, uint32_t word_base) {
    impl_->sample_ram.assign(bytes, 0);
    impl_->sample_ram_base = word_base;
    total_mb_ = 0;                                       // a custom RAM: the SMI does not gate it
    apply_dram_view(dram_cfg_);
    copy_ = std::make_shared<SampleCopy>(bytes);         // (both all zero: nothing to copy yet)
    dirty_.assign((bytes + 0x3FFF) >> 14, 0);
    dirty_next_ = 0;
    impl_->chip.set_sample_ram_dirty_map(dirty_.empty() ? nullptr : dirty_.data());
}

// A page with the same bytes is not written again, so zero pages of the copy stay untouched.
size_t Swp30Port::copy_dirty_pages(size_t max_pages) {
    const size_t n = dirty_.size();
    const auto& ram = impl_->sample_ram;
    size_t done = 0, at = dirty_next_ < n ? dirty_next_ : 0, left = n;
    while (left && done < max_pages) {
        const size_t run = std::min(left, n - at);
        const auto* hit = static_cast<const uint8_t*>(std::memchr(dirty_.data() + at, 1, run));
        if (!hit) {
            left -= run;
            at = at + run == n ? 0 : at + run;
            continue;
        }
        const size_t page = size_t(hit - dirty_.data());
        left -= page - at + 1;
        at = page + 1 == n ? 0 : page + 1;
        dirty_[page] = 0;
        const size_t off = page << 14, len = std::min<size_t>(0x4000, ram.size() - off);
        if (std::memcmp(copy_->data + off, ram.data() + off, len) != 0) std::memcpy(copy_->data + off, ram.data() + off, len);
        ++done;
    }
    dirty_next_ = at;
    return done;
}

size_t Swp30Port::sync_sample_copy(size_t max_pages) {
    Hold h(*this);
    if (!copy_ || copy_->held.exchange(true, std::memory_order_acquire)) return 0;
    const size_t n = copy_dirty_pages(max_pages);
    copy_->held.store(false, std::memory_order_release);
    return n;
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

namespace { thread_local int t_rendering = 0; }       // > 0 while this thread renders (exec of a render command)

void Swp30Port::catch_up_for_op() { if (exact_ops_ && !t_rendering) catch_up(); }

void Swp30Port::catch_up() {
    if (!sync_on_access_ || !clock_ns_) return;
    const uint64_t before = requested_;
    advance_to_ns(clock_ns_());
    if (requested_ != before) ++stats_.catchups;
}

uint32_t Swp30Port::read(uint32_t off, unsigned size) {
    if (off >= kRegBytes) return 0;
    catch_up();
    const uint32_t idx = (off >> 1) & 0xFFF;
    ++stats_.reg_reads;
    if (in_reset_) return 0;
    if (rec_) rec('R', idx, 0);
    uint16_t v;
    if (idx == 0x30F && !recording_ && clock_ns_)          // (the chip's own value is not used: no need to hold it)
        v = uint16_t(uint64_t(double(clock_ns_()) / (1e9 / kSampleRate)));
    else {
        Hold h(*this);
        v = impl_->chip.read16(offs_t(idx));
        if (idx == 0x30F && !recording_) v = uint16_t(xs_.samples);
    }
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
        uint16_t cur;
        { Hold h(*this); cur = impl_->chip.read16(offs_t(idx)); }
        v = (off & 1) ? uint16_t((cur & 0xFF00) | (val & 0xFF)) : uint16_t((cur & 0x00FF) | ((val & 0xFF) << 8));
    }
    ++stats_.reg_writes;
    if (idx == 0x20E) {
        ++stats_.keyons;
        if (on_keyon) {
            Hold h(*this);
            const uint64_t m = (uint64_t(impl_->chip.read16(0x18E)) << 48) | (uint64_t(impl_->chip.read16(0x18F)) << 32)
                             | (uint64_t(impl_->chip.read16(0x1CE)) << 16) | impl_->chip.read16(0x1CF);
            on_keyon(m);
        }
    }
    if (idx == 0x10E) recording_ = (v == 0x7000);
    if (trace_) trace_(true, idx, v);
    if (rec_) rec('W', idx, v);
    submit({kWrite, idx, v});
    if (write_wait_ns_ && write_waits(idx)) {
        stats_.wait_ns += write_wait_ns_;
        if (on_write_wait) on_write_wait(write_wait_ns_);
    }
}

// ---- time and audio ----------------------------------------------------------------

void Swp30Port::reset() {
    catch_up_for_op();                                    // exact: applies at the clock, like a register access
    if (rec_) rec('X', 0, 0);
    reset_chip();
    submit({kReset, 0, 0});
}

void Swp30Port::reset_chip() {                           // the front end's part of a reset
    recording_ = false;
    ++stats_.resets;                                      // the sample grid keeps running: time does not restart
}

void Swp30Port::set_reset_line(bool asserted) {
    catch_up_for_op();
    if (rec_) rec('S', asserted, 0);
    if (asserted && !in_reset_) reset_chip();
    in_reset_ = asserted;
    submit({kResetLine, asserted ? 1u : 0u, 0});
}

void Swp30Port::push_frame(int16_t l, int16_t r) {
    xframes_.push_back(l);
    xframes_.push_back(r);
    if (xframes_.size() >= 2048) flush_frames();
}

// Rendered frames reach the queue in batches (at the end of every render command): one lock per batch.
void Swp30Port::flush_frames() {
    if (xframes_.empty()) return;
    std::lock_guard<std::mutex> lk(frames_mu_);
    for (size_t k = 0; k < xframes_.size(); k += 2) {
        if ((queue_.size() - queue_head_) / 2 >= kQueueMaxFrames) {
            queue_head_ += 2;
            ++xs_.dropped_frames;
        }
        if (queue_head_ > 65536 && queue_head_ * 2 > queue_.size()) {
            queue_.erase(queue_.begin(), queue_.begin() + std::ptrdiff_t(queue_head_));
            queue_head_ = 0;
        }
        queue_.push_back(xframes_[k]);
        queue_.push_back(xframes_[k + 1]);
    }
    xframes_.clear();
}

const Swp30Port::Stats& Swp30Port::stats() const {
    stats_.samples = xs_.samples;
    stats_.dropped_frames = xs_.dropped_frames;
    stats_.peak = xs_.peak;
    stats_.render_s = xs_.render_s;
    std::copy(std::begin(xs_.melo_peak), std::end(xs_.melo_peak), std::begin(stats_.melo_peak));
    return stats_;
}

void Swp30Port::run_one() {
    ++frames_begun_;
    s32 l = 0, r = 0;
    if (chip_in_reset_) { ++xs_.samples; push_frame(0, 0); return; }
    if (on_input) {
        int32_t meli[16] = {};
        on_input(meli);
        for (int i = 0; i < 16; ++i) impl_->chip.set_meli(i, meli[i]);
    }
    impl_->chip.run_sample(l, r);                         // DAC scale: +-0x20000 (18 bit)
    // RS7000 levels (docs/FILTERS.md "Output level", docs/OUTPUT_LEVEL.md):
    //  * resampling: a 16-bit sample = DAC value >> 1 (MELO >> 5 in IC57): the owner's resamplings on the unit and the
    //    emulator then agree within 0.1 dB (2026-10-18), and flat-top at the same samples (2026-11-02, CLIPTEST);
    //  * the outputs: DAC value >> 2, 6 dB lower: the unit's analog outputs carry the same signal with 6 dB more room
    //    (CLIPTEST recorded from the outputs stays clean up to +5 dB on the resampling scale).  Until 2026-11-02 the
    //    outputs used the resampling scale and clipped 6 dB too early (chords, MULTI COMP's make-up gain).
    // on_frame sees the frame on the resampling scale, unclamped; the output is that >> kOutputShift.
    int32_t a = l >> 1, b = r >> 1;
    if (on_frame) on_frame(a, b);
    const auto out = [](int32_t v) { return int16_t(std::clamp<int32_t>(v >> kOutputShift, -32768, 32767)); };
    const int16_t oa = out(a), ob = out(b);
    xs_.peak = std::max<uint64_t>(xs_.peak, std::max(std::abs(int(oa)), std::abs(int(ob))));
    for (int i = 0; i < 16; ++i) { const int32_t m = std::abs(impl_->chip.melo(i)); if (m > xs_.melo_peak[i]) xs_.melo_peak[i] = m; }
    ++xs_.samples;
    push_frame(oa, ob);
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
    if (due <= requested_) return;
    requested_ = due;
    submit({kRender, 0, due});
}

void Swp30Port::run_samples(size_t n) {
    Hold h(*this);
    for (size_t i = 0; i < n; ++i) run_one();
    flush_frames();
    offline_ += n;
}

size_t Swp30Port::frames_available() const {
    std::lock_guard<std::mutex> lk(frames_mu_);
    return (queue_.size() - queue_head_) / 2;
}

size_t Swp30Port::take(int16_t* out, size_t frames) {
    std::lock_guard<std::mutex> lk(frames_mu_);
    const size_t n = std::min(frames, (queue_.size() - queue_head_) / 2);
    std::memcpy(out, queue_.data() + queue_head_, n * 2 * sizeof(int16_t));
    queue_head_ += n * 2;
    if (queue_head_ == queue_.size()) { queue_.clear(); queue_head_ = 0; }
    return n;
}

int Swp30Port::sounding_voices() const { Hold h(const_cast<Swp30Port&>(*this)); return impl_->chip.sounding_voices(); }
int32_t Swp30Port::melo(int i) const { Hold h(const_cast<Swp30Port&>(*this)); return impl_->chip.melo(i & 15); }

// ---- commands and the render thread ---------------------------------------------------

void Swp30Port::exec(const Cmd& c) {
    switch (c.op) {
    case kRender: {
        if (c.b <= rendered_) break;
        const auto t0 = std::chrono::steady_clock::now();
        ++t_rendering;                                    // on_frame callbacks (the recorder) run inside this
        while (rendered_ < c.b) { run_one(); ++rendered_; }
        --t_rendering;
        flush_frames();
        xs_.render_s += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        break;
    }
    case kWrite: impl_->chip.write16(offs_t(c.a), uint16_t(c.b)); break;
    case kWaveWrite: {
        const offs_t a = offs_t((c.a >> 1) & 0x1FFFFFF);
        uint32_t w = impl_->chip.wave_dword_r(a);
        w = (c.a & 1) ? (w & 0x0000FFFFu) | (uint32_t(c.b) << 16) : (w & 0xFFFF0000u) | uint32_t(c.b);
        impl_->chip.wave_dword_w(a, w);
        break;
    }
    case kResetLine:
        if (c.a && !chip_in_reset_) impl_->chip.reset();
        chip_in_reset_ = c.a != 0;
        break;
    case kReset: impl_->chip.reset(); break;
    case kDramCfg: apply_dram_view(int(c.a)); break;
    }
}

namespace {
inline void cpu_relax() {
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield");
#endif
}
}  // namespace

void Swp30Port::submit(const Cmd& c) {
    if (!threaded_ || owned_here()) { exec(c); return; }
    const uint32_t h = head_.load(std::memory_order_relaxed);
    if (h - tail_.load(std::memory_order_acquire) == kRing) { Hold hold(*this); }   // full (rare): carry it all out now
    ring_[h & (kRing - 1)] = c;
    head_.store(h + 1, std::memory_order_seq_cst);
    if (sleeping_.load(std::memory_order_seq_cst)) {
        std::lock_guard<std::mutex> lk(mu_);
        work_cv_.notify_one();
    }
}

void Swp30Port::drain() {
    uint32_t t = tail_.load(std::memory_order_relaxed);
    for (;;) {
        const uint32_t h = head_.load(std::memory_order_acquire);
        if (t == h) break;
        while (t != h) { exec(ring_[t & (kRing - 1)]); ++t; }
        tail_.store(t, std::memory_order_release);
    }
}

// Holding the chip: busy_ taken by exchange.  The front end (the CPU's thread) then carries out whatever is queued
// itself, so a register read needs no hand-over when the render thread is idle.
void Swp30Port::acquire() {
    for (;;) {
        if (!busy_.exchange(true, std::memory_order_acquire)) break;
        const auto t0 = std::chrono::steady_clock::now();
        bool spun_out = false;
        for (unsigned i = 1; busy_.load(std::memory_order_relaxed); ++i) {
            cpu_relax();
            if (!(i & 63) && std::chrono::steady_clock::now() - t0 > std::chrono::microseconds(200)) { spun_out = true; break; }
        }
        if (spun_out) {
            std::unique_lock<std::mutex> lk(mu_);
            main_waiting_.store(true, std::memory_order_seq_cst);
            while (busy_.load(std::memory_order_seq_cst)) idle_cv_.wait(lk);
            main_waiting_.store(false, std::memory_order_relaxed);
        }
    }
    owner_.store(std::this_thread::get_id(), std::memory_order_relaxed);
    drain();
    hold_depth_ = 1;
}

void Swp30Port::release() {
    if (--hold_depth_) return;
    owner_.store(std::thread::id(), std::memory_order_relaxed);
    busy_.store(false, std::memory_order_release);
}

void Swp30Port::sync() { Hold h(*this); }

void Swp30Port::worker_loop() {
    for (;;) {
        {   // spin a while for the next command before sleeping (a wake-up through the condition costs microseconds)
            const auto t0 = std::chrono::steady_clock::now();
            for (unsigned i = 1; !pending(); ++i) {
                cpu_relax();
                if (!(i & 63) && std::chrono::steady_clock::now() - t0 > std::chrono::microseconds(100)) break;
            }
        }
        if (!pending()) {
            sleeping_.store(true, std::memory_order_seq_cst);
            {
                std::unique_lock<std::mutex> lk(mu_);
                while (!stop_ && head_.load(std::memory_order_seq_cst) == tail_.load(std::memory_order_relaxed)) work_cv_.wait(lk);
            }
            sleeping_.store(false, std::memory_order_relaxed);
            if (stop_) return;
            continue;
        }
        if (busy_.exchange(true, std::memory_order_acquire)) { cpu_relax(); continue; }   // the front end holds the chip
        owner_.store(std::this_thread::get_id(), std::memory_order_relaxed);
        drain();
        owner_.store(std::thread::id(), std::memory_order_relaxed);
        busy_.store(false, std::memory_order_seq_cst);
        if (main_waiting_.load(std::memory_order_seq_cst)) {
            std::lock_guard<std::mutex> lk(mu_);
            idle_cv_.notify_all();
        }
    }
}

void Swp30Port::set_threaded(bool on) {
    if (on == threaded_) return;
    if (on) {
        if (rec_) return;                                 // the recording numbers events by the front end's samples
        threaded_ = true;
        stop_ = false;
        worker_ = std::thread([this] { worker_loop(); });
        return;
    }
    sync();
    {
        std::lock_guard<std::mutex> lk(mu_);
        stop_ = true;
        work_cv_.notify_all();
    }
    worker_.join();
    threaded_ = false;
}

// ---- state (Machine::save_state) ----------------------------------------------------------------------------------
// The chip's own state is S-MU2000's (swp30_device::state, its state_io), carried here as one block; around it the
// sample RAM, the DRAM view and the time grid.  The wave ROM and the sine table are not state.
void Swp30Port::state(rs7000lcd::StateIO& s, std::shared_ptr<SampleCopy>* leave_out, size_t* at) {
    Hold h(*this);
    flush_frames();
    s.tag("swp30");
    auto& im = *impl_;
    constexpr uint32_t kChipStateVersion = 18;           // the newest swp30_device::state layout (17: the filter glides,
                                                         // 18: the volume glide)
    std::vector<uint8_t> chip;
    if (s.writing()) {
        state_io w(chip);
        w.set_version(kChipStateVersion);
        im.chip.state(w);
    }
    s.vec(chip);
    if (s.reading() && s.ok()) {
        state_io r(chip.data(), chip.size());
        r.set_version(load_chip_version);
        im.chip.state(r);
        if (!r.ok()) { s.fail("SWP30: " + r.error()); return; }
    }
    s.tag("smpram");
    uint64_t ram = im.sample_ram.size();
    s.v(ram);
    if (s.reading() && ram != im.sample_ram.size()) { s.fail("the sample memory size differs from this machine's"); return; }
    if (s.writing() && leave_out && copy_ && !copy_->held.exchange(true, std::memory_order_acquire)) {
        copy_dirty_pages(dirty_.size());
        *leave_out = copy_;
        *at = s.position();
    } else s.raw(im.sample_ram.data(), im.sample_ram.size());
    s.v(im.sample_ram_base);
    s.v(total_mb_); s.v(dram_cfg_);
    s.vec(im.alias_ram, 0x2000);
    s.v(chip_ns_); s.v(requested_); s.v(rendered_); s.v(chip_in_reset_); s.v(in_reset_); s.v(recording_);
    s.v(frames_begun_); s.v(offline_);
    {
        std::lock_guard<std::mutex> lk(frames_mu_);
        std::vector<int16_t> q;
        if (s.writing()) q.assign(queue_.begin() + std::ptrdiff_t(queue_head_), queue_.end());
        s.vec(q, uint64_t(kQueueMaxFrames) * 2 + 4096);
        if (s.reading()) { queue_ = std::move(q); queue_head_ = 0; }
    }
    if (s.reading() && !dirty_.empty()) {               // loaded past the chip: every page is to be copied again
        std::fill(dirty_.begin(), dirty_.end(), uint8_t(1));
        if (s.ok()) sync_sample_copy(dirty_.size());
    }
    if (s.reading() && s.ok()) {
        // the chip's pointers into the sample RAM (or the alias view) for the restored geometry
        const std::vector<uint8_t> alias = im.alias_ram;
        apply_dram_view(dram_cfg_);
        if (im.view == DramView::Alias && alias.size() == im.alias_ram.size()) im.alias_ram = alias;
    }
}

void SmiPort::state(rs7000lcd::StateIO& s) { s.tag("smi"); s.v(regs_); s.v(writes_); }

}  // namespace rs7000swp
