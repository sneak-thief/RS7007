#include "rs7000sm/ssfdc.hpp"

#include <cstdio>
#include <cstring>

namespace rs7000sm {

namespace {
struct Row { int mb; uint8_t id; uint32_t page, spare, ppb, blocks, logical; };
// Linux nand_ids / SSFDC conventions for 3.3 V SmartMedia.  [INF]
const Row kRows[] = {
    {1,   0xE8, 256, 8,  16, 256,  250},
    {2,   0xEA, 256, 8,  16, 512,  500},
    {4,   0xE5, 512, 16, 16, 512,  500},
    {8,   0xE6, 512, 16, 16, 1024, 1000},
    {16,  0x73, 512, 16, 32, 1024, 1000},
    {32,  0x75, 512, 16, 32, 2048, 1000},
    {64,  0x76, 512, 16, 32, 4096, 1000},
    {128, 0x79, 512, 16, 32, 8192, 1000},
};

void fill(const Row& r, Geometry* g) {
    g->mb = r.mb; g->device = r.id; g->maker = 0xEC;
    g->page = r.page; g->spare = r.spare; g->ppb = r.ppb; g->blocks = r.blocks;
    g->zones = (r.blocks + 1023) / 1024;
    g->logical_per_zone = r.logical;
    g->addr_cycles = (g->pages() > 65536) ? 4 : 3;
}

inline int parity8(uint8_t v) { v ^= v >> 4; v ^= v >> 2; v ^= v >> 1; return v & 1; }
inline int parity16(uint16_t v) { return parity8(uint8_t(v ^ (v >> 8))); }
}  // namespace

bool geometry_for_mb(int mb, Geometry* out) {
    for (auto& r : kRows) if (r.mb == mb) { fill(r, out); return true; }
    return false;
}
bool geometry_for_id(uint8_t id, Geometry* out) {
    for (auto& r : kRows) if (r.id == id) { fill(r, out); return true; }
    return false;
}
bool geometry_for_image_size(uint64_t bytes, Geometry* out) {
    for (auto& r : kRows) {
        Geometry g; fill(r, &g);
        if (g.image_bytes() == bytes) { *out = g; return true; }
    }
    return false;
}

uint16_t encode_block_addr(uint32_t lba) {
    uint16_t v = uint16_t(0x1000 | (lba << 1));
    if (parity16(v)) v |= 1;     // total parity of the 16-bit field is even
    return v;
}

bool decode_block_addr(uint16_t f, uint32_t* lba) {
    if ((f & 0xF000) != 0x1000) return false;
    if (parity16(f)) return false;
    *lba = (f & 0x0FFF) >> 1;
    return true;
}

// ---- ECC -----------------------------------------------------------------

void ecc256(const uint8_t* d, uint8_t out[3]) {
    int rp_even[8] = {}, rp_odd[8] = {};      // line parity by address bit
    uint8_t par = 0;                          // xor of all bytes -> column parity
    for (int i = 0; i < 256; ++i) {
        const int p = parity8(d[i]);
        par ^= d[i];
        if (p)
            for (int k = 0; k < 8; ++k) ((i >> k) & 1 ? rp_odd[k] : rp_even[k]) ^= 1;
    }
    auto bit = [](int parity) { return uint8_t(parity ? 0 : 1); };    // stored inverted
    uint8_t e0 = 0, e1 = 0, e2 = 0;
    for (int k = 0; k < 4; ++k) {
        e0 |= uint8_t(bit(rp_even[k]) << (2 * k)) | uint8_t(bit(rp_odd[k]) << (2 * k + 1));
        e1 |= uint8_t(bit(rp_even[k + 4]) << (2 * k)) | uint8_t(bit(rp_odd[k + 4]) << (2 * k + 1));
    }
    e2 |= uint8_t(bit(parity8(par & 0xF0)) << 7);
    e2 |= uint8_t(bit(parity8(par & 0x0F)) << 6);
    e2 |= uint8_t(bit(parity8(par & 0xCC)) << 5);
    e2 |= uint8_t(bit(parity8(par & 0x33)) << 4);
    e2 |= uint8_t(bit(parity8(par & 0xAA)) << 3);
    e2 |= uint8_t(bit(parity8(par & 0x55)) << 2);
    e2 |= 0x03;
    out[0] = e0; out[1] = e1; out[2] = e2;
}

int ecc256_correct(uint8_t* data, const uint8_t stored[3], const uint8_t computed[3]) {
    const uint8_t s0 = stored[0] ^ computed[0], s1 = stored[1] ^ computed[1], s2 = (stored[2] ^ computed[2]) & 0xFC;
    if (!s0 && !s1 && !s2) return 0;
    // single data-bit error: every (even,odd) pair differs in exactly one bit
    auto pair_ok = [](unsigned v, int k) { return ((v >> (2 * k)) & 1) != ((v >> (2 * k + 1)) & 1); };
    bool ok = true;
    unsigned addr = 0;
    for (int k = 0; k < 4 && ok; ++k) { ok = pair_ok(s0, k); if (ok && ((s0 >> (2 * k + 1)) & 1)) addr |= 1u << k; }
    for (int k = 0; k < 4 && ok; ++k) { ok = pair_ok(s1, k); if (ok && ((s1 >> (2 * k + 1)) & 1)) addr |= 1u << (k + 4); }
    // column bits: (hi,lo) pairs at s2 bits 7/6, 5/4, 3/2
    unsigned col = 0;
    for (int k = 0; k < 3 && ok; ++k) {
        const int hi = (s2 >> (7 - 2 * k)) & 1, lo = (s2 >> (6 - 2 * k)) & 1;
        ok = hi != lo;
        if (ok && hi) col |= 4u >> k;       // 0xF0/0x0F -> bit2, 0xCC/0x33 -> bit1, 0xAA/0x55 -> bit0
    }
    if (ok) { data[addr] ^= uint8_t(1u << col); return 1; }
    // exactly one syndrome bit set: the error is in the ECC bytes themselves
    int n = 0;
    for (int v : {int(s0), int(s1), int(s2)}) for (int b = 0; b < 8; ++b) n += (v >> b) & 1;
    return n == 1 ? 2 : -1;
}

void make_spare(const Geometry& g, const uint8_t* data, int64_t lba, uint8_t* sp) {
    std::memset(sp, 0xFF, g.spare);
    const int e1 = g.spare == 16 ? SP_ECC1 : 0;
    const int e2 = g.spare == 16 ? SP_ECC2 : 0;
    if (g.page == 512) {
        ecc256(data, &sp[e1]);
        ecc256(data + 256, &sp[e2]);
    } else {
        ecc256(data, &sp[0]);
    }
    if (lba >= 0) {
        const uint16_t f = encode_block_addr(uint32_t(lba));
        sp[SP_ADDR1] = uint8_t(f >> 8); sp[SP_ADDR1 + 1] = uint8_t(f);
        if (g.spare == 16) { sp[SP_ADDR2] = uint8_t(f >> 8); sp[SP_ADDR2 + 1] = uint8_t(f); }
    }
}

// ---- image ---------------------------------------------------------------

NandImage::NandImage(const Geometry& g) : g_(g), raw_(size_t(g.image_bytes()), 0xFF) {}

void NandImage::erase_block(uint32_t b) {
    std::memset(page_raw(b * g_.ppb), 0xFF, size_t(g_.ppb) * g_.raw_page());
}

bool NandImage::save(const std::string& path, std::string* err) const {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { if (err) *err = "cannot write " + path; return false; }
    const bool ok = std::fwrite(raw_.data(), 1, raw_.size(), f) == raw_.size();
    std::fclose(f);
    if (!ok && err) *err = "short write to " + path;
    return ok;
}

bool NandImage::load(const std::string& path, std::string* err) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { if (err) *err = "cannot open " + path; return false; }
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (uint64_t(n) != g_.image_bytes()) { std::fclose(f); if (err) *err = "image size does not match geometry"; return false; }
    const bool ok = std::fread(raw_.data(), 1, raw_.size(), f) == raw_.size();
    std::fclose(f);
    if (!ok && err) *err = "short read from " + path;
    return ok;
}

