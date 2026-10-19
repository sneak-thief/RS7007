// Bridge between a host folder and a virtual SmartMedia card.
//
//   folder  --import-->  FAT volume  -->  SSFDC physical image  (what the OS sees)
//   physical image  --mount-->  FAT volume  --export-->  folder
//
// Names are mapped to 8.3 on the way in.  On export, a card file whose 8.3 name
// matches an existing host file (by the same mapping, case-insensitive) updates
// that host file instead of creating a second spelling.
#pragma once

#include <string>
#include <vector>

#include "rs7000sm/fat.hpp"
#include "rs7000sm/ssfdc.hpp"

namespace rs7000sm {

struct ImportReport {
    size_t files = 0, dirs = 0;
    uint64_t bytes = 0;
    std::vector<std::string> skipped;                          // "path: reason"
    std::vector<std::pair<std::string, std::string>> renamed;  // host path -> 8.3 path
    uint32_t free_clusters = 0, cluster_bytes = 0;
};

struct ExportReport {
    size_t written = 0, unchanged = 0, dirs = 0, pruned = 0;
    std::vector<std::string> notes;                            // mount problems, ECC fixes, conflicts
};

struct ExportOptions {
    bool prune = false;          // delete host files/folders that no longer exist on the card
};

// Builds a physical card image of `mb` megabytes holding the contents of `folder`.
bool build_card(const std::string& folder, int mb, Layout layout, NandImage* out, ImportReport* rep, std::string* err);

// The same on a plain array of 512-byte sectors (a SCSI disk image): format it as FAT12/16 and copy `folder` in.
bool build_volume(const std::string& folder, SectorImage* img, Layout layout, const std::string& label, ImportReport* rep, std::string* err);
// Writes the files of a plain sector image's FAT volume into `folder`.
bool export_volume(SectorImage& img, const std::string& folder, const ExportOptions& opt, ExportReport* rep, std::string* err);

// Writes the files on the card (as the OS would see them) into `folder`.
bool export_card(NandImage& card, const std::string& folder, const ExportOptions& opt, ExportReport* rep, std::string* err);

// Reads the card's logical volume (mount + ECC) into `img`; opens it as FAT.
bool open_volume(NandImage& card, SectorImage* img, FatVolume* vol, std::vector<std::string>* notes, std::string* err);

}  // namespace rs7000sm
