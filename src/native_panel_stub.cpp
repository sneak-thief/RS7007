// Built instead of native_panel.cpp when SDL2 was not found: --panel-native then says so.
#include "rs7000lcd/native_panel.hpp"

namespace rs7000lcd {

int run_with_window_thread(int (*fn)(int, char**), int argc, char** argv) { return fn(argc, argv); }

NativePanel::NativePanel(Panel& panel) : panel_(panel) {}
void NativePanel::setup_info(const std::string&) {}
void NativePanel::setup_result(const std::string&) {}
NativePanel::~NativePanel() = default;
bool NativePanel::start(std::string* err) {
    if (err) *err = "this build has no native panel window (SDL2 was not found when it was built; Linux: sudo apt install libsdl2-dev, then rebuild)";
    return false;
}
void NativePanel::stop() {}
void NativePanel::service() {}
void NativePanel::send_pot(unsigned, uint8_t) {}
void NativePanel::set_status(const std::string&) {}
void NativePanel::proll_message(const std::string&) {}

}  // namespace rs7000lcd
