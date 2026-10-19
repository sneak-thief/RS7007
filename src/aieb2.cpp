#include "rs7000swp/aieb2.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace rs7000swp {

const char* const Aieb2::kChannelNames[kChannels] = {"AS1", "AS2", "AS3", "AS4", "AS5", "AS6", "DIGITAL-L", "DIGITAL-R"};

Aieb2::~Aieb2() { close_wav(); }

uint32_t Aieb2::read(uint32_t, unsigned size) { return size >= 4 ? 0xFFFFFFFFu : (1u << (8 * size)) - 1; }

void Aieb2::write(uint32_t offset, unsigned, uint32_t value) {
    if (offset != 0) return;
    const uint8_t v = uint8_t(value), old = ctrl_;
    ++stats_.control_writes;
    // serial control: data (bit 4) is taken on the rising edge of the clock (bit 0); a word ends when a chip select
    // (bit 1 or 3) goes high again [I]
    if (!(old & 0x01) && (v & 0x01)) {
        shift_ = (shift_ << 1) | ((v >> 4) & 1);
        if (nbits_ < 32) ++nbits_;
    }
    const uint8_t cs_rise = uint8_t(~old & v & 0x0A);
    if (cs_rise && nbits_) {
        words_.push_back(Word{uint8_t(old & 0x0A), nbits_, shift_});
        if (words_.size() > 64) words_.erase(words_.begin());
        ++stats_.serial_words;
        shift_ = 0;
        nbits_ = 0;
    }
    ctrl_ = v;
}

void Aieb2::sample(const int32_t melo[16], int16_t out[kChannels]) {
    for (int i = 0; i < 6; ++i) out[i] = to16(melo[8 + i]);    // MEL0..MEL2: AS1..AS6
    out[6] = to16(melo[14]);                                   // MEL3: the stereo mix to the DIT2
    out[7] = to16(melo[15]);
    for (int i = 0; i < kChannels; ++i) stats_.peak[i] = std::max(stats_.peak[i], std::abs(int(out[i])));
    ++stats_.frames;
    if (wav_) {
        wav_buf_.insert(wav_buf_.end(), out, out + kChannels);
        if (wav_buf_.size() >= size_t(kChannels) * 4410) {      // write every 0.1 s
            for (int16_t s : wav_buf_) { const uint8_t b[2] = {uint8_t(s), uint8_t(uint16_t(s) >> 8)}; std::fwrite(b, 1, 2, wav_); }
            wav_frames_ += wav_buf_.size() / kChannels;
            wav_buf_.clear();
        }
    }
}

static void put16(std::FILE* f, uint16_t v) { const uint8_t b[2] = {uint8_t(v), uint8_t(v >> 8)}; std::fwrite(b, 1, 2, f); }
static void put32(std::FILE* f, uint32_t v) { put16(f, uint16_t(v)); put16(f, uint16_t(v >> 16)); }

bool Aieb2::open_wav(const std::string& path, std::string* err) {
    close_wav();
    wav_ = std::fopen(path.c_str(), "wb");
    if (!wav_) { if (err) *err = "cannot create " + path; return false; }
    wav_frames_ = 0;
    flush_wav_header();
    return true;
}

// WAVE_FORMAT_EXTENSIBLE, 8 channels, 16-bit PCM, no speaker mask (the channels are AS1..AS6, DIGITAL L/R).
void Aieb2::flush_wav_header() {
    const uint32_t data = uint32_t(std::min<uint64_t>(wav_frames_ * kChannels * 2, 0xFFFFFFFFu - 80));
    std::fseek(wav_, 0, SEEK_SET);
    std::fwrite("RIFF", 1, 4, wav_); put32(wav_, 4 + 8 + 40 + 8 + data);
    std::fwrite("WAVE", 1, 4, wav_);
    std::fwrite("fmt ", 1, 4, wav_); put32(wav_, 40);
    put16(wav_, 0xFFFE); put16(wav_, kChannels); put32(wav_, 44100); put32(wav_, 44100 * kChannels * 2);
    put16(wav_, kChannels * 2); put16(wav_, 16);
    put16(wav_, 22); put16(wav_, 16); put32(wav_, 0);           // cbSize, valid bits, channel mask (none)
    static const uint8_t pcm_guid[16] = {0x01, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71};
    std::fwrite(pcm_guid, 1, 16, wav_);
    std::fwrite("data", 1, 4, wav_); put32(wav_, data);
    std::fseek(wav_, 0, SEEK_END);
}

void Aieb2::close_wav() {
    if (!wav_) return;
    for (int16_t s : wav_buf_) put16(wav_, uint16_t(s));
    wav_frames_ += wav_buf_.size() / kChannels;
    wav_buf_.clear();
    flush_wav_header();
    std::fclose(wav_);
    wav_ = nullptr;
}

}  // namespace rs7000swp
