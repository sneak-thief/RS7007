// SH7709S on-chip peripheral registers as the RS7000 harness and tests use them.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/sh3_periph.hpp"
#include "rs7000lcd/sh3_scif.hpp"
#include "rs7000lcd/sh3_sci.hpp"

namespace rs7000lcd { class StateIO; }
namespace rs7000lcd {

// SH7709S on-chip peripheral registers as the harness sees them: the serial ports (SCI0, SCIF1/2) plus Sh3Periph (TMU,
// WDT, RTC, ADC, ports, BSC, DMAC, and storage for CPG / UBC / CMT / DAC / UDI).  Keys are 0xA4xxxxxx / 0xFFFFxxxx.
class OnChip : public BusDevice {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    OnChip() {
        periph.env.insn = [this] { return insn(); };
        periph.env.irq = [this](IntSrc s, bool level) { if (irq) irq(s, level); };
        periph.env.bus_read = [this](uint32_t a, unsigned n) { return dma_read ? dma_read(a, n) : 0u; };
        periph.env.bus_write = [this](uint32_t a, unsigned n, uint32_t v) { if (dma_write) dma_write(a, n, v); };
        // Legacy Port C hook: bits in pcdr_mask read as pcdr_pins() (the SmartMedia lines); registered first so later pin sources win.
        periph.ports.add_input(0xA4000124, 0xFF, [this] {
            const uint8_t l = periph.ports.latch(0xA4000124);
            return pcdr_pins ? uint8_t((l & ~pcdr_mask) | (pcdr_pins() & pcdr_mask)) : l;
        });
        sci.on_irq = [this](unsigned m) {                       // SCI0: ERI / RXI / TXI / TEI request levels
            if (!irq) return;
            irq(IntSrc::ERI, m & 1); irq(IntSrc::RXI, m & 2); irq(IntSrc::TXI, m & 4); irq(IntSrc::TEI, m & 8);
        };
        periph.ports.on_write = [this](uint32_t k, uint8_t v) {
            if (k == 0xA4000128 && swp_res_level) swp_res_level((v & 0x40) != 0);
        };
    }

    std::string console;
    std::map<uint32_t, uint32_t> touched;     // first-touch log: key -> access count
    bool log_all = false;

    uint32_t read(uint32_t off, unsigned size) override { return rd(key(off), size); }
    void write(uint32_t off, unsigned size, uint32_t v) override { wr(key(off), size, v); }

    Sh3Periph periph;
    // Port E data register (0xA4000128): bit 6 (CAS2L/PTE6) is the SWP-RES net, active low, to SWP30B pin 234 and IC57 pin 45.
    std::function<void(bool)> swp_res_level;
    // MIDI: SCIF1 (0xA4000140: RXD1 = MIDI IN, TXD1 = MIDI OUT A) and SCIF2 (0xA4000150: TXD2 = MIDI OUT B).
    Scif scif[2];
    // Console: SCI0 at 0xFFFFFE80 (SCBRR = 15 -> about 39 kbaud with Pphi = 20 MHz); its output lands in `console`.
    Sci sci;
    uint64_t sci_ns_ = 0;                                       // SCI0's clock (sci_advance_to_ns)
    static bool sci_key(uint32_t k) { return k >= Sci::kBase && k < Sci::kBase + 0x10; }
    static int scif_channel(uint32_t k) { return k >= 0xA4000140 && k < 0xA4000160 ? int((k - 0xA4000140) >> 4) : -1; }

