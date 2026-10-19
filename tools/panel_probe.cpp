// Runs the OS's own front-panel routines (V1.22) on the SH-3 core against the Panel device and the on-chip register
// model: the LED refresh (flash 0x4C304), the switch-matrix scan (0x6BCD8), the analog scan (0x366D4), the encoder
// interrupt handler (0x6AD5C) and the pad reader (0x35390).  This is how the device's addresses, polarities and slot
// numbering are checked against the firmware instead of against my reading of it.
//
//   panel_probe flash.bin
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <vector>

#include "rs7000lcd/flash.hpp"
#include "rs7000lcd/onchip.hpp"
#include "rs7000lcd/panel.hpp"
#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/sh3_cpu.hpp"

using namespace rs7000lcd;

namespace {
int g_fail = 0;
void check(bool ok, const char* what) { std::printf("  [%s] %s\n", ok ? " ok " : "FAIL", what); if (!ok) ++g_fail; }

struct Rig {
    std::vector<uint8_t> image;
    Flash ic37, ic79;
    Sh3Bus bus;
    OnChip onchip;
    Panel panel;
    Sh3Cpu cpu;
    std::map<uint32_t, std::function<void(Sh3Cpu&)>> fakes;   // OS functions replaced by a stand-in: run it, then return
    std::map<uint32_t, bool> stops;                              // stop the call when execution reaches one of these
    std::vector<uint32_t> hits;                                  // stop addresses reached (most recent last)
    std::vector<uint32_t> hit_r4;                                // r4 at each of them
    std::map<uint32_t, bool> hooked;

    void watch(uint32_t addr) {                                  // install the CPU hook once; it consults the maps
        if (hooked[addr]) return;
        hooked[addr] = true;
        cpu.add_hook(addr, [this, addr](Sh3Cpu& c) {
            if (auto it = fakes.find(addr); it != fakes.end()) { it->second(c); c.do_return(); return true; }
            if (stops.count(addr)) { hits.push_back(addr); hit_r4.push_back(c.state().r[4]); c.state().pc = 0x8C000200; return true; }
            return false;
        });
    }
    void fake(uint32_t addr, std::function<void(Sh3Cpu&)> f) { fakes[addr] = std::move(f); watch(addr); }
    void stop_at(uint32_t addr) { stops[addr] = true; watch(addr); }