bool NandImage::load_new(const std::string& path, NandImage* out, std::string* err) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { if (err) *err = "cannot open " + path; return false; }
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fclose(f);
    Geometry g;
    if (!geometry_for_image_size(uint64_t(n), &g)) { if (err) *err = "unrecognised image size (not a SmartMedia raw dump)"; return false; }
    *out = NandImage(g);
    return out->load(path, err);
}

// ---- logical view --------------------------------------------------------

namespace {
// The SSFDC card information structure of page 0 (the usual 0x80-byte one: CISTPL_DEVICE, CISTPL_JEDEC_C 0xDF 0x01,
// CISTPL_MANFID, CISTPL_FUNCID, two CISTPL_FUNCE, CISTPL_CONFIG, CISTPL_CFTABLE_ENTRYs, CISTPL_VERS_1 ...).  The RS7000 OS
// compares the first ten bytes with its own copy (flash 0x3942DC, in the check at 0x13FA8C) and refuses the card otherwise
// ("Card/Disk Not Ready"/"Bad Card"); the rest follows the common layout [INF] and is not read by the OS as far as seen.
const uint8_t kCis[] = {
    0x01, 0x03, 0xD9, 0x01, 0xFF, 0x18, 0x02, 0xDF, 0x01, 0x20, 0x04, 0x00, 0x00, 0x00, 0x00, 0x21, 0x02, 0x04, 0x01,
    0x22, 0x02, 0x01, 0x01, 0x22, 0x03, 0x02, 0x04, 0x07, 0x1A, 0x05, 0x01, 0x03, 0x00, 0x02, 0x0F, 0x1B, 0x08, 0xC0,
    0xC0, 0xA1, 0x01, 0x55, 0x08, 0x00, 0x20, 0x1B, 0x0A, 0xC1, 0x41, 0x99, 0x01, 0x55, 0x64, 0xF0, 0xFF, 0xFF, 0x20,
    0x1B, 0x0C, 0x82, 0x41, 0x18, 0xEA, 0x61, 0xF0, 0x01, 0x07, 0xF6, 0x03, 0x01, 0xEE, 0x1B, 0x0C, 0x83, 0x41, 0x18,
    0xEA, 0x61, 0xF0, 0x01, 0x07, 0xF6, 0x03, 0x01, 0xEE, 0x15, 0x14, 0x05, 0x00, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
    0x00, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x00, 0x00, 0x2E};
}

