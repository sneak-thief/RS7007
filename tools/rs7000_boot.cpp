// The RS7000 emulator: runs the unit's firmware (a real 4 MB flash dump IC37 + IC79 with --cold, or the V1.22 update
// file rebuilt as a flash image) on the SH-3 core (JIT or interpreter) with the models of the rest of the unit.
//
//   rs7000_boot flash.bin [--entry HEX] [--max N (0 = until Ctrl-C)] [--png out.png] [--trace lcd.trace]
//                         [--console] [--hist] [--break HEX]
//                         [--card FOLDER|IMAGE.smc] [--card-mb N] [--card-layout mbr|flat]
//                         [--card-ro] [--card-writeback] [--card-export DIR] [--card-save F.smc]
//                         [--card-trace N] [--card-at N] [--ptc-log N] [--svc-log FROM TO [--svc-skip-pc HEX]...]
//                         [--hist-targets] [--hist-from N] [--hist-to N] [--hist-top N]
//                         [--swp-rom WAVE_L.bin WAVE_H.bin] [--swp-sintab F.bin] [--swp-wav out.wav]
//                         [--swp-wave-image wave_words_lo_hi.bin [--swp-wave-le]] [--swp-trace N] [--swp-simm MB]
//                         [--audio pulse|pulse:SINK|cmd:COMMAND|wasapi|wasapi:NAME|coreaudio|coreaudio:NAME|null] [--audio-latency MS] [--audio-outs 1-2,3-4] [--audio-also DEV] [--audio-volume V] [--realtime]
//                         [--audio-in pulse[:SOURCE]|cmd:COMMAND|wasapi[:NAME]|wasapi-loopback[:NAME]|wav:FILE[,loop]|sine:HZ[,DB[,L|R]]|null] [--audio-in-gain DB] [--audio-in-monitor 0|1] [--audio-in-through]
//                         [--swp-batch] [--swp-thread 0|1] [--swp-write-wait NS | --swp-write-wait-mu2000] [--no-jit] [--battery VOLTS]
//                         [--aieb2] [--aieb2-wav F] [--aieb2-monitor]
//                         [--midi-in F] [--midi HEX@INSN]... [--midi-out-a F] [--midi-out-b F]
//                         [--sram-file F] [--flash-file F] [--save-every N]
//                         [--panel-port N] [--panel-host ADDR] [--panel-html F] [--panel-log]
//                         [--card-detect-high] [--invert-encoders] [--key-dwell N]
//                         [--cold] [--style-rom ic93.bin] [--dump-ram F] [--periph-irq] [--rtc-time YYYY-MM-DDTHH:MM:SS | --rtc-host]
//                         [--scsi ID=IMAGE[,cdrom|,removable][,ro]]... [--scsi-trace N] [--scsi-log N]
//                         [--no-spc] [--spc-open VAL] [--spc-ints V] [--spc-st2 V] [--spc-cmd V] [--spc-log N]
//                         [--key CODE@START[+HOLD]]... [--no-slave-open] [--swp-res-low] [--pc-log HEX]... [--pc-log-max N]
//                         [--enc K+@START | K-@START]... [--poke HEXADDR=HEXBYTE@INSN]... [--pot SLOT=V@START]... [--console-in TEXT@INSN]... [--ssi-trace N] [--ssi-drop]
//                         [--swp-tail N] [--swp-dump-meg F] [--dump-wave-ram F [--dump-wave-ram-mb N]]
//                         [--knob-sync | --no-knob-sync] [--knob-log] [--dump-ram-at F@INSN]... [--peek LABEL:ADDR:LEN[,ADDR:LEN]@INSN]...
//                         [--midi-pickup] [--limiter] [--led-log] [--no-led-beat-sync] [--timing-log FILE] [--no-scif-sync] [--midi-immediate] [--midi-latency MS] [--panel-native] [--midi-list] [--midi-in-port P] [--midi-out-a-port P] [--midi-out-b-port P]
//                         [--no-fast-io] [--io-spans] [--no-io-turbo] [--idle-skip] [--tick-wake] [--piano-roll] [--proll-edit FILE@INSN]
// --tick-wake: the sequencer's timer interrupt wakes the sequencer task on every sequencer tick, not only on every
// MIDI clock, so a busy lower task (the LCD's redraw) no longer holds notes back (docs/TIMING.md).  Off by default
// here; on in the plug-in and the iPad app.
// --idle-skip: while only the OS's idle task can run and no interrupt has come since it last woke the sequencer, the
// time up to the next peripheral event passes without running it (src/fast_io.cpp, docs/IDLE.md): the same music,
// about half the CPU instructions while a pattern plays.  Off by default here; on in the plug-in and the iPad app.
// Fast I/O (on by default; --no-fast-io turns it off): the OS's card ready waits, card page copies, SmartMedia ECC,
// sample upload loop and SCSI waits run as native code (src/fast_io.cpp, docs/FAST_IO.md), so LOAD and SAVE take
// much less emulated time.  The OS's delay loop (a busy-wait on the SWP30 sample counter) is fast-forwarded to the
// counter's end value too, never past the next peripheral event (RS7000_NO_DELAY_SKIP=1 turns that off).  I/O turbo (on by default; --no-io-turbo turns it off): while the OS loads or saves (card,
// SCSI or wave-memory traffic, 64 KB or more), a live run (sound, --realtime, the panel's sound) is not paced and plays
// silence, so the load runs as fast as the computer allows; real time resumes 0.25 s after the traffic stops.
// --io-spans prints each burst of card / SCSI / wave-memory traffic with its length in
// emulated seconds, and a fingerprint of the sample DRAM at exit (to compare runs).
// --knob-sync keeps the emulated knobs at the values the OS holds for the current track and knob mode (on by default
// with --panel-port; docs/KNOB_SYNC.md); --knob-log prints each knob it moves.  --dump-ram-at writes the SDRAM at an
// instruction count, --peek prints RAM bytes then (both for finding where the OS keeps things).
//
// IC57 (the "SSI", CS5 + 0x40000) is modelled as far as its wave-memory port (include/rs7000swp/ssi.hpp): that is how
// the OS copies sample data into the SWP30's sample DRAM when it loads anything with samples; --no-slave-open puts the
// plain CS5 latch there instead.  --ssi-trace N prints the first N transfers, --ssi-drop discards the data (debugging).
// --enc K+@START / K-@START turns encoder K (0..3, left to right) one step at an instruction count, like --key.
// --swp-tail N prints the last N SWP30 register accesses at exit; --swp-dump-meg F writes the MEG program, constants,
// mixer routing and registers at exit, and the reverb RAM to F.ram (tools/meg_dis.py, docs/MULTI_COMP.md); --dump-wave-ram F writes the first 8 MB of the sample DRAM (16-bit little-endian samples; --dump-wave-ram-mb N:
// the first N MB, up to 64).
//
// Real dumps: `--cold flash.bin` (IC37 + IC79 concatenated, 4 MB) starts at the reset vector 0xA0000000 and lets the
// boot loader and the HI7700 kernel in flash do everything (BSC/DMAC/TMU/interrupts are the on-chip models in
// sh3_periph; --periph-irq is implied); --style-rom adds IC93 (style/data ROM, CS0 + 0x400000).  The SCSI controller
// at CS5 + 0xC0000 is modelled by Spc (include/rs7000lcd/scsi.hpp); --scsi ID=IMAGE puts a drive on SCSI ID 0..5 or 7
// (6 is the RS7000's own) backed by a raw image file: a hard disk (512-byte sectors, default), a removable disk
// (`,removable`) or a CD-ROM (`,cdrom`, an ISO image, 2048-byte sectors, read-only); `,ro` makes a disk read-only.
// Writes go straight into the image.  --scsi-trace N prints the first N bus events (selections, CDBs, phases),
// --scsi-log N the first N commands each drive gets.  --no-spc / --spc-open VAL swap the controller for the plain latch
// / an open bus; --spc-open / --spc-ints / --spc-st2 / --spc-cmd select the old no-target stub (SpcStub) for experiments.  --pc-log HEX logs each hit of an address
// (registers, instruction count) without stopping; --swp-res-low flips the SWP-RES polarity back to "PE6 low = reset".
//
// Front panel: the switch matrix, LEDs, knobs, encoders, pads and card-detect are always on the bus (include/rs7000lcd/
// panel.hpp).  --panel-port N serves them to the browser UI (ui/dist/rs7000_panel.html) over a WebSocket on
// 127.0.0.1:N (0 = pick a free port); with --panel-html F the same port also serves that page, so you can open
// http://127.0.0.1:N/ and it connects by itself.  The run continues after the CPU stops so the panel stays up
// (Ctrl-C ends it).  --panel-log prints each input the page sends.  --card-detect-high / --invert-encoders flip the two polarities the firmware does not settle.
//
// Persistence: --sram-file keeps the 128 KB battery-backed SRAM (IC34) in a host file: loaded at start if it exists
// (it must be exactly 128 KB), written at exit, on Ctrl-C and every --save-every instructions (default 20 million, 0 =
// only at exit) when it has changed.  --flash-file does the same for the program flash (IC37 + IC79, 4 MB raw image,
// the same layout as flash.bin): if it exists it is used INSTEAD of the flash.bin argument, and what the OS
// programs or erases is written back to it.  The flash.bin you pass in is never modified.
//
// Live audio: --audio plays the SWP30 output while the OS runs (Windows build: wasapi = the default output device,
// wasapi:NAME = the first device whose name contains NAME; macOS: coreaudio = the default output, coreaudio:NAME as
// for wasapi, e.g. --audio coreaudio --audio-latency 30; Linux: pulse = PulseAudio, also WSL2/WSLg on Windows 11;
// cmd:COMMAND = raw S16LE 44.1 kHz stereo into COMMAND's stdin, e.g. "cmd:aplay -q -f S16_LE -r 44100 -c 2";
// null = discard at the real-time rate).  The run is then paced to real time by the device's clock.  The browser
// panel can also play the sound (its SOUND button); while a page listens and there is no --audio device, the run is
// paced by the wall clock.  --realtime paces by the wall clock without any audio.  --audio-latency (default 100 ms)
// is the total queue; --audio-outs 1-2,3-4 sends the mix to several channel pairs of a multi-channel device (e.g. an
// interface's 1-2 = line out, 3-4 = headphones; default 1-2); --audio-also DEV (repeatable) plays the same sound on another
// device too (some Windows drivers show line out and headphones as two stereo devices); the panel's MASTER VOLUME knob scales the live outputs (--audio-volume sets it until a page
// reports the knob).  --swp-wav still records the unscaled output.
//
// Sampling input: --audio-in feeds the RS7000's SAMPLING INPUT (the A/D converter, SWP30B MELI 0/1) from a recording
// device (pulse[:SOURCE], wasapi[:NAME], wasapi-loopback[:NAME] = what an output plays), a program's stdout
// (cmd:COMMAND, raw S16LE 44.1 kHz stereo), a WAV file (wav:FILE, from the start each time the A/D input opens;
// ",loop" repeats it) or a test tone (sine:HZ[,DB[,L|R]]).  It is listened to on the record page with SOURCE = A/D
// INPUT, where the OS routes it to the recorder by TYPE (stereo / mono L / R / L+R) and the meters and the LEVEL
// trigger see it.  --audio-in-gain DB (default 0, -60..+40) is the input knob; --audio-in-monitor 1 (the default)
// also plays it on the outputs while the A/D input is open.  The input is fed only while the A/D input is open;
// --audio-in-through feeds it all the time (the OS also mixes it into the normal output, at about -24 dB).  Without
// --audio-in the input is silent.  Live inputs need a real-time run (--audio or --realtime); docs/AUDIO_INPUT.md.
//
// SWP30 timing: by default every SWP30 register access first runs the chip up to the CPU's current time (sample-accurate,
// like S-MU2000's lock-step); --swp-batch restores the old per-slice rendering.  --swp-thread 0 renders the tone
// generator on the CPU's thread; the default (1 on hosts with two or more cores, RS7000_SWP_THREAD=0 also turns it
// off) renders it on its own thread with the same output, sample for sample.  --swp-write-wait NS holds the CPU NS
// nanoseconds per SWP30 register write (S-MU2000's rule for which writes wait); --swp-write-wait-mu2000 uses the value
// S-MU2000 measured on a real MU2000 (440 cycles at 28 MHz = 15714 ns).  Unmeasured on the RS7000, so off by default.
//
// CPU: the SH-3 core translates code blocks to x86-64 (src/sh3_jit.cpp, a port of S-MU2000's SH-2 JIT); results are
// identical to the interpreter.  --no-jit (or RS7000_JIT=0 in the environment) runs the interpreter only.
//
// --battery VOLTS: the backup lithium cell the OS measures at power-on (default 3.1; 0 = none: "Backup Battery Low").
//
// --aieb2 installs the AIEB2 I/O expansion board (include/rs7000swp/aieb2.hpp): the OS detects it at boot ("AIEB1 exist"),
// offers DIGITAL / OPTICAL as sampling sources and routes tracks set to AS1..AS6 (MIXER > Volume/Pan/Out > OUTPUT SEL) to
// the board instead of the main output.  --aieb2-wav F records AS1..AS6, DIGITAL L, DIGITAL R as one 8-channel WAV;
// --aieb2-monitor also mixes AS1..AS6 into the main/live output (odd outputs left, even right) to hear them.
//
// MIDI runs through the CPU's own SCIF1/SCIF2 (31250 baud as the OS sets them up).  --midi-in feeds a
// raw byte file into MIDI IN; --midi-out-a / --midi-out-b collect what the OS sends to OUT A / OUT B.  With --panel-port
// the page's Web MIDI ports are connected too: what the page sends goes to MIDI IN, OUT A / OUT B go to the page.
// --panel-native (or --window) opens the front panel in its own window instead of (or as well as) the browser page
// (SDL2; include/rs7000lcd/native_panel.hpp; closing the window ends the run like Ctrl-C).
// --midi-thru-a connects MIDI OUT A to MIDI IN, as a cable does (with UTILITY > TG PARAM OUT = OUT A, the internal
// sequencer's system exclusive then reaches the tone generator, docs/PEG.md).
// --midi-in-port / --midi-out-a-port / --midi-out-b-port connect MIDI IN / OUT A / OUT B to the computer's MIDI ports
// (Windows: its MIDI devices; Linux: ALSA raw MIDI /dev/snd/midiC*D*), chosen by number or part of the name as
// --midi-list prints them (include/rs7000lcd/midi_ports.hpp).
// --midi-pickup starts with MIDI CC pickup on (soft takeover for the CCs the knobs answer, README_MIDI.md; the page's
// MIDI CC Pickup button switches it); it applies to the page's MIDI and --midi, not to the --midi-in file.
//
// The SWP30B tone generator (S-MU2000/MAME core) is always mapped at 0x14000000.  Without
// --swp-rom it runs with empty wave ROM (registers work, voices play silence).  --swp-wav
// writes the 44.1 kHz stereo DAC output; --swp-simm MB sets the installed SIMM total (default 64 =
// 2 x 32 MB, which replaces the soldered 4 MB; 0 = none); --swp-trace N prints the first N register accesses.
//
// --card inserts a virtual SmartMedia card: a host folder is imported into a
// fresh card image (FAT + SSFDC), an .smc file is loaded as is.  Changes the OS
// makes are written back only when asked (--card-writeback for a folder,
// --card-export DIR, --card-save F.smc).

// The kernel (first 0x20000 bytes of flash) is not part of the update file,
// so execution starts at the OS entry with the OS copied to SDRAM where the
// loader would have put it (flash 0x20000.. -> RAM 0x10000..).
#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "rs7000swp/swp30_port.hpp"

#include "rs7000lcd/flash.hpp"
#include "rs7000lcd/onchip.hpp"
#include "rs7000lcd/open_bus.hpp"
#include "rs7000lcd/panel.hpp"
#include "rs7000lcd/panel_bridge.hpp"
#include "rs7000lcd/knob_sync.hpp"
#include "rs7000lcd/mfx_restore.hpp"
#include "rs7000lcd/led_beat_sync.hpp"
#include "rs7000lcd/timing_log.hpp"
#include "rs7000lcd/midi_scheduler.hpp"
#include "rs7000swp/limiter.hpp"
#include "rs7000lcd/midi_pickup.hpp"
#include "rs7000lcd/native_panel.hpp"
#include "rs7000lcd/midi_ports.hpp"
#include "rs7000lcd/emu_setup.hpp"
#include "rs7000swp/aieb2.hpp"
#include "rs7000swp/ssi.hpp"
#include "rs7000lcd/fast_io.hpp"
#include "rs7000lcd/piano_roll.hpp"
#include "rs7000swp/audio_out.hpp"
#include "rs7000swp/audio_in.hpp"
#include "rs7000lcd/persist.hpp"
#include "rs7000lcd/ws_server.hpp"
#include "rs7000lcd/rs7000_lcd_port.hpp"
#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/spc_stub.hpp"
#include "rs7000lcd/scsi.hpp"
#include "rs7000lcd/sh3_cpu.hpp"
#include "rs7000lcd/sh3_scif.hpp"
#include "rs7000lcd/sh3_sci.hpp"
#include "rs7000sm/host_card.hpp"
#include "rs7000sm/nand_chip.hpp"

using namespace rs7000lcd;


