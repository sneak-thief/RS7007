#include "rs7000lcd/rs7000_lcd.hpp"

namespace rs7000lcd {

namespace {
inline bool a0(uint32_t off) { return (off >> 1) & 1; }   // A0 = MA[1]
}

uint16_t Rs7000Lcd::read16(uint32_t off) { return a0(off) ? ctrl_.read_data() : ctrl_.read_status(); }

void Rs7000Lcd::write16(uint32_t off, uint16_t v) {
    if (a0(off)) ctrl_.write_command(uint8_t(v));
    else ctrl_.write_data(uint8_t(v));
}

// Big-endian SH: the low byte of a halfword sits at the odd address, and that
// is the only lane wired to the controller's D0..D7.
uint8_t Rs7000Lcd::read8(uint32_t off) {
    if (!(off & 1)) return 0x00;
    return read16(off & ~1u) & 0xFF;
}

void Rs7000Lcd::write8(uint32_t off, uint8_t v) {
    if (!(off & 1)) return;
    write16(off & ~1u, v);
}

const VirtualLcd& Rs7000Lcd::refresh() {
    panel_.present(ctrl_.render());
    return panel_;
}

}  // namespace rs7000lcd
