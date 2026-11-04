// The system's "open file" dialog (Windows: the common dialog; macOS: osascript; Linux: zenity or kdialog), for the
// panel window's emulator setup.  Blocks until the user has chosen.  false: cancelled (err empty) or no dialog (err).
#pragma once
#include <string>

namespace rs7000lcd {
bool pick_file(const std::string& title, const std::string& start, std::string* out, std::string* err);
}