// Unknown CS5/CS6 devices: read back what was written, log first touches.
class Latches : public BusDevice {
public:
    std::map<uint32_t, uint32_t> seen;
    uint32_t base = 0;
    int* log_left = nullptr;                                    // --latch-log N: print the first N accesses with the pc
    std::function<std::pair<uint32_t, uint64_t>()> where;
    void note(bool w, uint32_t off, unsigned size, uint32_t v) {
        if (!log_left || *log_left <= 0 || !where) return;
        --*log_left;
        const auto pw = where();
        std::printf("  latch %c%u %08X %s %0*X  pc=%08X insn=%llu\n", w ? 'W' : 'R', size, base + off, w ? "<-" : "->", size * 2, v, pw.first, (unsigned long long)pw.second);
    }
    std::map<uint32_t, uint32_t> force;                         // --force-read ADDR=VAL: reads of ADDR return VAL (experiments with devices that have no model yet)
    uint32_t read(uint32_t off, unsigned size) override {
        seen[base + off] |= 1;
        if (auto f = force.find(base + off); f != force.end()) { note(false, off, size, f->second); return f->second; }
        auto it = mem_.find(off);
        const uint32_t v = it == mem_.end() ? 0 : (it->second & (size == 4 ? 0xFFFFFFFFu : (1u << (8 * size)) - 1));
        note(false, off, size, v);
        return v;
    }
    void write(uint32_t off, unsigned size, uint32_t v) override {
        seen[base + off] |= 2;
        mem_[off] = v;
        note(true, off, size, v);
    }
private:
    std::map<uint32_t, uint32_t> mem_;
};

static bool write_wav(const std::string& path, const std::vector<int16_t>& pcm, uint32_t rate) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) f.put(char(v >> (8 * i))); };
    auto u16 = [&](uint16_t v) { f.put(char(v)); f.put(char(v >> 8)); };
    const uint32_t bytes = uint32_t(pcm.size() * 2);
    f.write("RIFF", 4); u32(36 + bytes); f.write("WAVEfmt ", 8); u32(16); u16(1); u16(2);
    u32(rate); u32(rate * 4); u16(4); u16(16); f.write("data", 4); u32(bytes);
    for (int16_t v : pcm) u16(uint16_t(v));
    return bool(f);
}

static std::vector<uint8_t> slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static volatile std::sig_atomic_t g_stop = 0;
static bool g_restart = false;                               // the menu changed the ROM files: start again once saved
static void on_signal(int) { g_stop = 1; }

