// The emulator setup file and its messages (include/rs7000lcd/emu_setup.hpp).
#include "rs7000lcd/emu_setup.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

#include "rs7000lcd/panel_bridge.hpp"     // Json

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace rs7000lcd {

namespace fs = std::filesystem;

namespace {
struct Key { const char* name; EmuSetup::Item EmuSetup::*item; const char* option; bool flag; };
const Key kKeys[] = {
    {"flash", &EmuSetup::flash, nullptr, false},             // argv[1]
    {"style", &EmuSetup::style, "--style-rom", false},
    {"wave", &EmuSetup::wave, "--swp-wave-image", false},
    {"wave_le", &EmuSetup::wave_le, "--swp-wave-le", true},
    {"audio", &EmuSetup::audio, "--audio", false},
    {"midi_in", &EmuSetup::midi_in, "--midi-in-port", false},
    {"midi_out_a", &EmuSetup::midi_out_a, "--midi-out-a-port", false},
    {"midi_out_b", &EmuSetup::midi_out_b, "--midi-out-b-port", false},
};
bool truthy(const std::string& v) { return v == "1" || v == "true" || v == "on" || v == "yes"; }
}  // namespace

std::string EmuSetup::json_escape(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c == '\n') o += "\\n";
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o;
}

bool EmuSetup::load(const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        for (const Key& key : kKeys)
            if (k == key.name) { (this->*key.item).value = v; (this->*key.item).set = true; }
    }
    return true;
}

bool EmuSetup::save(const std::string& path) const {
    std::ofstream f(path);
    if (!f) return false;
    f << "# RS7007 emulator setup, written by the menu (ROM files, audio output, MIDI ports).\n"
         "# A key here wins over the same option on rs7000_boot's command line; delete a line to let the command line decide.\n";
    for (const Key& key : kKeys)
        if ((this->*key.item).set) f << key.name << "=" << (this->*key.item).value << "\n";
    return bool(f);
}

std::vector<std::string> EmuSetup::apply_to_args(const std::vector<std::string>& args) const {
    std::vector<std::string> out;
    if (args.empty()) return out;
    out.push_back(args[0]);
    size_t i = 1;
    std::string flash_arg;
    if (args.size() > 1 && args[1].rfind("--", 0) != 0) { flash_arg = args[1]; i = 2; }
    if (flash.set && !flash.value.empty()) flash_arg = flash.value;
    if (!flash_arg.empty()) out.push_back(flash_arg);
    for (; i < args.size(); ++i) {
        const Key* hit = nullptr;
        for (const Key& key : kKeys) if (key.option && args[i] == key.option && (this->*key.item).set) hit = &key;
        if (!hit) { out.push_back(args[i]); continue; }
        if (!hit->flag && i + 1 < args.size()) ++i;              // drop the option and its value
    }
    for (const Key& key : kKeys) {
        if (!key.option || !(this->*key.item).set) continue;
        const std::string& v = (this->*key.item).value;
        if (key.flag) { if (truthy(v)) out.push_back(key.option); }
        else if (!v.empty()) { out.push_back(key.option); out.push_back(v); }
    }
    return out;
}

std::string EmuSetup::message(const Choices& c) const {
    auto str = [](const std::string& s) { return "\"" + json_escape(s) + "\""; };
    auto list = [&](const std::vector<std::string>& names) {
        std::string o = "[";
        for (size_t i = 0; i < names.size(); ++i) o += std::string(i ? "," : "") + "{\"value\":" + str(names[i]) + "}";
        return o + "]";
    };
    std::string a = "[";
    for (size_t i = 0; i < c.audio.size(); ++i) a += std::string(i ? "," : "") + "{\"value\":" + str(c.audio[i].first) + ",\"label\":" + str(c.audio[i].second) + "}";
    a += "]";
    return "{\"t\":\"setup\",\"host\":" + str(c.host) + ",\"flash\":" + str(flash.value) + ",\"style\":" + str(style.value) +
           ",\"wave\":" + str(wave.value) + ",\"wave_le\":" + (truthy(wave_le.value) ? "true" : "false") +
           ",\"audio\":{\"cur\":" + str(audio.value) + ",\"opts\":" + a + "}" +
           ",\"midi\":{\"in\":{\"cur\":" + str(midi_in.value) + ",\"opts\":" + list(c.midi_in) + "}" +
           ",\"a\":{\"cur\":" + str(midi_out_a.value) + ",\"opts\":" + list(c.midi_out) + "}" +
           ",\"b\":{\"cur\":" + str(midi_out_b.value) + ",\"opts\":" + list(c.midi_out) + "}}}";
}

EmuSetup EmuSetup::from_json(const Json& j) {
    EmuSetup s;
    auto get = [&](const char* k, Item& it) {
        const Json* v = j.get(k);
        if (!v) return;
        it.set = true;
        if (v->type == Json::Type::String) it.value = v->str;
        else if (v->type == Json::Type::Bool) it.value = v->b ? "1" : "0";
    };
    get("flash", s.flash); get("style", s.style); get("wave", s.wave); get("wave_le", s.wave_le);
    get("audio", s.audio); get("midi_in", s.midi_in); get("midi_a", s.midi_out_a); get("midi_b", s.midi_out_b);
    return s;
}

std::string EmuSetup::list_dir(const std::string& dir_in) {
    std::string dir = dir_in;
    if (dir.empty()) {
        const char* h = std::getenv("USERPROFILE");
        if (!h) h = std::getenv("HOME");
        std::error_code ec;
        dir = h ? std::string(h) : fs::current_path(ec).string();
    }
    std::error_code ec;
    fs::path p = fs::absolute(fs::path(dir), ec);
    if (ec) p = fs::path(dir);
    std::string err;
    struct E { std::string n, p; bool d; uintmax_t s; };
    std::vector<E> es;
    fs::directory_iterator it(p, fs::directory_options::skip_permission_denied, ec);
    if (ec) err = ec.message();
    else
        for (const auto& e : it) {
            std::error_code e2;
            const std::string n = e.path().filename().string();
            if (n.empty() || n[0] == '.') continue;
            const bool d = e.is_directory(e2);
            const uintmax_t sz = d ? 0 : e.file_size(e2);
            es.push_back({n, e.path().string(), d, e2 ? 0 : sz});
            if (es.size() > 2000) break;
        }
    std::sort(es.begin(), es.end(), [](const E& a, const E& b) { if (a.d != b.d) return a.d; return a.n < b.n; });
    std::ostringstream o;
    o << "{\"t\":\"ls\",\"dir\":\"" << json_escape(p.string()) << "\"";
    if (p.has_parent_path() && p.parent_path() != p) o << ",\"parent\":\"" << json_escape(p.parent_path().string()) << "\"";
    if (!err.empty()) o << ",\"err\":\"" << json_escape(err) << "\"";
    o << ",\"entries\":[";
    for (size_t i = 0; i < es.size(); ++i)
        o << (i ? "," : "") << "{\"n\":\"" << json_escape(es[i].n) << "\",\"p\":\"" << json_escape(es[i].p) << "\",\"d\":" << (es[i].d ? "true" : "false")
          << ",\"s\":" << es[i].s << "}";
    o << "]}";
    return o.str();
}

bool EmuSetup::restart_program(char** argv) {
#if defined(_WIN32)
    (void)argv;
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = GetCommandLineW();
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
#elif defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
    (void)argv;
    return false;
#else
    execvp(argv[0], argv);
    return false;
#endif
}

}  // namespace rs7000lcd
