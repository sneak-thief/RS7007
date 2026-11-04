// The system's "open file" dialog for the panel window's emulator setup (include/rs7000lcd/file_dialog.hpp).
#include "rs7000lcd/file_dialog.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>

#if defined(_WIN32)
#include <windows.h>
#include <commdlg.h>
#endif

namespace rs7000lcd {

#if defined(_WIN32)
namespace {
std::wstring widen(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(size_t(n > 0 ? n - 1 : 0), L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}
std::string narrow(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n > 0 ? n - 1 : 0), '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}
}  // namespace

bool pick_file(const std::string& title, const std::string& start, std::string* out, std::string* err) {
    wchar_t buf[4096] = {0};
    const std::wstring st = widen(start);
    if (!st.empty() && st.size() < 4000) st.copy(buf, st.size());
    const std::wstring t = widen(title);
    OPENFILENAMEW of{};
    of.lStructSize = sizeof of;
    of.lpstrFile = buf;
    of.nMaxFile = 4096;
    of.lpstrTitle = t.c_str();
    of.lpstrFilter = L"ROM images (*.bin;*.rom;*.img)\0*.bin;*.rom;*.img\0All files (*.*)\0*.*\0";
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&of)) { if (err) err->clear(); return false; }
    *out = narrow(buf);
    return true;
}
#else
namespace {
std::string quote(const std::string& s) {                    // for a POSIX shell
    std::string q = "'";
    for (char c : s) { if (c == '\'') q += "'\\''"; else q += c; }
    return q + "'";
}
bool run(const std::string& cmd, std::string* out) {
    FILE* p = popen(cmd.c_str(), "r");
    if (!p) return false;
    std::string r;
    char b[1024];
    while (std::fgets(b, sizeof b, p)) r += b;
    const int rc = pclose(p);
    while (!r.empty() && (r.back() == '\n' || r.back() == '\r')) r.pop_back();
    if (rc != 0 || r.empty()) return false;
    *out = r;
    return true;
}
}  // namespace

bool pick_file(const std::string& title, const std::string& start, std::string* out, std::string* err) {
    if (err) err->clear();
#if defined(__APPLE__)
    std::string cmd = "osascript -e " + quote("POSIX path of (choose file with prompt \"" + title + "\")") + " 2>/dev/null";
    return run(cmd, out);
#else
    if (std::system("command -v zenity >/dev/null 2>&1") == 0)
        return run("zenity --file-selection --title=" + quote(title) + (start.empty() ? std::string() : " --filename=" + quote(start)) + " 2>/dev/null", out);
    if (std::system("command -v kdialog >/dev/null 2>&1") == 0)
        return run("kdialog --getopenfilename " + quote(start.empty() ? "." : start) + " --title " + quote(title) + " 2>/dev/null", out);
    if (err) *err = "no file dialog on this system (install zenity), or use the browser panel's Browse";
    return false;
#endif
}
#endif

}  // namespace rs7000lcd
