// The emulator setup that the menu edits (README_NATIVE_PANEL.md, ui/README.md): the ROM files, the audio output and
// the MIDI ports of rs7000_boot, kept in a settings file (rs7007_setup.ini, next to rs7000_panel.ini).
//
// The file holds only what was chosen in a menu.  A key that is in the file wins over the same option on the command
// line (the menu was used last); a key that is not there leaves the command line alone.  rs7000_boot applies the file by
// rewriting its own arguments before it starts (apply_to_args), so --no-setup-file ignores it.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace rs7000lcd {

struct Json;

struct EmuSetup {
    // The keys, each with whether it is set (present in the file / the request).
    struct Item { std::string value; bool set = false; };
    Item flash, style, wave, wave_le, audio, midi_in, midi_out_a, midi_out_b;

    static const char* default_path() { return "rs7007_setup.ini"; }
    bool load(const std::string& path);                  // false: no file
    bool save(const std::string& path) const;

    // Command-line arguments with the file's keys applied: argv[1] (the flash image) and --style-rom,
    // --swp-wave-image, --swp-wave-le, --audio, --midi-in-port, --midi-out-a-port, --midi-out-b-port.
    std::vector<std::string> apply_to_args(const std::vector<std::string>& args) const;

    // The page's {"t":"setup",...}: what runs now and the choices.
    struct Choices {
        std::vector<std::pair<std::string, std::string>> audio;     // (spec, label)
        std::vector<std::string> midi_in, midi_out;
        std::string host;                                            // the computer's name (shown in the dialog)
    };
    std::string message(const Choices& c) const;
    // A {"t":"setup_apply",...} from a page: every key is set from it.
    static EmuSetup from_json(const Json& j);

    // A {"t":"ls","dir":D} reply: the folders and files in D (the user's home folder when D is empty).
    static std::string list_dir(const std::string& dir);

    static std::string json_escape(const std::string& s);

    // Start this program again with the command line it was started with (Windows: a new process in the same console,
    // then this one ends; elsewhere it replaces this process).  Returns false if that failed.
    static bool restart_program(char** argv);
};

}  // namespace rs7000lcd