void SsfdcCard::build(const std::vector<uint8_t>& sectors) {
    const Geometry& g = img_.geometry();
    img_ = NandImage(g);
    // block 0: CIS (no block address)
    std::memcpy(img_.page_data(0), kCis, std::min(sizeof kCis, size_t(g.page)));
    {
        std::vector<uint8_t> tmp(img_.page_data(0), img_.page_data(0) + g.page);
        make_spare(g, tmp.data(), -1, img_.page_spare(0));
        // The OS's CIS search (flash 0x134044, test at 0x140432) accepts a block as the CIS block only when one of its two
        // block-address fields (bytes 6-7, 11-12) is 0x0000; with 0xFFFF in both it rejects every block.  Not a valid
        // logical address (the tag bits are missing), so the host-side mount still skips it.
        std::memset(img_.page_spare(0) + SP_ADDR1, 0x00, 2);
        if (g.spare == 16) std::memset(img_.page_spare(0) + SP_ADDR2, 0x00, 2);
    }
    const uint32_t spb = g.sectors_per_block();
    const uint32_t sp = g.sector_pages();
    for (uint32_t z = 0; z < g.zones; ++z)
        for (uint32_t l = 0; l < g.logical_per_zone; ++l) {
            const uint32_t phys = z * 1024 + (z == 0 ? 1 : 0) + l;
            if (phys >= g.blocks) continue;
            const uint32_t lb = z * g.logical_per_zone + l;
            for (uint32_t s = 0; s < spb; ++s) {
                const size_t off = (size_t(lb) * spb + s) * 512;
                if (off + 512 > sectors.size()) continue;
                for (uint32_t k = 0; k < sp; ++k) {
                    const uint32_t page = phys * g.ppb + s * sp + k;
                    std::memcpy(img_.page_data(page), &sectors[off + k * g.page], g.page);
                    make_spare(g, img_.page_data(page), l, img_.page_spare(page));
                }
            }
        }
    map_.clear();
}

