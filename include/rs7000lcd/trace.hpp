// Replay of LCD bus traces (text format).
//
//   # comment
//   C 40            command byte(s)   -> write to +2
//   D 31 85 07      data byte(s)      -> write to +0
//   F 00 32768      data byte repeated N times (decimal count)
//   T 10            advance time by N milliseconds
//   S               read the status register
//
// The parser is separate from the target so a trace can be replayed straight
// into the controller or through the CPU bus (see sh3_bus.hpp).
#pragma once

#include <cstdint>
#include <string>

#include "rs7000lcd/rs7000_lcd.hpp"

namespace rs7000lcd {

class TraceSink {
public:
    virtual ~TraceSink() = default;
    virtual void command(uint8_t c) = 0;
    virtual void data(uint8_t d) = 0;
    virtual void status_read() {}
    virtual void advance_ms(uint64_t ms) = 0;
};

// Returns an empty string on success, else "line N: message".
std::string replay_trace(const std::string& text, TraceSink& sink);

// Convenience: replay straight into an Rs7000Lcd.
std::string replay_trace_text(Rs7000Lcd& lcd, const std::string& text);
std::string replay_trace_file(Rs7000Lcd& lcd, const std::string& path);

}  // namespace rs7000lcd
