#include "rs7000lcd/sh3_bus.hpp"

namespace rs7000lcd {

namespace {
inline uint32_t mask_for(unsigned size) { return size >= 4 ? 0xFFFFFFFFu : ((1u << (8 * size)) - 1); }
}

// Regions are matched first-to-last, and find() remembers the last hit.  That cache is only
// correct if no region shadows another, so track whether any two regions (bounding boxes,
// canonical address ranges) intersect and switch the cache off if they do.
void Sh3Bus::note_region(const Region& r) {
    const uint64_t lo = r.base, hi = uint64_t(r.base) + r.size - 1;
    for (const auto& o : regions_) {
        const uint64_t olo = o.base, ohi = uint64_t(o.base) + o.size - 1;
        if (lo <= ohi && olo <= hi) { overlap_ = true; break; }
    }
}

const uint8_t* Sh3Bus::page_for_fetch(uint32_t va) {
    if (va >= 0xE0000000u || logger_ || page_state_.empty()) return nullptr;
    const uint32_t page = (va & 0x1FFFFFFFu) >> kPageBits;
    if (!page_state_[page]) resolve_page(page);
    return rd_[page];
}

void Sh3Bus::invalidate_pages() {
    ++epoch_;
    const size_t want = fast_on_ ? kPages : 0;
    if (rd_.size() != want) {                       // first use or fast path switched: (re)allocate
        rd_.assign(want, nullptr);
        wr_.assign(want, nullptr);
        page_state_.assign(want, 0);
        dev_page_.assign(want, 0);
        ++table_epoch_;
    } else {                                        // only the pages filled since the last reset
        for (uint32_t p : resolved_) { rd_[p] = nullptr; wr_[p] = nullptr; page_state_[p] = 0; dev_page_[p] = 0; }
    }
    resolved_.clear();
}

// A page is eligible when the first region that matches its first byte is plain memory, the whole page maps to
// consecutive storage of that region (no mirror bits below the page size, page inside the region), and no
// earlier-mapped region could claim any byte of it (first-mapped wins).  Anything else stays on the slow path.
void Sh3Bus::resolve_page(uint32_t page) {
    page_state_[page] = 1;
    resolved_.push_back(page);
    const uint32_t pa = page << kPageBits, psize = 1u << kPageBits;
    for (size_t i = 0; i < regions_.size(); ++i) {
        Region& r = regions_[i];
        const uint32_t p = pa & ~r.mirror;
        const bool touches = (r.mirror & (psize - 1)) ? true                 // fine-grained mirror: be conservative
                           : (uint64_t(p) < uint64_t(r.base) + r.size && uint64_t(p) + psize > r.base);
        if (!touches) continue;
        if ((r.mirror & (psize - 1)) || p < r.base || uint64_t(p - r.base) + psize > r.size) return;   // slow
        if (r.dev) { dev_page_[page] = uint16_t(i + 1); return; }   // a whole page of one device: find() skips the search
        uint8_t* base = r.mem.data() + (p - r.base);
        rd_[page] = base;
        if (!r.rom && !watched(page)) wr_[page] = base;
        return;
    }
}

void Sh3Bus::map_ram(const std::string& name, uint32_t base, uint32_t size, uint32_t mirror, unsigned width) {
    Region r;
    r.name = name; r.base = base; r.size = size; r.mirror = mirror; r.width = width;
    r.mem.assign(size, 0);
    note_region(r);
    regions_.push_back(std::move(r));
    ++content_epoch_;
    invalidate_pages();
}

void Sh3Bus::map_rom(const std::string& name, uint32_t base, uint32_t size, const std::vector<uint8_t>& image,
                     uint32_t mirror, unsigned width) {
    Region r;
    r.name = name; r.base = base; r.size = size; r.mirror = mirror; r.width = width; r.rom = true;
    r.mem.assign(size, 0xFF);   // unprogrammed flash reads as 0xFF
    for (size_t i = 0; i < image.size() && i < size; ++i) r.mem[i] = image[i];
    note_region(r);
    regions_.push_back(std::move(r));
    ++content_epoch_;
    invalidate_pages();
}

void Sh3Bus::map_device(const std::string& name, uint32_t base, uint32_t size, unsigned width, BusDevice& dev,
                        uint32_t mirror) {
    Region r;
    r.name = name; r.base = base; r.size = size; r.mirror = mirror; r.width = width; r.dev = &dev;
    note_region(r);
    regions_.push_back(std::move(r));
    ++content_epoch_;
    invalidate_pages();
}

void Sh3Bus::watch_page(uint32_t page) {
    if (page >= kPages) return;
    if (watch_.size() != kPages) watch_.assign(kPages, 0);
    watch_[page] = 1;
    if (page < wr_.size()) wr_[page] = nullptr;
}

void Sh3Bus::unwatch_page(uint32_t page) {
    if (page >= watch_.size() || !watch_[page]) return;
    watch_[page] = 0;
    if (page < page_state_.size() && page_state_[page]) {   // re-resolve so the fast write pointer comes back
        page_state_[page] = 0;
        dev_page_[page] = 0;
        rd_[page] = nullptr; wr_[page] = nullptr;
    }
}

const std::vector<uint8_t>* Sh3Bus::memory_view(const std::string& name) const {
    for (auto& r : regions_)
        if (r.name == name && !r.dev) return &r.mem;
    return nullptr;
}

std::vector<uint8_t>* Sh3Bus::memory(const std::string& name) {
    ++content_epoch_;
    invalidate_pages();
    for (auto& r : regions_)
        if (r.name == name && !r.dev) return &r.mem;
    return nullptr;
}

Sh3Bus::Region* Sh3Bus::find(uint32_t paddr, uint32_t* offset) {
    auto hit = [&](Region& r) {
        const uint32_t p = paddr & ~r.mirror;
        if (p >= r.base && p - r.base < r.size) { *offset = p - r.base; return true; }
        return false;
    };
    if (!page_state_.empty()) {                     // a page that belongs wholly to one device (resolve_page)
        const uint32_t pg = paddr >> kPageBits;
        if (!page_state_[pg]) resolve_page(pg);
        if (const uint16_t i = dev_page_[pg]) {
            Region& r = regions_[i - 1];
            *offset = (paddr & ~r.mirror) - r.base;
            return &r;
        }
    }
    if (!overlap_ && last_ < regions_.size() && hit(regions_[last_])) return &regions_[last_];
    for (size_t i = 0; i < regions_.size(); ++i)
        if (hit(regions_[i])) { last_ = i; return &regions_[i]; }
    return nullptr;
}

uint32_t Sh3Bus::device_access(Region& r, uint32_t off, unsigned size, bool write, uint32_t value) {
    if (size <= r.width) {
        if (write) { r.dev->write(off, size, value & mask_for(size)); return 0; }
        return r.dev->read(off, size) & mask_for(size);
    }
    // Wider than the bus: consecutive cycles, most significant part first (big-endian).
    const unsigned n = size / r.width;
    uint32_t result = 0;
    for (unsigned i = 0; i < n; ++i) {
        const unsigned shift = 8 * r.width * (n - 1 - i);
        const uint32_t o = off + i * r.width;
        if (write) r.dev->write(o, r.width, (value >> shift) & mask_for(r.width));
        else result |= (r.dev->read(o, r.width) & mask_for(r.width)) << shift;
    }
    return result;
}

uint32_t Sh3Bus::access(uint32_t va, unsigned size, bool write, uint32_t value) {
    if (va & (size - 1)) { ++stats_.unaligned; va &= ~(size - 1); }
    BusAccess log;
    log.vaddr = va; log.size = size; log.write = write; log.value = value & mask_for(size);

    uint32_t result = 0;
    if (va >= 0xE0000000u) {                       // P4: control space
        ++stats_.p4_accesses;
        log.paddr = va;
        if (p4_) {
            if (write) p4_->write(va, size, log.value); else result = p4_->read(va, size) & mask_for(size);
            log.region = "P4";
        } else {
            result = mask_for(size);
            (write ? stats_.unmapped_writes : stats_.unmapped_reads)++;
        }
    } else {
        const uint32_t pa = to_physical(va);
        log.paddr = pa;
        if (!page_state_.empty() && !page_state_[pa >> kPageBits]) {
            resolve_page(pa >> kPageBits);
            if (!logger_ && !(va & (size - 1))) {      // now eligible? take the fast path from here on
                if (!write && rd_[pa >> kPageBits]) return size == 1 ? read8(va) : size == 2 ? read16(va) : read32(va);
                if (write && wr_[pa >> kPageBits]) {
                    if (size == 1) write8(va, uint8_t(value)); else if (size == 2) write16(va, uint16_t(value)); else write32(va, value);
                    return 0;
                }
            }
        }
        uint32_t off = 0;
        Region* r = find(pa, &off);
        if (!r) {
            result = mask_for(size);
            (write ? stats_.unmapped_writes : stats_.unmapped_reads)++;
        } else {
            log.region = r->name.c_str();
            if (r->dev) {
                if (is_cacheable_window(va) && !r->dev->cache_safe()) ++stats_.cached_device_accesses;
                result = device_access(*r, off, size, write, value);
            } else if (write) {
                if (r->rom) ++stats_.rom_writes;
                else {
                    for (unsigned i = 0; i < size; ++i)
                        r->mem[off + i] = uint8_t(value >> (8 * (size - 1 - i)));   // big-endian
                    if (!watch_.empty() && watch_[pa >> kPageBits] && code_write_hook) code_write_hook(pa >> kPageBits);
                }
            } else {
                for (unsigned i = 0; i < size; ++i) result = (result << 8) | r->mem[off + i];
            }
        }
    }
    if (!write) log.value = result;
    if (logger_) logger_(log);
    return result;
}

}  // namespace rs7000lcd
