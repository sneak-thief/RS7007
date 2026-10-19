// Minimal model of the SCSI protocol controller at CS5 + 0xC0000 (0x140C0000..0x140C003F), as the
// firmware's SCSI driver (OS flash 0x1111A0..0x112400) uses it.  [I] = inferred from that driver only.
// The chip is IC51 on the main board (SPC7214F0B, a Fujitsu MB8660x-family SCSI protocol controller; CN12 is the
// 50-pin SCSI connector with its own 110 ohm termination), not part of the optional AIEB1 board.  Its address
// lines AD0..AD4 are MA1..MA5, so the 32 registers sit at a 2-byte stride with the data on the low byte; SPC-IRQ
// goes to IRQ1 and SPC-DREQ/DACK to the CPU's DMAC (not modelled).
//
//   +0x00 INTS   interrupt status, write-1-to-clear (the ISR writes back what it read); bit 4 = command
//                complete, bit 2 = selection time-out (MB89352-like numbering) [I]
//   +0x02 status 2, write-1-to-clear, read by the ISR when INTS bit 4 is set [I]
//   +0x16 PSNS   SCSI bus signals: b7 REQ, b4 SEL, b3 BSY, b2:0 MSG/CD/IO [I]
//   +0x22 SSTS   FIFO flags: b1 full, b0 empty (the driver waits for them) [I]
//   +0x24 DREG   data FIFO
//   +0x28 CMD    command register (the driver writes 0x0A before loading message + CDB bytes) [I]
//   The INTS output is IRQ1.
//
// No target answers: a command that starts a selection ends in a time-out interrupt.
#pragma once

#include <cstdint>
#include <cstdio>
#include <functional>

#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/sh3_intc.hpp"

namespace rs7000lcd {

class SpcStub : public BusDevice {
public:
    std::function<uint64_t()> insn = [] { return uint64_t(0); };
    std::function<void(IntSrc, bool)> irq;
    uint8_t timeout_ints = 0x10;                 // INTS after a selection with no target: command complete [I]
    uint8_t timeout_st2 = 0x20;                  // +0x02 cause code of the completion: 0x20 = selection time-out (the driver maps INTS&0x10 with +2&0x20 to its "no target" error 0xFDAF) [I]
    uint32_t timeout_delay = 20000;              // instructions (25 ns each)
    uint8_t select_cmd = 0x0A;                   // command code that starts a selection [I]
    int open_bus = -1;                           // >= 0: no chip fitted, every read returns this value (experiment)
    int log = 0;                                 // print the first N register accesses
    std::function<uint32_t()> pc = [] { return 0u; };

    uint32_t read(uint32_t off, unsigned size) override {
        update();
        if (open_bus >= 0) { const uint32_t v = uint32_t(open_bus) & (size == 1 ? 0xFF : 0xFFFF); note(false, off, size, v); return v; }
        const uint32_t r = off & ~1u;
        uint32_t v = 0;
        switch (r) {
            case 0x00: v = ints_; break;
            case 0x02: v = st2_; break;
            case 0x16: v = psns_; break;
            case 0x22: v = 0x01; break;          // FIFO empty, not full
            default: v = reg_[(r >> 1) & 31]; break;
        }
        if (size == 1 && (off & 1) == 0) v = 0;  // 16-bit bus: the register sits in the odd (low) byte lane
        note(false, off, size, v);
        return v;
    }
    void write(uint32_t off, unsigned size, uint32_t v) override {
        update();
        note(true, off, size, v);
        const uint32_t r = off & ~1u;
        v &= 0xFF;
        if (r == 0x00) { ints_ = uint8_t(ints_ & ~v); set_irq(); return; }
        if (r == 0x02) { st2_ = uint8_t(st2_ & ~v); return; }
        reg_[(r >> 1) & 31] = uint8_t(v);
        if (r == 0x28 && v == select_cmd) { pending_ = true; due_ = insn() + timeout_delay; ++selections; }
    }
    // Called from the main loop so the IRQ rises even when the CPU does not touch the device.
    void advance() { update(); }
    uint64_t next_event() const { return pending_ ? due_ : UINT64_MAX; }
    uint64_t selections = 0;

private:
    void update() {
        if (pending_ && insn() >= due_) { pending_ = false; st2_ = timeout_st2; ints_ |= timeout_ints; set_irq(); }
    }
    void set_irq() {
        const bool on = ints_ != 0;
        if (on != irq_on_) { irq_on_ = on; if (irq) irq(IntSrc::IRQ1, on); }
    }
    void note(bool w, uint32_t off, unsigned size, uint32_t v) {
        if (log <= 0) return;
        --log;
        std::printf("  spc %c%u %08X %s %0*X pc=%08X insn=%llu\n", w ? 'W' : 'R', size, 0x140C0000u + off, w ? "<-" : "->", size * 2, v, pc(), (unsigned long long)insn());
    }
    uint8_t reg_[32] = {};
    uint8_t ints_ = 0, st2_ = 0, psns_ = 0;
    bool pending_ = false, irq_on_ = false;
    uint64_t due_ = 0;
};

}  // namespace rs7000lcd
