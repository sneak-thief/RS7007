// scsidisk: build and inspect SCSI disk images (raw 512-byte sectors, FAT12/FAT16) for rs7000_boot --scsi.
//
//   scsidisk new    <folder> <out.img> [--mb 100] [--layout mbr|flat] [--label NAME]
//   scsidisk export <in.img> <folder> [--prune]
//   scsidisk ls     <in.img> [dir]
//   scsidisk info   <in.img>
//
// A disk image is just the drive's sectors, so images made by dd from a real drive, or by any PC tool, also work.
// The RS7000 needs a FAT-formatted disk (an all-zero image shows as a drive with no free space).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string>

#include "rs7000sm/host_card.hpp"
#include "rs7000lcd/portable_time.hpp"

using namespace rs7000sm;

static int usage() {
    std::fputs("usage:\n  scsidisk new <folder> <out.img> [--mb N] [--layout mbr|flat] [--label NAME]\n"
               "  scsidisk export <in.img> <folder> [--prune]\n"
               "  scsidisk ls <in.img> [dir]\n  scsidisk info <in.img>\n", stderr);
    return 2;
}

static bool load(const char* path, SectorImage* img) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { std::fprintf(stderr, "cannot open %s\n", path); return false; }
    img->data.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    img->data.resize(img->data.size() / 512 * 512);
    if (img->data.empty()) { std::fprintf(stderr, "%s: empty image\n", path); return false; }
    return true;
}

static bool save(const char* path, const SectorImage& img) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) { std::fprintf(stderr, "cannot write %s\n", path); return false; }
    f.write((const char*)img.data.data(), std::streamsize(img.data.size()));
    return bool(f);
}

static void walk(const FatVolume& v, const std::string& dir, int depth, size_t* files, uint64_t* bytes) {
    std::vector<FatEntry> es;
    std::string err;
    if (!v.list(dir, &es, &err)) { std::fprintf(stderr, "list %s: %s\n", dir.c_str(), err.c_str()); return; }
    for (auto& e : es) {
        char tm[32] = "";
        if (e.mtime) { std::tm t; gmtime_r(&e.mtime, &t); std::strftime(tm, sizeof tm, "%Y-%m-%d %H:%M", &t); }
        std::printf("%*s%-12s %10s  %s\n", depth * 2, "", e.name.c_str(), e.dir ? "<DIR>" : std::to_string(e.size).c_str(), tm);
        if (e.dir) walk(v, dir.empty() ? e.name : dir + "/" + e.name, depth + 1, files, bytes);
        else { ++*files; *bytes += e.size; }
    }
}

int main(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string cmd = argv[1];
    std::string err;
    int mb = 100;
    Layout layout = Layout::Mbr;
    std::string label = "RS7000";
    for (int i = 3; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--mb") && i + 1 < argc) mb = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--layout") && i + 1 < argc) layout = std::strcmp(argv[++i], "flat") == 0 ? Layout::Flat : Layout::Mbr;
        else if (!std::strcmp(argv[i], "--label") && i + 1 < argc) label = argv[++i];
    }
    if (cmd == "new") {
        if (argc < 4) return usage();
        if (mb < 1 || mb > 2000) { std::fprintf(stderr, "--mb must be 1..2000 (FAT16)\n"); return 1; }
        SectorImage img(size_t(mb) * 2048);
        const char* out = argv[3];
        ImportReport rep;
        if (!build_volume(argv[2], &img, layout, label, &rep, &err)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
        if (!save(out, img)) return 1;
        std::printf("%s: %d MB disk, %zu files, %zu dirs, %llu bytes; %u free clusters of %u bytes\n", out, mb, rep.files, rep.dirs,
                    (unsigned long long)rep.bytes, rep.free_clusters, rep.cluster_bytes);
        for (auto& r : rep.renamed) std::printf("  renamed: %s -> %s\n", r.first.c_str(), r.second.c_str());
        for (auto& s : rep.skipped) std::printf("  skipped: %s\n", s.c_str());
        return 0;
    }
    SectorImage img;
    if (!load(argv[2], &img)) return 1;
    if (cmd == "export" && argc >= 4) {
        ExportOptions opt;
        for (int i = 4; i < argc; ++i) if (!std::strcmp(argv[i], "--prune")) opt.prune = true;
        ExportReport rep;
        if (!export_volume(img, argv[3], opt, &rep, &err)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
        std::printf("%zu written, %zu unchanged, %zu new dirs, %zu pruned\n", rep.written, rep.unchanged, rep.dirs, rep.pruned);
        return 0;
    }
    FatVolume vol;
    if (!vol.open(img, &err)) { std::fprintf(stderr, "no FAT volume: %s\n", err.c_str()); return 1; }
    if (cmd == "info") {
        std::printf("%zu sectors (%.1f MB)  FAT%d  partition at LBA %u  %u clusters of %u bytes, %u free\n", img.sectors(),
                    img.sectors() / 2048.0, vol.is_fat16() ? 16 : 12, vol.partition_start(), vol.total_clusters(), vol.cluster_bytes(),
                    vol.free_clusters());
        return 0;
    }
    if (cmd == "ls") {
        size_t f = 0; uint64_t b = 0;
        walk(vol, argc >= 4 ? argv[3] : "", 0, &f, &b);
        std::printf("%zu files, %llu bytes\n", f, (unsigned long long)b);
        return 0;
    }
    return usage();
}
