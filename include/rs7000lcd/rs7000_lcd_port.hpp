// Connects the LCD block to the CPU bus.
//
//   Rs7000LcdPort  - BusDevice for the CS5 +0x80000 window (/LCDC), 16-bit bus
//   LcdTraceWriter - records what the CPU actually sends into the trace format
//                    that lcd_replay and replay_trace() understand
//   attach_lcd()   - maps the port at physical 0x14080000 (OS uses 0xB4080000)
//
// Wiring (schematic): /CS = /LCDC, A0 = MA[1], /RD = /MRD, /WR = /MWR, data on
// D0..D7 only.  Area 5 is a 16-bit area, so a longword access is two halfword
// cycles; the bus splits those before they get here.
#pragma once

#include <cstdint>
#include <iosfwd>
#include <memory>
#include <vector>

#include "rs7000lcd/rs7000_lcd.hpp"
#include "rs7000lcd/sh3_bus.hpp"

namespace rs7000lcd { class StateIO; }
namespace rs7000lcd {

constexpr uint32_t kLcdPhysBase = Rs7000Lcd::kPhysBase;   // 0x14080000
constexpr uint32_t kLcdSlotSize = 0x40000;                // CS5 is split in 256 KB slots (A20:A18)

class LcdTraceWriter {
public:
    explicit LcdTraceWriter(std::ostream& os) : os_(os) {}
    ~LcdTraceWriter() { flush(); }
    void command(uint8_t c);
    void data(uint8_t d);
    void advance_ns(uint64_t ns);   // emits "T n" once at least 1 ms has gone by
    void flush();
private:
    void emit_pending();
    void emit_time();
    std::ostream& os_;
    char kind_ = 0;                 // 'C' or 'D'
    std::vector<uint8_t> bytes_;
    uint64_t ns_acc_ = 0;
};

class Rs7000LcdPort : public BusDevice {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    explicit Rs7000LcdPort(Rs7000Lcd& lcd, double cpu_hz = 80e6) : lcd_(lcd), cpu_hz_(cpu_hz) {}

    uint32_t read(uint32_t offset, unsigned size) override;
    void write(uint32_t offset, unsigned size, uint32_t value) override;

    // Timebase: call with the CPU cycles that elapsed (e.g. after each
    // instruction or each slice).  Drives the controller's frame timing,
    // flashing and the optional busy flag.
    void set_cpu_hz(double hz) { cpu_hz_ = hz; }
    void advance_cycles(uint64_t cycles);
    void advance_ns(uint64_t ns);

    // Start / stop recording CPU accesses as a replayable trace.
    void record_trace(std::ostream* os);

    Rs7000Lcd& lcd() { return lcd_; }

private:
    Rs7000Lcd& lcd_;
    double cpu_hz_;
    double ns_frac_ = 0.0;
    std::unique_ptr<LcdTraceWriter> trace_;
};

// Maps the LCD at physical 0x14080000.  `mirror` = address bits the CS5 decode
// ignores (A25:A21 are not documented; 0 = map exactly one slot).
inline void attach_lcd(Sh3Bus& bus, Rs7000LcdPort& port, uint32_t mirror = 0) {
    bus.map_device("LCDC", kLcdPhysBase, kLcdSlotSize, 2, port, mirror);
}

}  // namespace rs7000lcd
