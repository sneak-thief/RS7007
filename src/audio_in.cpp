#include "rs7000swp/audio_in.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <thread>

#if defined(__unix__) || defined(__APPLE__)
#include <dlfcn.h>
#include <unistd.h>
#define RS7K_POSIX 1
#endif

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>
#define RS7K_WASAPI 1
#endif

namespace rs7000swp {

// ---------------------------------------------------------------------------------------------- WAV reader
namespace {
uint32_t le32(const unsigned char* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint16_t le16(const unsigned char* p) { return uint16_t(p[0] | p[1] << 8); }
int16_t sat16(double v) { return int16_t(std::lround(std::max(-32768.0, std::min(32767.0, v)))); }
}  // namespace

bool read_wav_stereo(const std::string& path, std::vector<int16_t>* lr, std::string* err, unsigned* src_rate, unsigned* src_channels) {
    auto fail = [&](const std::string& m) { if (err) *err = path + ": " + m; return false; };
    std::ifstream f(path, std::ios::binary);
    if (!f) return fail("cannot open");
    std::vector<unsigned char> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (d.size() < 12 || std::memcmp(d.data(), "RIFF", 4) || std::memcmp(d.data() + 8, "WAVE", 4)) return fail("not a WAV file (RIFF/WAVE)");
    unsigned fmt = 0, ch = 0, rate = 0, bits = 0, align = 0;
    const unsigned char* data = nullptr;
    size_t data_len = 0;
    for (size_t p = 12; p + 8 <= d.size();) {
        const uint32_t len = le32(&d[p + 4]);
        const size_t body = p + 8, avail = std::min<size_t>(len, d.size() - body);
        if (!std::memcmp(&d[p], "fmt ", 4) && avail >= 16) {
            fmt = le16(&d[body]); ch = le16(&d[body + 2]); rate = le32(&d[body + 4]); align = le16(&d[body + 12]); bits = le16(&d[body + 14]);
            if (fmt == 0xFFFE && avail >= 26) fmt = le16(&d[body + 24]);      // WAVE_FORMAT_EXTENSIBLE: the sub-format's tag
        } else if (!std::memcmp(&d[p], "data", 4)) {
            data = &d[body]; data_len = avail;
        }
        p = body + len + (len & 1);
    }
    if (!fmt) return fail("no fmt chunk");
    if (!data) return fail("no data chunk");
    const bool pcm = fmt == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
    const bool flt = fmt == 3 && (bits == 32 || bits == 64);
    if (!pcm && !flt) return fail("unsupported sample format (tag " + std::to_string(fmt) + ", " + std::to_string(bits) + " bits): use PCM or float");
    if (!ch || !rate || align < ch * (bits / 8)) return fail("bad fmt chunk");
    const size_t frames = data_len / align, bps = bits / 8;
    auto sample = [&](size_t fr, unsigned c) -> double {                // as 16-bit, unclamped
        const unsigned char* s = data + fr * align + c * bps;
        if (flt) { if (bits == 32) { float v; std::memcpy(&v, s, 4); return v * 32768.0; } double v; std::memcpy(&v, s, 8); return v * 32768.0; }
        switch (bits) {
        case 8: return (int(s[0]) - 128) * 256.0;
        case 16: return int16_t(le16(s));
        case 24: return int32_t(uint32_t(s[0]) << 8 | uint32_t(s[1]) << 16 | uint32_t(s[2]) << 24) / 65536.0;
        default: return int32_t(le32(s)) / 65536.0;
        }
    };
    const unsigned c1 = ch > 1 ? 1 : 0;
    lr->clear();
    if (rate == AudioInput::kRate) {
        lr->resize(frames * 2);
        for (size_t i = 0; i < frames; ++i) { (*lr)[2 * i] = sat16(sample(i, 0)); (*lr)[2 * i + 1] = sat16(sample(i, c1)); }
    } else if (frames) {
        const double step = double(rate) / AudioInput::kRate;              // source frames per output frame
        const size_t out = size_t(double(frames - 1) / step) + 1;
        lr->resize(out * 2);
        for (size_t i = 0; i < out; ++i) {
            const double x = i * step;
            const size_t a = size_t(x), b = std::min(a + 1, frames - 1);
            const double t = x - double(a);
            for (unsigned c = 0; c < 2; ++c) {
                const unsigned sc = c ? c1 : 0;
                (*lr)[2 * i + c] = sat16(sample(a, sc) * (1 - t) + sample(b, sc) * t);
            }
        }
    }
    if (src_rate) *src_rate = rate;
    if (src_channels) *src_channels = ch;
    return true;
}

// ---------------------------------------------------------------------------------------------- base
struct AudioInput::Thread { std::thread t; };

AudioInput::~AudioInput() { close(); }

void AudioInput::close() {
    if (!thread_) return;
    stop_ = true;
    if (thread_->t.joinable()) thread_->t.join();
    thread_.reset();
}

void AudioInput::start(size_t target_frames) {
    live_ = true;
    target_ = std::max<size_t>(64, target_frames);
    ring_.reset(new AudioRing(std::max<size_t>(kRate, target_ * 4)));
    thread_.reset(new Thread);
    thread_->t = std::thread([this] {
        while (!stop_.load())
            if (!pump()) { errors_++; failed_ = true; break; }
    });
}

void AudioInput::deliver(const int16_t* lr, size_t frames) {
    captured_ += frames;
    const size_t n = ring_->push(lr, frames);
    if (n < frames) dropped_in_ += frames - n;                            // full: nothing has been reading
}

void AudioInput::next(int16_t* l, int16_t* r) {
    ++read_;
    if (!live_) { generate(l, r); return; }
    *l = *r = 0;
    const bool ended = failed_.load();                                    // (what it delivered before is still played)
    size_t have = ring_->size();
    if (!primed_) {                                                       // let the queue build up to the target first
        if (have < target_ && !ended) return;
        primed_ = true;
    }
    if (have > target_ * 2) {                                             // behind: drop down to the target
        int16_t junk[2 * 256];
        while (have > target_) { const size_t k = ring_->pop(junk, std::min<size_t>(256, have - target_)); if (!k) break; skipped_ += k; have -= k; }
    }
    int16_t f[2];
    if (ring_->pop(f, 1)) { *l = f[0]; *r = f[1]; }
    else { ++missing_; primed_ = ended; }                                 // ran dry: build up again
}

void AudioInput::restart() {
    if (!live_) { rewind(); return; }
    int16_t junk[2 * 256];
    for (size_t k; (k = ring_->pop(junk, 256)) != 0;) skipped_ += k;
    primed_ = false;
}

AudioInput::Stats AudioInput::stats() const {
    Stats s;
    s.frames_read = read_; s.frames_missing = missing_; s.frames_skipped = skipped_ + dropped_in_.load();
    s.frames_captured = captured_; s.device_errors = errors_;
    return s;
}

std::string AudioInput::last_error() const { return failed_.load() ? error_ : std::string(); }

// ---------------------------------------------------------------------------------------------- sources
namespace {

class NullInput : public AudioInput {
public:
    NullInput() { desc_ = "silence"; }
};

class WavInput : public AudioInput {
public:
    bool open(const std::string& path, bool loop, std::string* err) {
        unsigned rate = 0, ch = 0;
        if (!read_wav_stereo(path, &lr_, err, &rate, &ch)) return false;
        loop_ = loop;
        char b[200];
        std::snprintf(b, sizeof b, " (%u Hz, %u channel%s, %.2f s%s)", rate, ch, ch == 1 ? "" : "s", lr_.size() / 2.0 / kRate,
                      loop ? ", looped" : ", once from the start each time the A/D input opens");
        desc_ = "WAV file " + path + b;
        return true;
    }
protected:
    void generate(int16_t* l, int16_t* r) override {
        const size_t n = lr_.size() / 2;
        if (pos_ >= n) { if (loop_ && n) pos_ = 0; else { *l = *r = 0; return; } }
        *l = lr_[2 * pos_]; *r = lr_[2 * pos_ + 1];
        ++pos_;
    }
    void rewind() override { pos_ = 0; }
private:
    std::vector<int16_t> lr_;
    size_t pos_ = 0;
    bool loop_ = false;
};

class SineInput : public AudioInput {
public:
    bool open(const std::string& args, std::string* err) {
        double hz = 440, db = -12;
        char side = 'B';
        char s[8] = {0};
        const int n = std::sscanf(args.c_str(), "%lf,%lf,%7s", &hz, &db, s);
        if (!args.empty() && n < 1) { if (err) *err = "sine:HZ[,DB[,L|R]]: cannot read '" + args + "'"; return false; }
        if (n == 3) side = char(std::toupper(static_cast<unsigned char>(s[0])));
        if (hz <= 0 || hz >= kRate / 2.0 || db > 0 || (side != 'B' && side != 'L' && side != 'R')) {
            if (err) *err = "sine:HZ[,DB[,L|R]]: HZ in 0..22050, DB <= 0, side L or R";
            return false;
        }
        step_ = 2 * 3.14159265358979323846 * hz / kRate;
        amp_ = 32767.0 * std::pow(10.0, db / 20);
        side_ = side;
        char b[120];
        std::snprintf(b, sizeof b, "sine %.1f Hz at %.1f dBFS%s", hz, db, side == 'L' ? ", left only" : side == 'R' ? ", right only" : "");
        desc_ = b;
        return true;
    }
protected:
    void generate(int16_t* l, int16_t* r) override {
        const int16_t v = sat16(amp_ * std::sin(step_ * double(pos_++)));
        *l = side_ == 'R' ? 0 : v;
        *r = side_ == 'L' ? 0 : v;
    }
    void rewind() override { pos_ = 0; }
private:
    double step_ = 0, amp_ = 0;
    uint64_t pos_ = 0;
    char side_ = 'B';
};

constexpr size_t kBlock = AudioInput::kRate / 200;                      // 5 ms

#ifdef RS7K_POSIX
class CommandInput : public AudioInput {
public:
    ~CommandInput() override {
        stop_ = true;
        if (pipe_) ::pclose(pipe_);                                      // ends a blocked fread (the program exits)
        close();
    }
    bool open(const std::string& cmd, size_t target, std::string* err) {
        std::signal(SIGPIPE, SIG_IGN);
        pipe_ = ::popen(cmd.c_str(), "r");
        if (!pipe_) { if (err) *err = "cannot start: " + cmd; return false; }
        desc_ = "command: " + cmd;
        start(target);
        return true;
    }
protected:
    bool pump() override {
        unsigned char b[kBlock * 4];
        const size_t n = std::fread(b, 4, kBlock, pipe_);
        if (n == 0) { error_ = std::feof(pipe_) ? "the input command ended" : std::string("reading the input command: ") + std::strerror(errno); return false; }
        int16_t lr[kBlock * 2];
        for (size_t i = 0; i < n * 2; ++i) lr[i] = int16_t(uint16_t(b[2 * i] | b[2 * i + 1] << 8));
        deliver(lr, n);
        return true;
    }
private:
    FILE* pipe_ = nullptr;
};

// The few libpulse-simple declarations needed (as for the output, loaded at run time).
struct pa_simple;
struct PaSampleSpec { int format; uint32_t rate; uint8_t channels; };
struct PaBufferAttr { uint32_t maxlength, tlength, prebuf, minreq, fragsize; };
constexpr int kPaSampleS16LE = 3, kPaStreamRecord = 2;
using pa_simple_new_t = pa_simple* (*)(const char*, const char*, int, const char*, const char*, const PaSampleSpec*,
                                       const void*, const PaBufferAttr*, int*);
using pa_simple_read_t = int (*)(pa_simple*, void*, size_t, int*);
using pa_simple_free_t = void (*)(pa_simple*);
using pa_strerror_t = const char* (*)(int);

class PulseInput : public AudioInput {
public:
    ~PulseInput() override {
        close();                                                         // pa_simple_read returns within a block
        if (s_ && free_) free_(s_);
        if (lib_) ::dlclose(lib_);
    }
    bool open(const std::string& source, unsigned latency_ms, size_t target, std::string* err) {
        lib_ = ::dlopen("libpulse-simple.so.0", RTLD_NOW | RTLD_GLOBAL);
        if (!lib_) { if (err) *err = "libpulse-simple.so.0 not found (install the libpulse0 package), or use --audio-in cmd:..."; return false; }
        auto sym = [&](const char* n) { return ::dlsym(lib_, n); };
        new_ = reinterpret_cast<pa_simple_new_t>(sym("pa_simple_new"));
        read_ = reinterpret_cast<pa_simple_read_t>(sym("pa_simple_read"));
        free_ = reinterpret_cast<pa_simple_free_t>(sym("pa_simple_free"));
        strerror_ = reinterpret_cast<pa_strerror_t>(sym("pa_strerror"));
        if (!new_ || !read_ || !free_) { if (err) *err = "libpulse-simple.so.0 lacks the pa_simple_* functions"; return false; }
        PaSampleSpec ss{kPaSampleS16LE, kRate, 2};
        const uint32_t none = 0xFFFFFFFFu;
        // fragsize: how much the server collects before handing it over (a quarter of the latency, at least a block)
        PaBufferAttr attr{none, none, none, none, uint32_t(std::max<size_t>(kBlock, size_t(latency_ms) * kRate / 4000) * 4)};
        int e = 0;
        s_ = new_(nullptr, "RS7000 emulator", kPaStreamRecord, source.empty() ? nullptr : source.c_str(), "SAMPLING INPUT", &ss, nullptr, &attr, &e);
        if (!s_) {
            if (err) {
                *err = std::string("cannot open the PulseAudio recording stream: ") + (strerror_ ? strerror_(e) : "error " + std::to_string(e));
                if (!std::getenv("PULSE_SERVER")) *err += " (PULSE_SERVER is not set; under WSL2 it is normally unix:/mnt/wslg/PulseServer)";
            }
            return false;
        }
        desc_ = "PulseAudio" + (source.empty() ? std::string(" (default source)") : " source " + source);
        start(target);
        return true;
    }
protected:
    bool pump() override {
        int16_t lr[kBlock * 2];
        int e = 0;
        if (read_(s_, lr, sizeof lr, &e) < 0) { error_ = std::string("PulseAudio read failed: ") + (strerror_ ? strerror_(e) : std::to_string(e)); return false; }
        deliver(lr, kBlock);
        return true;
    }
private:
    void* lib_ = nullptr;
    pa_simple* s_ = nullptr;
    pa_simple_new_t new_ = nullptr;
    pa_simple_read_t read_ = nullptr;
    pa_simple_free_t free_ = nullptr;
    pa_strerror_t strerror_ = nullptr;
};
#endif

#ifdef RS7K_WASAPI
// Shared-mode WASAPI capture, 44.1 kHz 16-bit stereo converted by Windows (AUTOCONVERTPCM).  Polled every few ms
// (event-driven loopback capture is unreliable on older Windows 10 builds: no events while nothing plays).
static const GUID kInClsidEnum = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID kInIidEnum = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const GUID kInIidClient = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
static const GUID kInIidCapture = {0xC8ADBD64, 0xE71E, 0x48A0, {0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17}};
static const GUID kInSubtypePcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

static const PROPERTYKEY kInFriendlyName = {{0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14};

std::string in_hr(HRESULT hr) {
    char b[64];
    std::snprintf(b, sizeof b, "0x%08lX", static_cast<unsigned long>(hr));
    char m[256] = {0};
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, DWORD(hr), 0, m, sizeof m, nullptr);
    std::string t(m);
    while (!t.empty() && (t.back() == '\n' || t.back() == '\r' || t.back() == ' ' || t.back() == '.')) t.pop_back();
    return t.empty() ? std::string(b) : t + " (" + b + ")";
}
std::string in_narrow(const wchar_t* w) {
    if (!w) return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n > 0 ? n - 1 : 0), '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}
std::string in_lower(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c + 32); return s; }

class WasapiInput : public AudioInput {
public:
    ~WasapiInput() override {
        close();
        if (client_) client_->Stop();
        if (capture_) capture_->Release();
        if (client_) client_->Release();
        if (device_) device_->Release();
        if (enum_) enum_->Release();
        if (com_) CoUninitialize();
    }
    bool open(const std::string& want, bool loopback, unsigned latency_ms, size_t target, std::string* err) {
        auto fail = [&](const std::string& what, HRESULT hr) { if (err) *err = "WASAPI input: " + what + ": " + in_hr(hr); return false; };
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        com_ = SUCCEEDED(hr);
        if (FAILED(hr = CoCreateInstance(kInClsidEnum, nullptr, CLSCTX_ALL, kInIidEnum, reinterpret_cast<void**>(&enum_)))) return fail("no device enumerator", hr);
        const EDataFlow flow = loopback ? eRender : eCapture;
        std::string name, names;
        IMMDeviceCollection* col = nullptr;
        if (SUCCEEDED(enum_->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &col))) {
            UINT n = 0;
            col->GetCount(&n);
            LPWSTR def_id = nullptr;
            IMMDevice* def = nullptr;
            if (want.empty() && SUCCEEDED(enum_->GetDefaultAudioEndpoint(flow, eConsole, &def))) { def->GetId(&def_id); def->Release(); }
            for (UINT i = 0; i < n; ++i) {
                IMMDevice* d = nullptr;
                if (FAILED(col->Item(i, &d))) continue;
                std::string nm = "device " + std::to_string(i);
                IPropertyStore* ps = nullptr;
                if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps))) {
                    PROPVARIANT v;
                    PropVariantInit(&v);
                    if (SUCCEEDED(ps->GetValue(kInFriendlyName, &v)) && v.vt == VT_LPWSTR) nm = in_narrow(v.pwszVal);
                    PropVariantClear(&v);
                    ps->Release();
                }
                LPWSTR id = nullptr;
                d->GetId(&id);
                const bool match = want.empty() ? (def_id && id && wcscmp(id, def_id) == 0) : in_lower(nm).find(in_lower(want)) != std::string::npos;
                CoTaskMemFree(id);
                if (match && !device_) { device_ = d; name = nm; continue; }
                names += "\n    " + nm;
                d->Release();
            }
            CoTaskMemFree(def_id);
            col->Release();
        }
        if (!device_) {
            if (err) *err = std::string("WASAPI input: no ") + (loopback ? "output" : "recording") + " device" +
                            (want.empty() ? std::string(" (no default)") : " matches '" + want + "'") + "; the devices are:" + (names.empty() ? std::string(" (none)") : names);
            return false;
        }
        if (FAILED(hr = device_->Activate(kInIidClient, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client_)))) return fail("cannot open the device", hr);
        WAVEFORMATEXTENSIBLE f{};
        f.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        f.Format.nChannels = 2;
        f.Format.nSamplesPerSec = kRate;
        f.Format.wBitsPerSample = 16;
        f.Format.nBlockAlign = 4;
        f.Format.nAvgBytesPerSec = kRate * 4;
        f.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
        f.Samples.wValidBitsPerSample = 16;
        f.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
        f.SubFormat = kInSubtypePcm;
        const REFERENCE_TIME buffer = REFERENCE_TIME(std::max(40u, latency_ms)) * 10000;
        DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        if (loopback) flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
        if (FAILED(hr = client_->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, buffer, 0, reinterpret_cast<WAVEFORMATEX*>(&f), nullptr)))
            return fail("cannot start a 44.1 kHz stereo capture stream", hr);
        if (FAILED(hr = client_->GetService(kInIidCapture, reinterpret_cast<void**>(&capture_)))) return fail("no capture client", hr);
        if (FAILED(hr = client_->Start())) return fail("Start", hr);
        desc_ = (loopback ? "WASAPI loopback of " : "WASAPI ") + (name.empty() ? std::string("default device") : name);
        start(target);
        return true;
    }
