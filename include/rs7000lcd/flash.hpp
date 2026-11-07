// AMD / Fujitsu style (JEDEC command set) 16-bit parallel flash, as the OS's flash driver uses it
// (flash 0x10A2xx-0x10AB00: unlock AA/55 at word addresses 0x555/0x2AA, autoselect 90, program A0,
// erase 80 + AA 55 + 30 (sector) or 10 (chip), reset F0, DQ7 data polling with DQ5 as the time-out flag).
//
// The unit has two of them: IC37 "program 1" (kernel + OS) at CS0 + 0x000000 and IC79 "program 2" at
// CS0 + 0x200000, both 16 Mbit (2 MB).  The OS's sector table (RAM 0x8C1B7E70, from flash 0x1C7E70) is
// 0x0, 0x4000, 0x6000, 0x8000, then 64 KB steps up to 0x1F0000: a bottom-boot map, 16K + 8K + 8K + 32K + 31 x 64K =
// 35 sectors, which is what the AM29LV160B / AM29F160B / MBM29LV160B family has.  The part itself is not
// named in what we have, so the identification codes below (AMD 0x01, device 0x2249) are an assumption and can be
// changed with set_ids().
//
// Model: array bytes are kept the way the CPU sees them (big-endian words), so a 2 MB slice of flash.bin loads as is.
// Programming can only clear bits, erasing sets them (0xFF); an operation takes a few status reads
// (busy_reads_program / busy_reads_erase) during which DQ7 reads inverted and DQ6 toggles, then completes.  The time
// base is therefore "reads of the chip", not nanoseconds: the OS's polling loops end after a few iterations.
// Not modelled: unlock bypass, erase suspend, sector protection, the 50 us window for several sectors in one erase,
// byte-mode (BYTE# pin) access, wear/limits.
#pragma once
#include <cstdint>
#include <vector>

#include "rs7000lcd/sh3_bus.hpp"

namespace rs7000lcd { class StateIO; }
namespace rs7000lcd {

class Flash : public BusDevice {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    explicit Flash(size_t bytes = 0x200000);

    // Contents (CPU view).  load() pads with 0xFF / truncates; it resets the dirty state and the write counters.
    void load(const std::vector<uint8_t>& image);
    const std::vector<uint8_t>& data() const { return mem_; }
    size_t size() const { return mem_.size(); }

    void set_ids(uint16_t manufacturer, uint16_t device) { mfr_ = manufacturer; dev_ = device; }
    // Status reads an operation stays busy for.
    unsigned busy_reads_program = 3, busy_reads_erase = 12;

    // BusDevice (16-bit bus: sizes 1 and 2; offsets relative to the chip).
    uint32_t read(uint32_t off, unsigned size) override;
    void write(uint32_t off, unsigned size, uint32_t v) override;
    bool cache_safe() const override { return true; }      // plain array reads, like ROM

    // Bumped whenever the array changes (a program that flips a bit, an erase of a sector that was not blank).
    uint64_t generation() const { return generation_; }
    bool busy() const { return state_ == State::Program || state_ == State::Erase; }

    struct Stats { uint64_t programs = 0, sector_erases = 0, chip_erases = 0, bad_sequences = 0, writes_while_busy = 0; };
    const Stats& stats() const { return stats_; }

    // Sector number and extent of a byte offset in the bottom-boot map.
    static unsigned sector_of(uint32_t off, uint32_t* start = nullptr, uint32_t* len = nullptr);

private:
    enum class State { Read, Autoselect, ProgramData, Program, Erase };
    uint16_t word_at(uint32_t off) const { return uint16_t((mem_[off & ~1u] << 8) | mem_[(off & ~1u) + 1]); }
    void command_cycle(uint32_t off, uint16_t data);
    void start_program(uint32_t off, unsigned size, uint32_t v);
    void start_erase(uint32_t off, uint32_t len, bool chip);
    uint32_t busy_status(unsigned size, uint32_t off);

    std::vector<uint8_t> mem_;
    uint16_t mfr_ = 0x0001, dev_ = 0x2249;
    State state_ = State::Read;
    unsigned seq_ = 0;                  // matched cycles of the current command sequence (0..5)
    bool erase_seq_ = false;            // the sequence is the erase one (after 80)
    unsigned busy_left_ = 0;
    bool toggle_ = false;
    bool erase_busy_ = false;
    uint16_t prog_data_ = 0;            // data word of the running program operation (DQ7 polling compares its complement)
    uint64_t generation_ = 0;
    Stats stats_;
};

}  // namespace rs7000lcd
