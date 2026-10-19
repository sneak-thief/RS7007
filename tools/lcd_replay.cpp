// Replays a bus trace and renders the panel.
//   lcd_replay trace.txt out.png [--scale N] [--pbm f] [--ascii] [--warnings]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "rs7000lcd/trace.hpp"

using namespace rs7000lcd;

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: %s trace out.png [--scale N] [--pbm f] [--ascii] [--warnings]\n", argv[0]); return 2; }
    PanelStyle st;
    std::string pbm;
    bool ascii = false, warns = false;
    for (int i = 3; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--scale") && i + 1 < argc) st.scale = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--pbm") && i + 1 < argc) pbm = argv[++i];
        else if (!std::strcmp(argv[i], "--ascii")) ascii = true;
        else if (!std::strcmp(argv[i], "--warnings")) warns = true;
    }
    Rs7000Lcd lcd;
    std::string e = replay_trace_file(lcd, argv[1]);
    if (!e.empty()) { std::fprintf(stderr, "%s: %s\n", argv[1], e.c_str()); return 1; }
    const VirtualLcd& p = lcd.refresh();
    if (!p.write_png(argv[2], st)) { std::fprintf(stderr, "cannot write %s\n", argv[2]); return 1; }
    if (!pbm.empty() && !p.write_pbm(pbm)) return 1;
    if (ascii) std::fputs(p.ascii().c_str(), stdout);
    if (warns)
        for (auto& w : lcd.controller().warnings()) std::fprintf(stderr, "warning: %s\n", w.c_str());
    return 0;
}