protected:
    bool pump() override {
        if (!thread_com_) { CoInitializeEx(nullptr, COINIT_MULTITHREADED); thread_com_ = true; }
        UINT32 packet = 0;
        HRESULT hr = capture_->GetNextPacketSize(&packet);
        if (FAILED(hr)) { error_ = "WASAPI input: " + in_hr(hr); return false; }
        if (!packet) { Sleep(3); return true; }
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD fl = 0;
        if (FAILED(hr = capture_->GetBuffer(&data, &frames, &fl, nullptr, nullptr))) { error_ = "WASAPI input: " + in_hr(hr); return false; }
        if (fl & AUDCLNT_BUFFERFLAGS_SILENT) { buf_.assign(size_t(frames) * 2, 0); deliver(buf_.data(), frames); }
        else deliver(reinterpret_cast<const int16_t*>(data), frames);
        capture_->ReleaseBuffer(frames);
        return true;
    }
private:
    bool com_ = false, thread_com_ = false;
    IMMDeviceEnumerator* enum_ = nullptr;
    IMMDevice* device_ = nullptr;
    IAudioClient* client_ = nullptr;
    IAudioCaptureClient* capture_ = nullptr;
    std::vector<int16_t> buf_;
};
#endif

}  // namespace

std::unique_ptr<AudioInput> AudioInput::open(const std::string& spec, unsigned latency_ms, std::string* err) {
    latency_ms = std::max(20u, std::min(2000u, latency_ms));
    const size_t target = size_t(latency_ms) * kRate / 1000;
    auto rest = [&](size_t n) { return spec.size() > n ? spec.substr(n) : std::string(); };
    if (spec == "null" || spec == "none") return std::unique_ptr<AudioInput>(new NullInput);
    if (spec.rfind("wav:", 0) == 0 && spec.size() > 4) {
        std::string path = spec.substr(4);
        bool loop = false;
        if (path.size() > 5 && path.compare(path.size() - 5, 5, ",loop") == 0) { loop = true; path.resize(path.size() - 5); }
        std::unique_ptr<WavInput> in(new WavInput);
        if (!in->open(path, loop, err)) return nullptr;
        return in;
    }
    if (spec == "sine" || spec.rfind("sine:", 0) == 0) {
        std::unique_ptr<SineInput> in(new SineInput);
        if (!in->open(rest(5), err)) return nullptr;
        return in;
    }
#ifdef RS7K_POSIX
    if (spec == "pulse" || spec.rfind("pulse:", 0) == 0) {
        std::unique_ptr<PulseInput> in(new PulseInput);
        if (!in->open(rest(6), latency_ms, target, err)) return nullptr;
        return in;
    }
    if (spec.rfind("cmd:", 0) == 0 && spec.size() > 4) {
        std::unique_ptr<CommandInput> in(new CommandInput);
        if (!in->open(spec.substr(4), target, err)) return nullptr;
        return in;
    }
#endif
#ifdef RS7K_WASAPI
    if (spec == "wasapi-loopback" || spec.rfind("wasapi-loopback:", 0) == 0) {
        std::unique_ptr<WasapiInput> in(new WasapiInput);
        if (!in->open(rest(16), true, latency_ms, target, err)) return nullptr;
        return in;
    }
    if (spec == "wasapi" || spec.rfind("wasapi:", 0) == 0 || spec == "default") {
        std::unique_ptr<WasapiInput> in(new WasapiInput);
        if (!in->open(spec.rfind("wasapi:", 0) == 0 ? rest(7) : std::string(), false, latency_ms, target, err)) return nullptr;
        return in;
    }
    if (err) *err = "unknown audio input '" + spec + "' (on Windows: wasapi[:NAME], wasapi-loopback[:NAME], wav:FILE[,loop], sine:HZ[,DB[,L|R]] or null)";
    return nullptr;
#else
    if (err) *err = "unknown audio input '" + spec + "' (use pulse[:SOURCE], cmd:COMMAND, wav:FILE[,loop], sine:HZ[,DB[,L|R]] or null)";
    return nullptr;
#endif
}

}  // namespace rs7000swp
