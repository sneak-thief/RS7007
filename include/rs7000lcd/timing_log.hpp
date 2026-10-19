// TimingLog: a CSV of everything needed to profile the timing of the RS7000's output (docs/TIMING.md;
// tools/timing_jitter.py reads it).  rs7000_boot --timing-log FILE.
//
// One event per line, `kind,emu_ns,...` (emu_ns = emulated time in ns since power-on, 25 ns per instruction):
//   midi,NS,PORT,B0[,B1[,B2]]   a complete MIDI message on OUT A (0) / OUT B (1), at the end of its last stop bit;
//                               running status filled in; real-time bytes (F8 clock, FA start, FB, FC stop) alone
//   keyon,NS,MASK               SWP30 key-on (hex mask of the voices), at the sample it takes effect
//   pos,NS,TICK,BAR,SECTION,PATTERN,SONGMODE   the sequencer's position (TICK -1 = stopped at the top)
//   key,NS,CODE,DOWN            a panel key (as the emulator applies it)
//   deliver,NS,WALL_NS,WHERE,PORT,N[,DUE_NS,PUSH_NS]   N MIDI bytes whose last one left the RS7000 at NS were handed
//                               to WHERE (port = the host's MIDI port, page = the WebSocket) at host time WALL_NS
//                               (steady clock); scheduled bytes (midi_scheduler.hpp) also give the host time they were
//                               due and the time the emulator produced them
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>

namespace rs7000lcd {

class TimingLog {
public:
    ~TimingLog() { if (f_) std::fclose(f_); }
    bool open(const std::string& path) {
        f_ = std::fopen(path.c_str(), "w");
        if (f_) std::fprintf(f_, "# rs7000 timing log v1: kind,emu_ns,...\n");
        return f_ != nullptr;
    }
    bool on() const { return f_ != nullptr; }

    // One byte leaving MIDI OUT A / B.
    void midi_byte(unsigned port, double ns, uint8_t b) {
        if (!f_ || port > 1) return;
        Port& p = ports_[port];
        if (b >= 0xF8) { std::fprintf(f_, "midi,%.0f,%u,%u\n", ns, port, b); return; }   // real time: anywhere
        if (b & 0x80) {
            if (b >= 0xF0) { p.status = 0; p.n = 0; if (b == 0xF0 || b == 0xF7) return; std::fprintf(f_, "midi,%.0f,%u,%u\n", ns, port, b); return; }
            p.status = b; p.n = 0; return;
        }
        if (!p.status) return;                                     // (inside sysex, or no status yet)
        p.data[p.n++] = b;
        const unsigned need = (p.status & 0xE0) == 0xC0 ? 1 : 2;   // program change / channel pressure: one data byte
        if (p.n < need) return;
        if (need == 1) std::fprintf(f_, "midi,%.0f,%u,%u,%u\n", ns, port, p.status, p.data[0]);
        else std::fprintf(f_, "midi,%.0f,%u,%u,%u,%u\n", ns, port, p.status, p.data[0], p.data[1]);
        p.n = 0;                                                   // running status stays
    }
    void keyon(double ns, uint64_t mask) { if (f_) std::fprintf(f_, "keyon,%.0f,%llx\n", ns, (unsigned long long)mask); }
    void pos(double ns, long long tick, unsigned bar, unsigned section, unsigned pattern, unsigned songmode) {
        if (f_) std::fprintf(f_, "pos,%.0f,%lld,%u,%u,%u,%u\n", ns, tick, bar, section, pattern, songmode);
    }
    void key(double ns, unsigned code, bool down) { if (f_) std::fprintf(f_, "key,%.0f,%u,%d\n", ns, code, down ? 1 : 0); }
    void deliver(double ns, double wall_ns, const char* where, unsigned port, size_t n, double due_ns = -1, double push_ns = -1) {
        if (!f_) return;
        if (due_ns < 0) std::fprintf(f_, "deliver,%.0f,%.0f,%s,%u,%zu\n", ns, wall_ns, where, port, n);
        else std::fprintf(f_, "deliver,%.0f,%.0f,%s,%u,%zu,%.0f,%.0f\n", ns, wall_ns, where, port, n, due_ns, push_ns);
    }
    void flush() { if (f_) std::fflush(f_); }

private:
    struct Port { uint8_t status = 0; uint8_t data[2] = {0, 0}; unsigned n = 0; };
    Port ports_[2];
    std::FILE* f_ = nullptr;
};

}  // namespace rs7000lcd
