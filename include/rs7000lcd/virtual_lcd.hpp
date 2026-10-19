// Virtual 240x64 STN/FSTN panel fed from the SED1335 output.
//
// The controller outputs C/R*FX = 246 pixels per line on the RS7000; the panel
// is 240 wide, so the last 6 are clipped (assumption, see docs).  The panel
// keeps a small persistence model so flashing attributes look like a slow LCD
// rather than a hard blink.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "rs7000lcd/sed1335.hpp"

namespace rs7000lcd {

struct PanelStyle {
    int scale = 4;               // integer pixel scale for image export
    bool pixel_gap = true;       // draw the dot grid between pixels
    uint8_t bg[3] = {0xB4, 0xC8, 0x8C};     // unlit backlit-green background
    uint8_t fg[3] = {0x1E, 0x2A, 0x14};     // lit (dark) pixel colour
    uint8_t gap[3] = {0xA0, 0xB4, 0x7A};    // grid colour between pixels
};

class VirtualLcd {
public:
    VirtualLcd(int width = 240, int height = 64, double persistence = 0.0);

    int width() const { return w_; }
    int height() const { return h_; }

    // Latch a controller frame: crops/pads to the panel size.  Blank frames
    // (uninitialised / display off) clear the panel.
    void present(const Frame& f);

    // Pixel level in 0..1 (1 = fully dark).  With persistence 0 this is 0 or 1.
    float level(int x, int y) const { return gray_[size_t(y) * w_ + x]; }
    // Hard on/off view of the last presented frame.
    uint8_t on(int x, int y) const { return on_[size_t(y) * w_ + x]; }
    const std::vector<uint8_t>& on_bitmap() const { return on_; }

    std::vector<uint8_t> to_rgb(const PanelStyle& st, int* out_w = nullptr, int* out_h = nullptr) const;
    bool write_png(const std::string& path, const PanelStyle& st = {}) const;
    bool write_pbm(const std::string& path) const;

    // ASCII preview ('#' on, '.' off), handy in test failures and terminals.
    std::string ascii() const;

private:
    int w_, h_;
    double persist_;
    std::vector<uint8_t> on_;
    std::vector<float> gray_;
};

}  // namespace rs7000lcd
