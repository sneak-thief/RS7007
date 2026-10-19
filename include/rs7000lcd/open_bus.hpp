// A bus window with nothing fitted behind it: reads return the pulled-up data lines (all ones), writes go nowhere.
//
// Was used for CS5 + 0x40000..0x7FFFF (now rs7000swp::Ssi, which keeps this read-as-ones behaviour outside its wave port), where the OS programs a second SWP30-style register file (the code is shared
// with machines that have a second tone generator) and then waits for a 32-bit position read from it to reach a
// target (OS flash 0x182EC6..0x182F12, reads at 0x1404033C/E, 0x1404037C/E, 0x140403E0..E4).  The wait ends only if the
// position reads as 0xFFFFFFFF, which is what floating, pulled-up data lines give [I].
#pragma once

#include <cstdint>

#include "rs7000lcd/sh3_bus.hpp"

namespace rs7000lcd {

class OpenBus : public BusDevice {
public:
    uint64_t reads = 0, writes = 0;
    uint32_t read(uint32_t, unsigned size) override {
        ++reads;
        return size == 1 ? 0xFFu : size == 2 ? 0xFFFFu : 0xFFFFFFFFu;
    }
    void write(uint32_t, unsigned, uint32_t) override { ++writes; }
    bool cache_safe() const override { return true; }
};

}  // namespace rs7000lcd