    std::function<uint64_t()> insn = [] { return uint64_t(0); };   // instruction counter = time base
    // Port C data register inputs (0xA4000124): returns the value of the pins in `pcdr_mask`.
    std::function<uint8_t()> pcdr_pins;
    uint8_t pcdr_mask = 0;
    // Other input pins: for a port data register, the bits in `mask` read as the pin levels returned by `fn` (when the pin is not an output).
    void add_pins(uint32_t reg, uint8_t mask, std::function<uint8_t()> fn) { periph.ports.add_input(reg, mask, std::move(fn)); }
    // Called after every byte written to an on-chip register other than the serial ports (the panel watches PCDR / PEDR).
    std::function<void(uint32_t, uint8_t)> reg_written;
    // Interrupt lines from the peripherals (TUNIn, ITI, RCMI, ADI, DEIn ...).  Empty = not delivered.
    std::function<void(IntSrc, bool)> irq;
    // DMAC bus access (virtual addresses).
    std::function<uint32_t(uint32_t, unsigned)> dma_read;
    std::function<void(uint32_t, unsigned, uint32_t)> dma_write;
    // Bring the time-driven peripherals up to date (interrupt lines) / instruction count of the next point that needs it.
    void advance() { periph.advance(); scif_irq_update(); }
    // With scif_sync, the SCIFs also count: the moment a MIDI byte finishes (TDFE / TEND / RDF can change) ends the chunk.
    uint64_t next_event() {
        uint64_t ev = periph.next_event();
        if (scif_sync)
            for (auto& sc : scif) {
                const double e = sc.next_event_ns();
                if (e < 0) continue;
                const uint64_t at = uint64_t(std::ceil((double(sc.clock_ns()) + e) / 25.0));
                if (at < ev) ev = at;
            }
        if (sci_sync)
            if (const double e = sci.next_event_ns(); e >= 0) {
                const uint64_t at = uint64_t(std::ceil((double(sci_ns_) + e) / 25.0));
                if (at < ev) ev = at;
            }
        return ev;
    }
    // Bring the SCIFs up to the CPU's clock (25 ns per instruction) before every access to them, and count their events
    // in next_event(): MIDI bytes then start and finish on the instruction (docs/TIMING.md).  Off = advanced only at the
    // end of the harness's chunk of instructions (the old behaviour; up to 250 us late).
    bool scif_sync = false;
    // The same for SCI0 (the OS's debug console): caught up before every access and counted in next_event(), so its
    // interrupts do not depend on where the host's chunks of instructions end.  Off = advanced only by the harness.
    bool sci_sync = false;
    void sci_advance_to_ns(uint64_t t) { if (t > sci_ns_) { sci.advance_ns(t - sci_ns_); sci_ns_ = t; } }
    void sci_catch_up() { if (sci_sync) sci_advance_to_ns(insn() * 25); }
    void scif_catch_up() { if (scif_sync) { const uint64_t t = insn() * 25; for (auto& sc : scif) sc.advance_to_ns(t); } }

    // SCIF1 / SCIF2 request levels -> SCIFA / SCIFB lines (which SCIF has which vector group is [I]); polled after every access and every advance().
    void scif_irq_update() {
        if (!irq) return;
        static const IntSrc tx[2] = {IntSrc::SCIFA_TXI, IntSrc::SCIFB_TXI}, rx[2] = {IntSrc::SCIFA_RXI, IntSrc::SCIFB_RXI};
        for (int c = 0; c < 2; ++c) {
            const bool t = scif[c].irq_tx(), r = scif[c].irq_rx();
            if (t != scif_tx_[c]) { scif_tx_[c] = t; irq(tx[c], t); }
            if (r != scif_rx_[c]) { scif_rx_[c] = r; irq(rx[c], r); }
        }
    }

    uint32_t rd(uint32_t k, unsigned size) {
        touched[k]++;
        if (int ch = scif_channel(k); ch >= 0) {
            scif_catch_up();
            const uint32_t v = scif[ch].read(k & 0xF, size);
            scif_irq_update();
            if (log_all) std::fprintf(stderr, "  onchip R%u %08X -> %0*X (SCIF%d)\n", size, k, size * 2, v, ch + 1);
            return v;
        }
        if (sci_key(k)) {
            sci_catch_up();
            uint32_t v = 0;
            for (unsigned i = 0; i < size; ++i) v = (v << 8) | sci.read8(k + i - Sci::kBase);
            if (log_all) std::fprintf(stderr, "  onchip R%u %08X -> %0*X (SCI0)\n", size, k, size * 2, v);
            return v;
        }
        const uint32_t v = periph.read(k, size);
        if (log_all) std::fprintf(stderr, "  onchip R%u %08X -> %0*X\n", size, k, size * 2, v);
        return v;
    }
    void wr(uint32_t k, unsigned size, uint32_t v) {
        touched[k]++;
        if (int ch = scif_channel(k); ch >= 0) {
            scif_catch_up();
            scif[ch].write(k & 0xF, size, v);
            scif_irq_update();
            if (log_all) std::fprintf(stderr, "  onchip W%u %08X <- %0*X (SCIF%d)\n", size, k, size * 2, v, ch + 1);
            return;
        }
        if (sci_key(k)) {
            sci_catch_up();
            for (unsigned i = 0; i < size; ++i) sci.write8(k + i - Sci::kBase, uint8_t(v >> (8 * (size - 1 - i))));
            if (log_all) std::fprintf(stderr, "  onchip W%u %08X <- %0*X (SCI0)\n", size, k, size * 2, v);
            return;
        }
        // A conversion that is still running samples the analog inputs when it ends; the multiplexer lines are on port C.
        if (k >= 0xA4000120 && k < 0xA4000138) periph.adc.sync();
        periph.write(k, size, v);
        if (reg_written)
            for (unsigned i = 0; i < size; ++i) reg_written(k + i, uint8_t(v >> (8 * (size - 1 - i))));
        if (log_all) std::fprintf(stderr, "  onchip W%u %08X <- %0*X\n", size, k, size * 2, v);
    }

private:
    bool scif_tx_[2] = {false, false}, scif_rx_[2] = {false, false};
    static uint32_t key(uint32_t off) { return off >= 0xE0000000u ? off : 0xA4000000u + off; }
};

}  // namespace rs7000lcd