static int boot_main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--midi-list") {                 // the host's MIDI ports, for --midi-*-port
            const auto ins = rs7000lcd::MidiPorts::list_inputs(), outs = rs7000lcd::MidiPorts::list_outputs();
            std::printf("MIDI inputs (--midi-in-port):%s\n", ins.empty() ? " none" : "");
            for (size_t k = 0; k < ins.size(); ++k) std::printf("  %zu  %s\n", k, ins[k].c_str());
            std::printf("MIDI outputs (--midi-out-a-port, --midi-out-b-port):%s\n", outs.empty() ? " none" : "");
            for (size_t k = 0; k < outs.size(); ++k) std::printf("  %zu  %s\n", k, outs[k].c_str());
            return 0;
        }
    if (argc < 2) { std::fprintf(stderr, "usage: %s flash.bin [--entry HEX] [--max N] [--png f] [--trace f] [--console] [--hist] [--break HEX] [--sram-file F] [--flash-file F] [--save-every N]\n", argv[0]); return 2; }
    uint32_t entry = 0x8C010040;
    uint64_t max_insn = 50000000;
    bool max_given = false;
    std::string png, trace_path;
    bool periph_irq = false, rtc_host = false, cold = false, use_spc = true;
    uint8_t spc_ints = 0x10, spc_st2 = 0x20, spc_cmd = 0x0A;
    int spc_log = 0, spc_open = -1;
    struct KeyEvent { uint64_t at; unsigned code; bool down; };
    std::vector<KeyEvent> key_events;              // --key: scheduled panel switch presses
    bool slave_open = true;                        // CS5 + 0x40000..0x7FFFF reads as all ones (see open_bus.hpp)
    bool swp_res_high = true;                      // PE6 high = SWP30 reset asserted [I]: see README_STATUS.md; --swp-res-low gives the schematic-name reading (active low)
    std::vector<uint32_t> pc_logs;                 // --pc-log ADDR: log each hit (registers, insn count) without stopping
    int pc_log_max = 200;
    std::string style_rom, dump_ram;
    std::vector<std::pair<uint64_t, std::string>> dump_ram_at;   // --dump-ram-at F@INSN
    std::vector<std::pair<uint64_t, std::pair<uint32_t, uint8_t>>> pokes;   // --poke ADDR=BYTE@INSN
    std::vector<std::pair<uint64_t, std::string>> peeks;         // --peek LABEL:ADDR:LEN[,ADDR:LEN...]@INSN
    bool midi_pickup_opt = false;                                  // --midi-pickup
    bool limiter_opt = false;                                      // --limiter: the live output's true-peak limiter on at start
    bool led_log = false;                                          // --led-log: print LED word and LCD changes with the instruction count
    bool led_beat_sync_on = true;                                  // --no-led-beat-sync: leave the OS's sixteenth countdown alone
    bool midi_immediate = false;                                   // --midi-immediate: host MIDI ports get bytes as produced (docs/TIMING.md)
    double midi_latency_ms = -1;                                   // --midi-latency MS: extra delay of scheduled MIDI out (-1 = auto)
    bool scif_sync = true;                                         // --no-scif-sync: MIDI ports only advanced per chunk (docs/TIMING.md)
    std::string timing_log_path;                                   // --timing-log FILE: MIDI out, key-ons, position, keys (docs/TIMING.md)
    bool native_opt = false;                                       // --panel-native
    std::string midi_in_port, midi_out_port[2];                    // --midi-in-port / --midi-out-a-port / --midi-out-b-port
    int knob_sync_opt = -1; bool knob_log = false;               // --knob-sync / --no-knob-sync (default: with the panel), --knob-log
    size_t top_n = 12;
    std::vector<std::string> forced;
    std::vector<std::string> scsi_specs;
    std::vector<std::pair<uint64_t, std::string>> console_in;   // --console-in TEXT@INSN
    std::vector<std::pair<uint64_t, std::vector<uint8_t>>> midi_at;   // --midi HEXBYTES@INSN
    int scsi_trace = 0, scsi_log = 0, ssi_trace = 0;
    bool ssi_drop = false;
    std::string swp_dump_meg, dump_wave_ram;
    int dump_wave_ram_mb = 8;
    bool spc_legacy = false;
    int latch_log = 0;
    bool svc_tail_show = false;
    uint64_t svc_log_from = ~0ull, svc_log_to = 0; std::set<int> svc_skip_pc;   // --svc-log FROM TO [--svc-skip-pc HEX]: print every kernel call in the window
    uint64_t hist_from = 0, hist_to = ~0ull, hist_prev = 0; bool hist_targets = false;   // --hist-from N --hist-to M --hist-targets
    std::string rtc_time;
    bool io_turbo_on = true;                   // run unpaced (sound muted) while the OS loads or saves
    bool fast_io_on = true;                    // native versions of the OS's card / wave-memory loops (src/fast_io.cpp)
    bool idle_skip_on = false;                 // the idle fast-forward (--idle-skip)
    bool tick_wake_on = false;                 // wake the sequencer task on every sequencer tick (--tick-wake)
    bool proll_cli = false;                    // --piano-roll: piano roll on without a page, its messages printed
    std::vector<std::pair<uint64_t, std::string>> proll_edits;
    bool io_spans = false;                     // --io-spans: print each burst of card / SCSI / wave-memory activity with its length
    bool show_console = false, hist = false, onchip_log = false, regs_dump = false;
    std::string seq_prefix;
    std::string swp_rom_l, swp_rom_h, swp_sintab, swp_wav, swp_wave_image;
    int swp_trace = 0, swp_simm_mb = 64, swp_tail = 0;
    bool swp_wave_le = false;
    std::string audio_dev_spec;                                // --audio
    std::vector<std::string> audio_also_specs;                 // --audio-also (repeatable): more outputs, same sound
    unsigned audio_latency_ms = 100;
    unsigned audio_pairs = 1;                    // --audio-outs: output channel pairs that get the mix (bit p = 2p+1 / 2p+2)
    double audio_volume = 1.0;
    bool realtime = false;
    std::string audio_in_spec;                                 // --audio-in: the SAMPLING INPUT (A/D converter)
    double audio_in_gain_db = 0;
    bool audio_in_monitor = true, audio_in_through = false;
    bool swp_batch = false;
    int swp_thread = -1;                           // --swp-thread: -1 = by the number of cores
    bool no_jit = false;
    bool aieb2_on = false, aieb2_monitor = false;
    std::string aieb2_wav;
    double battery_volts = 3.1;
    uint32_t swp_write_wait = 0;   // --swp-wave-le: the image is already little-endian 32-bit words (default: rs7kdump's big-endian words)
    std::string midi_in, midi_out_a, midi_out_b;
    bool midi_thru_a = false;                                  // --midi-thru-a: a cable from MIDI OUT A to MIDI IN
    std::vector<uint32_t> breaks;
    std::string card_path, card_layout = "mbr", card_export, card_save;
    int card_mb = 16, card_trace = 0, ptc_log = 0;
    uint64_t card_at = 0; bool card_at_set = false;   // --card-at N: the card goes into the slot at instruction N instead of being there from reset
    bool card_ro = false, card_writeback = false;
    std::string sram_file, flash_file;
    uint64_t save_every = 20000000;
    int panel_port = -1;                                   // -1 = no server
    std::string panel_host = "127.0.0.1", panel_html;
    bool card_detect_high = false, invert_encoders = false, panel_log = false;
    int key_dwell = -1;                                            // --key-dwell N (scans of a key's column; -1 = Panel's default)
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--entry" && i + 1 < argc) entry = uint32_t(std::stoul(argv[++i], nullptr, 16));
        else if (a == "--max" && i + 1 < argc) { max_insn = std::stoull(argv[++i]); max_given = true; }
        else if (a == "--png" && i + 1 < argc) png = argv[++i];
        else if (a == "--trace" && i + 1 < argc) trace_path = argv[++i];
        else if (a == "--console") show_console = true;
        else if (a == "--hist") hist = true;
        else if (a == "--io-spans") io_spans = true;
        else if (a == "--piano-roll") proll_cli = true;
        else if (a == "--proll-edit" && i + 1 < argc) {        // --proll-edit FILE@INSN[M]: apply a {"t":"proll_edit"} message from a file
            const std::string v = argv[++i]; const auto at = v.rfind('@');
            std::string n = v.substr(at + 1); uint64_t m = 1; if (!n.empty() && (n.back() == 'M' || n.back() == 'm')) { m = 1000000; n.pop_back(); }
            proll_edits.push_back({std::stoull(n) * m, v.substr(0, at)});
        }
        else if (a == "--fast-io") fast_io_on = true;
        else if (a == "--no-fast-io") fast_io_on = false;
        else if (a == "--idle-skip") idle_skip_on = true;
        else if (a == "--no-idle-skip") idle_skip_on = false;
        else if (a == "--tick-wake") tick_wake_on = true;
        else if (a == "--no-tick-wake") tick_wake_on = false;
        else if (a == "--io-turbo") io_turbo_on = true;
        else if (a == "--no-io-turbo") io_turbo_on = false;
        else if (a == "--hist-targets") { hist = true; hist_targets = true; }
        else if (a == "--hist-from" && i + 1 < argc) { std::string t = argv[++i]; uint64_t m = 1; if (!t.empty() && (t.back() == 'M' || t.back() == 'm')) { m = 1000000; t.pop_back(); } hist_from = std::stoull(t) * m; }
        else if (a == "--hist-to" && i + 1 < argc) { std::string t = argv[++i]; uint64_t m = 1; if (!t.empty() && (t.back() == 'M' || t.back() == 'm')) { m = 1000000; t.pop_back(); } hist_to = std::stoull(t) * m; }
        else if (a == "--onchip-log") onchip_log = true;
        else if (a == "--regs") regs_dump = true;
        else if (a == "--seq" && i + 1 < argc) seq_prefix = argv[++i];
        else if (a == "--card" && i + 1 < argc) card_path = argv[++i];
        else if (a == "--card-mb" && i + 1 < argc) card_mb = std::atoi(argv[++i]);
        else if (a == "--card-layout" && i + 1 < argc) card_layout = argv[++i];
        else if (a == "--card-ro") card_ro = true;
        else if (a == "--card-writeback") card_writeback = true;
        else if (a == "--card-export" && i + 1 < argc) card_export = argv[++i];
        else if (a == "--card-save" && i + 1 < argc) card_save = argv[++i];
        else if (a == "--card-trace" && i + 1 < argc) card_trace = std::atoi(argv[++i]);
        else if (a == "--card-at" && i + 1 < argc) {                // --card-at N[M]: insert the card (PTC0 + chip) at instruction N
            std::string t = argv[++i]; uint64_t m = 1;
            if (!t.empty() && (t.back() == 'M' || t.back() == 'm')) { m = 1000000; t.pop_back(); }
            card_at = uint64_t(std::stoull(t)) * m; card_at_set = true;
        }
        else if (a == "--ptc-log" && i + 1 < argc) ptc_log = std::atoi(argv[++i]);   // print the first N port C reads (card pins)
        else if (a == "--swp-wave-image" && i + 1 < argc) swp_wave_image = argv[++i];
        else if (a == "--swp-wave-le") swp_wave_le = true;
        else if (a == "--audio" && i + 1 < argc) audio_dev_spec = argv[++i];
        else if (a == "--audio-also" && i + 1 < argc) audio_also_specs.push_back(argv[++i]);
        else if (a == "--audio-latency" && i + 1 < argc) audio_latency_ms = unsigned(std::max(20, std::atoi(argv[++i])));
        else if (a == "--audio-outs" && i + 1 < argc) {
            std::string e;
            if (!rs7000swp::AudioOutput::parse_outs(argv[++i], &audio_pairs, &e)) { std::fprintf(stderr, "%s\n", e.c_str()); return 2; }
        }
        else if (a == "--audio-volume" && i + 1 < argc) audio_volume = std::max(0.0, std::min(1.0, std::atof(argv[++i])));
        else if (a == "--realtime") realtime = true;
        else if (a == "--audio-in" && i + 1 < argc) audio_in_spec = argv[++i];
        else if (a == "--audio-in-gain" && i + 1 < argc) audio_in_gain_db = std::max(-60.0, std::min(40.0, std::atof(argv[++i])));
        else if (a == "--audio-in-monitor" && i + 1 < argc) audio_in_monitor = std::atoi(argv[++i]) != 0;
        else if (a == "--audio-in-through") audio_in_through = true;
        else if (a == "--swp-batch") swp_batch = true;
        else if (a == "--swp-thread" && i + 1 < argc) swp_thread = std::atoi(argv[++i]) != 0;
        else if (a == "--no-jit") no_jit = true;
        else if (a == "--aieb2") aieb2_on = true;
        else if (a == "--aieb2-monitor") { aieb2_on = true; aieb2_monitor = true; }
        else if (a == "--aieb2-wav" && i + 1 < argc) { aieb2_on = true; aieb2_wav = argv[++i]; }
        else if (a == "--battery" && i + 1 < argc) battery_volts = std::max(0.0, std::atof(argv[++i]));
        else if (a == "--swp-write-wait" && i + 1 < argc) swp_write_wait = uint32_t(std::max(0, std::atoi(argv[++i])));
        else if (a == "--swp-write-wait-mu2000") swp_write_wait = 15714;
        else if (a == "--swp-rom" && i + 2 < argc) { swp_rom_l = argv[++i]; swp_rom_h = argv[++i]; }
        else if (a == "--swp-sintab" && i + 1 < argc) swp_sintab = argv[++i];
        else if (a == "--swp-simm" && i + 1 < argc) swp_simm_mb = std::atoi(argv[++i]);
        else if (a == "--midi-in" && i + 1 < argc) midi_in = argv[++i];
        else if (a == "--midi-out-a" && i + 1 < argc) midi_out_a = argv[++i];
        else if (a == "--midi-thru-a") midi_thru_a = true;
        else if (a == "--midi-out-b" && i + 1 < argc) midi_out_b = argv[++i];
        else if (a == "--swp-wav" && i + 1 < argc) swp_wav = argv[++i];
        else if (a == "--swp-trace" && i + 1 < argc) swp_trace = std::atoi(argv[++i]);
        else if (a == "--swp-tail" && i + 1 < argc) swp_tail = std::atoi(argv[++i]);   // print the last N SWP30 register accesses at exit
        else if (a == "--sram-file" && i + 1 < argc) sram_file = argv[++i];
        else if (a == "--flash-file" && i + 1 < argc) flash_file = argv[++i];
        else if (a == "--save-every" && i + 1 < argc) save_every = std::stoull(argv[++i]);
        else if (a == "--panel-port" && i + 1 < argc) panel_port = std::atoi(argv[++i]);
        else if (a == "--panel-host" && i + 1 < argc) panel_host = argv[++i];
        else if (a == "--panel-html" && i + 1 < argc) panel_html = argv[++i];
        else if (a == "--panel-log") panel_log = true;
        else if (a == "--card-detect-high") card_detect_high = true;
        else if (a == "--periph-irq") periph_irq = true;
        else if (a == "--cold") cold = true;
        else if (a == "--key" && i + 1 < argc) {                    // --key CODE@START[+HOLD]: panel switch CODE (hex matrix code) down at instruction START for HOLD instructions
            unsigned code = 0;
            const std::string v = argv[++i];
            const auto at = v.find('@');
            if (at == std::string::npos) { std::fprintf(stderr, "bad --key %s (use CODE@START[+HOLD], CODE in hex, counts in instructions, M = million)\n", v.c_str()); return 1; }
            code = unsigned(std::stoul(v.substr(0, at), nullptr, 16));
            auto num = [](std::string t) { uint64_t m = 1; if (!t.empty() && (t.back() == 'M' || t.back() == 'm')) { m = 1000000; t.pop_back(); } return uint64_t(std::stoull(t)) * m; };
            const auto plus = v.find('+', at);
            const uint64_t start = num(v.substr(at + 1, plus == std::string::npos ? std::string::npos : plus - at - 1));
            const uint64_t hold = plus == std::string::npos ? 2000000 : num(v.substr(plus + 1));
            key_events.push_back({start, code, true});
            key_events.push_back({start + hold, code, false});
        }
        else if (a == "--enc" && i + 1 < argc) {               // --enc K+@START / K-@START: one encoder step (K = 0..3)
            const std::string v = argv[++i];
            const auto at = v.find('@');
            if (at < 2 || (v[1] != '+' && v[1] != '-')) { std::fprintf(stderr, "bad --enc %s (use K+@START or K-@START)\n", v.c_str()); return 1; }
            std::string t = v.substr(at + 1); uint64_t m = 1;
            if (!t.empty() && (t.back() == 'M' || t.back() == 'm')) { m = 1000000; t.pop_back(); }
            key_events.push_back({uint64_t(std::stoull(t)) * m, 0x1000u | unsigned(v[0] - '0'), v[1] == '+'});
        }
        else if (a == "--pot" && i + 1 < argc) {               // --pot SLOT=VALUE@START: set an analog slot (0..23) to 0..255
            const std::string v = argv[++i];
            const auto eq = v.find('='), at = v.find('@');
            if (eq == std::string::npos || at == std::string::npos || at < eq) { std::fprintf(stderr, "bad --pot %s (use SLOT=VALUE@START)\n", v.c_str()); return 1; }
            std::string t = v.substr(at + 1); uint64_t m = 1;
            if (!t.empty() && (t.back() == 'M' || t.back() == 'm')) { m = 1000000; t.pop_back(); }
            const unsigned slot = unsigned(std::stoul(v.substr(0, eq))), val = unsigned(std::stoul(v.substr(eq + 1, at - eq - 1)));
            key_events.push_back({uint64_t(std::stoull(t)) * m, 0x2000u | (slot << 8) | (val & 0xFF), true});
        }
        else if (a == "--no-spc") use_spc = false;
        else if (a == "--no-slave-open") slave_open = false;
        else if (a == "--swp-res-low") swp_res_high = false;
        else if (a == "--spc-open" && i + 1 < argc) { spc_open = int(std::stoul(argv[++i], nullptr, 16)); spc_legacy = true; }
        else if (a == "--scsi" && i + 1 < argc) scsi_specs.push_back(argv[++i]);
        else if (a == "--console-in" && i + 1 < argc) {        // type a line into the debug console (SCI0) at an instruction count
            const std::string v = argv[++i];
            const auto at = v.rfind('@');
            std::string t = v.substr(0, at);
            uint64_t when = 0;
            if (at != std::string::npos) { std::string n = v.substr(at + 1); uint64_t m = 1; if (!n.empty() && (n.back() == 'M' || n.back() == 'm')) { m = 1000000; n.pop_back(); } when = std::stoull(n) * m; }
            console_in.push_back({when, t + "\r"});
        }
        else if (a == "--midi" && i + 1 < argc) {              // --midi 903C64@1700M: bytes into MIDI IN at an instruction count
            const std::string v = argv[++i];
            const auto at = v.rfind('@');
            const std::string hx = v.substr(0, at);
            std::vector<uint8_t> by;
            for (size_t k = 0; k + 1 < hx.size(); k += 2) by.push_back(uint8_t(std::stoul(hx.substr(k, 2), nullptr, 16)));
            uint64_t when = 0;
            if (at != std::string::npos) { std::string n = v.substr(at + 1); uint64_t m = 1; if (!n.empty() && (n.back() == 'M' || n.back() == 'm')) { m = 1000000; n.pop_back(); } when = std::stoull(n) * m; }
            midi_at.push_back({when, by});
        }
        else if (a == "--scsi-trace" && i + 1 < argc) scsi_trace = std::atoi(argv[++i]);
        else if (a == "--scsi-log" && i + 1 < argc) scsi_log = std::atoi(argv[++i]);
        else if (a == "--ssi-trace" && i + 1 < argc) ssi_trace = std::atoi(argv[++i]);   // first N wave-memory transfers through IC57
        else if (a == "--ssi-drop") ssi_drop = true;                                     // debugging: IC57 discards sample data
        else if (a == "--dump-wave-ram-mb" && i + 1 < argc) dump_wave_ram_mb = std::max(1, std::min(64, std::atoi(argv[++i])));
        else if (a == "--dump-wave-ram" && i + 1 < argc) dump_wave_ram = argv[++i];     // first 8 MB of the sample DRAM at exit (16-bit samples, little-endian)
        else if (a == "--swp-dump-meg" && i + 1 < argc) swp_dump_meg = argv[++i];        // MEG program, mixer routing, registers (+ F.ram) at exit
        else if (a == "--pc-log" && i + 1 < argc) pc_logs.push_back(uint32_t(std::stoul(argv[++i], nullptr, 16)));
        else if (a == "--pc-log-max" && i + 1 < argc) pc_log_max = std::atoi(argv[++i]);
        else if (a == "--spc-ints" && i + 1 < argc) { spc_ints = uint8_t(std::stoul(argv[++i], nullptr, 16)); spc_legacy = true; }
        else if (a == "--spc-st2" && i + 1 < argc) { spc_st2 = uint8_t(std::stoul(argv[++i], nullptr, 16)); spc_legacy = true; }
        else if (a == "--spc-cmd" && i + 1 < argc) { spc_cmd = uint8_t(std::stoul(argv[++i], nullptr, 16)); spc_legacy = true; }
        else if (a == "--spc-log" && i + 1 < argc) spc_log = std::atoi(argv[++i]);
        else if (a == "--force-read" && i + 1 < argc) forced.push_back(argv[++i]);
        else if (a == "--latch-log" && i + 1 < argc) latch_log = std::atoi(argv[++i]);
        else if (a == "--svc-tail") svc_tail_show = true;
        else if (a == "--svc-log" && i + 2 < argc) { auto cv = [](std::string t) { uint64_t m = 1; if (!t.empty() && (t.back() == 'M' || t.back() == 'm')) { m = 1000000; t.pop_back(); } return std::stoull(t) * m; }; svc_log_from = cv(argv[++i]); svc_log_to = cv(argv[++i]); }
        else if (a == "--svc-skip-pc" && i + 1 < argc) svc_skip_pc.insert(int(std::stoul(argv[++i], nullptr, 16)));
        else if (a == "--hist-top" && i + 1 < argc) top_n = size_t(std::atoi(argv[++i]));
        else if (a == "--dump-ram" && i + 1 < argc) dump_ram = argv[++i];
        else if (a == "--knob-sync") knob_sync_opt = 1;          // keep the knobs at the OS's values for the track / mode
        else if (a == "--no-knob-sync") knob_sync_opt = 0;
        else if (a == "--knob-log") knob_log = true;
        else if (a == "--midi-pickup") midi_pickup_opt = true;
        else if (a == "--limiter") limiter_opt = true;
        else if (a == "--led-log") led_log = true;
        else if (a == "--no-led-beat-sync") led_beat_sync_on = false;
        else if (a == "--timing-log" && i + 1 < argc) timing_log_path = argv[++i];
        else if (a == "--no-scif-sync") scif_sync = false;
        else if (a == "--midi-immediate") midi_immediate = true;
        else if (a == "--midi-latency" && i + 1 < argc) midi_latency_ms = std::atof(argv[++i]);
        else if (a == "--panel-native" || a == "--window") native_opt = true;
        else if (a == "--midi-in-port" && i + 1 < argc) midi_in_port = argv[++i];
        else if (a == "--midi-out-a-port" && i + 1 < argc) midi_out_port[0] = argv[++i];
        else if (a == "--midi-out-b-port" && i + 1 < argc) midi_out_port[1] = argv[++i];
        else if (a == "--poke" && i + 1 < argc) {              // --poke HEXADDR=HEXBYTE@INSN[M]: write one RAM byte (experiments)
            const std::string v = argv[++i]; const auto at = v.rfind('@'), eq = v.find('=');
            std::string n = v.substr(at + 1); uint64_t m = 1; if (!n.empty() && (n.back() == 'M' || n.back() == 'm')) { m = 1000000; n.pop_back(); }
            pokes.push_back({std::stoull(n) * m, {uint32_t(std::stoul(v.substr(0, eq), nullptr, 16)), uint8_t(std::stoul(v.substr(eq + 1, at - eq - 1), nullptr, 16))}});
        }
        else if (a == "--peek" && i + 1 < argc) {              // --peek LABEL:HEXADDR:LEN[,HEXADDR:LEN]...@INSN[M]: print RAM bytes
            const std::string v = argv[++i]; const auto at = v.rfind('@');
            std::string n = v.substr(at + 1); uint64_t m = 1; if (!n.empty() && (n.back() == 'M' || n.back() == 'm')) { m = 1000000; n.pop_back(); }
            peeks.push_back({std::stoull(n) * m, v.substr(0, at)});
        }
        else if (a == "--dump-ram-at" && i + 1 < argc) {       // --dump-ram-at FILE@INSN[M]: SDRAM snapshot during the run
            const std::string v = argv[++i]; const auto at = v.rfind('@');
            std::string n = v.substr(at + 1); uint64_t m = 1; if (!n.empty() && (n.back() == 'M' || n.back() == 'm')) { m = 1000000; n.pop_back(); }
            dump_ram_at.push_back({std::stoull(n) * m, v.substr(0, at)});
        }
        else if (a == "--style-rom" && i + 1 < argc) style_rom = argv[++i];
        else if (a == "--rtc-host") rtc_host = true;
        else if (a == "--rtc-time" && i + 1 < argc) rtc_time = argv[++i];
        else if (a == "--invert-encoders") invert_encoders = true;
        else if (a == "--key-dwell" && i + 1 < argc) key_dwell = std::atoi(argv[++i]);
        else if (a == "--break" && i + 1 < argc) breaks.push_back(uint32_t(std::stoul(argv[++i], nullptr, 16)));
    }

    std::vector<uint8_t> flash = slurp(argv[1]);
    if (flash.size() != 0x400000) { std::fprintf(stderr, "expected a 4 MB flash image, got %zu bytes\n", flash.size()); return 1; }

    // Program flash: IC37 (kernel + OS) and IC79 (resources), 2 MB each, behind the CPU's CS0.  A flash file from an
    // earlier run replaces the image; the original stays untouched.
    Tracker flash_track, sram_track;
    bool flash_file_missing = false;
    if (!flash_file.empty()) {
        std::vector<uint8_t> saved; size_t found = 0;
        switch (load_exact(flash_file, 0x400000, &saved, &found)) {
        case LoadResult::Loaded: flash = std::move(saved); std::printf("flash: image loaded from %s\n", flash_file.c_str()); break;
        case LoadResult::Missing: flash_file_missing = true; break;
        case LoadResult::WrongSize: std::fprintf(stderr, "flash: %s is %zu bytes, expected 4194304; not touching it\n", flash_file.c_str(), found); return 1;
        case LoadResult::Unreadable: std::fprintf(stderr, "flash: cannot read %s\n", flash_file.c_str()); return 1;
        }
    }
    Flash ic37, ic79;
    ic37.load(std::vector<uint8_t>(flash.begin(), flash.begin() + 0x200000));
    ic79.load(std::vector<uint8_t>(flash.begin() + 0x200000, flash.end()));
    flash_track.set_saved(flash);
    auto flash_image = [&] { std::vector<uint8_t> v = ic37.data(); v.insert(v.end(), ic79.data().begin(), ic79.data().end()); return v; };

    Sh3Bus bus;
    // CS0 is an 8 MB block (A22:A21 pick IC37 / IC79 / IC93, the fourth slot is empty, A23 and up are not decoded).  Without
    // an IC93 image the block is treated as 4 MB, as before.
    std::vector<uint8_t> style_img;
    if (!style_rom.empty()) {
        style_img = slurp(style_rom);
        if (style_img.size() != 0x200000) { std::fprintf(stderr, "style rom: %s is %zu bytes, expected 2097152\n", style_rom.c_str(), style_img.size()); return 1; }
    }
    const uint32_t cs0_mirror = style_img.empty() ? 0x03C00000u : 0x03800000u;
    bus.map_device("ic37", 0x00000000, 0x200000, 2, ic37, cs0_mirror);
    bus.map_device("ic79", 0x00200000, 0x200000, 2, ic79, cs0_mirror);
    if (!style_img.empty()) bus.map_rom("ic93", 0x00400000, 0x200000, style_img, cs0_mirror, 2);
    bus.map_ram("sdram", 0x0C000000, 0x800000);
    if (!cold) {   // what the (missing) loader does: OS image to RAM at flash address - 0x10000
        auto* ram = bus.memory("sdram");
        std::copy(flash.begin() + 0x20000, flash.begin() + 0x200000, ram->begin() + 0x10000);
    }
    bus.map_ram("sram", 0x18000000, 0x20000);
    bool sram_file_missing = false;
    if (!sram_file.empty()) {
        std::vector<uint8_t> saved; size_t found = 0;
        switch (load_exact(sram_file, 0x20000, &saved, &found)) {
        case LoadResult::Loaded: *bus.memory("sram") = saved; std::printf("sram: loaded %s\n", sram_file.c_str()); break;
        case LoadResult::Missing: sram_file_missing = true; break;
        case LoadResult::WrongSize: std::fprintf(stderr, "sram: %s is %zu bytes, expected 131072; not touching it\n", sram_file.c_str(), found); return 1;
        case LoadResult::Unreadable: std::fprintf(stderr, "sram: cannot read %s\n", sram_file.c_str()); return 1;
        }
    }
    sram_track.set_saved(*bus.memory("sram"));
    // Writes the files that changed (or do not exist yet).  Returns false if a write failed.
    auto persist = [&](const char* why) {
        bool ok = true; std::string err;
        if (!sram_file.empty()) {
            const auto& m = *bus.memory_view("sram");      // read-only view: keeps the JIT's translations
            if (sram_file_missing) { ok &= save_atomic(sram_file, m, &err); if (ok) { sram_track.set_saved(m); sram_file_missing = false; std::printf("sram: created %s (%s)\n", sram_file.c_str(), why); } }
            else if (sram_track.save_if_changed(sram_file, m, &err)) std::printf("sram: saved %s (%s)\n", sram_file.c_str(), why);
            if (!err.empty()) { std::fprintf(stderr, "sram: %s\n", err.c_str()); ok = false; err.clear(); }
        }
        if (!flash_file.empty()) {
            const auto img = flash_image();
            if (flash_file_missing && ic37.generation() + ic79.generation() == 0) { /* nothing programmed yet: do not create a copy of flash.bin */ }
            else {
                if (flash_track.save_if_changed(flash_file, img, &err)) { std::printf("flash: saved %s (%s; programs %llu, sector erases %llu, chip erases %llu)\n", flash_file.c_str(), why,
                    (unsigned long long)(ic37.stats().programs + ic79.stats().programs), (unsigned long long)(ic37.stats().sector_erases + ic79.stats().sector_erases),
                    (unsigned long long)(ic37.stats().chip_erases + ic79.stats().chip_erases)); flash_file_missing = false; }
                if (!err.empty()) { std::fprintf(stderr, "flash: %s\n", err.c_str()); ok = false; }
            }
        }
        return ok;
    };

    Rs7000Lcd lcd;
    Rs7000LcdPort lcd_port(lcd, 80e6);
    attach_lcd(bus, lcd_port);
    std::ostringstream lcd_trace;
    lcd_port.record_trace(&lcd_trace);

    OnChip onchip;
    onchip.log_all = onchip_log;
    bus.map_device("onchip", 0x04000000, 0x01000000, 4, onchip);
    bus.set_p4_handler(&onchip);
    // Front panel: first-mapped-wins, so it goes in front of the SWP30 window and the CS5 / CS6 catch-alls.
    Panel panel;
    panel.battery_volts = battery_volts;
    panel.attach(bus);
    panel.card_detect_high = card_detect_high;
    panel.invert_encoders = invert_encoders;
    if (key_dwell >= 0) panel.key_dwell = unsigned(key_dwell);
    onchip.add_pins(0xA4000126, 0x01, [&] { return panel.ptd_pins(); });            // PTD0: EFFECT switch
    onchip.add_pins(0xA4000124, 0x01, [&] { return panel.ptc_pins(); });            // PTC0: card detect
    onchip.add_pins(0xA400012A, 0xFF, [&] { return panel.ptf_pins(); });            // PTF: encoders
    onchip.add_pins(0xA400012E, 0x18, [&] { return panel.pth_pins(); });            // PTH3 / PTH4: pads
    onchip.periph.adc.analog_in = [&](unsigned ch) { return uint16_t(panel.adc(ch) << 2); };   // the panel's knobs are 8-bit, the ADC is 10-bit
    onchip.reg_written = [&](uint32_t k, uint8_t v) {
        if (k == 0xA4000124) panel.on_pcdr_write(v);
        else if (k == 0xA4000128) { panel.on_pedr_write(v); if (swp_trace > 0) std::printf("PEDR <- %02X insn=%llu\n", v, (unsigned long long)onchip.insn()); }
    };
    std::vector<uint8_t> midi_a, midi_b;
    onchip.sci.on_tx = [&](uint8_t b) { onchip.console += char(b); };
    PanelBridge* midi_page = nullptr;                          // the page's Web MIDI outputs (set once the bridge exists)
    rs7000lcd::MidiPorts midi_ports;                           // the computer's MIDI ports (--midi-*-port)
    {
        std::string err;
        auto fail = [&](const std::vector<std::string>& names) {
            std::fprintf(stderr, "midi: %s; the ports are:%s\n", err.c_str(), names.empty() ? " (none)" : "");
            for (size_t k = 0; k < names.size(); ++k) std::fprintf(stderr, "  %zu  %s\n", k, names[k].c_str());
            return 1;
        };
        if (!midi_in_port.empty() && !midi_ports.open_input(midi_in_port, &err)) return fail(rs7000lcd::MidiPorts::list_inputs());
        for (unsigned p = 0; p < 2; ++p)
            if (!midi_out_port[p].empty() && !midi_ports.open_output(p, midi_out_port[p], &err)) return fail(rs7000lcd::MidiPorts::list_outputs());
        if (midi_ports.any())
            std::printf("midi: IN <- %s, OUT A -> %s, OUT B -> %s\n", midi_ports.input_name().empty() ? "-" : midi_ports.input_name().c_str(),
                        midi_ports.output_name(0).empty() ? "-" : midi_ports.output_name(0).c_str(),
                        midi_ports.output_name(1).empty() ? "-" : midi_ports.output_name(1).c_str());
    }
    // --timing-log (docs/TIMING.md): every MIDI OUT byte at the end of its stop bit (emulated time), and when it was
    // handed to the host's MIDI port (host time)
    static rs7000lcd::TimingLog tlog;
    if (!timing_log_path.empty() && !tlog.open(timing_log_path)) { std::fprintf(stderr, "cannot write %s\n", timing_log_path.c_str()); return 1; }
    auto wall_ns = [] { return double(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); };
    // Live runs send MIDI OUT to the host ports at a steady delay after its emulated time (midi_scheduler.hpp): with
    // an audio device, when the sound of that moment is heard; with the wall-clock pacer, --midi-latency after it.
    rs7000lcd::MidiScheduler midi_sched;                       // (declared after midi_ports: stops before it closes)
    rs7000lcd::EmuWallMap emu_wall(0.0005, 0.04);
    bool midi_sched_live = false;                              // set by the main loop while the run is paced
    double midi_margin_s = 0;
    midi_sched.send = [&](unsigned p, uint8_t b) { midi_ports.send(p, b); };
    midi_sched.keep_sent = tlog.on();
    auto midi_tx = [&](unsigned p, uint8_t b) {
        const double emu = onchip.scif[p].time_ns();
        (p ? midi_b : midi_a).push_back(b);
        if (p == 0 && midi_thru_a) onchip.scif[0].feed_rx(b);   // the cable: each byte arrives as it finishes leaving
        if (midi_page) midi_page->midi_out(p, b, emu);
        const bool to_port = !midi_ports.output_name(p).empty();
        if (to_port && midi_sched_live && emu_wall.ready()) {
            if (!midi_sched.running()) midi_sched.start();
            midi_sched.push(p, b, emu_wall.wall_of(emu * 1e-9 + midi_margin_s), emu);
        } else if (to_port) {
            midi_ports.send(p, b);
            if (tlog.on()) tlog.deliver(emu, wall_ns(), "port", p, 1);
        }
        if (tlog.on()) tlog.midi_byte(p, emu, b);
    };
    onchip.scif[0].on_tx = [&](uint8_t b) { midi_tx(0, b); };
    onchip.scif[1].on_tx = [&](uint8_t b) { midi_tx(1, b); };
    if (!midi_in.empty()) {
        std::ifstream mf(midi_in, std::ios::binary);
        if (!mf) { std::fprintf(stderr, "cannot read %s\n", midi_in.c_str()); return 1; }
        onchip.scif[0].feed_rx(std::vector<uint8_t>((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>()));
    }
    uint64_t scif_insn = 0;
    // SWP30B: first-mapped wins, so it goes in front of the CS5 catch-all.
    rs7000swp::Swp30Port swp;
    {
        std::string err;
        if (!swp_rom_l.empty() && !swp.load_wave_rom(swp_rom_l, swp_rom_h, &err)) { std::fprintf(stderr, "swp: %s\n", err.c_str()); return 1; }
        if (!swp_wave_image.empty()) {
            auto img = slurp(swp_wave_image);
            if (img.empty() || img.size() % 4) {
                std::error_code ec;
                const bool there = std::filesystem::exists(swp_wave_image, ec);
                const std::string cwd = std::filesystem::current_path(ec).string();
                if (!there) std::fprintf(stderr, "swp: cannot use wave image %s: file not found (looked in %s)\n", swp_wave_image.c_str(), cwd.c_str());
                else std::fprintf(stderr, "swp: cannot use wave image %s: it is %zu bytes; a wave image is a whole number of 4-byte words (the dump is normally 16 MB)\n",
                                  swp_wave_image.c_str(), img.size());
                return 1;
            }
            if (swp_wave_le) swp.set_wave_rom(std::move(img));
            else swp.set_wave_image_be(std::move(img));       // rs7kdump writes each 32-bit word big-endian
        }
        if (!swp_sintab.empty()) { if (!swp.load_sintab(swp_sintab, &err)) { std::fprintf(stderr, "swp: %s\n", err.c_str()); return 1; } }
        else swp.use_standin_sintab();
        swp.set_sample_memory(4, unsigned(swp_simm_mb));
        if (swp_trace > 0) {
            auto left_p = std::make_shared<int>(swp_trace);        // outlives this block (the callback runs for the whole session)
            swp.set_trace([left_p](bool w, uint32_t idx, uint16_t v) {
                int& left = *left_p;
                if (left <= 0) return;
                --left;
                std::printf("SWP30 %c reg[%03X] chan=%02X slot=%02X %s %04X\n", w ? 'W' : 'R', idx, idx >> 6, idx & 63, w ? "<-" : "->", v);
            });
        }
    }
    Sh3Cpu* cpu_ptr = nullptr;                                 // set once the CPU exists; the SWP30 counter register reads CPU time
    swp.set_clock_ns([&] { return cpu_ptr ? cpu_ptr->instructions() * 25 : uint64_t(0); });
    struct SwpAcc { bool w; uint32_t idx; uint16_t v; uint32_t pc; uint64_t insn; };
    std::vector<SwpAcc> swp_ring(size_t(std::max(swp_tail, 0)));
    uint64_t swp_ring_n = 0;
    if (swp_tail > 0)
        swp.set_trace([&](bool w, uint32_t idx, uint16_t v) {
            swp_ring[swp_ring_n++ % swp_ring.size()] = {w, idx, v, cpu_ptr ? cpu_ptr->state().pc : 0u, cpu_ptr ? cpu_ptr->instructions() : 0};
        });
    swp.set_sync_on_access(!swp_batch);
    swp.set_write_wait_ns(swp_write_wait);
    uint64_t swp_wait_rem_ns = 0;                              // sub-instruction remainder of the write waits
    swp.on_write_wait = [&](uint32_t ns) {
        if (!cpu_ptr) return;
        swp_wait_rem_ns += ns;
        cpu_ptr->stall(swp_wait_rem_ns / 25);
        swp_wait_rem_ns %= 25;
    };
    attach_swp30(bus, swp);
    rs7000swp::SmiPort smi(swp);                               // IC63: sample-DRAM geometry registers (CS6 + 0x40000)
    attach_smi(bus, smi);
    swp.set_reset_line(!swp_res_high);                         // power-up: PEDR = 0 (PE6 low): running with the default polarity
    onchip.swp_res_level = [&](bool high) { swp.set_reset_line(swp_res_high ? high : !high); };
    std::vector<int16_t> swp_pcm;
    Latches cs5, cs6a, cs6b;
    if (latch_log > 0) { cs5.log_left = cs6a.log_left = cs6b.log_left = &latch_log; }
    for (const auto& f : forced) {
        const auto eq = f.find('=');
        if (eq == std::string::npos) { std::fprintf(stderr, "bad --force-read %s (use ADDR=VAL, hex)\n", f.c_str()); return 1; }
        const uint32_t a = uint32_t(std::stoul(f.substr(0, eq), nullptr, 16)), v = uint32_t(std::stoul(f.substr(eq + 1), nullptr, 16));
        (a >= 0x18100000 ? cs6b : a >= 0x18000000 ? cs6a : cs5).force[a] = v;
    }
    cs5.base = 0x14000000; cs6a.base = 0x18020000; cs6b.base = 0x18100000;
    // CS5 + 0xC0000: the SCSI controller IC51 (mapped first, so it wins the overlap with the CS5 catch-all)
    SpcStub spc_stub;                                          // old no-target model, only for the --spc-* experiments
    spc_stub.timeout_ints = spc_ints; spc_stub.timeout_st2 = spc_st2; spc_stub.select_cmd = spc_cmd; spc_stub.log = spc_log; spc_stub.open_bus = spc_open;
    Spc spc;
    spc.log = spc_log;
    spc.trace = scsi_trace;
    for (const auto& spec : scsi_specs) {
        const auto eq = spec.find('=');
        if (eq == std::string::npos || eq == 0) { std::fprintf(stderr, "bad --scsi %s (use ID=IMAGE[,cdrom|,removable][,ro])\n", spec.c_str()); return 1; }
        const int id = std::atoi(spec.substr(0, eq).c_str());
        if (id < 0 || id > 7 || id == Spc::kOwnId) { std::fprintf(stderr, "--scsi %s: the ID must be 0..5 or 7 (6 is the RS7000)\n", spec.c_str()); return 1; }
        if (spc.device(id)) { std::fprintf(stderr, "--scsi %s: ID %d is already in use\n", spec.c_str(), id); return 1; }
        std::string path = spec.substr(eq + 1);
        ScsiDisk::Kind kind = ScsiDisk::Kind::Disk;
        bool ro = false;
        for (;;) {                                             // trailing options
            const auto c = path.rfind(',');
            if (c == std::string::npos) break;
            const std::string opt = path.substr(c + 1);
            if (opt == "cdrom") kind = ScsiDisk::Kind::Cdrom;
            else if (opt == "removable") kind = ScsiDisk::Kind::Removable;
            else if (opt == "ro") ro = true;
            else if (opt == "disk") kind = ScsiDisk::Kind::Disk;
            else break;
            path.erase(c);
        }
        auto disk = std::make_shared<ScsiDisk>();
        disk->log = scsi_log;
        std::string err;
        if (!disk->open(path, kind, ro, &err)) { std::fprintf(stderr, "--scsi: %s\n", err.c_str()); return 1; }
        std::printf("scsi: ID %d = %s\n", id, disk->describe().c_str());
        spc.attach(id, disk);
    }
    if (use_spc && spc_legacy) bus.map_device("spc", Spc::kRegBase, Spc::kRegSize, 2, spc_stub);
    else if (use_spc) {
        bus.map_device("spc", Spc::kRegBase, Spc::kRegSize, 2, spc);
        bus.map_device("spc-dma", Spc::kDmaBase, Spc::kDmaSize, 2, spc.dma_port);
    }
    if (!scsi_specs.empty() && (!use_spc || spc_legacy)) { std::fprintf(stderr, "--scsi needs the SCSI controller (drop --no-spc / --spc-*)\n"); return 1; }
    // CS5 + 0x40000..0x7FFFF: IC57, the "SSI": its wave-memory port moves sample data between the CPU and the SWP30's
    // wave memory; every other register reads all ones, as the open bus this used to be (include/rs7000swp/ssi.hpp)
    rs7000swp::Ssi ssi(swp);
    ssi.trace = ssi_trace;
    ssi.drop_writes = ssi_drop;
    if (slave_open) bus.map_device("ssi", rs7000swp::Ssi::kPhysBase, rs7000swp::Ssi::kSize, 2, ssi);
    bus.map_device("cs5", 0x14000000, 0x04000000, 2, cs5);
    // CS6 minus the SmartMedia window (0x18080000..0x18100000), which has its own devices.
    bus.map_device("cs6a", 0x18020000, 0x00060000, 1, cs6a);
    // AIEB2 I/O expansion board: control latch in CS6 (first-mapped wins, so it goes in front of the CS6 catch-all).
    rs7000swp::Aieb2 aieb2;
    if (aieb2_on) bus.map_device("aieb2", rs7000swp::Aieb2::kPhysBase, rs7000swp::Aieb2::kSize, 1, aieb2);
    if (aieb2_on) {
        onchip.add_pins(0xA400012C, 0x04, [&] { return aieb2.pg_pins(); });       // PTG2 = CN2 pin 29 ("IO"): presence loopback
        aieb2.monitor = aieb2_monitor;
        if (!aieb2_wav.empty()) {
            std::string err;
            if (!aieb2.open_wav(aieb2_wav, &err)) { std::fprintf(stderr, "aieb2: %s\n", err.c_str()); return 1; }
        }
        swp.on_frame = [&](int32_t& l, int32_t& r) {
            int32_t m[16];
            for (int i = 0; i < 16; ++i) m[i] = swp.melo(i);
            int16_t o[rs7000swp::Aieb2::kChannels];
            aieb2.sample(m, o);
            if (aieb2.monitor) {                           // (the frame is on the resampling scale, as the AIEB2's 16 bits)
                l += o[0] + o[2] + o[4];
                r += o[1] + o[3] + o[5];
            }
        };
        std::printf("aieb2: I/O expansion board installed (AS1-AS6, DIGITAL/OPTICAL OUT%s%s%s)\n",
                    aieb2_monitor ? "; AS outputs mixed into the main output" : "", aieb2_wav.empty() ? "" : "; recording to ",
                    aieb2_wav.c_str());
    }
    // ---- SAMPLING INPUT (--audio-in): the A/D converter on MELI 0/1 --------------------------------------------
    std::unique_ptr<rs7000swp::AudioInput> audio_in;
    if (!audio_in_spec.empty()) {
        std::string err;
        audio_in = rs7000swp::AudioInput::open(audio_in_spec, audio_latency_ms, &err);
        if (!audio_in) { std::fprintf(stderr, "audio-in: %s\n", err.c_str()); return 1; }
        std::printf("audio-in: %s, gain %+.1f dB; used on the record page with SOURCE = A/D INPUT (%s)%s\n", audio_in->description().c_str(),
                    audio_in_gain_db, audio_in_monitor ? "monitored on the outputs there" : "not monitored",
                    audio_in_through ? "; also fed in normal play (--audio-in-through)" : "");
    }
    struct AdState { bool open = false; int16_t l = 0, r = 0; } ad;   // (l / r: the last input frame after the gain)
    const int32_t in_gain = int32_t(std::lround(std::pow(10.0, audio_in_gain_db / 20) * 4096));   // 4.12 fixed point
    if (audio_in) {
        // The A/D converter's 16 bits sit on the serial line as MELO's do: x << 5 comes back as x after an unattenuated
        // route (the scale the recorder takes MELO at; the unit's analog INPUT knob sets the real level) [I].
        // By default the input is only there while the A/D input is open (the record page with SOURCE = A/D INPUT).  In
        // normal play V1.22 also routes MELI 0/1 into the mix (about -24 dB) and the effects; --audio-in-through feeds
        // the input all the time, so that is heard too, as it would be on the unit (docs/AUDIO_INPUT.md).
        swp.on_input = [&ssi, &ad, &audio_in, in_gain, through = audio_in_through](int32_t* meli) {
            const bool open = ssi.ad_input();
            if (open && !ad.open) audio_in->restart();     // a file / tone starts again; a device drops what it queued
            ad.open = open;
            if (!open && !through) { ad.l = ad.r = 0; return; }
            int16_t l, r;
            audio_in->next(&l, &r);
            const auto g = [in_gain](int16_t v) { return int16_t(std::clamp<int32_t>((int32_t(v) * in_gain) >> 12, -32768, 32767)); };
            ad.l = g(l); ad.r = g(r);
            meli[0] = int32_t(ad.l) << 5;
            meli[1] = int32_t(ad.r) << 5;
        };
    }
    {                                                          // IC57 records MELO 0/1 (A/D input or resampling)
        auto prev = swp.on_frame;
        const bool monitor = audio_in_monitor;
        swp.on_frame = [&ssi, &swp, prev, monitor](int32_t& l, int32_t& r) {
            if (prev) prev(l, r);
            // MELO 0/1 on the resampling scale (16-bit << 5): unclamped for the outputs, 16-bit for the recorder
            const int32_t w0 = swp.melo(0) >> 5, w1 = swp.melo(1) >> 5;
            const auto sat = [](int32_t v) { return int16_t(std::clamp<int32_t>(v, -32768, 32767)); };
            if (ssi.resampling()) { l = w0; r = w1; }      // the mix comes out on MELO 0/1 through IC57
            else if (monitor && ssi.ad_input()) { l += w0; r += w1; }   // the A/D input as the OS routed it [?]
            ssi.record_frame(sat(w0), sat(w1));
        };
    }
    if (swp_thread < 0) {
        const char* e = std::getenv("RS7000_SWP_THREAD");
        swp_thread = e && *e ? (*e != '0') : std::thread::hardware_concurrency() >= 2;
    }
    swp.set_threaded(swp_thread != 0);                       // (after the callbacks above: they run on the render thread)
    bus.map_device("cs6b", 0x18100000, 0x03F00000, 1, cs6b);

    // ---- SmartMedia card --------------------------------------------------
    rs7000sm::NandChip chip;
    rs7000sm::SmartMediaPorts sm_ports(chip);
    rs7000sm::NandImage card{rs7000sm::Geometry{}};
    bool have_card = false, card_is_folder = false;
    std::ostringstream card_log;
    if (!card_path.empty()) {
        std::string err;
        namespace fs = std::filesystem;
        if (fs::is_directory(card_path)) {
            rs7000sm::ImportReport rep;
            const auto layout = card_layout == "flat" ? rs7000sm::Layout::Flat : rs7000sm::Layout::Mbr;
            if (!rs7000sm::build_card(card_path, card_mb, layout, &card, &rep, &err)) { std::fprintf(stderr, "card: %s\n", err.c_str()); return 1; }
            std::printf("card: imported %s -> %d MB card, %zu files, %zu dirs, %llu bytes, %zu skipped, %zu renamed\n", card_path.c_str(), card_mb,
                        rep.files, rep.dirs, (unsigned long long)rep.bytes, rep.skipped.size(), rep.renamed.size());
            card_is_folder = true;
        } else {
            if (!rs7000sm::NandImage::load_new(card_path, &card, &err)) { std::fprintf(stderr, "card: %s\n", err.c_str()); return 1; }
            std::printf("card: loaded %s (%d MB)\n", card_path.c_str(), card.geometry().mb);
        }
        have_card = true;
    }
    rs7000sm::attach_smartmedia(bus, sm_ports);
    if (have_card && !card_at_set) { chip.insert(&card); chip.set_write_protect(card_ro); }
    std::function<uint64_t()> insn_now = [] { return uint64_t(0); };
    int traced = 0;
    chip.set_trace([&](const char* what, uint32_t v) {
        if (traced++ < card_trace) std::printf("  nand %-4s %02X  (insn %llu)\n", what, v, (unsigned long long)insn_now());
    });
    onchip.pcdr_mask = 0x0E;
    onchip.pcdr_pins = [&] {
        chip.sync();                                  // R/B is read through port C: the chip clock must be current
        const uint8_t v = chip.pcdr_bits();
        if (ptc_log > 0 && have_card) { --ptc_log; std::printf("  PTC read %02X (insn %llu)\n", v, (unsigned long long)insn_now()); }
        return v;
    };
    uint64_t chip_insn = 0;
    chip.set_sync([&] {
        const uint64_t n = insn_now();
        chip.tick((n - chip_insn) * 25);            // ~2 cycles per instruction at 80 MHz
        chip_insn = n;
    });

    // ---- front-panel UI bridge ---------------------------------------------------------------------
    panel.set_card(have_card && !card_at_set);
    WsServer panel_server;
    PanelBridge panel_bridge(panel, panel_server);
    const bool panel_on = panel_port >= 0;
    if (panel_log) panel_bridge.log = [](const std::string& l) { std::printf("panel input: %s\n", l.c_str()); std::fflush(stdout); };
    if (panel_on) {
        midi_page = &panel_bridge;
        std::string err;
        if (!panel_html.empty()) {
            std::ifstream hf(panel_html, std::ios::binary);
            if (!hf) { std::fprintf(stderr, "cannot read %s\n", panel_html.c_str()); return 1; }
            panel_server.set_page(std::string((std::istreambuf_iterator<char>(hf)), std::istreambuf_iterator<char>()));
        }
        if (!panel_server.listen(uint16_t(panel_port), &err, panel_host)) { std::fprintf(stderr, "panel: %s\n", err.c_str()); return 1; }
        panel_bridge.set_lcd_source([&](std::vector<uint8_t>& packed, int& w, int& h) {
            const VirtualLcd& v = lcd.refresh();
            w = v.width(); h = v.height();
            packed = PanelBridge::pack_1bpp(v.on_bitmap(), w, h);
            return true;
        });
        std::printf("panel: WebSocket on ws://%s:%u/%s\n", panel_host.c_str(), unsigned(panel_server.port()),
                    panel_html.empty() ? "  (open ui/dist/rs7000_panel.html and put that URL in the Emulator box, or pass --panel-html)" : "");
        if (!panel_html.empty()) std::printf("panel: open http://%s:%u/\n", panel_host.c_str(), unsigned(panel_server.port()));
        std::fflush(stdout);
    }
    // native front panel window
    std::unique_ptr<rs7000lcd::NativePanel> native;
    if (native_opt) {
        native = std::make_unique<rs7000lcd::NativePanel>(panel);
        native->set_lcd_source([&](std::vector<uint8_t>& packed, int& w, int& h) {
            const VirtualLcd& v = lcd.refresh();
            w = v.width(); h = v.height();
            packed = PanelBridge::pack_1bpp(v.on_bitmap(), w, h);
            return true;
        });
        if (panel_log) native->log = [](const std::string& l) { std::printf("panel input: %s\n", l.c_str()); std::fflush(stdout); };
        std::string err;
        if (!native->start(&err)) { std::fprintf(stderr, "panel window: %s\n", err.c_str()); return 1; }
        std::printf("panel: window open (settings in %s)\n", native->settings_file.c_str());
        if (midi_ports.any()) {
            std::string st;
            if (!midi_ports.input_name().empty()) st += "MIDI in: " + midi_ports.input_name();
            for (unsigned p = 0; p < 2; ++p)
                if (!midi_ports.output_name(p).empty()) st += std::string(st.empty() ? "" : "   ") + "out " + char('A' + p) + ": " + midi_ports.output_name(p);
            native->set_status(st);
            std::printf("panel: %s\n", st.c_str());   // (the window no longer shows it)
        }
        std::fflush(stdout);
    }
    panel.on_card = [&](bool inserted) {
        if (!inserted) { chip.eject(); return; }
        if (have_card) { chip.insert(&card); chip.set_write_protect(card_ro); }
        else {                                                  // nothing to put in the slot: take it back and tell the page
            std::fprintf(stderr, "panel: no card image was given (--card), so there is no card to insert\n");
            panel.set_card(false);
            panel_bridge.send_card_state();
        }
    };
    auto panel_service = [&](bool force) {
        if (!panel_on && !native) return;
        static auto last = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        if (!force && now - last < std::chrono::milliseconds(1)) return;   // input reaches the OS within about 1 ms
        last = now;
        if (panel_on) panel_bridge.service();
        if (native) { native->service(); if (native->quit_requested()) g_stop = 1; }
    };

    Sh3Cpu cpu(bus);
    std::unique_ptr<rs7000lcd::KnobSync> knob_sync;
    uint64_t knob_next = 0, naming_next = 0, led_log_next = 0, led_log_lcd = 0, led_sync_next = 0, tlog_next = 0;
    rs7000lcd::LedBeatSync led_beat_sync;                          // the BPM LEDs in bar / beat mode change with the bar
    led_beat_sync.rd8 = [&bus](uint32_t a) { return bus.read8(a); };
    led_beat_sync.wr8 = [&bus](uint32_t a, uint8_t v) { bus.write8(a, v); };
    led_beat_sync.enabled = led_beat_sync_on;
    if (led_log) {                                                 // every LED word change, after the page's own hook
        auto prev = panel.on_led_word;
        panel.on_led_word = [prev, &cpu_ptr_for_log = cpu_ptr](unsigned g, uint16_t w) {
            if (prev) prev(g, w);
            std::printf("led word %u = %04X at insn %llu\n", g, w, cpu_ptr_for_log ? (unsigned long long)cpu_ptr_for_log->instructions() : 0ull);
        };
    }
    if (knob_sync_opt == 1 || (knob_sync_opt == -1 && (panel_on || native))) {
        auto* ram = bus.memory("sdram");
        knob_sync = std::make_unique<rs7000lcd::KnobSync>(
            [ram](uint32_t a) { const uint32_t o = a & 0x00FFFFFF; return o < ram->size() ? (*ram)[o] : uint8_t(0); },
            [&panel](unsigned s) { return panel.pot(s); });
        panel_bridge.pot_view = [&knob_sync](unsigned s) { return uint8_t(knob_sync->shown(s)); };   // the page draws these
    }
    // MASTER EFFECT knobs put back where the page / window left them (docs/MASTER_EFFECT_RESTORE.md)
    rs7000lcd::MfxRestore mfx_restore([&panel](unsigned s) { return panel.pot(s); }, [&panel](unsigned s, uint8_t v) { panel.set_pot(s, v); });
    panel_bridge.on_mfx_restore = [&](unsigned s, uint8_t v) { mfx_restore.request(s, v, cpu.instructions()); };
    if (native) native->on_mfx_restore = [&](unsigned s, uint8_t v) { mfx_restore.request(s, v, cpu.instructions()); };
    // ---- emulator setup: the menu's ROM files, audio output and MIDI ports (rs7007_setup.ini, emu_setup.hpp) ------------
    // The page ({"t":"setup",...} on connect, {"t":"setup_apply"} / {"t":"ls"} back) and the panel window (the same
    // JSON) both come here, on this thread.  MIDI ports switch at once, the audio output at the top of the next chunk
    // (setup_audio), new ROM files save everything and restart the program (g_restart).
    rs7000lcd::EmuSetup setup_now;
    auto set_item = [](rs7000lcd::EmuSetup::Item& it, const std::string& v) { it.value = v; it.set = true; };
    set_item(setup_now.flash, argv[1]); set_item(setup_now.style, style_rom); set_item(setup_now.wave, swp_wave_image);
    set_item(setup_now.wave_le, swp_wave_le ? "1" : "0"); set_item(setup_now.audio, audio_dev_spec);
    set_item(setup_now.midi_in, midi_ports.input_name()); set_item(setup_now.midi_out_a, midi_ports.output_name(0));
    set_item(setup_now.midi_out_b, midi_ports.output_name(1));
    struct { bool pending = false; std::string spec; } setup_audio;
    rs7000lcd::EmuSetup setup_file;                          // what the file gets: only what actually opened
    auto save_setup_file = [&] {
        if (!setup_file.save(rs7000lcd::EmuSetup::default_path())) { std::fprintf(stderr, "setup: cannot write %s\n", rs7000lcd::EmuSetup::default_path()); return false; }
        return true;
    };
    auto setup_message = [&] {
        rs7000lcd::EmuSetup::Choices c;
        c.audio = rs7000swp::AudioOutput::devices();
        c.midi_in = rs7000lcd::MidiPorts::list_inputs();
        c.midi_out = rs7000lcd::MidiPorts::list_outputs();
        const char* h = std::getenv("COMPUTERNAME");
        if (!h) h = std::getenv("HOSTNAME");
        c.host = h ? h : "";
        return setup_now.message(c);
    };
    // -> {"t":"setup_result","ok":B,"restart":B,"note":TEXT}
    auto setup_apply = [&](const std::string& text) -> std::string {
        Json j;
        if (!Json::parse(text, &j)) return "{\"t\":\"setup_result\",\"ok\":false,\"note\":\"bad request\"}";
        rs7000lcd::EmuSetup want = rs7000lcd::EmuSetup::from_json(j);
        auto result = [](bool ok, bool restart, const std::string& note) {
            return std::string("{\"t\":\"setup_result\",\"ok\":") + (ok ? "true" : "false") + ",\"restart\":" + (restart ? "true" : "false") +
                   ",\"note\":\"" + rs7000lcd::EmuSetup::json_escape(note) + "\"}";
        };
        auto is_file = [](const std::string& f) { std::error_code ec; return std::filesystem::is_regular_file(f, ec); };
        if (want.flash.value.empty() || !is_file(want.flash.value)) return result(false, false, "The flash file was not found: " + want.flash.value);
        if (!want.style.value.empty() && !is_file(want.style.value)) return result(false, false, "The style ROM file was not found: " + want.style.value);
        if (want.wave.value.empty() || !is_file(want.wave.value)) return result(false, false, "The wave ROM file was not found: " + want.wave.value);
        std::string note;
        // MIDI ports: reopen the ones that changed
        auto midi_set = [&](int port, const std::string& name, rs7000lcd::EmuSetup::Item& now) {
            if (name == now.value) return;
            std::string err;
            if (port < 0) { midi_ports.close_input(); if (!name.empty() && !midi_ports.open_input(name, &err)) note += "MIDI IN: " + err + ". "; }
            else { midi_ports.close_output(unsigned(port)); if (!name.empty() && !midi_ports.open_output(unsigned(port), name, &err)) note += std::string("MIDI OUT ") + char('A' + port) + ": " + err + ". "; }
            now.value = port < 0 ? midi_ports.input_name() : midi_ports.output_name(unsigned(port));
            std::printf("setup: MIDI %s -> %s\n", port < 0 ? "IN" : port ? "OUT B" : "OUT A", now.value.empty() ? "-" : now.value.c_str());
        };
        midi_set(-1, want.midi_in.value, setup_now.midi_in);
        midi_set(0, want.midi_out_a.value, setup_now.midi_out_a);
        midi_set(1, want.midi_out_b.value, setup_now.midi_out_b);
        if (want.audio.value != setup_now.audio.value) { setup_audio.pending = true; setup_audio.spec = want.audio.value; }
        const bool restart = want.flash.value != setup_now.flash.value || want.style.value != setup_now.style.value ||
                             want.wave.value != setup_now.wave.value || (want.wave_le.value == "1") != (setup_now.wave_le.value == "1");
        // the file gets everything, so it decides next time: the ROM files as chosen, the ports that opened, the audio
        // output once it has opened (setup_audio, below)
        setup_file = setup_now;
        setup_file.flash = want.flash; setup_file.style = want.style; setup_file.wave = want.wave; setup_file.wave_le = want.wave_le;
        if (!save_setup_file()) note += std::string("Could not write ") + rs7000lcd::EmuSetup::default_path() + ". ";
        if (setup_audio.pending && !restart) note += "Opening the audio output... ";
        if (restart) {
            std::printf("setup: new ROM files; saving and restarting\n"); std::fflush(stdout);
            g_restart = true; g_stop = 1;
            return result(true, true, note + "Restarting with the new ROM files...");
        }
        return result(note.empty(), false, note.empty() ? std::string("Applied.") : note);
    };
    if (panel_on) {
        panel_bridge.setup_message = setup_message;
        panel_bridge.on_setup = [&](const Json& j, int client) {
            const Json* t = j.get("t");
            if (t && t->str == "ls") { const Json* d = j.get("dir"); panel_bridge.send_to(client, rs7000lcd::EmuSetup::list_dir(d && d->type == Json::Type::String ? d->str : std::string())); return; }
            std::string text = "{\"t\":\"setup_apply\"";
            for (const auto& kv : j.obj)
                if (kv.second.type == Json::Type::String) text += ",\"" + kv.first + "\":\"" + rs7000lcd::EmuSetup::json_escape(kv.second.str) + "\"";
                else if (kv.second.type == Json::Type::Bool) text += ",\"" + kv.first + "\":" + (kv.second.b ? "true" : "false");
            text += "}";
            panel_bridge.send_to(client, setup_apply(text));
            panel_bridge.send_text(setup_message());
            if (native) native->setup_info(setup_message());
        };
    }
    if (native) {
        native->setup_info(setup_message());
        native->on_setup = [&](const std::string& json) {
            native->setup_result(setup_apply(json));
            native->setup_info(setup_message());
            if (panel_on) panel_bridge.send_text(setup_message());
        };
    }
    // MIDI CC pickup (soft takeover) for MIDI from the page and --midi
    rs7000lcd::MidiPickup midi_pickup([ram = bus.memory("sdram")](uint32_t a) { const uint32_t o = a & 0x00FFFFFF; return o < ram->size() ? (*ram)[o] : uint8_t(0); });
    midi_pickup.set_enabled(midi_pickup_opt);
    if (native) {
        native->on_pickup = [&](bool on) { midi_pickup.set_enabled(on); };
        if (midi_pickup_opt) native->set_pickup(true);
        if (limiter_opt) native->set_limiter(true);
    }
    auto midi_to_os = [&](const std::vector<uint8_t>& b) { onchip.scif[0].feed_rx(midi_pickup.filter(b, cpu.instructions())); };
    panel_bridge.on_midi_in = midi_to_os;
    panel_bridge.on_pickup = [&](bool on) { midi_pickup.set_enabled(on); };
    // True-peak brickwall limiter on the live output, after MASTER VOLUME (docs/LIMITER.md); the page's / window's
    // Limiter button or --limiter.  Not on --swp-wav captures or resampling.
    rs7000swp::TruePeakLimiter limiter(44100.0);
    limiter.set_enabled(limiter_opt);
    auto set_limiter = [&](bool on) { if (on != limiter.enabled()) std::printf("limiter %s\n", on ? "on" : "off"); limiter.set_enabled(on); };
    panel_bridge.on_limiter = set_limiter;
    if (native) native->on_limiter = set_limiter;
    // Piano roll (docs/PIANO_ROLL.md): the page's Piano Roll window shows and edits the phrase of the current track
    rs7000lcd::PianoRoll proll;
    proll.rd8 = [&bus](uint32_t a) { return bus.read8(a); };
    proll.wr8 = [&bus](uint32_t a, uint8_t v) { bus.write8(a, v); };
    proll.enabled = proll_cli;
    // edits made while the pattern plays are applied at the start of a sequencer tick (PianoRoll::on_tick)
    cpu.add_native(rs7000lcd::PianoRoll::kSeqTick, [&](rs7000lcd::Sh3Cpu&) { proll.on_tick(); return false; });
    proll.now_ = [&cpu] { return cpu.instructions(); };
    proll.lcd_bits = [&lcd] { return lcd.refresh().on_bitmap(); };
    proll.press_exit = [&] {                                   // EXIT (0x23) down now, up 3 M instructions later
        key_events.push_back({cpu.instructions(), 0x23, true});
        key_events.push_back({cpu.instructions() + 3000000, 0x23, false});
    };
    // Clients: the browser pages (any page that wants it) and the native window's Piano Roll (--panel-native).
    bool proll_page = false, proll_native = false;
    auto proll_send = [&](const std::string& m) {
        if (m.empty()) return;
        if (panel_on) panel_bridge.send_text(m);
        if (native) native->proll_message(m);
        if (proll_cli) std::printf("proll: %s (insn %llu)\n", m.c_str(), (unsigned long long)cpu.instructions());
    };
    auto proll_want = [&] { proll.enabled = proll_page || proll_native || proll_cli; };
    panel_bridge.on_proll = [&](bool on) { proll_page = on; proll_want(); if (on) proll_send(proll.poll(true)); };
    if (native) {
        native->on_proll = [&](bool on) { proll_native = on; proll_want(); if (on) proll_send(proll.poll(true)); };
        native->on_proll_edit = [&](const std::string& text) {
            rs7000lcd::Json j;
            if (rs7000lcd::Json::parse(text, &j)) proll_send(proll.apply(j));
        };
        native->on_midi_in = [&](const std::vector<uint8_t>& b) { midi_to_os(b); };   // the Piano Roll's keyboard
        native->on_switch = [&](unsigned code, bool down) { proll.key(code, down); };  // EDIT opens the Piano Roll
    }
    panel_bridge.on_proll_edit = [&](const rs7000lcd::Json& j) { proll_send(proll.apply(j)); };
    panel_bridge.on_proll_close = [&] { proll.close(); };
    panel_bridge.on_switch = [&](unsigned code, bool down) { proll.key(code, down); tlog.key(double(cpu.instructions()) * 25, code, down); };
    panel_bridge.on_midi_sent = [&](unsigned port, size_t n, double emu) { if (tlog.on()) tlog.deliver(emu, wall_ns(), "page", port, n); };
    swp.on_keyon = [&](uint64_t voices) { if (tlog.on()) tlog.keyon(double(cpu.instructions()) * 25, voices); };
    uint64_t proll_next = 0, proll_pos_next = 0;
    cpu_ptr = &cpu;
    uint64_t midi_port_next = 0;
    if (no_jit) cpu.set_jit(false);
    if (cold) { cpu.reset(true); periph_irq = true; }   // real boot from the reset vector: the kernel in flash handles exceptions and interrupts
    else cpu.set_exception_mode(ExceptionMode::Stop);   // no kernel: report exceptions instead of vectoring into empty memory
    onchip.insn = [&] { return cpu.instructions(); };
    onchip.scif_sync = scif_sync;
    spc.insn = spc_stub.insn = [&] { return cpu.instructions(); };
    spc.pc = spc_stub.pc = [&] { return cpu.state().pc; };
    spc.dreq = [&] {                                           // SPC-DREQ: one unit on a DMAC channel set to external request
        auto& dmac = onchip.periph.dmac;
        static int shown = 0;
        if (scsi_trace > 0 && shown < 4) {
            ++shown;
            for (int ch = 0; ch < 4; ++ch)
                if (dmac.chcr(ch) & 1) std::printf("  scsi: DMAC ch%d SAR %08X DAR %08X TCR %06X CHCR %08X DMAOR %04X\n", ch, dmac.sar(ch), dmac.dar(ch), dmac.count(ch), dmac.chcr(ch), dmac.dmaor());
        }
        const uint64_t u = dmac.units;
        dmac.request(0);
        return dmac.units != u;
    };
    for (Latches* l : {&cs5, &cs6a, &cs6b}) l->where = [&] { return std::make_pair(cpu.state().pc, cpu.instructions()); };
    onchip.dma_read = [&](uint32_t a, unsigned n) { return n == 1 ? uint32_t(bus.read8(a)) : n == 2 ? uint32_t(bus.read16(a)) : bus.read32(a); };
    onchip.dma_write = [&](uint32_t a, unsigned n, uint32_t v) { if (n == 1) bus.write8(a, uint8_t(v)); else if (n == 2) bus.write16(a, uint16_t(v)); else bus.write32(a, v); };
    if (periph_irq) onchip.irq = [&](IntSrc src, bool level) { cpu.intc().set_line(src, level); };
    if (periph_irq) spc.irq = spc_stub.irq = [&](IntSrc src, bool level) { cpu.intc().set_line(src, level); };
    if (rtc_host) onchip.periph.rtc.set_from_host();
    else if (!rtc_time.empty()) {
        int y, mo, d, h = 0, mi = 0, se = 0;
        if (std::sscanf(rtc_time.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se) < 3 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 59) {
            std::fprintf(stderr, "bad --rtc-time %s (use YYYY-MM-DDTHH:MM:SS)\n", rtc_time.c_str());
            return 1;
        }
        onchip.periph.rtc.set_time(y, mo, d, h, mi, se);
    }
    insn_now = [&] { return cpu.instructions(); };
    if (!cold) { cpu.state().pc = entry; cpu.state().r[15] = 0x8C7FFFF0; }
    for (uint32_t b : breaks) cpu.add_breakpoint(b);
    FastIo fast_io;
    if (fast_io_on) {
        fast_io.install(cpu, bus, [&] { chip.sync(); chip.finish_busy(); }, [&](uint64_t n) { spc.skip_ahead(n); });
        if (!std::getenv("RS7000_NO_DELAY_SKIP")) fast_io.counter_free = [&] { return swp.counter_free_running(); };
    }
    if (idle_skip_on) fast_io.install_idle(cpu, bus);
    if (tick_wake_on) fast_io.install_tick_wake(cpu, bus);
    for (uint32_t a : pc_logs) cpu.add_hook(a, [&pc_log_max, a](Sh3Cpu& c) {
        if (pc_log_max > 0) {
            --pc_log_max;
            const auto& r = c.state();
            std::printf("  pc-log %08X insn=%llu r0=%08X r4=%08X r5=%08X r6=%08X r7=%08X pr=%08X sp=%08X\n", a, (unsigned long long)c.instructions(), r.r[0], r.r[4], r.r[5], r.r[6], r.r[7], r.pr, r.r[15]);
        }
        return false;
    });

    // The OS reaches its RTOS through TRAPA #31 with the service code in R0
    // (negative).  The kernel is not in the update file; until it is modelled,
    // every service "succeeds" (R0 = 0) and the calls are tallied.
    struct Svc { uint64_t n = 0; uint32_t first_pc = 0; uint32_t first_args[4] = {}; };
    std::map<int32_t, Svc> svcs;
    std::map<std::pair<int32_t, uint32_t>, std::pair<uint64_t, uint64_t>> svc_sites;   // (code, pc) -> (count, last insn)
    std::vector<std::pair<uint64_t, std::array<uint32_t, 7>>> svc_tail;   // cold boot: the last kernel calls (the kernel handles them)
    cpu.set_trap_handler([&](Sh3Cpu& c, unsigned imm) {
        if (imm != 31) return false;
        auto& s = c.state();
        Svc& v = svcs[int32_t(s.r[0])];
        if (!v.n++) { v.first_pc = s.pc - 2; for (int i = 0; i < 4; ++i) v.first_args[i] = s.r[4 + i]; }
        if (cold) {                                                 // observe only: the real kernel does the work
            auto& site = svc_sites[{int32_t(s.r[0]), s.pc - 2}];
            ++site.first; site.second = c.instructions();
            if (c.instructions() >= svc_log_from && c.instructions() < svc_log_to && !svc_skip_pc.count(int(s.pc - 2)))
                std::printf("svc %llu code %d r4=%08X r5=%08X r6=%08X r7=%08X pc=%08X pr=%08X\n", (unsigned long long)c.instructions(), int32_t(s.r[0]), s.r[4], s.r[5], s.r[6], s.r[7], s.pc - 2, s.pr);
            svc_tail.push_back({c.instructions(), {s.r[0], s.r[4], s.r[5], s.r[6], s.r[7], s.pc - 2, s.pr}});
            if (svc_tail.size() > 24) svc_tail.erase(svc_tail.begin());
            return false;
        }
        s.r[0] = 0;
        return true;
    });

    // Frame sequence: whenever the panel content differs from the last saved
    // frame (checked every 200k instructions), save out/<prefix>_NNN.png.
    std::vector<uint8_t> last_frame;
    int frame_no = 0;
    auto snapshot = [&](bool force) {
        if (seq_prefix.empty()) return;
        lcd.refresh();
        if (!force && lcd.panel().on_bitmap() == last_frame) return;
        last_frame = lcd.panel().on_bitmap();
        char name[512];
        std::snprintf(name, sizeof name, "%s_%03d.png", seq_prefix.c_str(), frame_no++);
        lcd.panel().write_png(name);
        std::printf("frame %03d at %llu instructions -> %s\n", frame_no - 1, (unsigned long long)cpu.instructions(), name);
    };

    std::map<uint32_t, uint64_t> pc_hist;
    struct IoSpan { uint64_t start, end, card0, scsi0, wave0, card1, scsi1, wave1; };
    std::vector<IoSpan> io_spans_v; uint64_t io_card = 0, io_scsi = 0, io_wave = 0;
    // I/O turbo: storage traffic (card pages, SCSI bytes, wave-memory words) seen in the last 0.25 s of emulated time,
    // and at least 64 KB of it since the burst began, means the OS is loading or saving: no pacing, sound muted.
    struct Turbo { uint64_t last = 0, card = 0, scsi = 0, wave = 0, burst_bytes = 0, burst_start = 0; bool on = false;
                   uint64_t on_insn = 0; std::chrono::steady_clock::time_point on_wall; } turbo;
    StopReason why = StopReason::None;
    uint64_t done = 0, last_save = 0;
    // ---- live audio -----------------------------------------------------------------------------------------------
    std::unique_ptr<rs7000swp::AudioOutput> audio_dev;
    // --audio-also: more devices that get the same samples, e.g. an interface's line out and headphone endpoints,
    // which some Windows drivers show as separate stereo devices.  Only the first device paces the run; the others are
    // kept topped up from it (on the same hardware they run on the same clock).
    std::vector<std::unique_ptr<rs7000swp::AudioOutput>> audio_also;
    rs7000swp::use_fine_timer();                                // Windows: 1 ms sleeps instead of 15.6 ms (no-op elsewhere)
    if (audio_dev_spec.empty() && !audio_also_specs.empty()) { std::fprintf(stderr, "--audio-also needs --audio (the device that paces the run)\n"); return 2; }
    if (!audio_dev_spec.empty()) {
        std::string err;
        audio_dev = rs7000swp::AudioOutput::open(audio_dev_spec, audio_latency_ms, &err, audio_pairs);
        if (!audio_dev) { std::fprintf(stderr, "audio: %s\n", err.c_str()); return 1; }
        std::printf("audio: %s, %u ms latency target; the run is paced by the audio clock\n", audio_dev->description().c_str(), audio_latency_ms);
        for (const auto& spec : audio_also_specs) {
            std::unique_ptr<rs7000swp::AudioOutput> o = rs7000swp::AudioOutput::open(spec, audio_latency_ms, &err);
            if (!o) { std::fprintf(stderr, "audio (--audio-also): %s\n", err.c_str()); return 1; }
            std::printf("audio: also %s (the same sound; paced by the first device)\n", o->description().c_str());
            audio_also.push_back(std::move(o));
        }
        std::fflush(stdout);
    }
    rs7000swp::RealtimePacer pacer;
    bool pacing_active = false;                                 // wall-clock pacing was on in the previous chunk
    bool audio_dev_warned = false;
    uint64_t last_underruns = 0, last_slips = 0;
    bool first_speed_note = true;                               // the first report covers start-up (boot, wave image, JIT)
    auto last_speed_note = std::chrono::steady_clock::now();
    std::vector<int16_t> chunk_pcm, live_pcm;
    using clk = std::chrono::steady_clock;
    const auto wall_start = clk::now();
    double t_cpu = 0, t_swp = 0;                                // seconds spent in the CPU / the SWP30 (speed report)
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    if (audio_in && audio_in->live() && !audio_dev && !realtime)
        std::printf("audio-in: note: a live input needs a real-time run (--audio or --realtime, or a panel page playing the sound); "
                    "faster, it runs dry (silence) and slower, it skips\n");
    // --max 0 = no budget; a live run (sound, panel page or --realtime) without --max also runs until Ctrl-C.
    if (max_insn == 0 || (!max_given && (!audio_dev_spec.empty() || panel_on || realtime))) {
        max_insn = UINT64_MAX;
        std::printf("run: no instruction budget, Ctrl-C ends the run (and saves)\n");
    }
    while (done < max_insn) {
        if (g_stop) { std::printf(g_restart ? "restart: saving\n" : "interrupted: saving\n"); break; }
        if (setup_audio.pending) {                              // the menu chose another audio output
            setup_audio.pending = false;
            for (auto& o : audio_also) o->close(false);
            audio_also.clear();
            if (audio_dev) { audio_dev->close(false); audio_dev.reset(); }
            audio_dev_warned = false;
            std::string err;
            if (!setup_audio.spec.empty()) {
                audio_dev = rs7000swp::AudioOutput::open(setup_audio.spec, audio_latency_ms, &err, audio_pairs);
                if (audio_dev) std::printf("setup: audio %s\n", audio_dev->description().c_str());
                else std::fprintf(stderr, "setup: audio: %s\n", err.c_str());
            } else std::printf("setup: no audio device\n");
            set_item(setup_now.audio, audio_dev ? setup_audio.spec : std::string());
            std::string res;
            if (audio_dev || setup_audio.spec.empty()) {
                if (!setup_file.flash.set) setup_file = setup_now;
                setup_file.audio = setup_now.audio;
                save_setup_file();
                res = "{\"t\":\"setup_result\",\"ok\":true,\"note\":\"" + rs7000lcd::EmuSetup::json_escape(audio_dev ? "Audio: " + audio_dev->description() : std::string("No audio output.")) + "\"}";
            } else res = "{\"t\":\"setup_result\",\"ok\":false,\"note\":\"" + rs7000lcd::EmuSetup::json_escape("Audio: " + err) + "\"}";
            if (panel_on) { panel_bridge.send_text(res); panel_bridge.send_text(setup_message()); }
            if (native) { native->setup_result(res); native->setup_info(setup_message()); }
            if (audio_dev && max_insn != UINT64_MAX && !max_given) max_insn = UINT64_MAX;
            std::fflush(stdout);
        }
        if (save_every && done - last_save >= save_every) { persist("periodic"); last_save = done; }
        if (card_at_set && have_card && cpu.instructions() >= card_at) { card_at_set = false; panel.set_card(true); std::printf("card inserted at insn %llu\n", (unsigned long long)cpu.instructions()); }
        for (auto it = console_in.begin(); it != console_in.end();) {
            if (it->first <= cpu.instructions()) { for (char c : it->second) onchip.sci.feed_rx(uint8_t(c)); it = console_in.erase(it); }
            else ++it;
        }
        if (led_log && cpu.instructions() >= led_log_next) {          // LCD changes, checked every 0.2 M instructions (5 ms)
            led_log_next = cpu.instructions() + 200000;
            const auto& bits = lcd.refresh().on_bitmap();
            uint64_t h = 1469598103934665603ull; for (uint8_t b : bits) h = (h ^ b) * 1099511628211ull;
            if (h != led_log_lcd) { led_log_lcd = h; std::printf("lcd change at insn %llu\n", (unsigned long long)cpu.instructions()); }
        }
        if (tlog.on() && cpu.instructions() >= tlog_next) {         // the sequencer's position, every 0.25 M instructions
            tlog_next = cpu.instructions() + 250000;
            auto be = [&](uint32_t a, int n) { uint32_t v = 0; for (int i = 0; i < n; ++i) v = (v << 8) | bus.read8(a + uint32_t(i)); return v; };
            const uint32_t tick = be(0x8C527B84, 4);
            tlog.pos(double(cpu.instructions()) * 25, tick == 0xFFFFFFFFu ? -1LL : (long long)tick, be(0x8C527B88, 2), be(0x8C527B0A, 1), be(0x8C527B09, 1), be(0x8C52652A, 1));
        }
        if (cpu.instructions() >= led_sync_next) {                    // every 1 M instructions (docs/LED_DISPLAY.md)
            led_sync_next = cpu.instructions() + 1000000;
            led_beat_sync.step();
        }
        if ((panel_on || native) && cpu.instructions() >= naming_next) {   // every 1 M: naming pages, MASTER EFFECT restore   // naming pages: the page's keyboard turns alphabetical
            naming_next = cpu.instructions() + 1000000;
            const bool naming = rs7000lcd::PanelBridge::is_naming_page(bus.read8(0x8C507803));
            panel_bridge.set_naming(naming);
            if (native) native->set_naming(naming);
            for (unsigned s : mfx_restore.step(cpu.instructions()))
                std::printf("master effect knob restore: slot %u -> %u at insn %llu\n", s, panel.pot(s), (unsigned long long)cpu.instructions());
        }
        if (knob_sync && cpu.instructions() >= knob_next) {     // every 1 M instructions (25 ms of CPU time)
            knob_next = cpu.instructions() + 1000000;
            for (unsigned s : knob_sync->step(cpu.instructions())) {
                const uint8_t shown = uint8_t(knob_sync->shown(s));
                if (panel_on) panel_bridge.send_pot(s, shown);
                if (native) native->send_pot(s, shown);
                if (knob_log) std::printf("knob sync: slot %u -> %u (track %u, select %u, a/f/p %u) at insn %llu\n", s, shown, knob_sync->track() + 1,
                                          knob_sync->select_mode(), knob_sync->afp_mode(), (unsigned long long)cpu.instructions());
            }
        }
        for (auto it = pokes.begin(); it != pokes.end();) {
            if (it->first <= cpu.instructions()) {
                bus.write8(it->second.first, it->second.second);
                std::printf("poke %08X = %02X at insn %llu\n", it->second.first, it->second.second, (unsigned long long)cpu.instructions());
                it = pokes.erase(it);
            } else ++it;
        }
        for (auto it = peeks.begin(); it != peeks.end();) {
            if (it->first <= cpu.instructions()) {
                const auto& m = *bus.memory("sdram");
                const std::string& spec = it->second; const auto c1 = spec.find(':');
                std::printf("peek %s:", spec.substr(0, c1).c_str());
                std::stringstream ss(spec.substr(c1 + 1)); std::string item;
                while (std::getline(ss, item, ',')) {
                    const auto c = item.find(':');
                    const uint32_t ad = uint32_t(std::stoul(item.substr(0, c), nullptr, 16)) & 0x00FFFFFF; const int len = std::stoi(item.substr(c + 1));
                    for (int k = 0; k < len; ++k) std::printf(" %02X", (ad + k) < m.size() ? m[ad + k] : 0);
                    std::printf(" |");
                }
                std::printf("\n");
                it = peeks.erase(it);
            } else ++it;
        }
        for (auto it = dump_ram_at.begin(); it != dump_ram_at.end();) {
            if (it->first <= cpu.instructions()) {
                std::ofstream rf(it->second, std::ios::binary);
                const auto& m = *bus.memory("sdram");
                rf.write(reinterpret_cast<const char*>(m.data()), std::streamsize(m.size()));
                it = dump_ram_at.erase(it);
            } else ++it;
        }
        if (midi_ports.any() && cpu.instructions() >= midi_port_next) {      // the computer's MIDI IN port, every 1 ms
            midi_port_next = cpu.instructions() + 40000;
            const auto b = midi_ports.take_input();
            if (!b.empty()) midi_to_os(b);
        }
        if (proll.enabled && (panel_on || proll_native) && cpu.instructions() >= proll_pos_next) {   // the play head, every 1 M instructions (25 ms)
            proll_pos_next = cpu.instructions() + 1000000;
            const double delay = audio_dev && audio_dev->alive() ? double(audio_dev->queued_frames()) / 44100.0 : 0.0;
            const std::string m = proll.position(delay);
            if (!m.empty()) { if (panel_on) panel_bridge.send_text(m); if (native && proll_native) native->proll_message(m); }
        }
        if (proll.enabled && cpu.instructions() >= proll_next) {      // the piano roll looks at the OS every 2 M instructions (50 ms)
            proll_next = cpu.instructions() + 2000000;
            proll_send(proll.poll(false));
        }
        for (auto it = proll_edits.begin(); it != proll_edits.end();) {
            if (it->first <= cpu.instructions()) {
                std::ifstream f(it->second); std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                rs7000lcd::Json j;
                if (rs7000lcd::Json::parse(text, &j)) proll_send(proll.apply(j));
                else std::fprintf(stderr, "--proll-edit %s: not JSON\n", it->second.c_str());
                it = proll_edits.erase(it);
            } else ++it;
        }
        for (auto it = midi_at.begin(); it != midi_at.end();) {
            if (it->first <= cpu.instructions()) { midi_to_os(it->second); it = midi_at.erase(it); }
            else ++it;
        }
        for (auto it = key_events.begin(); it != key_events.end();) {   // scheduled key presses (--key)
            if (it->at <= cpu.instructions()) {
                if (it->code & 0x2000) {
                    panel.set_pot((it->code >> 8) & 0x1F, uint8_t(it->code & 0xFF));
                    std::printf("pot %u = %u at insn %llu\n", (it->code >> 8) & 0x1F, it->code & 0xFF, (unsigned long long)cpu.instructions());
                } else if (it->code & 0x1000) {
                    panel.encoder_step(it->code & 3, it->down ? 1 : -1);
                    std::printf("encoder %u %s at insn %llu\n", it->code & 3, it->down ? "+1" : "-1", (unsigned long long)cpu.instructions());
                } else {
                    panel.set_switch(it->code, it->down);
                    proll.key(it->code, it->down);
                    tlog.key(double(cpu.instructions()) * 25, it->code, it->down);
                    std::printf("key %02X %s at insn %llu\n", it->code, it->down ? "down" : "up", (unsigned long long)cpu.instructions());
                }
                it = key_events.erase(it);
            } else ++it;
        }
        uint64_t chunk = std::min<uint64_t>(seq_prefix.empty() ? 10000 : 200000, max_insn - done);
        if (periph_irq) {                                           // stop when a peripheral needs to raise its line
            const uint64_t ev = std::min(onchip.next_event(), spc.next_event()), now = cpu.instructions();
            if (ev > now && ev - now < chunk) chunk = ev - now;
            else if (ev <= now) chunk = 1;
        }
        if (hist) {
            for (uint64_t i = 0; i < chunk; ++i) {
                {
                    const uint64_t n = cpu.instructions();
                    const uint32_t pc = cpu.state().pc;
                    if (n >= hist_from && n < hist_to) {
                        if (!hist_targets) pc_hist[pc]++;
                        else { if (pc != hist_prev + 2 && pc != hist_prev + 4) pc_hist[pc]++; hist_prev = pc; }   // taken-branch targets only
                    }
                }
                why = cpu.step();
                if (why != StopReason::None) break;
            }
        } else {
            const auto t0 = clk::now();
            why = cpu.run(chunk);
            t_cpu += std::chrono::duration<double>(clk::now() - t0).count();
            if (why == StopReason::MaxInstructions) why = StopReason::None;
        }
        lcd_port.advance_cycles(chunk * 2);          // ~2 cycles per instruction, rough
        { const uint64_t n = cpu.instructions(); chip.tick((n - chip_insn) * 25); chip_insn = n; }
        { const uint64_t n = cpu.instructions(); for (auto& sc : onchip.scif) sc.advance_to_ns(n * 25); onchip.sci.advance_ns((n - scif_insn) * 25); scif_insn = n; }
        onchip.advance();                           // peripheral interrupt lines at the end of the chunk
        spc.advance();
        spc_stub.advance();
        {   // SWP30: 25 ns per instruction, same rough clock as the card timing
            const auto t0 = clk::now();
            const uint64_t n = cpu.instructions();
            swp.advance_to_ns(n * 25);
            chunk_pcm.clear();
            {
                int16_t buf[1024];
                while (size_t got = swp.take(buf, 512)) chunk_pcm.insert(chunk_pcm.end(), buf, buf + got * 2);
            }
            if (!swp_wav.empty()) swp_pcm.insert(swp_pcm.end(), chunk_pcm.begin(), chunk_pcm.end());
            const bool to_page = panel_on && panel_bridge.audio_wanted();
            if (turbo.on) chunk_pcm.clear();                // the OS is loading / saving: nothing plays (see I/O turbo)
            if (!chunk_pcm.empty() && (audio_dev || to_page)) {
                live_pcm = chunk_pcm;
                const double knob = native ? native->master_volume()
                                  : panel_bridge.master_volume_x1000 >= 0 ? panel_bridge.master_volume_x1000 / 1000.0 : audio_volume;
                rs7000swp::apply_gain(live_pcm.data(), live_pcm.size(), rs7000swp::volume_to_gain(knob));
                limiter.process(live_pcm.data(), live_pcm.size() / 2);   // (off: a 2.2 ms delay, samples unchanged)
                if (audio_dev) audio_dev->push(live_pcm.data(), live_pcm.size() / 2);
                for (auto& o : audio_also) if (o->alive()) o->push(live_pcm.data(), live_pcm.size() / 2);
                if (to_page) panel_bridge.send_audio(live_pcm.data(), live_pcm.size() / 2);
            }
            t_swp += std::chrono::duration<double>(clk::now() - t0).count();
        }
        if (io_turbo_on) {   // ---- I/O turbo: is the OS loading or saving? ---------------------------------------------
            const auto& cs = chip.stats(); const auto& ps = spc.stats(); const auto& ws = ssi.stats();
            const uint64_t card_n = cs.page_reads + cs.programs, scsi_n = ps.bytes_in + ps.bytes_out, wave_n = ws.words_written + ws.words_read;
            const uint64_t n = cpu.instructions();
            const uint64_t bytes = (card_n - turbo.card) * 512 + (scsi_n - turbo.scsi) + (wave_n - turbo.wave) * 2;
            turbo.card = card_n; turbo.scsi = scsi_n; turbo.wave = wave_n;
            if (bytes) {
                if (n - turbo.last > 10000000ull) { turbo.burst_bytes = 0; turbo.burst_start = n; }   // a new burst
                turbo.burst_bytes += bytes;
                turbo.last = n;
            }
            const bool live = audio_dev || realtime || (panel_on && panel_bridge.audio_wanted());
            const bool want = live && turbo.burst_bytes >= 65536 && n - turbo.last <= 10000000ull;
            if (want && !turbo.on) {
                turbo.on = true; turbo.on_insn = n; turbo.on_wall = std::chrono::steady_clock::now();
            } else if (!want && turbo.on) {
                turbo.on = false;
                pacing_active = false;                      // the pacer restarts from here
                const double emu = double(n - turbo.on_insn) * 25e-9;
                const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - turbo.on_wall).count();
                if (emu >= 1.0)                             // (not for the card's short mount scans)
                    std::fprintf(stderr, "I/O turbo: a load / save ran unpaced, %.1f s of emulated time in %.1f s (--no-io-turbo to keep real time)\n", emu, wall);
            }
            if (turbo.on && audio_dev && audio_dev->alive()) {   // keep the device fed with silence, no waiting
                static const std::vector<int16_t> zeros(2 * 1024, 0);
                while (audio_dev->queued_frames() < audio_dev->target_frames()) audio_dev->push(zeros.data(), 1024);
                for (auto& o : audio_also)
                    while (o->alive() && o->queued_frames() < o->target_frames()) o->push(zeros.data(), 1024);
            }
        }
        // ---- real-time pacing: by the audio device's clock if there is one, else by the wall clock -------------------
        if (turbo.on) {
            // no pacing while the OS loads or saves
        } else if (audio_dev && audio_dev->alive()) {
            while (audio_dev->queued_frames() > audio_dev->target_frames() && audio_dev->alive() && !g_stop) {
                panel_service(false);
                std::this_thread::sleep_for(std::chrono::microseconds(700));
            }
        } else {
            if (audio_dev && !audio_dev_warned) {
                audio_dev_warned = true;
                std::fprintf(stderr, "audio: device stopped (%s); pacing by the wall clock from now on\n", audio_dev->last_error().c_str());
            }
            const bool pace = audio_dev || realtime || (panel_on && panel_bridge.audio_wanted());
            if (pace && !pacing_active) pacer.reset(double(cpu.instructions()) * 25e-9);   // (re)start: no stale reference
            pacing_active = pace;
            if (pace) pacer.wait(double(cpu.instructions()) * 25e-9);
        }
        {   // ---- MIDI OUT scheduling: emulated time -> host time ------------------------------------------------------
            const double emu_s = double(cpu.instructions()) * 25e-9;
            const bool audio_live = audio_dev && audio_dev->alive() && !turbo.on;
            const bool live = !midi_immediate && midi_ports.any() && !turbo.on && (audio_live || pacing_active);
            if (live) {
                if (audio_live) {                       // heard when the queue in front of it has played
                    emu_wall.sample(emu_s, clk::now() + std::chrono::duration_cast<clk::duration>(
                                                std::chrono::duration<double>(double(audio_dev->queued_frames()) / 44100.0)));
                    midi_margin_s = midi_latency_ms >= 0 ? midi_latency_ms * 1e-3 : 0.0;
                } else {                                // the pacer keeps the emulation 20-25 ms ahead of its reference
                    emu_wall.sample(emu_s, pacer.wall_of(emu_s));
                    midi_margin_s = (midi_latency_ms >= 0 ? midi_latency_ms : 5.0) * 1e-3;
                }
            } else if (midi_sched_live) emu_wall.reset();
            midi_sched_live = live;
            auto tns = [](clk::time_point t) { return double(std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count()); };
            if (tlog.on() && midi_sched.running())
                for (const auto& sv : midi_sched.take_sent())
                    tlog.deliver(sv.emu_ns, tns(sv.at), "port", sv.port, 1, tns(sv.due), tns(sv.pushed));
        }
        if (audio_dev || realtime || (panel_on && panel_bridge.audio_wanted())) {   // tell the user once in a while if the host is too slow
            const auto now = std::chrono::steady_clock::now();
            if (now - last_speed_note > std::chrono::seconds(5)) {
                last_speed_note = now;
                const uint64_t u = audio_dev ? audio_dev->stats().underruns : 0, sl = pacer.slips();
                if (first_speed_note) {
                    if (u || sl) std::fprintf(stderr, "audio: %llu underruns, %llu slips while starting up (normal: the first seconds include "
                                                      "loading and translating code); later ones are reported\n", (unsigned long long)u, (unsigned long long)sl);
                } else if (u > last_underruns || sl > last_slips)
                    std::fprintf(stderr, "audio: the emulation is falling behind real time (%llu new underruns, %llu new slips; %llu / %llu in all); "
                                         "close other programs or raise --audio-latency\n", (unsigned long long)(u - last_underruns),
                                 (unsigned long long)(sl - last_slips), (unsigned long long)u, (unsigned long long)sl);
                first_speed_note = false;
                last_underruns = u; last_slips = sl;
            }
        }
        if (io_spans) {   // a burst ends after 40M instructions (1 s) without card, SCSI or wave-memory traffic
            const auto& cs = chip.stats(); const auto& ps = spc.stats(); const auto& ws = ssi.stats();
            const uint64_t card_n = cs.page_reads + cs.programs, scsi_n = ps.bytes_in + ps.bytes_out, wave_n = ws.words_written + ws.words_read;
            const uint64_t n = cpu.instructions();
            if (card_n != io_card || scsi_n != io_scsi || wave_n != io_wave) {
                if (io_spans_v.empty() || n - io_spans_v.back().end > 40000000ull)
                    io_spans_v.push_back({done, n, io_card, io_scsi, io_wave, card_n, scsi_n, wave_n});
                auto& b = io_spans_v.back(); b.end = n; b.card1 = card_n; b.scsi1 = scsi_n; b.wave1 = wave_n;
                io_card = card_n; io_scsi = scsi_n; io_wave = wave_n;
            }
        }
        snapshot(false);
        panel_service(false);
        done = cpu.instructions();
        if (why != StopReason::None) break;
    }
    swp.sync();                                                // the render thread's last samples
    if (!swp_wav.empty()) {
        int16_t buf[1024];
        while (size_t got = swp.take(buf, 512)) swp_pcm.insert(swp_pcm.end(), buf, buf + got * 2);
    }
    if (io_spans) {   // a fingerprint of the sample DRAM, to compare runs (e.g. with and without --no-fast-io)
        uint64_t h = 1469598103934665603ull;
        for (uint32_t i = 0; i < (32u << 20); ++i) { h ^= swp.wave_read16(rs7000swp::Ssi::kDramHalf + i); h *= 1099511628211ull; }
        std::printf("io: sample DRAM (64 MB) fingerprint %016llX\n", (unsigned long long)h);
    }
    for (const auto& b : io_spans_v)
        std::printf("io span: insn %llu..%llu = %.2f s at 25 ns: %llu card pages, %llu SCSI bytes, %llu wave samples\n",
                    (unsigned long long)b.start, (unsigned long long)b.end, double(b.end - b.start) * 25e-9,
                    (unsigned long long)(b.card1 - b.card0), (unsigned long long)(b.scsi1 - b.scsi0), (unsigned long long)(b.wave1 - b.wave0));

    if (audio_dev) {
        audio_dev->close(!g_stop);                              // play out what is queued unless interrupted
        for (auto& o : audio_also) o->close(!g_stop);
        auto report = [](const char* what, const rs7000swp::AudioOutput& o) {
            const auto st = o.stats();
            std::printf("audio%s: %llu frames in, %llu played (%llu silence), %llu underruns, %llu dropped%s\n", what,
                        (unsigned long long)st.frames_in, (unsigned long long)st.frames_played, (unsigned long long)st.silence_frames,
                        (unsigned long long)st.underruns, (unsigned long long)st.frames_dropped, st.device_errors ? ", device error" : "");
        };
        report("", *audio_dev);
        for (auto& o : audio_also) report(" (also)", *o);
    }
    if (panel_on && panel_bridge.stats().audio_blocks)
        std::printf("audio: %llu blocks streamed to the page, %llu skipped for a slow page\n",
                    (unsigned long long)panel_bridge.stats().audio_blocks, (unsigned long long)panel_bridge.stats().audio_skipped);
    {
        const double wall = std::chrono::duration<double>(clk::now() - wall_start).count();
        const double unit = double(cpu.instructions()) * 25e-9;
        const double swp_render = swp.stats().render_s;
        if (swp.threaded())   // rendering overlaps the CPU (and part of it runs on this thread when the CPU needs the chip's state)
            std::printf("speed: %.2f s of unit time in %.2f s wall = %.2fx real time (CPU thread %.2f s, SWP30 rendering %.2f s on its own thread, rest %.2f s)\n",
                        unit, wall, wall > 0 ? unit / wall : 0.0, t_cpu + t_swp, swp_render, wall - t_cpu - t_swp);
        else
            std::printf("speed: %.2f s of unit time in %.2f s wall = %.2fx real time (CPU %.2f s, SWP30 rendering %.2f s, rest %.2f s)\n",
                        unit, wall, wall > 0 ? unit / wall : 0.0, std::max(0.0, t_cpu + t_swp - swp_render), swp_render,
                        wall - t_cpu - t_swp);
        const auto js = cpu.jit_stats();
        if (!cpu.jit_on()) std::printf("jit: off (interpreter only)\n");
        else std::printf("jit: %llu blocks (%llu insns native, %llu via interpreter, %llu KB code), %llu block runs from the dispatcher + %llu chained by lookup, %llu helper calls, "
                         "%llu invalidations, %llu flushes, %llu declined, %llu hot pages\n",
                         (unsigned long long)js.blocks, (unsigned long long)js.insns_native, (unsigned long long)js.insns_helper,
                         (unsigned long long)(js.code_bytes / 1024), (unsigned long long)js.entries, (unsigned long long)js.chained, (unsigned long long)js.helper_calls,
                         (unsigned long long)js.invalidations, (unsigned long long)js.flushes, (unsigned long long)js.declined,
                         (unsigned long long)js.hot_pages);
    }
    const char* names[] = {"none", "instruction budget", "sleep", "trapa", "illegal", "breakpoint", "halt"};
    std::printf("stopped: %s after %llu instructions\n  %s\n  pc=%08X pr=%08X sp=%08X\n",
                g_restart ? "stopped to restart with the new ROM files"
                : g_stop && (why == StopReason::None || why == StopReason::MaxInstructions) ? "interrupted (Ctrl-C)"
                                                                                       : names[int(why == StopReason::None ? StopReason::MaxInstructions : why)],
                (unsigned long long)cpu.instructions(), cpu.stop_message().c_str(),
                cpu.state().pc, cpu.state().pr, cpu.state().r[15]);

    if ((panel_on || native) && !g_stop) {                     // keep the panel up after the CPU has stopped
        std::printf("panel: CPU stopped; the panel stays up until Ctrl-C%s\n", native ? " or the window is closed" : "");
        std::fflush(stdout);
        while (!g_stop) { panel_service(true); std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
        std::printf("interrupted: saving\n");
    }
    if (regs_dump) {
        for (int i = 0; i < 16; ++i) std::printf("  r%-2d=%08X%s", i, cpu.state().r[i], (i % 4 == 3) ? "\n" : "");
        std::printf("  TCNT2=%08X  sr=%08X vbr=%08X gbr=%08X intevt=%03X expevt=%03X\n", onchip.rd(0xFFFFFEB0, 4), cpu.state().sr, cpu.state().vbr, cpu.state().gbr, cpu.state().intevt, cpu.state().expevt);
        std::printf("  IPRA=%04X IPRB=%04X IPRC=%04X IPRD=%04X IPRE=%04X  asserted:", cpu.intc().read(0xFFFFFEE2, 2), cpu.intc().read(0xFFFFFEE4, 2),
                    cpu.intc().read(0xA4000016, 2), cpu.intc().read(0xA4000018, 2), cpu.intc().read(0xA400001A, 2));
        for (int i = 0; i < Sh3Intc::kSources; ++i) if (cpu.intc().line(IntSrc(i))) std::printf(" %s", Sh3Intc::name(IntSrc(i)));
        std::printf("\n");
    }
    if (!dump_ram.empty()) {                                   // SDRAM as it is at the end of the run (physical 0x0C000000..)
        std::ofstream rf(dump_ram, std::ios::binary);
        const auto& m = *bus.memory("sdram");
        rf.write(reinterpret_cast<const char*>(m.data()), std::streamsize(m.size()));
    }
    onchip.sci.drain();                                        // characters still on the wire at the end of the run
    const bool saved_ok = persist("exit");
    if (!sram_file.empty() || !flash_file.empty())
        std::printf("persistence: flash programs=%llu sector erases=%llu chip erases=%llu bad command sequences=%llu%s\n",
                    (unsigned long long)(ic37.stats().programs + ic79.stats().programs), (unsigned long long)(ic37.stats().sector_erases + ic79.stats().sector_erases),
                    (unsigned long long)(ic37.stats().chip_erases + ic79.stats().chip_erases), (unsigned long long)(ic37.stats().bad_sequences + ic79.stats().bad_sequences),
                    saved_ok ? "" : "  SAVE FAILED");
    if (show_console || !onchip.console.empty()) {
        std::printf("---- console (SCI0) ----\n%s%s----\n", onchip.console.c_str(), onchip.console.empty() || onchip.console.back() == '\n' ? "" : "\n");
    }
    if (hist) {
        std::vector<std::pair<uint64_t, uint32_t>> v;
        for (auto& kv : pc_hist) v.push_back({kv.second, kv.first});
        std::sort(v.rbegin(), v.rend());
        std::printf("top PCs:\n");
        for (size_t i = 0; i < std::min<size_t>(top_n, v.size()); ++i) std::printf("  %08X  %llu\n", v[i].second, (unsigned long long)v[i].first);
    }
    if (cold && !svc_sites.empty()) {
        std::printf("kernel call sites (code @ pc: count, last at insn):\n");
        for (auto& kv : svc_sites) std::printf("  %4d @ %08X: %llu, last %llu\n", kv.first.first, kv.first.second, (unsigned long long)kv.second.first, (unsigned long long)kv.second.second);
    }
    if (cold && !svc_tail.empty() && svc_tail_show) {
        std::printf("last kernel calls (TRAPA #31: insn, R0 code, R4..R7, pc):\n");
        for (auto& e : svc_tail) std::printf("  %10llu  %4d  %08X %08X %08X %08X  pc=%08X pr=%08X\n", (unsigned long long)e.first, int32_t(e.second[0]), e.second[1], e.second[2], e.second[3], e.second[4], e.second[5], e.second[6]);
    }
    if (!svcs.empty()) {
        std::printf("kernel services called (TRAPA #31, R0 code): ");
        for (auto& kv : svcs) std::printf(" %d x%llu", kv.first, (unsigned long long)kv.second.n);
        std::printf("\n");
    }
    std::printf("unmapped: %llu reads, %llu writes; ROM writes %llu; unaligned %llu\n",
                (unsigned long long)bus.stats().unmapped_reads, (unsigned long long)bus.stats().unmapped_writes,
                (unsigned long long)bus.stats().rom_writes, (unsigned long long)bus.stats().unaligned);
    std::printf("LCD: initialised=%d display_on=%d frames=%llu\n", lcd.controller().state().initialised,
                lcd.controller().state().display_on, (unsigned long long)lcd.controller().frame_count());
    if (swp_tail > 0) {
        std::printf("---- last %llu SWP30 register accesses ----\n", (unsigned long long)std::min<uint64_t>(swp_ring_n, swp_ring.size()));
        for (uint64_t i = swp_ring_n > swp_ring.size() ? swp_ring_n - swp_ring.size() : 0; i < swp_ring_n; ++i) {
            const auto& e = swp_ring[i % swp_ring.size()];
            std::printf("  SWP30 %c reg[%03X] %s %04X pc=%08X insn=%llu\n", e.w ? 'W' : 'R', e.idx, e.w ? "<-" : "->", e.v, e.pc, (unsigned long long)e.insn);
        }
    }
    if (!swp_dump_meg.empty()) swp.dump_meg(swp_dump_meg);
    if (!dump_wave_ram.empty()) {
        std::vector<uint8_t> out(size_t(dump_wave_ram_mb) << 20);
        for (uint32_t i = 0; i < out.size() / 2; ++i) { const uint16_t v = swp.wave_read16(rs7000swp::Ssi::kDramHalf + i); out[2 * i] = uint8_t(v); out[2 * i + 1] = uint8_t(v >> 8); }
        if (std::FILE* f = std::fopen(dump_wave_ram.c_str(), "wb")) { std::fwrite(out.data(), 1, out.size(), f); std::fclose(f); }
    }
    if (slave_open) {
        const auto& is = ssi.stats();
        std::printf("ssi: recording %llu sessions, %llu frames\n", (unsigned long long)ssi.rec_stats().sessions, (unsigned long long)ssi.rec_stats().frames);
        std::printf("ssi: wave memory %llu write sessions (%llu samples), %llu read sessions (%llu samples)\n",
                    (unsigned long long)is.write_sessions, (unsigned long long)is.words_written,
                    (unsigned long long)is.read_sessions, (unsigned long long)is.words_read);
    }
    if (use_spc && !spc_legacy) {
        const auto& ss = spc.stats();
        std::printf("scsi: %llu selections (%llu timed out), %llu commands, %llu bytes in, %llu bytes out, %llu DMA units\n",
                    (unsigned long long)ss.selections, (unsigned long long)ss.timeouts, (unsigned long long)ss.commands,
                    (unsigned long long)ss.bytes_in, (unsigned long long)ss.bytes_out, (unsigned long long)ss.dma_units);
    }
    {
        const auto& ps = panel.stats();
        std::printf("panel: key scans %llu, LED commits %llu (blank %llu, unknown strobe %llu), ADC reads %llu, encoder steps %llu / clears %llu, pad hits %llu\n",
                    (unsigned long long)ps.key_scans, (unsigned long long)ps.led_commits, (unsigned long long)ps.led_blank, (unsigned long long)ps.led_unknown,
                    (unsigned long long)ps.adc_reads, (unsigned long long)ps.encoder_steps, (unsigned long long)ps.encoder_clears, (unsigned long long)ps.pad_hits);
        if (panel_on) {
            const auto& bs = panel_bridge.stats();
            std::printf("panel UI: %llu messages (%llu bad, %llu unknown), %llu LED / %llu LCD messages sent, %llu connections\n",
                        (unsigned long long)bs.messages, (unsigned long long)bs.bad, (unsigned long long)bs.unknown,
                        (unsigned long long)bs.led_msgs, (unsigned long long)bs.lcd_msgs, (unsigned long long)panel_server.stats().upgrades);
        }
    }
    std::printf("CS5/CS6 touched:");
    for (auto& kv : cs5.seen) std::printf(" %08X(%s)", kv.first, kv.second == 3 ? "rw" : kv.second == 1 ? "r" : "w");
    for (auto& kv : cs6a.seen) std::printf(" %08X(%s)", kv.first, kv.second == 3 ? "rw" : kv.second == 1 ? "r" : "w");
    for (auto& kv : cs6b.seen) std::printf(" %08X(%s)", kv.first, kv.second == 3 ? "rw" : kv.second == 1 ? "r" : "w");
    std::printf("\n");

    {
        const auto& st = swp.stats();
        std::printf("SWP30: reset line %s, resets=%llu, writes ignored in reset=%llu\n", swp.in_reset() ? "asserted" : "released",
                    (unsigned long long)st.resets, (unsigned long long)st.writes_in_reset);
        std::printf("SWP30: reg reads=%llu writes=%llu (byte accesses %llu) keyons=%llu samples=%llu peak=%llu wave_rom=%s\n",
                    (unsigned long long)st.reg_reads, (unsigned long long)st.reg_writes, (unsigned long long)st.byte_accesses,
                    (unsigned long long)st.keyons, (unsigned long long)st.samples, (unsigned long long)st.peak,
                    swp.has_wave_rom() ? "yes" : "no");
        if (aieb2_on) {
            aieb2.close_wav();
            const auto& as = aieb2.stats();
            std::printf("AIEB2: %llu control writes, %llu serial words; output peaks", (unsigned long long)as.control_writes, (unsigned long long)as.serial_words);
            for (int c = 0; c < rs7000swp::Aieb2::kChannels; ++c) std::printf(" %s %d", rs7000swp::Aieb2::kChannelNames[c], as.peak[c]);
            std::printf("%s%s\n", aieb2_wav.empty() ? "" : "; written to ", aieb2_wav.c_str());
        }
        if (audio_in) {
            const auto is = audio_in->stats();
            std::printf("audio-in: %llu frames read", (unsigned long long)is.frames_read);
            if (audio_in->live()) std::printf(", %llu captured, %llu missing (silence), %llu skipped", (unsigned long long)is.frames_captured,
                                              (unsigned long long)is.frames_missing, (unsigned long long)is.frames_skipped);
            const std::string e = audio_in->last_error();
            std::printf("%s%s\n", e.empty() ? "" : "; stopped: ", e.c_str());
            audio_in->close();
        }
        { const auto& sp = swp.stats(); std::printf("SWP30: MELO peaks:"); for (int m = 0; m < 16; ++m) std::printf(" %d", sp.melo_peak[m] >> 11); std::printf("  (16-bit scale)\n"); }
        std::printf("SWP30: timing %s, %llu catch-ups, write waits %.3f ms charged to the CPU%s\n",
                    swp.sync_on_access() ? "sample-accurate (sync on access)" : "per CPU slice (--swp-batch)",
                    (unsigned long long)st.catchups, double(st.wait_ns) / 1e6,
                    swp.write_wait_ns() ? "" : " (off)");
        if (!swp_wav.empty()) {
            if (write_wav(swp_wav, swp_pcm, 44100)) std::printf("SWP30: %zu frames written to %s\n", swp_pcm.size() / 2, swp_wav.c_str());
            else std::fprintf(stderr, "cannot write %s\n", swp_wav.c_str());
        }
    }

    std::printf("MIDI: SCIF1 %.0f baud, %llu bytes out (A), %llu in; SCIF2 %.0f baud, %llu bytes out (B)\n",
                onchip.scif[0].baud(), (unsigned long long)onchip.scif[0].stats().tx_bytes, (unsigned long long)onchip.scif[0].stats().rx_bytes,
                onchip.scif[1].baud(), (unsigned long long)onchip.scif[1].stats().tx_bytes);
    if (midi_pickup.enabled() || midi_pickup.stats().held || midi_pickup.stats().pickups)
        std::printf("MIDI CC pickup: %s, %llu messages passed, %llu CCs held back, %llu pickups\n", midi_pickup.enabled() ? "on" : "off",
                    (unsigned long long)midi_pickup.stats().passed, (unsigned long long)midi_pickup.stats().held, (unsigned long long)midi_pickup.stats().pickups);
    for (int i = 0; i < 2; ++i) {
        auto& sc = onchip.scif[i];
        std::printf("SCIF%d: SCR=%02X FCR=%02X SSR=%04X tx fifo %u rx fifo %u irq_tx=%d\n", i + 1, sc.read(4, 1), sc.read(0xC, 1), sc.read(8, 2), sc.tx_count(), sc.rx_count(), int(sc.irq_tx()));
    }
    if (!midi_out_a.empty()) std::ofstream(midi_out_a, std::ios::binary).write(reinterpret_cast<const char*>(midi_a.data()), std::streamsize(midi_a.size()));
    if (!midi_out_b.empty()) std::ofstream(midi_out_b, std::ios::binary).write(reinterpret_cast<const char*>(midi_b.data()), std::streamsize(midi_b.size()));

    if (fast_io_on) {
        const auto& fs = fast_io.stats();
        if (fs.card_waits || fs.scsi_waits || fs.pages_read || fs.pages_written || fs.wave_words || fs.declined)
            std::printf("fast I/O: %llu card waits and %llu SCSI waits skipped, %llu pages read, %llu written, %llu ECC blocks, %llu wave words in %llu calls, %llu calls left to the OS\n",
                        (unsigned long long)fs.card_waits, (unsigned long long)fs.scsi_waits, (unsigned long long)fs.pages_read, (unsigned long long)fs.pages_written,
                        (unsigned long long)fs.ecc_blocks, (unsigned long long)fs.wave_words, (unsigned long long)fs.wave_calls, (unsigned long long)fs.declined);
    }
    if (tick_wake_on) std::printf("tick wake: %llu sequencer ticks woke the sequencer task\n", (unsigned long long)fast_io.stats().tick_wakes);
    if (idle_skip_on)
        std::printf("idle skip: %llu idle waits, %llu instruction slots skipped\n", (unsigned long long)fast_io.stats().idle_skips,
                    (unsigned long long)fast_io.stats().idle_insns);
    if (fast_io_on && fast_io.stats().delay_skips)
        std::printf("fast I/O: %llu sample-counter delay waits skipped\n", (unsigned long long)fast_io.stats().delay_skips);
    if (have_card) {
        const auto& st = chip.stats();
        std::printf("SmartMedia: resets=%llu id_reads=%llu page_reads=%llu programs=%llu erases=%llu bad_cmds=%llu rejected=%llu ecc(match/mismatch)=%llu/%llu dirty=%d\n",
                    (unsigned long long)st.resets, (unsigned long long)st.id_reads, (unsigned long long)st.page_reads, (unsigned long long)st.programs,
                    (unsigned long long)st.erases, (unsigned long long)st.bad_commands, (unsigned long long)st.rejected,
                    (unsigned long long)st.ecc_match, (unsigned long long)st.ecc_mismatch, chip.dirty());
        std::string err;
        if (!card_save.empty()) {
            if (card.save(card_save, &err)) std::printf("card: image saved to %s\n", card_save.c_str());
            else std::fprintf(stderr, "card: %s\n", err.c_str());
        }
        std::string out = card_export;
        if (out.empty() && card_writeback && card_is_folder) out = card_path;
        if (!out.empty()) {
            if (!chip.dirty() && card_export.empty()) std::printf("card: unchanged, nothing written back\n");
            else {
                rs7000sm::ExportReport er;
                if (rs7000sm::export_card(card, out, {}, &er, &err))
                    std::printf("card: exported to %s: %zu written, %zu unchanged, %zu dirs\n", out.c_str(), er.written, er.unchanged, er.dirs);
                else std::fprintf(stderr, "card: export failed: %s\n", err.c_str());
                for (auto& n : er.notes) std::printf("  note: %s\n", n.c_str());
            }
        }
    }
    lcd_port.record_trace(nullptr);
    if (!trace_path.empty()) std::ofstream(trace_path) << lcd_trace.str();
    if (!png.empty()) {
        lcd.refresh();
        if (!lcd.panel().write_png(png)) { std::fprintf(stderr, "cannot write %s\n", png.c_str()); return 1; }
    }
    return saved_ok ? 0 : 1;
}