size_t SsfdcCard::mount(std::vector<std::string>* problems) {
    const Geometry& g = img_.geometry();
    map_.assign(size_t(g.zones) * g.logical_per_zone, -1);
    size_t found = 0;
    char buf[96];
    for (uint32_t b = 0; b < g.blocks; ++b) {
        const uint8_t* sp = img_.page_spare(b * g.ppb);
        if (sp[SP_BLOCK_STATUS] != 0xFF) { if (problems) { std::snprintf(buf, sizeof buf, "block %u marked bad", b); problems->push_back(buf); } continue; }
        uint32_t lba = 0;
        uint16_t f1 = uint16_t(sp[SP_ADDR1] << 8 | sp[SP_ADDR1 + 1]);
        bool ok = decode_block_addr(f1, &lba);
        if (!ok && g.spare == 16) ok = decode_block_addr(uint16_t(sp[SP_ADDR2] << 8 | sp[SP_ADDR2 + 1]), &lba);
        if (!ok) continue;                       // CIS / free / unrecognised
        const uint32_t zone = b / 1024;
        if (zone >= g.zones || lba >= g.logical_per_zone) { if (problems) { std::snprintf(buf, sizeof buf, "block %u: lba %u out of range", b, lba); problems->push_back(buf); } continue; }
        int32_t& slot = map_[size_t(zone) * g.logical_per_zone + lba];
        if (slot >= 0 && problems) { std::snprintf(buf, sizeof buf, "zone %u lba %u mapped twice (blocks %d and %u)", zone, lba, slot, b); problems->push_back(buf); }
        if (slot < 0) ++found;
        slot = int32_t(b);
    }
    return found;
}

int64_t SsfdcCard::physical_block(uint32_t zone, uint32_t lba) const {
    const Geometry& g = img_.geometry();
    const size_t i = size_t(zone) * g.logical_per_zone + lba;
    return i < map_.size() ? map_[i] : -1;
}

std::vector<uint8_t> SsfdcCard::read_all(bool correct, size_t* fixed, size_t* bad) const {
    const Geometry& g = img_.geometry();
    std::vector<uint8_t> out(size_t(g.logical_sectors()) * 512, 0xFF);
    const uint32_t spb = g.sectors_per_block(), sp = g.sector_pages();
    size_t nfix = 0, nbad = 0;
    for (uint32_t lb = 0; lb < g.logical_blocks(); ++lb) {
        const uint32_t zone = lb / g.logical_per_zone, l = lb % g.logical_per_zone;
        const int64_t phys = physical_block(zone, l);
        if (phys < 0) continue;
        for (uint32_t s = 0; s < spb; ++s)
            for (uint32_t k = 0; k < sp; ++k) {
                const uint32_t page = uint32_t(phys) * g.ppb + s * sp + k;
                uint8_t* dst = &out[(size_t(lb) * spb + s) * 512 + k * g.page];
                std::memcpy(dst, img_.page_data(page), g.page);
                if (!correct) continue;
                const uint8_t* spare = img_.page_spare(page);
                for (uint32_t h = 0; h < g.page / 256; ++h) {
                    const uint8_t* stored = g.spare == 16 ? &spare[h == 0 ? SP_ECC1 : SP_ECC2] : &spare[0];
                    uint8_t calc[3];
                    ecc256(dst + h * 256, calc);
                    const int r = ecc256_correct(dst + h * 256, stored, calc);
                    if (r == 1) ++nfix; else if (r < 0) ++nbad;
                }
            }
    }
    if (fixed) *fixed = nfix;
    if (bad) *bad = nbad;
    return out;
}

}  // namespace rs7000sm
