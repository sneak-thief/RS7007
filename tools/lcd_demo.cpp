// Renders the synthetic demo scene to PNG/PBM.
//   lcd_demo out.png [--scale N] [--pbm out.pbm] [--ascii]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "rs7000lcd/demo_scene.hpp"

using namespace rs7000lcd;

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s out.png [--scale N] [--pbm f] [--ascii]\n", argv[0]); return 2; }
    PanelStyle st;
    std::string pbm;
    bool ascii = false;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--scale") && i + 1 < argc) st.scale = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--pbm") && i + 1 < argc) pbm = argv[++i];
        else if (!std::strcmp(argv[i], "--ascii")) ascii = true;
    }
    Rs7000Lcd lcd;
    demo::build_demo(lcd);
    const VirtualLcd& p = lcd.refresh();
    if (!p.write_png(argv[1], st)) { std::fprintf(stderr, "cannot write %s\n", argv[1]); return 1; }
    if (!pbm.empty() && !p.write_pbm(pbm)) return 1;
    if (ascii) std::fputs(p.ascii().c_str(), stdout);
    return 0;
}
