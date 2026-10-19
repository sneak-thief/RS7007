// Host-file persistence for the memories that survive power-off on the real unit: the battery-backed SRAM (IC34,
// 128 KB) and the program flash (IC37 + IC79, 2 x 2 MB).  The files are plain raw images in the byte order the CPU
// sees, so a real dump can be dropped in and the files can be inspected with any hex editor.
//
//   load_exact()  reads a file that must have exactly the expected size
//   save_atomic() writes <path>.tmp and renames it over <path>, so a crash or Ctrl-C never leaves a half-written image
//   Tracker       remembers what was last saved and says whether the memory differs (cheap compare, no hashing)
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace rs7000lcd {

enum class LoadResult { Loaded, Missing, WrongSize, Unreadable };

inline LoadResult load_exact(const std::string& path, size_t expected, std::vector<uint8_t>* out, size_t* found = nullptr) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return LoadResult::Missing;
    std::vector<uint8_t> b;
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) b.insert(b.end(), buf, buf + n);
    const bool err = std::ferror(f) != 0;
    std::fclose(f);
    if (err) return LoadResult::Unreadable;
    if (found) *found = b.size();
    if (b.size() != expected) return LoadResult::WrongSize;
    *out = std::move(b);
    return LoadResult::Loaded;
}

inline bool save_atomic(const std::string& path, const std::vector<uint8_t>& data, std::string* err = nullptr) {
    const std::string tmp = path + ".tmp";
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) { if (err) *err = "cannot create " + tmp; return false; }
    const bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    const bool closed = std::fclose(f) == 0;
    if (!ok || !closed) { std::remove(tmp.c_str()); if (err) *err = "write to " + tmp + " failed"; return false; }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        std::remove(path.c_str());                                  // rename over an existing file fails on some systems
        if (std::rename(tmp.c_str(), path.c_str()) != 0) { std::remove(tmp.c_str()); if (err) *err = "cannot replace " + path; return false; }
    }
    return true;
}

class Tracker {
public:
    void set_saved(const std::vector<uint8_t>& data) { saved_ = data; }
    bool differs(const std::vector<uint8_t>& data) const { return data != saved_; }
    // Save if the memory differs from what was saved last.  Returns true if a file was written.
    bool save_if_changed(const std::string& path, const std::vector<uint8_t>& data, std::string* err = nullptr) {
        if (!differs(data)) return false;
        if (!save_atomic(path, data, err)) return false;
        saved_ = data;
        return true;
    }
private:
    std::vector<uint8_t> saved_;
};

}  // namespace rs7000lcd
