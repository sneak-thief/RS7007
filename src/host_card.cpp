#include "rs7000sm/host_card.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>

namespace fs = std::filesystem;

namespace rs7000sm {

namespace {
std::time_t to_time_t(const fs::file_time_type& t) {
    using namespace std::chrono;
    return system_clock::to_time_t(time_point_cast<system_clock::duration>(t - fs::file_time_type::clock::now() + system_clock::now()));
}

std::string upper(std::string s) { for (auto& c : s) c = char(std::toupper(uint8_t(c))); return s; }

// Sorted children of a host directory, each paired with its 8.3 name (deterministic clash resolution).
std::vector<std::pair<fs::directory_entry, std::string>> children(const fs::path& dir) {
    std::vector<fs::directory_entry> v;
    for (auto& e : fs::directory_iterator(dir)) v.push_back(e);
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.path().filename().string() < b.path().filename().string(); });
    std::vector<std::string> taken;
    std::vector<std::pair<fs::directory_entry, std::string>> out;
    for (auto& e : v) {
        const std::string host = e.path().filename().string();
        if (host.empty() || host[0] == '.') { out.push_back({e, ""}); continue; }     // hidden files are not copied
        std::string sn = FatVolume::short_name(host, taken);
        taken.push_back(sn);
        out.push_back({e, sn});
    }
    return out;
}

bool import_dir(FatVolume& vol, const fs::path& host, const std::string& card, ImportReport* rep, std::string* err) {
    for (auto& [e, sn] : children(host)) {
        const std::string hostname = e.path().filename().string();
        const std::string cpath = card.empty() ? sn : card + "/" + sn;
        if (sn.empty()) { rep->skipped.push_back(e.path().string() + ": hidden"); continue; }
        std::error_code ec;
        const std::time_t mt = to_time_t(fs::last_write_time(e.path(), ec));
        if (upper(hostname) != sn) rep->renamed.push_back({(host / hostname).string(), cpath});
        if (e.is_directory(ec)) {
            if (!vol.mkdir(cpath, mt, err)) return false;
            ++rep->dirs;
            if (!import_dir(vol, e.path(), cpath, rep, err)) return false;
        } else if (e.is_regular_file(ec)) {
            std::ifstream f(e.path(), std::ios::binary);
            std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            if (!vol.write_file(cpath, data, mt, err)) { if (err) *err = cpath + ": " + *err; return false; }
            ++rep->files; rep->bytes += data.size();
        } else {
            rep->skipped.push_back(e.path().string() + ": not a regular file");
        }
    }
    return true;
}
}  // namespace

bool build_card(const std::string& folder, int mb, Layout layout, NandImage* out, ImportReport* rep, std::string* err) {
    Geometry g;
    if (!geometry_for_mb(mb, &g)) { if (err) *err = "unsupported card size (use 1, 2, 4, 8, 16, 32, 64 or 128)"; return false; }
    if (!fs::is_directory(folder)) { if (err) *err = "not a directory: " + folder; return false; }
    SectorImage img(g.logical_sectors());
    if (!FatVolume::format(img, layout, "NO NAME", err)) return false;
    FatVolume vol;
    if (!vol.open(img, err)) return false;
    ImportReport local;
    if (!rep) rep = &local;
    if (!import_dir(vol, folder, "", rep, err)) return false;
    rep->free_clusters = vol.free_clusters();
    rep->cluster_bytes = vol.cluster_bytes();
    *out = NandImage(g);
    SsfdcCard card(*out);
    card.build(img.data);
    return true;
}

bool build_volume(const std::string& folder, SectorImage* img, Layout layout, const std::string& label, ImportReport* rep, std::string* err) {
    if (!fs::is_directory(folder)) { if (err) *err = "not a directory: " + folder; return false; }
    if (!FatVolume::format(*img, layout, label, err)) return false;
    FatVolume vol;
    if (!vol.open(*img, err)) return false;
    ImportReport local;
    if (!rep) rep = &local;
    if (!import_dir(vol, folder, "", rep, err)) return false;
    rep->free_clusters = vol.free_clusters();
    rep->cluster_bytes = vol.cluster_bytes();
    return true;
}

bool open_volume(NandImage& card, SectorImage* img, FatVolume* vol, std::vector<std::string>* notes, std::string* err) {
    SsfdcCard c(card);
    std::vector<std::string> problems;
    const size_t n = c.mount(&problems);
    if (notes) for (auto& p : problems) notes->push_back("mount: " + p);
    if (n == 0) { if (err) *err = "no logical blocks found (blank or unformatted card)"; return false; }
    size_t fixed = 0, bad = 0;
    img->data = c.read_all(true, &fixed, &bad);
    if (notes) {
        if (fixed) notes->push_back("ECC corrected " + std::to_string(fixed) + " page half(s)");
        if (bad) notes->push_back("ECC: " + std::to_string(bad) + " uncorrectable page half(s)");
    }
    return vol->open(*img, err);
}

namespace {
bool export_dir(const FatVolume& vol, const std::string& card, const fs::path& host, const ExportOptions& opt,
                ExportReport* rep, std::string* err) {
    std::vector<FatEntry> entries;
    if (!vol.list(card, &entries, err)) return false;
    std::error_code ec;
    fs::create_directories(host, ec);
    // map 8.3 name -> existing host spelling
    std::map<std::string, std::string> existing;
    for (auto& [e, sn] : children(host)) if (!sn.empty()) existing[sn] = e.path().filename().string();
    std::vector<std::string> on_card;
    for (auto& e : entries) {
        const std::string spelling = existing.count(e.name) ? existing[e.name] : e.name;
        on_card.push_back(e.name);
        const fs::path hp = host / spelling;
        const std::string cp = card.empty() ? e.name : card + "/" + e.name;
        if (e.dir) {
            if (!fs::exists(hp)) ++rep->dirs;
            if (!export_dir(vol, cp, hp, opt, rep, err)) return false;
            continue;
        }
        std::vector<uint8_t> data;
        if (!vol.read_file(cp, &data, err)) return false;
        bool same = false;
        if (fs::is_regular_file(hp, ec) && fs::file_size(hp, ec) == data.size()) {
            std::ifstream f(hp, std::ios::binary);
            std::vector<uint8_t> cur((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            same = cur == data;
        }
        if (same) { ++rep->unchanged; continue; }
        std::ofstream f(hp, std::ios::binary | std::ios::trunc);
        if (!f) { if (err) *err = "cannot write " + hp.string(); return false; }
        f.write((const char*)data.data(), std::streamsize(data.size()));
        f.close();
        ++rep->written;
    }
    if (opt.prune) {
        for (auto& [sn, spelling] : existing) {
            if (std::find(on_card.begin(), on_card.end(), sn) != on_card.end()) continue;
            std::error_code e2;
            fs::remove_all(host / spelling, e2);
            ++rep->pruned;
        }
    }
    return true;
}
}  // namespace

bool export_volume(SectorImage& img, const std::string& folder, const ExportOptions& opt, ExportReport* rep, std::string* err) {
    FatVolume vol;
    ExportReport local;
    if (!rep) rep = &local;
    if (!vol.open(img, err)) return false;
    return export_dir(vol, "", folder, opt, rep, err);
}

bool export_card(NandImage& card, const std::string& folder, const ExportOptions& opt, ExportReport* rep, std::string* err) {
    SectorImage img;
    FatVolume vol;
    ExportReport local;
    if (!rep) rep = &local;
    if (!open_volume(card, &img, &vol, &rep->notes, err)) return false;
    return export_dir(vol, "", folder, opt, rep, err);
}

}  // namespace rs7000sm