// The panel window (--panel-native) needs the main thread on macOS: the program then runs on a thread of its own
// (rs7000lcd::run_with_window_thread; elsewhere it runs here as before).
// rs7007_setup.ini (the menu's ROM files, audio output and MIDI ports, emu_setup.hpp) is applied to the arguments
// first, unless --no-setup-file.  When the menu changes the ROM files, the program saves and starts again.
int main(int argc, char** argv) {
    std::vector<std::string> args(argv, argv + argc);
    bool use_file = true;
    for (auto it = args.begin(); it != args.end();)
        if (*it == "--no-setup-file") { use_file = false; it = args.erase(it); } else ++it;
    rs7000lcd::EmuSetup st;
    if (use_file && st.load(rs7000lcd::EmuSetup::default_path())) {
        args = st.apply_to_args(args);
        std::printf("setup: %s applied (--no-setup-file ignores it)\n", rs7000lcd::EmuSetup::default_path());
    }
    std::vector<char*> av;
    for (auto& a : args) av.push_back(&a[0]);
    av.push_back(nullptr);
    const int ac = int(args.size());
    int rc = 0;
    bool window = false;
    for (int i = 1; i < ac; ++i) if (!std::strcmp(av[size_t(i)], "--panel-native") || !std::strcmp(av[size_t(i)], "--window")) window = true;
    rc = window ? rs7000lcd::run_with_window_thread(boot_main, ac, av.data()) : boot_main(ac, av.data());
    if (g_restart) {
        std::fflush(stdout);
        if (!rs7000lcd::EmuSetup::restart_program(argv)) std::fprintf(stderr, "setup: could not restart; start rs7000_boot again\n");
    }
    return rc;
}
