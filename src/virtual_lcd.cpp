#include "rs7000lcd/virtual_lcd.hpp"

#include <algorithm>

#include "rs7000lcd/png_writer.hpp"

namespace rs7000lcd {

VirtualLcd::VirtualLcd(int w, int h, double persistence)
    : w_(w), h_(h), persist_(persistence), on_(size_t(w) * h, 0), gray_(size_t(w) * h, 0.f) {}

void VirtualLcd::present(const Frame& f) {
    for (int y = 0; y < h_; ++y)
        for (int x = 0; x < w_; ++x) {
            uint8_t v = (x < f.width && y < f.height) ? f.at(x, y) : 0;
            size_t i = size_t(y) * w_ + x;
            on_[i] = v;
            gray_[i] = float(persist_) * gray_[i] + float(1.0 - persist_) * float(v);
        }
}

std::vector<uint8_t> VirtualLcd::to_rgb(const PanelStyle& st, int* ow, int* oh) const {
    const int s = std::max(1, st.scale);
    const int W = w_ * s, H = h_ * s;
    std::vector<uint8_t> img(size_t(W) * H * 3);
    const bool gap = st.pixel_gap && s >= 3;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const int px = x / s, py = y / s;
            const bool in_gap = gap && ((x % s) == s - 1 || (y % s) == s - 1);
            const float l = gray_[size_t(py) * w_ + px];
            uint8_t* o = &img[(size_t(y) * W + x) * 3];
            for (int c = 0; c < 3; ++c) {
                float base = in_gap ? st.gap[c] : float(st.bg[c]) * (1.f - l) + float(st.fg[c]) * l;
                o[c] = uint8_t(std::clamp(base, 0.f, 255.f));
            }
        }
    if (ow) *ow = W;
    if (oh) *oh = H;
    return img;
}

bool VirtualLcd::write_png(const std::string& path, const PanelStyle& st) const {
    int W, H;
    auto img = to_rgb(st, &W, &H);
    return write_png_rgb(path, W, H, img.data());
}

bool VirtualLcd::write_pbm(const std::string& path) const { return rs7000lcd::write_pbm(path, w_, h_, on_.data()); }

std::string VirtualLcd::ascii() const {
    std::string s;
    s.reserve(size_t(w_ + 1) * h_);
    for (int y = 0; y < h_; ++y) {
        for (int x = 0; x < w_; ++x) s += on_[size_t(y) * w_ + x] ? '#' : '.';
        s += '\n';
    }
    return s;
}

}  // namespace rs7000lcd
