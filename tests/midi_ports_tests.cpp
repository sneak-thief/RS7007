// MidiPorts: port choice, message splitting for Windows ports, and the Linux raw-device path with plain files.
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "rs7000lcd/midi_ports.hpp"

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
using B = std::vector<uint8_t>;
using rs7000lcd::MidiPorts;

int main() {
    const std::vector<std::string> names = {"Microsoft GS Wavetable Synth", "UM-ONE", "loopMIDI Port"};
    CHECK(MidiPorts::pick(names, "1") == 1);
    CHECK(MidiPorts::pick(names, "um-one") == 1);
    CHECK(MidiPorts::pick(names, "loop") == 2);
    CHECK(MidiPorts::pick(names, "nothing") == -1);
    CHECK(MidiPorts::pick(names, "7") == -1);
    // running status, real-time in the middle, SysEx, a status byte cutting a SysEx short
    const auto m = MidiPorts::split_messages(B{0x90, 60, 100, 62, 90, 0xF8, 0xB0, 7, 0xFE, 100, 0xF0, 0x43, 0x10, 0xF7, 0xC1, 5, 0xF0, 1, 0x80, 60, 0});
    const std::vector<B> want = {{0x90, 60, 100}, {0x90, 62, 90}, {0xF8}, {0xFE}, {0xB0, 7, 100}, {0xF0, 0x43, 0x10, 0xF7}, {0xC1, 5}, {0x80, 60, 0}};
    CHECK(m == want);
#if !defined(_WIN32)
    {   // a raw device is just a file of bytes: read what it holds, write what the OS sends
        const std::string in = "/dev/shm/rs7000_midi_in_test", out = "/dev/shm/rs7000_midi_out_test";
        { std::ofstream f(in, std::ios::binary); f.put(char(0x90)); f.put(60); f.put(100); }
        { std::ofstream f(out, std::ios::binary); }
        MidiPorts p;
        std::string err;
        const bool ok_in = p.open_input(in, &err), ok_out = p.open_output(0, out, &err);
        CHECK(ok_in && ok_out);
        CHECK(p.take_input() == (B{0x90, 60, 100}));
        for (uint8_t b : B{0xB0, 74, 10}) p.send(0, b);
        p.send(1, 0x90);                                    // OUT B not open: ignored
        std::ifstream f(out, std::ios::binary);
        const B got((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(got == (B{0xB0, 74, 10}));
        std::remove(in.c_str()); std::remove(out.c_str());
    }
#endif
    std::printf("midi_ports_tests: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