    explicit Rig(const std::vector<uint8_t>& flash) : image(flash), cpu(bus) {
        ic37.load(std::vector<uint8_t>(flash.begin(), flash.begin() + 0x200000));
        ic79.load(std::vector<uint8_t>(flash.begin() + 0x200000, flash.end()));
        bus.map_device("ic37", 0x00000000, 0x200000, 2, ic37, 0x03C00000);
        bus.map_device("ic79", 0x00200000, 0x200000, 2, ic79, 0x03C00000);
        bus.map_ram("sdram", 0x0C000000, 0x800000);
        auto* ram = bus.memory("sdram");
        std::copy(flash.begin() + 0x20000, flash.begin() + 0x200000, ram->begin() + 0x10000);
        bus.map_device("onchip", 0x04000000, 0x01000000, 4, onchip);
        bus.set_p4_handler(&onchip);
        panel.attach(bus);
        onchip.insn = [&] { return cpu.instructions(); };
        onchip.add_pins(0xA4000126, 0x01, [&] { return panel.ptd_pins(); });
        onchip.add_pins(0xA4000124, 0x01, [&] { return panel.ptc_pins(); });
        onchip.add_pins(0xA400012A, 0xFF, [&] { return panel.ptf_pins(); });
        onchip.add_pins(0xA400012E, 0x18, [&] { return panel.pth_pins(); });
        onchip.periph.adc.analog_in = [&](unsigned ch) { return uint16_t(panel.adc(ch) << 2); };
        onchip.reg_written = [&](uint32_t k, uint8_t v) {
            if (k == 0xA4000124) panel.on_pcdr_write(v);
            else if (k == 0xA4000128) panel.on_pedr_write(v);
        };
        cpu.set_exception_mode(ExceptionMode::Stop);
        cpu.set_trap_handler([](Sh3Cpu& c, unsigned imm) {          // the RTOS: every service "succeeds" at once
            if (imm != 31) return false;
            c.state().r[0] = 0;
            return true;
        });
        cpu.reset();
    }
    static uint32_t ram(uint32_t flash_addr) { return 0x8C000000 + flash_addr - 0x10000; }   // where the OS copy of a routine runs
    // Call an OS routine (flash address) with r4, r5.  Runs until it returns; false if it was cut short at a stop address.
    bool call(uint32_t rom_addr, uint32_t r4 = 0, uint32_t r5 = 0, uint64_t* insn = nullptr) {
        const uint32_t sentinel = 0x8C000200;
        cpu.add_breakpoint(sentinel);
        auto& s = cpu.state();
        s.sr = 0x400000F0;
        s.pc = ram(rom_addr);
        s.pr = sentinel;
        s.r[15] = 0x8C7FF000;
        s.r[4] = r4; s.r[5] = r5;
        const size_t hits0 = hits.size();
        const uint64_t before = cpu.instructions();
        const StopReason why = cpu.run(20000000);
        if (insn) *insn = cpu.instructions() - before;
        if (why != StopReason::Breakpoint) std::printf("  (routine at %06X stopped with reason %d: %s)\n", rom_addr, int(why), cpu.stop_message().c_str());
        return hits.size() == hits0;
    }
};
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s flash.bin\n", argv[0]); return 2; }
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> img((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (img.size() != 0x400000) { std::fprintf(stderr, "need the 4 MB flash image\n"); return 1; }
    Rig r(img);
    auto& bus = r.bus;
    auto& panel = r.panel;

    // ------------------------------------------------------------------------------------------ LEDs
    std::printf("LED refresh (0x4C304, ten calls = one full cycle)\n");
    uint16_t words[16];
    for (int g = 0; g < 16; ++g) { words[g] = uint16_t(0x1111 * (g + 1) ^ (g * 0x0307)); bus.write16(0x8C5068DE + 2 * g, words[g]); }
    unsigned changes = 0;
    panel.on_led_word = [&](unsigned, uint16_t) { ++changes; };
    for (int i = 0; i < 10; ++i) r.call(0x4C304);
    const auto& st = panel.stats();
    std::printf("  %llu commits, %llu blanks, %llu unknown strobe patterns, %u word changes\n", (unsigned long long)st.led_commits,
                (unsigned long long)st.led_blank, (unsigned long long)st.led_unknown, changes);
    check(st.led_commits == 10 && st.led_blank == 10 && st.led_unknown == 0, "10 phases: each blanked, then one strobe pattern from the table with data");
    bool ok = true;
    for (int g = 4; g < 10; ++g) ok &= panel.led_word(g) == words[g];
    check(ok, "groups 4..9 carry the RAM words unchanged");
    ok = true;
    for (int g = 0; g < 4; ++g) ok &= (panel.led_word(g) & 0xFFFF) == (words[g] & 0x00FF);
    check(ok, "groups 0..3 carry the low byte of w[g]");
    ok = true;
    for (int g = 0; g < 4; ++g) ok &= (panel.led_word(g + 6) & 0xFC00) == (words[g + 6] & 0xFC00);
    check(ok, "bits 15..10 of groups 6..9 also ride on phases 0..3 (word g + 6)");
    // Light a single LED the way the firmware does (0x4C840 sets bit) and refresh again.
    bus.write16(0x8C5068DE + 2 * 2, 0x0004);                     // PATTERN (id 0x22): group 2, bit 2
    for (int g = 0; g < 16; ++g) if (g != 2) bus.write16(0x8C5068DE + 2 * g, 0);
    for (int i = 0; i < 10; ++i) r.call(0x4C304);
    check(panel.led(0x22), "LED 0x22 (PATTERN) lit");
    bool only = true;
    for (unsigned id = 0; id < 256; ++id) if (id != 0x22 && id != Panel::kEffectLedId && panel.led(id)) only = false;
    check(only, "nothing else lit");

    // ------------------------------------------------------------------------------------------ switches
    std::printf("switch scan (0x6BCD8)\n");
    const uint32_t ctx = 0x8C600000;                             // the scan task's context block
    for (uint32_t i = 0; i < 0x300; ++i) bus.write8(ctx + i, 0);
    uint64_t n = 0;
    r.call(0x6BCD8, ctx, 0, &n);
    std::printf("  idle scan: %llu instructions, %llu SW-IN reads\n", (unsigned long long)n, (unsigned long long)panel.stats().key_scans);
    check(panel.stats().key_scans == 11, "11 columns read");
    // The scan restarts the event count (ctx + 0) on every pass; the events of one pass are queued from ctx + 4.
    std::printf("  events after the first idle scan: %u (the card-detect pin settles from its power-up state)\n", unsigned(bus.read8(ctx)));
    check(bus.read8(ctx) == 1 && bus.read32(ctx + 4) == 0x59, "  ... and that event is 0x59");
    r.call(0x6BCD8, ctx);
    check(bus.read8(ctx) == 0, "a second idle scan posts nothing");
    auto event = [&](unsigned i) { return bus.read32(ctx + 4 + 4 * i); };
    panel.set_switch(0x44, true);                                // PLAY: column 8, row 4
    r.call(0x6BCD8, ctx);
    check(bus.read8(ctx) == 1 && event(0) == 0x44, "pressing 0x44 posts event 0x44");
    r.call(0x6BCD8, ctx);
    check(bus.read8(ctx) == 0, "holding it posts nothing more");
    panel.set_switch(0x44, false);
    r.call(0x6BCD8, ctx);
    check(bus.read8(ctx) == 1 && event(0) == 0x44, "releasing it posts it again");
    panel.set_switch(0x44, true); panel.set_switch(0x2B, true);
    r.call(0x6BCD8, ctx);
    check(bus.read8(ctx) == 2 && event(0) == 0x2B && event(1) == 0x44, "two keys in one pass: queued in column order");
    panel.set_switch(0x44, false); panel.set_switch(0x2B, false);
    r.call(0x6BCD8, ctx);
    // Every matrix position, one at a time.
    ok = true;
    unsigned bad_code = 0;
    for (unsigned code = 0; code < 88 && ok; ++code) {
        for (uint32_t i = 0; i < 0x40; ++i) bus.write8(ctx + i, 0);       // reset the event queue only
        panel.set_switch(code, true);
        r.call(0x6BCD8, ctx);
        const bool one = bus.read8(ctx) == 1 && event(0) == code;
        panel.set_switch(code, false);
        r.call(0x6BCD8, ctx);
        if (!one) { ok = false; bad_code = code; }
    }
    if (!ok) std::printf("  first mismatch at code 0x%02X\n", bad_code);
    check(ok, "all 88 matrix positions come back as their own code");
    {
        for (uint32_t i = 0; i < 0x40; ++i) bus.write8(ctx + i, 0);
        panel.set_switch(0x58, true);
        r.call(0x6BCD8, ctx);
        check(bus.read8(ctx) == 1 && event(0) == 0x58, "EFFECT (PTD0 high) posts event 0x58");
        panel.set_switch(0x58, false);
        r.call(0x6BCD8, ctx);
        for (uint32_t i = 0; i < 0x40; ++i) bus.write8(ctx + i, 0);
        panel.set_card(true);
        r.call(0x6BCD8, ctx);
        check(bus.read8(ctx) == 1 && event(0) == 0x59, "card change posts event 0x59");
        check(bus.read8(ctx + 0x1C5) == 1, "firmware flag at +0x1C5 follows PTC0 low = card in");
        panel.set_card(false);
        r.call(0x6BCD8, ctx);
    }

    // ------------------------------------------------------------------------------------------ analog
    std::printf("analog scan (0x366D4, mux banks 0..2)\n");
    for (unsigned s = 0; s < Panel::kSlots; ++s) panel.set_pot(s, uint8_t(s * 9 + 5));
    r.onchip.write(0x90, 1, 0x18);                  // the OS's A/D init (seen in the boot log) leaves ADCSR = scan mode (MULTI), CKS = 1; 0x366D4 only ORs in CH / ADST
    for (unsigned bank = 0; bank < 3; ++bank) {
        r.call(0x366D4, bank);
        bool same = true;
        for (unsigned ch = 0; ch < 8; ++ch) {
            const uint8_t got = bus.read8(0x8C5046FA + bank * 8 + ch);
            // bank 2, channel 7 is the backup battery (BATT via IC22), not a knob: the panel reports the cell voltage there
            const uint8_t want = (bank == 2 && ch == 7) ? panel.battery_adc() : panel.pot(bank * 8 + ch);
            if (got != want) { same = false; std::printf("    bank %u ch %u: firmware stored %02X, expected %02X\n", bank, ch, got, want); }
        }
        char what[80];
        std::snprintf(what, sizeof what, "bank %u: eight channels land in slots %u..%u", bank, bank * 8, bank * 8 + 7);
        check(same, what);
    }

    // ------------------------------------------------------------------------------------------ encoders
    std::printf("encoder handler (0x6AD5C)\n");
    // The two step functions and the OS call that gates the handler are OS code with their own state: stand-ins record the call.
    const uint32_t kUp = 0x8C0440E4, kDown = 0x8C04546A;         // reached when B is high / B is low
    std::vector<std::pair<uint32_t, uint32_t>> steps;            // (function, encoder k)
    r.fake(0x8C05F5E0, [](Sh3Cpu& c) { c.state().r[0] = 0; });
    r.fake(kUp, [&](Sh3Cpu& c) { steps.push_back({kUp, c.state().r[4] & 0xFF}); });
    r.fake(kDown, [&](Sh3Cpu& c) { steps.push_back({kDown, c.state().r[4] & 0xFF}); });
    bus.write8(0x8C5077FE, 0);
    panel.on_pedr_write(0x01);                                   // PE0 idles high
    for (unsigned k = 0; k < 4; ++k) {
        for (int dir : {+1, -1}) {
            steps.clear();
            panel.encoder_step(k, dir);
            r.call(0x6AD5C);
            char what[96];
            std::snprintf(what, sizeof what, "encoder %u, %s: handler calls %s(%u) once", k, dir > 0 ? "+1" : "-1", dir > 0 ? "0x440E4" : "0x4546A", k);
            check(steps.size() == 1 && steps[0].first == (dir > 0 ? kUp : kDown) && steps[0].second == k, what);
            check(panel.encoder_latch() == 0, "  latch cleared by the PE0 pulse at the end of the handler");
        }
    }
    steps.clear();
    panel.encoder_step(2, +1);
    panel.encoder_step(0, -1);
    r.call(0x6AD5C);
    check(steps.size() == 2 && steps[0] == std::make_pair(kDown, 0u) && steps[1] == std::make_pair(kUp, 2u), "two latched encoders: both reported, lowest k first");
    steps.clear();
    r.call(0x6AD5C);
    check(steps.empty(), "nothing latched: the handler returns without a step");
    check(panel.stats().encoder_clears == 9, "PE0 was pulsed after each of the nine handler runs that had something latched");
    r.fakes.clear();

    // ------------------------------------------------------------------------------------------ pads
    std::printf("pad reader (0x35390)\n");
    bus.write8(0x8C504716, 0); bus.write8(0x8C504714, 0); bus.write8(0x8C50471C, 0);
    r.call(0x35390);
    check(bus.read8(0x8C504714) == 0, "no pad: nothing recorded");
    panel.pad(0, true);
    r.call(0x35390);
    check(bus.read8(0x8C504714) == 1 && bus.read8(0x8C504716) == 0x08, "PTH3 high is seen as pad 1 (state byte 0x08)");
    panel.set_pot(Panel::kPadVelocitySlot, 100);
    r.call(0x35390);                                             // second sample: stable, so the OS starts the velocity read
    check(panel.mux_bank() == 1, "the OS selects mux bank 1 for the velocity read (PTC7:6 = 01)");
    panel.pad(0, false);

    std::printf("%s (%d failures)\n", g_fail ? "FAILED" : "all good", g_fail);
    return g_fail ? 1 : 0;
}
