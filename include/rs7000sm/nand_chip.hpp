// SmartMedia NAND chip as the RS7000 CPU sees it, plus the bus glue.
//
// Wiring (firmware + schematic):
//   data port      physical 0x18080000 (CS6, 8-bit): reads pulse /RD, writes /WR
//   control latch  physical 0x180C0000, write-only, low nibble: 2 idle, 1 data,
//                  5 address (ALE), 9 command (CLE); bit 1 = /CE (0 = selected),
//                  bit 0 = /WP (not enforced here), bits 5:4 kept by the OS
//   CPU port C data register (0xA4000124): bit 1 = card present, bit 2 = busy
//                  (high = busy), bit 3 = refuse-write flag the OS tests before
//                  some operations (modelled as the card's write-protect switch)
#pragma once

#include <cstdint>
#include <functional>

#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000sm/ssfdc.hpp"

namespace rs7000lcd { class StateIO; }
namespace rs7000sm {

struct NandTiming {          // nanoseconds a command keeps R/B busy
    uint64_t reset = 5000, read = 7000, program = 250000, erase = 2000000;
};

class NandChip {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    struct Stats {
        uint64_t resets = 0, id_reads = 0, page_reads = 0, programs = 0, erases = 0, bad_commands = 0;
        uint64_t ecc_match = 0, ecc_mismatch = 0;      // ECC the OS wrote vs. the model's own computation
        uint64_t rejected = 0;                         // program/erase refused (write protect, bad address)
    };

    NandChip() = default;
    void insert(NandImage* img) { img_ = img; reset_state(); }
    void eject() { img_ = nullptr; reset_state(); }
    void attach_image(NandImage* img) { img_ = img; }     // a restored state: the card was in, its command state is restored
    bool present() const { return img_ != nullptr; }
    void set_write_protect(bool p) { wp_ = p; }
    void set_timing(const NandTiming& t) { timing_ = t; }

    // pins
    // Called before every pin access so a host can bring the chip's clock up to date first.
    void set_sync(std::function<void()> f) { sync_ = std::move(f); }
    void sync() { if (sync_) sync_(); }      // bring the chip clock up to date (the busy line is read through port C, not through a chip pin)
    void write_ctrl(uint8_t v) { if (sync_) sync_(); ctrl_ = v; }
    uint8_t ctrl() const { return ctrl_; }
    void data_write(uint8_t v);
    uint8_t data_read();
    void tick(uint64_t ns) { now_ns_ += ns; if (busy_ns_ > ns) busy_ns_ -= ns; else busy_ns_ = 0; }

    bool busy() const { return busy_ns_ > 0; }
    void finish_busy() { busy_ns_ = 0; }     // end the current operation's busy time now (fast I/O, src/fast_io.cpp)
    // Port C bits 1..3 as the OS reads them [I]: with a card in, bits 1 and 3 are both high; bit 2 is busy (R/B low).
    // The OS debounces bit 3 (flash 0x140DE0: three samples in a row) and bit 1 (0x140E68: eight samples 50 us apart)
    // and, when either reads 0, takes the card as absent: it answers "Card/Disk Not Ready" (error 0xFD54) to any file
    // operation without touching the chip.  Write protect is not on port C: the OS gets it from bit 7 of the 0x70
    // status byte (0 = protected), which the chip model already returns.
    uint8_t pcdr_bits() const { return uint8_t((present() ? 0x0A : 0) | (busy() ? 0x04 : 0)); }

    // Set whenever the card contents change; the host bridge uses it to know when to export.
    bool dirty() const { return dirty_; }
    void clear_dirty() { dirty_ = false; }
    uint64_t last_change_ns() const { return last_change_ns_; }
    uint64_t now_ns() const { return now_ns_; }

    const Stats& stats() const { return stats_; }
    // Optional command trace: (what, value) e.g. ("cmd", 0x00), ("addr", 0x12).
    void set_trace(std::function<void(const char*, uint32_t)> f) { trace_ = std::move(f); }

private:
    enum class Mode { Idle, ReadId, ReadAddr, ReadData, ProgAddr, ProgData, EraseAddr, Status };
    void reset_state();
    void command(uint8_t c);
    void address(uint8_t a);
    void load_read_page();
    void commit_program();
    void commit_erase();
    uint32_t page_from_addr(int first) const;

    NandImage* img_ = nullptr;
    NandTiming timing_;
    bool wp_ = false, dirty_ = false;
    uint8_t ctrl_ = 0x02;
    Mode mode_ = Mode::Idle;
    uint8_t area_ = 0;                 // 0 = A (0-255), 1 = B (256-511), 2 = C (spare)
    uint8_t addr_[4] = {};
    int addr_n_ = 0;
    uint32_t page_ = 0, pos_ = 0, id_pos_ = 0;
    std::vector<uint8_t> buf_;         // program buffer (page + spare)
    bool fail_ = false;
    uint64_t busy_ns_ = 0, now_ns_ = 0, last_change_ns_ = 0;
    Stats stats_;
    std::function<void(const char*, uint32_t)> trace_;
    std::function<void()> sync_;
};

// ---- bus glue ------------------------------------------------------------

class SmartMediaDataPort : public rs7000lcd::BusDevice {
public:
    explicit SmartMediaDataPort(NandChip& c) : chip_(c) {}
    uint32_t read(uint32_t, unsigned) override { return chip_.data_read(); }
    void write(uint32_t, unsigned, uint32_t v) override { chip_.data_write(uint8_t(v)); }
private:
    NandChip& chip_;
};

class SmartMediaCtrlLatch : public rs7000lcd::BusDevice {
public:
    explicit SmartMediaCtrlLatch(NandChip& c) : chip_(c) {}
    uint32_t read(uint32_t, unsigned) override { return 0xFF; }      // write-only
    void write(uint32_t, unsigned, uint32_t v) override { chip_.write_ctrl(uint8_t(v)); }
private:
    NandChip& chip_;
};

constexpr uint32_t kSmDataPhys = 0x18080000, kSmCtrlPhys = 0x180C0000, kSmSlotSize = 0x40000;

struct SmartMediaPorts {
    explicit SmartMediaPorts(NandChip& c) : data(c), ctrl(c) {}
    SmartMediaDataPort data;
    SmartMediaCtrlLatch ctrl;
};

inline void attach_smartmedia(rs7000lcd::Sh3Bus& bus, SmartMediaPorts& p) {
    bus.map_device("SM_DATA", kSmDataPhys, kSmSlotSize, 1, p.data);
    bus.map_device("SM_CTRL", kSmCtrlPhys, kSmSlotSize, 1, p.ctrl);
}

}  // namespace rs7000sm
