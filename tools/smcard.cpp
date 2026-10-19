// smcard: build and inspect virtual SmartMedia cards.
//
//   smcard new    <folder> <out.smc> [--mb 16] [--layout mbr|flat]
//   smcard export <in.smc> <folder> [--prune]
//   smcard ls     <in.smc> [dir]
//   smcard info   <in.smc>
//   smcard check  <in.smc>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

#include "rs7000sm/host_card.hpp"
#include "rs7000lcd/portable_time.hpp"

using namespace rs7000sm;

static int usage() {
    std::fputs("usage:\n  smcard new <folder> <out.smc> [--mb N] [--layout mbr|flat]\n  smcard export <in.smc> <folder> [--prune]\n"
               "  smcard ls <in.smc> [dir]\n  smcard info <in.smc>\n  smcard check <in.smc>\n", stderr);
    return 2;
}

static bool load(const char* path, NandImage* img) {
    std::string err;
    if (!NandImage::load_new(path, img, &err)) { std::fprintf(stderr, "%s\n", err.c_str()); return false; }
    return true;
}

static void walk(const FatVolume& v, const std::string& dir, int depth, size_t* files, uint64_t* bytes, bool print, bool* ok) {
    std::vector<FatEntry> es;
    std::string err;
    if (!v.list(dir, &es, &err)) { std::fprintf(stderr, "list %s: %s\n", dir.c_str(), err.c_str()); *ok = false; return; }
    for (auto& e : es) {
        const std::string p = dir.empty() ? e.name : dir + "/" + e.name;
        if (print) {
            char tm[32] = "";
            if (e.mtime) { std::tm t; gmtime_r(&e.mtime, &t); std::strftime(tm, sizeof tm, "%Y-%m-%d %H:%M", &t); }
            std::printf("%*s%-12s %10s  %s\n", depth * 2, "", e.name.c_str(), e.dir ? "<DIR>" : std::to_string(e.size).c_str(), tm);
        }
        if (e.dir) walk(v, p, depth + 1, files, bytes, print, ok);
        else {
            ++*files; *bytes += e.size;
            std::vector<uint8_t> d;
            if (!v.read_file(p, &d, &err)) { std::fprintf(stderr, "read %s: %s\n", p.c_str(), err.c_str()); *ok = false; }
        }
    }
}

int main(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string cmd = argv[1];
    std::string err;
    if (cmd == "new" && argc >= 4) {
        int mb = 16;
        Layout layout = Layout::Mbr;
        for (int i = 4; i < argc; ++i) {
            if (!std::strcmp(argv[i], "--mb") && i + 1 < argc) mb = std::atoi(argv[++i]);
            else if (!std::strcmp(argv[i], "--layout") && i + 1 < argc) layout = std::strcmp(argv[++i], "flat") == 0 ? Layout::Flat : Layout::Mbr;
        }
        NandImage img{Geometry{}};
        ImportReport rep;
        if (!build_card(argv[2], mb, layout, &img, &rep, &err)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
        if (!img.save(argv[3], &err)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
        std::printf("%s: %d MB card, %zu files, %zu dirs, %llu bytes; %u free clusters of %u bytes\n", argv[3], mb, rep.files, rep.dirs,
                    (unsigned long long)rep.bytes, rep.free_clusters, rep.cluster_bytes);
        for (auto& r : rep.renamed) std::printf("  renamed: %s -> %s\n", r.first.c_str(), r.second.c_str());
        for (auto& s : rep.skipped) std::printf("  skipped: %s\n", s.c_str());
        return 0;
    }
    NandImage img{Geometry{}};
    if (!load(argv[2], &img)) return 1;
    if (cmd == "export" && argc >= 4) {
        ExportOptions opt;
        for (int i = 4; i < argc; ++i) if (!std::strcmp(argv[i], "--prune")) opt.prune = true;
        ExportReport rep;
        if (!export_card(img, argv[3], opt, &rep, &err)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
        std::printf("%zu written, %zu unchanged, %zu new dirs, %zu pruned\n", rep.written, rep.unchanged, rep.dirs, rep.pruned);
        for (auto& n : rep.notes) std::printf("  note: %s\n", n.c_str());
        return 0;
    }
    SectorImage sec;
    FatVolume vol;
    std::vector<std::string> notes;
    if (cmd == "info") {
        const Geometry& g = img.geometry();
        std::printf("%d MB  ID %02X %02X  page %u+%u  %u pages/block  %u blocks  %u zone(s)  %u logical blocks  %d address cycles\n", g.mb, g.maker,
                    g.device, g.page, g.spare, g.ppb, g.blocks, g.zones, g.logical_blocks(), g.addr_cycles);
    }
    if (!open_volume(img, &sec, &vol, &notes, &err)) {
        std::fprintf(stderr, "no readable volume: %s\n", err.c_str());
        for (auto& n : notes) std::fprintf(stderr, "  %s\n", n.c_str());
        return cmd == "info" ? 0 : 1;
    }
    if (cmd == "info") {
        std::printf("FAT%d  partition at LBA %u  %u clusters of %u bytes, %u free\n", vol.is_fat16() ? 16 : 12, vol.partition_start(),
                    vol.total_clusters(), vol.cluster_bytes(), vol.free_clusters());
        for (auto& n : notes) std::printf("  note: %s\n", n.c_str());
        return 0;
    }
    if (cmd == "ls") {
        size_t f = 0; uint64_t b = 0; bool ok = true;
        walk(vol, argc >= 4 ? argv[3] : "", 0, &f, &b, true, &ok);
        std::printf("%zu files, %llu bytes\n", f, (unsigned long long)b);
        return ok ? 0 : 1;
    }
    if (cmd == "check") {
        size_t f = 0; uint64_t b = 0; bool ok = true;
        walk(vol, "", 0, &f, &b, false, &ok);
        for (auto& n : notes) std::printf("note: %s\n", n.c_str());
        std::printf("%s: %zu files, %llu bytes, all readable=%s\n", argv[2], f, (unsigned long long)b, ok ? "yes" : "NO");
        return ok ? 0 : 1;
    }
    return usage();
}
