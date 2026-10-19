// SmartMedia (SSFDC) physical card model: geometry, spare-area format, ECC,
// logical-block mapping.  Host-side, no bus involved.
//
// Layout facts used here come from the public SSFDC conventions and from what
// the RS7000 OS does (see docs/SMARTMEDIA.md); the ones that are inferences
// rather than firmware facts are marked [INF].
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rs7000sm {

struct Geometry {
    int mb = 0;                 // nominal capacity
    uint8_t maker = 0xEC;       // read-ID byte 1  [INF] (Samsung)
    uint8_t device = 0;         // read-ID byte 2
    uint32_t page = 512;        // data bytes per page: 256 or 512
    uint32_t spare = 16;        // spare bytes per page: 8 or 16
    uint32_t ppb = 32;          // pages per block
    uint32_t blocks = 1024;     // physical blocks
    uint32_t zones = 1;
    uint32_t logical_per_zone = 1000;
    int addr_cycles = 3;        // column + page address bytes (4 for >= 64 MB)

    uint32_t pages() const { return blocks * ppb; }
    uint32_t raw_page() const { return page + spare; }
    uint64_t image_bytes() const { return uint64_t(pages()) * raw_page(); }
    uint32_t logical_blocks() const { return zones * logical_per_zone; }
    uint32_t sector_pages() const { return page == 256 ? 2 : 1; }          // pages per 512-byte sector
    uint32_t sectors_per_block() const { return ppb / sector_pages(); }
    uint32_t logical_sectors() const { return logical_blocks() * sectors_per_block(); }
};

// 1, 2, 4, 8, 16, 32, 64 or 128 MB.  Returns false for other sizes.
bool geometry_for_mb(int mb, Geometry* out);
// By read-ID device byte (3.3 V parts).
bool geometry_for_id(uint8_t device, Geometry* out);
// By raw image size in bytes.
bool geometry_for_image_size(uint64_t bytes, Geometry* out);

// ---- spare area ----------------------------------------------------------
// 16-byte layout: 0-3 reserved, 4 data status, 5 block status, 6-7 block
// address, 8-10 ECC of data[256..511], 11-12 block address (copy), 13-15 ECC of
// data[0..255].  8-byte layout (256-byte pages): 0-2 ECC, 3 reserved, 4/5
// status, 6-7 block address.
constexpr int SP_DATA_STATUS = 4, SP_BLOCK_STATUS = 5, SP_ADDR1 = 6, SP_ADDR2 = 11, SP_ECC2 = 8, SP_ECC1 = 13;

uint16_t encode_block_addr(uint32_t lba);               // 0x1000 | lba<<1 | even parity bit
bool decode_block_addr(uint16_t field, uint32_t* lba);  // false if tag or parity is wrong
void make_spare(const Geometry& g, const uint8_t* page_data, int64_t lba /* -1 = none */, uint8_t* spare);

// ECC over 256 bytes (SmartMedia order): out[0] = line parity of address bits 0-3,
// out[1] = bits 4-7, out[2] = column parity | 3.  All bits stored inverted.  [INF]
void ecc256(const uint8_t* data, uint8_t out[3]);
// Returns 0 = clean, 1 = corrected single-bit error in data, 2 = error in ECC bytes, -1 = uncorrectable.
int ecc256_correct(uint8_t* data, const uint8_t stored[3], const uint8_t computed[3]);

// ---- physical image ------------------------------------------------------
class NandImage {
public:
    explicit NandImage(const Geometry& g);       // erased (all 0xFF)
    const Geometry& geometry() const { return g_; }
    uint8_t* page_raw(uint32_t page) { return &raw_[size_t(page) * g_.raw_page()]; }
    const uint8_t* page_raw(uint32_t page) const { return &raw_[size_t(page) * g_.raw_page()]; }
    uint8_t* page_data(uint32_t page) { return page_raw(page); }
    uint8_t* page_spare(uint32_t page) { return page_raw(page) + g_.page; }
    const uint8_t* page_spare(uint32_t page) const { return page_raw(page) + g_.page; }
    void erase_block(uint32_t block);
    bool load(const std::string& path, std::string* err);   // geometry must match the file size
    bool save(const std::string& path, std::string* err) const;
    std::vector<uint8_t>& bytes() { return raw_; }
    const std::vector<uint8_t>& bytes() const { return raw_; }
    static bool load_new(const std::string& path, NandImage* out, std::string* err);   // geometry from size

private:
    Geometry g_;
    std::vector<uint8_t> raw_;
};

// ---- logical view --------------------------------------------------------
// Presents the card as an array of 512-byte sectors by following the block
// addresses in the spare areas (what a real SmartMedia reader does).
class SsfdcCard {
public:
    explicit SsfdcCard(NandImage& img) : img_(img) {}

    // Writes a fresh layout: CIS block, logical blocks placed contiguously
    // after it.  Contents of `sectors` (logical_sectors() * 512 bytes) are
    // stored; spare areas get block addresses and ECC.
    void build(const std::vector<uint8_t>& sectors);
    // Scans spare areas.  Returns the number of logical blocks found; fills
    // problems with anything odd (duplicates, bad parity, ECC errors).
    size_t mount(std::vector<std::string>* problems = nullptr);
    // Reads every logical sector (unmapped blocks read as 0xFF) and applies
    // ECC correction when `correct` is set.
    std::vector<uint8_t> read_all(bool correct = true, size_t* ecc_fixed = nullptr, size_t* ecc_bad = nullptr) const;

    int64_t physical_block(uint32_t zone, uint32_t lba) const;   // -1 if unmapped

private:
    NandImage& img_;
    std::vector<int32_t> map_;       // [zone * 1000 + lba] -> physical block
};

}  // namespace rs7000sm
