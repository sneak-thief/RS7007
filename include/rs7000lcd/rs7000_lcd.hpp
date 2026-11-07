// RS7000 LCD block: SED1335 + 240x64 panel behind the CS5 +0x80000 window.
//
// Physical 0x14080000 (cached/uncached mirrors are the caller's business).
// Halfword accesses, only D0..D7 reach the controller:
//   offset 0 : A0=0   read = status, write = data
//   offset 2 : A0=1   read = data,   write = command
#pragma once

#include <cstdint>

#include "rs7000lcd/sed1335.hpp"
#include "rs7000lcd/virtual_lcd.hpp"

namespace rs7000lcd { class StateIO; }
namespace rs7000lcd {

class Rs7000Lcd {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    static constexpr uint32_t kPhysBase = 0x14080000;

    explicit Rs7000Lcd(const Sed1335Config& cfg = {}, double persistence = 0.0)
        : ctrl_(cfg), panel_(240, 64, persistence) {}

    // offset is relative to kPhysBase
    uint16_t read16(uint32_t offset);
    void     write16(uint32_t offset, uint16_t v);
    uint8_t  read8(uint32_t offset);
    void     write8(uint32_t offset, uint8_t v);

    void tick(uint64_t ns) { ctrl_.tick(ns); }

    // Render the controller and latch it into the panel.
    const VirtualLcd& refresh();

    Sed1335& controller() { return ctrl_; }
    const VirtualLcd& panel() const { return panel_; }

private:
    Sed1335 ctrl_;
    VirtualLcd panel_;
};

}  // namespace rs7000lcd
