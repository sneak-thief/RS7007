#include "rs7000lcd/fast_io.hpp"

#include <cstring>

#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/sh3_cpu.hpp"

namespace rs7000lcd {

namespace {

// OS V1.22 code as it sits in RAM (flash offset = RAM address - 0x8C000000 + 0x10000), literal pools included.
// RAM 0x8C1303CC..0x8C130404: set the card time-out (0x1303CC), the ready wait's tick (0x1303D6), its literals.
const uint8_t kTickCode[] = {
    0xd3,0x0c,0x00,0x0b,0x23,0x41,0x00,0x0b,0x00,0x09,0x2f,0xe6,0x4f,0x22,0xde,0x09,0x63,0xe1,0x23,0x38,0x8b,0x03,0xe0,0x00,
    0x4f,0x26,0x00,0x0b,0x6e,0xf6,0xbf,0xdb,0xe4,0x01,0xe0,0x01,0x63,0xe1,0x73,0xff,0x2e,0x31,0x4f,0x26,0x00,0x0b,0x6e,0xf6,
    0x8c,0x10,0xea,0x84,0x8c,0x58,0x14,0x84};
constexpr uint32_t kTickBase = 0x8C1303CCu;
// RAM 0x8C1303A4..: the wait the tick calls (a one-tick TMU2 delay at 0x8C10EA84), only checked to be what it was
const uint8_t kTickWait[] = {0x2f,0xe6,0x4f,0x22,0xde,0x14,0x7f,0xfc,0x63,0xf3,0x73,0x02,0xa0,0x05,0x23,0x41,0x4e,0x0b,0xe4,0x01};
constexpr uint32_t kTickWaitBase = 0x8C1303A4u;
// RAM 0x8C130AE0..0x8C130BA8: page read (0x130AE0), page write (0x130B30), a 16-bit read, their literal pool.
const uint8_t kPageCode[] = {
    0xd2,0x2f,0xe1,0x03,0x60,0x20,0x60,0x0c,0x21,0x08,0x8f,0x03,0xe7,0x00,0x91,0x50,0xa0,0x01,0x00,0x09,0x91,0x4e,0x41,0x15,
    0xd6,0x2a,0x8b,0x05,0x63,0x60,0x24,0x30,0x77,0x01,0x37,0x13,0x8f,0xfa,0x74,0x01,0xd3,0x25,0xe4,0x03,0x60,0x30,0x60,0x0c,
    0x24,0x08,0x8f,0x02,0xe7,0x00,0xa0,0x01,0xe4,0x08,0xe4,0x10,0x44,0x15,0x8b,0x05,0x62,0x60,0x25,0x20,0x77,0x01,0x37,0x43,
    0x8f,0xfa,0x75,0x01,0x00,0x0b,0x00,0x09,0xd3,0x1b,0xe1,0x03,0x60,0x30,0x60,0x0c,0x21,0x08,0x8f,0x03,0xe7,0x00,0x91,0x28,
    0xa0,0x01,0x00,0x09,0x91,0x26,0x41,0x15,0xd6,0x16,0x8b,0x04,0x63,0x44,0x77,0x01,0x37,0x13,0x8f,0xfb,0x26,0x30,0xe4,0x03,
    0xd3,0x11,0x60,0x30,0x60,0x0c,0x24,0x08,0x8f,0x02,0xe7,0x00,0xa0,0x01,0xe4,0x08,0xe4,0x10,0x44,0x15,0x8b,0x04,0x77,0x01,
    0x63,0x54,0x37,0x43,0x8f,0xfb,0x26,0x30,0x00,0x0b,0x00,0x09,0xd5,0x09,0x63,0x50,0x63,0x3c,0x43,0x18,0x24,0x31,0x62,0x50,
    0x62,0x2c,0x63,0x41,0x23,0x2b,0x00,0x0b,0x24,0x31,0x01,0x00,0x02,0x00,0xff,0xff,0x8c,0x13,0x03,0xd2,0x8c,0x12,0x2a,0x6e,
    0x8c,0x58,0x14,0x89,0xb8,0x08,0x00,0x00};
constexpr uint32_t kPageBase = 0x8C130AE0u;
// RAM 0x8C185B34..0x8C185BB2: the sample upload loop of the wave write routine (0x8C1859D0), and the literal
// 0xB404061E at 0x8C185C08.
const uint8_t kWaveCode[] = {
    0x60,0xd3,0x88,0x01,0x89,0x07,0x60,0xd3,0x88,0x03,0x8b,0x0e,0xa0,0x03,0x00,0x09,0x62,0x71,0x62,0x2d,0x2e,0x22,0x63,0x61,
    0x63,0x3d,0x23,0x88,0x8b,0xf8,0x63,0x45,0x2a,0x31,0x62,0x71,0x62,0x2d,0x75,0xff,0x2e,0x22,0x60,0xd3,0x88,0x02,0x89,0x07,
    0x60,0xd3,0x88,0x03,0x8b,0x0f,0xa0,0x03,0x00,0x09,0x62,0x71,0x62,0x2d,0x2e,0x22,0x63,0x61,0x63,0x3d,0x23,0xc8,0x8b,0xf8,
    0x63,0x45,0xd2,0x22,0x22,0x31,0x61,0x71,0x61,0x1d,0x75,0xff,0x2e,0x12,0x2d,0xd8,0x8b,0x0f,0xa0,0x03,0x00,0x09,0x63,0x71,
    0x63,0x3d,0x2e,0x32,0x62,0x61,0x62,0x2d,0x22,0xb9,0x32,0xb0,0x89,0xf7,0x63,0x45,0x2a,0x31,0x62,0x71,0x62,0x2d,0x75,0xff,
    0x2e,0x22,0x25,0x58,0x8b,0xc0};
constexpr uint32_t kWaveBase = 0x8C185B34u;
const uint8_t kWaveLit[] = {0xb4,0x04,0x06,0x1e};
constexpr uint32_t kWaveLitAt = 0x8C185C08u;

// RAM 0x8C10120E..0x8C10124A: the SCSI driver's wait (r4 x 500 counts of TMU2), and its literals 500 / 0xFEAC
// (0x8C1012E6) and 50000 (0x8C1012F0, the counter's reload value).
const uint8_t kScsiCode[] = {
    0x4f,0x12,0x93,0x69,0x24,0x3e,0x97,0x68,0x04,0x1a,0x55,0x71,0x66,0x53,0x35,0x42,0x8f,0x02,0x36,0x48,0xa0,0x02,0x64,0x63,
    0xd4,0x32,0x34,0x6c,0x35,0x46,0x8b,0x06,0x56,0x71,0x35,0x62,0x8b,0x08,0x36,0x46,0x89,0xfa,0xa0,0x05,0x00,0x09,0x56,0x71,
    0x36,0x46,0x89,0xfc,0x36,0x56,0x8b,0xfa,0x00,0x0b,0x4f,0x16};
constexpr uint32_t kScsiBase = 0x8C10120Eu;
const uint8_t kScsiLit1[] = {0x01,0xf4,0xfe,0xac};
const uint8_t kScsiLit2[] = {0x00,0x00,0xc3,0x50};

// RAM 0x8C12F8CC..0x8C12F9C8: the SmartMedia ECC of 256 bytes (0x8C12F954) and its bit-packing helper
// (0x8C12F8CC); literals 0x0080 / 0x0100 at 0x8C12FA14.
const uint8_t kEccCode[] = {
    0x2f,0xe6,0xe0,0x00,0x2f,0xd6,0x2f,0xc6,0x2f,0xb6,0xec,0x04,0x2f,0x96,0x6b,0x03,0x99,0x9a,0x6d,0x93,0x27,0x00,0x6e,0x93,
    0x26,0x00,0x63,0x5c,0x62,0xdc,0x23,0x28,0x89,0x02,0x62,0x60,0x22,0xeb,0x26,0x20,0x6e,0xec,0x4e,0x01,0x62,0x4c,0x63,0xdc,
    0x22,0x38,0x89,0x02,0x63,0x60,0x23,0xeb,0x26,0x30,0x6e,0xec,0x4e,0x01,0x6d,0xdc,0x4d,0x01,0x7b,0x01,0x62,0xbc,0x32,0xc3,
    0x8b,0xe7,0x66,0x93,0x6b,0x03,0x6e,0xdc,0x62,0x5c,0x22,0xe8,0x89,0x02,0x61,0x70,0x21,0x6b,0x27,0x10,0x66,0x6c,0x46,0x01,
    0x62,0x4c,0x22,0xe8,0x89,0x02,0x61,0x70,0x21,0x6b,0x27,0x10,0x66,0x6c,0x46,0x01,0x6d,0xe3,0x4d,0x21,0x7b,0x01,0x62,0xbc,
    0x32,0xc3,0x8b,0xe8,0x69,0xf6,0x6b,0xf6,0x6c,0xf6,0x6d,0xf6,0x00,0x0b,0x6e,0xf6,0x2f,0xd6,0x60,0x53,0x91,0x5d,0x2f,0xc6,
    0x2f,0xb6,0xec,0x40,0x2f,0xa6,0x2f,0x96,0x2f,0x86,0x69,0x73,0x4f,0x22,0x68,0x63,0xe7,0x00,0x6b,0x73,0x6a,0x73,0x6d,0x73,
    0x66,0x73,0xe3,0x3f,0x07,0x6c,0x67,0x7c,0x37,0x4c,0x67,0x70,0x23,0x79,0x67,0x7c,0x27,0xc8,0x8d,0x03,0x2d,0x3a,0x2b,0x6a,
    0x63,0x67,0x2a,0x3a,0x76,0x01,0x36,0x12,0x8b,0xef,0x67,0x93,0x66,0x83,0x65,0xb3,0xbf,0x96,0x64,0xa3,0x62,0x80,0x60,0xdc,
    0x62,0x27,0x60,0x07,0x28,0x20,0x40,0x08,0x63,0x90,0xcb,0x03,0x63,0x37,0x29,0x30,0x52,0xf7,0x22,0x00,0x4f,0x26,0x68,0xf6,
    0x69,0xf6,0x6a,0xf6,0x6b,0xf6,0x6c,0xf6,0x00,0x0b,0x6d,0xf6};
// RAM 0x8C183B2A..0x8C183B4E: the delay routine (r4 = sample periods), a busy-wait on SWP30 register 0x30F
// (0xB400061E), which ticks once per sample period; literals 0xB400061E and 0x10000 (the wrap) at 0x8C183BB4.
const uint8_t kDelayCode[] = {
    0xd7,0x22,0x65,0x71,0xd1,0x22,0x66,0x5d,0x65,0x71,0x63,0x5d,0x36,0x37,0x8b,0x03,0x60,0x5d,0x30,0x68,0xa0,0x02,0x30,0x1c,
    0x60,0x5d,0x30,0x68,0x63,0x4d,0x30,0x32,0x8b,0xf2,0x00,0x0b,0x00,0x09};
constexpr uint32_t kDelayBase = 0x8C183B2Au;
constexpr uint32_t kDelayLoop = 0x8C183B32u;   // the loop head: r6 = counter at entry, r4 = periods to wait
const uint8_t kDelayLit[] = {0xb4,0x00,0x06,0x1e,0x00,0x01,0x00,0x00};
constexpr uint32_t kDelayLitAt = 0x8C183BB4u;

// RAM 0x8C0E04F0..0x8C0E0511: the idle task's loop (task 5, entry 0x8C0E04EA, priority 11, the lowest; traced with
// cre_tsk).  wup_tsk(11) wakes the sequencer task (TRAPA #31, r0 = -39, r4 = 11); then, if the byte at 0x8C527BE4 is
// set, it clears it and sets bit 1 of event flag 2 (unless the byte at 0x8C52652A is 3); and round again.
const uint8_t kIdleCode[] = {
    0xe4,0x0b,0xe0,0xd9,0xc3,0x1f,0x62,0x10,0x22,0x28,0x89,0xf9,0x21,0xd0,0x60,0xc0,0x60,0x0c,0x88,0x03,0x89,0xf4,0xe5,0x01,
    0xe4,0x02,0xe0,0xd0,0xc3,0x1f,0xaf,0xef,0x00,0x09};
constexpr uint32_t kIdleLoop = 0x8C0E04F0u;
const uint8_t kIdleLit[] = {0x8c,0x52,0x65,0x2a,0x8c,0x52,0x7b,0xe4};
constexpr uint32_t kIdleLitAt = 0x8C0E0584u;
constexpr uint32_t kIdleFlag = 0x8C527BE4u;

// RAM 0x8C0E0622..0x8C0E065D: two paths of the sequencer's timer interrupt handler (TMU1, vector 0x420, handler
// 0x8C0E058C as def_inh installs it), internal sync, the transport running.  It runs once per sequencer tick (480 per
// quarter note).  On every 20th tick (a MIDI clock) it comes through 0x8C0E0622: tick count + 1, clock count + 1 and
// wup_tsk(11), the sequencer task (TRAPA #31, r0 = -39, r4 = 11).  On the other 19 it comes through 0x8C0E064A: the
// same two counts, and no wake-up.  Both then add 1 to the timer count and leave.
const uint8_t kSeqTickCode[] = {
    0xe4,0x0b,0x61,0xe0,0xe0,0xd9,0x71,0x01,0x2e,0x10,0x63,0xc2,0x73,0x01,0x2c,0x32,0xc3,0x1f,0x62,0xd2,0x72,0x01,0xa0,0x72,
    0x2d,0x22,0x61,0xe0,0x61,0x1c,0x31,0x63,0x89,0x6d,0x61,0xb1,0x21,0x18,0x89,0x05,0x60,0xe0,0x70,0x01,0x2e,0x00,0x62,0xc2,
    0x72,0x01,0x2c,0x22,0x63,0xd2,0x73,0x01,0xa0,0x61,0x2d,0x32};
constexpr uint32_t kTickWakePath = 0x8C0E0622u, kTickQuietPath = 0x8C0E064Au;

constexpr uint32_t kEccBase = 0x8C12F8CCu;
const uint8_t kEccLit[] = {0x00,0x80,0x01,0x00};
constexpr uint32_t kEccLitAt = 0x8C12FA14u;

constexpr uint32_t kTimeout = 0x8C581484u;    // u16: ticks left before the card driver gives up
constexpr uint32_t kGeometry = 0x8C581489u;   // u8: bits 1-0 non-zero = 512-byte pages (else 256)
constexpr uint32_t kDataPort = 0xB8080000u;   // the card's data port
constexpr uint32_t kWaveStatus = 0xB40407FEu, kWaveDataA = 0xB404061Cu, kWaveDataB = 0xB404061Eu;
constexpr uint32_t kSwpCounter = 0xB400021Eu, kSwpCounterCopy = 0x8C5B9494u;

inline uint32_t sx8(uint32_t v) { return uint32_t(int32_t(int8_t(v))); }
inline uint32_t sx16(uint32_t v) { return uint32_t(int32_t(int16_t(v))); }

}  // namespace

void FastIo::install_idle(Sh3Cpu& cpu, Sh3Bus& b) {
    bus = &b;
    cpu.add_native(kIdleLoop, [this](Sh3Cpu& c) { return idle_wait(c); });
}

void FastIo::install_tick_wake(Sh3Cpu& cpu, Sh3Bus& b) {
    bus = &b;
    cpu.add_native(kTickQuietPath, [this](Sh3Cpu& c) { return tick_wake(c); });
}

bool FastIo::code_is(uint32_t ram, const uint8_t* bytes, uint32_t n) const {
    if (((ram & 0xFFFu) + n) > 0x1000u) return false;
    const uint8_t* page = bus->page_for_fetch(ram);
    return page && std::memcmp(page + (ram & 0xFFFu), bytes, n) == 0;
}

void FastIo::install(Sh3Cpu& cpu, Sh3Bus& b, std::function<void()> ready, std::function<void(uint64_t)> scsi) {
    bus = &b;
    card_ready = std::move(ready);
    scsi_wait = std::move(scsi);
    cpu.add_native(kEcc, [this](Sh3Cpu& c) { return ecc(c); });
    cpu.add_native(kScsiWait, [this](Sh3Cpu& c) { return scsi_wait_native(c); });
    cpu.add_native(kCardTick, [this](Sh3Cpu& c) { return card_tick(c); });
    cpu.add_native(kPageRead, [this](Sh3Cpu& c) { return page_read(c); });
    cpu.add_native(kPageWrite, [this](Sh3Cpu& c) { return page_write(c); });
    cpu.add_native(kWaveLoop, [this](Sh3Cpu& c) { return wave_loop(c); });
    cpu.add_native(kDelayLoop, [this](Sh3Cpu& c) { return delay_wait(c); });
}

// 0x8C1303D6: if the time-out count is 0, return 0; else wait one timer tick (0x8C1303A4 with r4 = 1), count it
// down and return 1.  Natively the tick takes no time: the card is made ready instead, so the caller's next look at
// the ready line (port C bit 2) finds it ready.  Registers as the OS leaves them, except the scratch registers of
// the timer loop (r2, r5-r7: timer readings).
bool FastIo::card_tick(Sh3Cpu& c) {
    if (!code_is(kTickBase, kTickCode, sizeof kTickCode) || !code_is(kTickWaitBase, kTickWait, sizeof kTickWait)) { ++stats_.declined; return false; }
    auto& s = c.state();
    const uint16_t left = c.rd16(kTimeout);
    if (left == 0) {
        s.r[0] = 0;
        s.r[3] = 0;
    } else {
        if (card_ready) card_ready();
        s.r[1] = 1;                           // the tick's loop counter
        s.r[4] = 1;
        s.r[0] = 1;
        s.r[3] = sx16(left) - 1;
        c.wr16(kTimeout, uint16_t(left - 1));
        ++stats_.card_waits;
    }
    c.set_t_flag(true);
    s.pc = s.pr;
    return true;
}

// 0x8C130AE0: read 512 (or 256) data bytes from the data port to @r4, then 16 (or 8) spare bytes to @r5.
bool FastIo::page_read(Sh3Cpu& c) {
    if (!code_is(kPageBase, kPageCode, sizeof kPageCode)) { ++stats_.declined; return false; }
    auto& s = c.state();
    const uint32_t geo = c.rd8(kGeometry);
    const uint32_t n = (geo & 3) ? 0x200 : 0x100, ns = (geo & 3) ? 16 : 8;
    uint32_t dst = s.r[4], sp = s.r[5], last = 0;
    for (uint32_t i = 0; i < n; ++i) c.wr8(dst++, c.rd8(kDataPort));
    for (uint32_t i = 0; i < ns; ++i) { last = c.rd8(kDataPort); c.wr8(sp++, uint8_t(last)); }
    s.r[0] = geo; s.r[1] = n; s.r[2] = sx8(last); s.r[3] = kGeometry;
    s.r[4] = ns; s.r[5] = sp; s.r[6] = kDataPort; s.r[7] = ns;
    c.set_t_flag(true);
    s.pc = s.pr;
    ++stats_.pages_read;
    return true;
}

// 0x8C130B30: write 512 (or 256) data bytes from @r4 to the data port, then 16 (or 8) spare bytes from @r5.
bool FastIo::page_write(Sh3Cpu& c) {
    if (!code_is(kPageBase, kPageCode, sizeof kPageCode)) { ++stats_.declined; return false; }
    auto& s = c.state();
    const uint32_t geo = c.rd8(kGeometry);
    const uint32_t n = (geo & 3) ? 0x200 : 0x100, ns = (geo & 3) ? 16 : 8;
    uint32_t src = s.r[4], sp = s.r[5], last = 0;
    for (uint32_t i = 0; i < n; ++i) c.wr8(kDataPort, c.rd8(src++));
    for (uint32_t i = 0; i < ns; ++i) { last = c.rd8(sp++); c.wr8(kDataPort, uint8_t(last)); }
    s.r[0] = geo; s.r[1] = n; s.r[3] = sx8(last);
    s.r[4] = ns; s.r[5] = sp; s.r[6] = kDataPort; s.r[7] = ns;
    c.set_t_flag(true);
    s.pc = s.pr;
    ++stats_.pages_written;
    return true;
}

// 0x8C185BAE, the test at the head of the upload loop (r5 = 16-bit words left, r4 = source, r13 = mode: 1 = stream
// A, 2 = B, 3 = A and B alternately, 0 = A with the combined full test).  Each word waits while the FIFO-full bit
// of its stream is set in 0x7FE (re-reading the SWP30 counter at 0xB400021E into 0x8C5B9494 while it waits), is
// written to the stream's data register, and is followed by one more counter read.  The model's FIFOs never fill;
// if one does, the native loop stops inside the OS's wait loop, after the same accesses the OS would have made, and
// the OS's code goes on from there.  Ends at 0x8C185BB2 with r5 = 0, as the loop does.
bool FastIo::wave_loop(Sh3Cpu& c) {
    auto& s = c.state();
    const uint32_t mode = s.r[13];
    if (s.r[6] != kWaveStatus || s.r[7] != kSwpCounter || s.r[10] != kWaveDataA || s.r[14] != kSwpCounterCopy ||
        s.r[8] != 0x2000 || s.r[11] != 0x2200 || s.r[12] != 0x200 || mode > 3 || (s.r[4] & 1) ||
        (mode == 3 && (s.r[5] & 1)) || !code_is(kWaveBase, kWaveCode, sizeof kWaveCode) || !code_is(kWaveLitAt, kWaveLit, 4)) {
        ++stats_.declined;
        return false;
    }
    if (s.r[5] == 0) return false;            // nothing to do: the OS's test falls through by itself
    ++stats_.wave_calls;
    s.r[0] = mode;
    // a full FIFO: make the OS's first wait step (counter read and store), then continue in its wait loop at `at`
    auto wait_in_os = [&](uint16_t st, uint32_t at) {
        const uint16_t t = c.rd16(kSwpCounter);
        c.wr32(kSwpCounterCopy, t);
        if (mode == 0) { s.r[2] = st & 0x2200; s.r[3] = t; c.set_t_flag(true); }
        else { s.r[3] = st; s.r[2] = t; c.set_t_flag(false); }
        s.pc = at;
        return true;
    };
    auto put = [&](uint32_t reg) {
        const uint16_t v = c.rd16(s.r[4]); s.r[4] += 2;
        c.wr16(reg, v);
        const uint16_t t = c.rd16(kSwpCounter);
        s.r[5] -= 1;
        c.wr32(kSwpCounterCopy, t);
        s.r[3] = sx16(v);
        if (reg == kWaveDataA) s.r[2] = t; else { s.r[2] = kWaveDataB; s.r[1] = t; }
        ++stats_.wave_words;
    };
    while (s.r[5] != 0) {
        if (mode == 0) {
            const uint16_t st = c.rd16(kWaveStatus);
            if ((st & 0x2200) == 0x2200) return wait_in_os(st, 0x8C185B98u);
            put(kWaveDataA);
            continue;
        }
        if (mode != 2) {                                       // stream A (modes 1 and 3)
            const uint16_t st = c.rd16(kWaveStatus);
            if (st & 0x2000) return wait_in_os(st, 0x8C185B4Au);
            put(kWaveDataA);
        }
        if (mode != 1) {                                       // stream B (modes 2 and 3)
            const uint16_t st = c.rd16(kWaveStatus);
            if (st & 0x200) return wait_in_os(st, 0x8C185B74u);
            put(kWaveDataB);
        }
    }
    c.set_t_flag(true);
    s.pc = kWaveLoop + 4;                     // past "tst r5,r5 / bf": 0x8C185BB2
    return true;
}

// 0x8C12F954: the ECC of the 256 bytes at r5, with the parity table at r4 (the driver passes flash 0x3941DC): the
// three ECC bytes go to @r6, @r7 and @(5th argument, on the stack).  The same arithmetic as the OS's code, step for
// step, with the table read from memory, so the result is the OS's own; the scratch registers are left as it leaves
// them.
bool FastIo::ecc(Sh3Cpu& c) {
    if (!code_is(kEccBase, kEccCode, sizeof kEccCode) || !code_is(kEccLitAt, kEccLit, 4)) { ++stats_.declined; return false; }
    auto& s = c.state();
    const uint32_t table = s.r[4], data = s.r[5], out_a = s.r[6], out_b = s.r[7];
    uint32_t r13 = 0, r11 = 0, r10 = 0;
    for (uint32_t i = 0; i < 0x100; ++i) {
        const uint32_t t = c.rd8(table + c.rd8(data + i));      // (sign extension does not matter: only bits 0-6 are used)
        r13 ^= t & 63;
        if (t & 64) { r11 ^= i; r10 ^= ~i; }
    }
    // the helper (0x8C12F8CC) with r4 = r10, r5 = r11: interleave the bits into @r6 and @r7
    uint8_t a = 0, b = 0;
    uint32_t m = 0x80, bit = 0x80, r1 = 0x100;
    for (int k = 0; k < 4; ++k) {
        if (r11 & m) a |= uint8_t(bit);
        bit >>= 1;
        if (r10 & m) a |= uint8_t(bit);
        bit >>= 1;
        m >>= 1;
    }
    c.wr8(out_b, 0); c.wr8(out_a, a);           // (the helper clears @r7, then @r6, then sets bits of @r6)
    bit = 0x80;
    for (int k = 0; k < 4; ++k) {
        if (r11 & m) { r1 = uint32_t(int32_t(int8_t(b))) | bit; b |= uint8_t(bit); }   // (mov.b @r7,r1 / or r6,r1)
        bit >>= 1;
        if (r10 & m) { r1 = uint32_t(int32_t(int8_t(b))) | bit; b |= uint8_t(bit); }
        bit >>= 1;
        m >>= 1;
    }
    // what the two routines leave on the stack below sp (saved registers), so that memory is the same too
    const uint32_t sp = s.r[15];
    const uint32_t saved[12] = {s.r[13], s.r[12], s.r[11], s.r[10], s.r[9], s.r[8], s.pr,   // 0x8C12F954's pushes
                                s.r[14], r13, 64, r11, out_b};                                  // the helper's
    for (int i = 0; i < 12; ++i) c.wr32(sp - 4 * uint32_t(i + 1), saved[i]);
    const uint8_t na = uint8_t(~a), nb = uint8_t(~b);   // the OS inverts both
    const uint32_t c3 = ((~(r13 & 0xFF)) << 2) | 3;
    const uint32_t third = c.rd32(s.r[15]);
    c.wr8(out_a, na);
    c.wr8(out_b, nb);
    c.wr8(third, uint8_t(c3));
    s.r[0] = c3; s.r[1] = r1; s.r[2] = third; s.r[3] = ~uint32_t(int32_t(int8_t(b)));
    s.r[4] = r10; s.r[5] = r11; s.r[6] = 0; s.r[7] = out_b;
    c.set_t_flag(true);
    s.pc = s.pr;
    ++stats_.ecc_blocks;
    return true;
}

// 0x8C10120E: wait r4 x 500 counts of TMU2.  Natively no time passes; the SCSI controller instead completes what
// it would have completed by the end of the wait.  r3 = 500, r7 = 0xFFFFFEAC as the OS leaves them; r4-r6 hold timer
// readings in the OS's version (scratch registers).
bool FastIo::scsi_wait_native(Sh3Cpu& c) {
    if (!code_is(kScsiBase, kScsiCode, sizeof kScsiCode) || !code_is(0x8C1012E6u, kScsiLit1, 4) || !code_is(0x8C1012F0u, kScsiLit2, 4)) {
        ++stats_.declined;
        return false;
    }
    auto& s = c.state();
    const uint64_t units = s.r[4] & 0xFFFF;   // (mulu.w)
    if (scsi_wait) scsi_wait(units * kScsiUnit);
    s.r[3] = 0x1F4;
    s.r[7] = 0xFFFFFEACu;
    s.pc = s.pr;
    ++stats_.scsi_waits;
    return true;
}

// The delay loop re-reads the sample counter about 100 times a sample period and does nothing else, so its iterations
// can be counted instead of run.  Bit-exact: this replays them arithmetically -- each one reads the counter at the
// instruction count it would have (the read is the loop's first instruction, and the count is advanced before an
// instruction executes, so it sees (head + 1) x 25 ns), and takes 9 instructions, or 11 on the path where the counter
// has wrapped past its start value.  The clock then lands on the loop head of the last iteration that would not have
// left, and the loop's own code runs from there: it reads the counter and leaves exactly when the real loop would.
// It never lands past the end of this run() (where the harness raises the next peripheral interrupt), so an
// interrupt is taken at the same instruction as without the fast-forward.  The counter is
// floor(ns / (1e9 / 44100)) (Swp30Port::read, clock = instructions x 25 ns).
bool FastIo::delay_wait(Sh3Cpu& c) {
    if (!counter_free || !counter_free()) return false;
    if (!code_is(kDelayBase, kDelayCode, sizeof kDelayCode) || !code_is(kDelayLitAt, kDelayLit, sizeof kDelayLit)) {
        ++stats_.declined;
        return false;
    }
    auto& s = c.state();
    constexpr double kPeriod = 1e9 / 44100.0;
    auto counter_at = [&](uint64_t insn) { return uint32_t(uint64_t(double(ns_at(insn)) / kPeriod)) & 0xFFFFu; };
    const uint32_t start = s.r[6] & 0xFFFFu, n = s.r[4] & 0xFFFFu;
    const uint64_t now = c.instructions(), end = c.run_end();
    uint64_t head = now;
    for (;;) {
        const uint32_t v = counter_at(head + 1);
        const bool wrapped = start > v;                                    // cmp/gt r3,r6: the 11-instruction path
        const uint32_t elapsed = wrapped ? v - start + 0x10000u : v - start;
        if (elapsed >= n) break;                                           // this iteration leaves: run it for real
        const uint64_t next = head + (wrapped ? 11 : 9);
        if (next > end) break;                                             // the rest of this run(), for real
        head = next;
    }
    if (head == now) return false;
    c.stall(head - now);
    ++stats_.delay_skips;
    return true;
}

// The idle task runs only when every other task waits, and all it does is wake the sequencer task, which runs one
// pass (and sets event flag 9 for the sound driver) and sleeps again: about 7,300 rounds a second while a pattern
// plays, most of the CPU's time, nearly all in the kernel.  What wakes the other tasks for real is an interrupt (the
// timers, MIDI, SCSI, the panel), so once a round has run with no interrupt since the one before, the next round
// would find nothing new either.  Then the clock moves to the end of this run(), where the harness raises the next
// peripheral event, and the loop head is looked at again from there.  After any interrupt one round runs for real,
// so every interrupt still gets its sequencer pass at once.  Not bit-exact (the passes in between are not run), so it
// is an option (MachineConfig::idle_skip, Machine::set_idle_skip; rs7000_boot --idle-skip).
bool FastIo::idle_wait(Sh3Cpu& c) {
    if (!idle_on) return false;
    if (!code_is(kIdleLoop, kIdleCode, sizeof kIdleCode) || !code_is(kIdleLitAt, kIdleLit, sizeof kIdleLit)) {
        ++stats_.declined;
        return false;
    }
    const uint64_t taken = c.interrupts_taken();
    if (taken != idle_seen_) { idle_seen_ = taken; return false; }   // an interrupt since: one round for real
    if (bus->read8(kIdleFlag) != 0) return false;                     // a display request: the round handles it
    const uint64_t now = c.instructions(), end = c.run_end();
    if (end <= now) return false;
    c.stall(end - now);
    ++stats_.idle_skips;
    stats_.idle_insns += end - now;
    return true;                                                       // the pc stays on the loop head
}

// Between MIDI clocks nothing wakes the sequencer task but the idle task's loop (and its own one-tick time-out), so a
// lower task that keeps the CPU (the LCD's redraw, mostly) holds the next notes back until it lets go or the kernel's
// tick comes: up to about 3 ms (docs/TIMING.md).  Here the 19 quiet ticks take the 20th's path: the same two counts,
// and the wake-up.  A wake-up for a task that is not asleep is only counted by the kernel, as the idle loop's are.
bool FastIo::tick_wake(Sh3Cpu& c) {
    if (!tick_wake_on) return false;
    if (!code_is(kTickWakePath, kSeqTickCode, sizeof kSeqTickCode)) { ++stats_.declined; return false; }
    c.state().pc = kTickWakePath;
    ++stats_.tick_wakes;
    return true;
}

}  // namespace rs7000lcd
