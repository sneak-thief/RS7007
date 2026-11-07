// Physical bus as seen by an SH-3 (SH7709S) CPU core.
//
// Core-agnostic: an interpreter calls read8/16/32 and write8/16/32 with the
// *virtual* address the program used; the bus does
//   * SH-3 address-space translation (MMU off): P0/U0, P1, P2, P3 all map to
//     physical = va & 0x1FFFFFFF; P4 (0xE0000000+) goes to an optional handler;
//   * big-endian byte ordering for RAM/ROM;
//   * splitting of accesses wider than the area's bus width into consecutive
//     narrower cycles, high part first (e.g. CS5 is 16 bits wide, so a longword
//     write to the LCD becomes two halfword cycles: +0 then +2);
//   * region lookup with mirroring.
//
// On-chip peripheral registers (0xFFFFFE80 SCI, 0xA4000000 area, ...) belong
// to the CPU core, not to this bus: handle them first and fall through to the
// bus for everything else.
//
// Caches are not modelled here. A core that models the 16 KB cache must send
// accesses to device regions around it; the bus counts device accesses made
// through a cacheable window (P0/P1/P3) so that mistake is visible.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace rs7000lcd {

class BusDevice {
public:
    virtual ~BusDevice() = default;
    // `offset` is relative to the region base after mirror removal and keeps
    // its low bits (they select the byte lane).  `size` is 1, 2 or 4 and never
    // exceeds the width the device was mapped with.  Values are CPU-native
    // (an N-byte access returns/accepts the low N bytes).
    virtual uint32_t read(uint32_t offset, unsigned size) = 0;
    virtual void write(uint32_t offset, unsigned size, uint32_t value) = 0;
    // True if reading has no side effects (ROM-like), so access through a cacheable window is not a mistake.
    virtual bool cache_safe() const { return false; }
};

struct BusAccess {
    uint32_t vaddr = 0;
    uint32_t paddr = 0;
    unsigned size = 0;
    bool write = false;
    uint32_t value = 0;       // data written, or data returned by a read
    const char* region = nullptr;   // nullptr = unmapped
};

struct BusStats {
    uint64_t unmapped_reads = 0, unmapped_writes = 0;
    uint64_t rom_writes = 0;
    uint64_t unaligned = 0;               // misaligned accesses (aligned down; real HW raises an address error)
    uint64_t cached_device_accesses = 0;  // device touched through P0/P1/P3
    uint64_t p4_accesses = 0;
};

class Sh3Bus {
public:
    // base/size are physical; mirror = physical address bits that are ignored.
    // width = bus width in bytes (1, 2 or 4).
    void map_ram(const std::string& name, uint32_t base, uint32_t size, uint32_t mirror = 0, unsigned width = 4);
    void map_rom(const std::string& name, uint32_t base, uint32_t size, const std::vector<uint8_t>& image,
                 uint32_t mirror = 0, unsigned width = 4);
    void map_device(const std::string& name, uint32_t base, uint32_t size, unsigned width, BusDevice& dev,
                    uint32_t mirror = 0);
    void set_p4_handler(BusDevice* dev) { p4_ = dev; }

    // Fast path: aligned accesses to a 4 KB page that lies wholly inside one plain RAM/ROM region (and that no
    // earlier-mapped region touches) go straight to the storage through a page table filled on first use.  Device
    // regions, P4, unaligned accesses, ROM writes and runs with a logger always take access(), so the observable
    // behaviour (values, statistics, logging, first-mapped-wins) is unchanged.
    uint8_t read8(uint32_t va) {
        if (const uint8_t* p = fast_ptr(rd_, va, 1)) return *p;
        return uint8_t(access(va, 1, false, 0));
    }
    uint16_t read16(uint32_t va) {
        if (const uint8_t* p = fast_ptr(rd_, va, 2)) return uint16_t((p[0] << 8) | p[1]);
        return uint16_t(access(va, 2, false, 0));
    }
    uint32_t read32(uint32_t va) {
        if (const uint8_t* p = fast_ptr(rd_, va, 4)) return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
        return access(va, 4, false, 0);
    }
    void write8(uint32_t va, uint8_t v) {
        if (uint8_t* p = fast_ptr(wr_, va, 1)) { *p = v; return; }
        access(va, 1, true, v);
    }
    void write16(uint32_t va, uint16_t v) {
        if (uint8_t* p = fast_ptr(wr_, va, 2)) { p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); return; }
        access(va, 2, true, v);
    }
    void write32(uint32_t va, uint32_t v) {
        if (uint8_t* p = fast_ptr(wr_, va, 4)) { p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v); return; }
        access(va, 4, true, v);
    }

    // Direct view of a RAM/ROM region's storage (big-endian bytes), or nullptr.  Calling it drops the fast-path
    // page table, so resizing or reassigning the vector before the next access is safe.
    std::vector<uint8_t>* memory(const std::string& name);
    // Turn the fast path off (true) or back on; for A/B checks.  The page table is rebuilt lazily either way.
    void set_fast_path(bool on) { fast_on_ = on; invalidate_pages(); }
    void contents_replaced() { ++content_epoch_; invalidate_pages(); }   // RAM was written behind the bus (a restored state)
    // For a CPU-side fetch cache: storage of the fast-path page holding physical address `pa` (nullptr if that page
    // must go through access()), and a counter that changes whenever such pointers may have become invalid.
    const uint8_t* page_for_fetch(uint32_t va);
    uint64_t epoch() const { return epoch_; }

    // ---- support for a CPU JIT ----------------------------------------------------------------------------------
    // The fast-path page tables (physical page -> storage, nullptr = slow path or not resolved yet).  The arrays are
    // reallocated only when table_epoch() changes; entries change at any time and are re-read by generated code.
    uint8_t* const* rd_table() const { return rd_.empty() ? nullptr : rd_.data(); }
    uint8_t* const* wr_table() const { return wr_.empty() ? nullptr : wr_.data(); }
    uint64_t table_epoch() const { return table_epoch_; }
    // Bumped by anything that may have changed memory contents behind the bus's back (memory(), new mappings), so
    // a JIT drops its translations.
    uint64_t content_epoch() const { return content_epoch_; }
    bool has_logger() const { return bool(logger_); }
    // Code pages: a watched physical page takes every write through access() (its wr_table() entry stays null) and
    // reports it to code_write_hook once the write is done; the hook is expected to drop its translations of the page
    // and call unwatch_page().
    void watch_page(uint32_t page);
    void unwatch_page(uint32_t page);
    bool watched(uint32_t page) const { return page < watch_.size() && watch_[page]; }
    std::function<void(uint32_t page)> code_write_hook;
    // Read-only view of a RAM/ROM region (unlike memory(), keeps the fast path and any JIT translations).
    const std::vector<uint8_t>* memory_view(const std::string& name) const;

    static uint32_t to_physical(uint32_t va) { return va & 0x1FFFFFFFu; }
    static bool is_cacheable_window(uint32_t va) {   // P0/U0, P1, P3
        const uint32_t top = va >> 29;   // 0-3 P0/U0, 4 P1, 5 P2 (uncached), 6 P3, 7 P4
        return top <= 4 || top == 6;
    }

    const BusStats& stats() const { return stats_; }
    void set_logger(std::function<void(const BusAccess&)> f) { logger_ = std::move(f); ++epoch_; }

private:
    struct Region {
        std::string name;
        uint32_t base, size, mirror;
        unsigned width;
        bool rom = false;
        std::vector<uint8_t> mem;     // RAM/ROM storage
        BusDevice* dev = nullptr;
    };
    uint32_t access(uint32_t va, unsigned size, bool write, uint32_t value);
    Region* find(uint32_t paddr, uint32_t* offset);
    uint32_t device_access(Region& r, uint32_t off, unsigned size, bool write, uint32_t value);

    static constexpr unsigned kPageBits = 12;
    static constexpr size_t kPages = size_t(1) << (29 - kPageBits);    // 512 MB physical space in 4 KB pages
    uint8_t* fast_ptr(std::vector<uint8_t*>& tab, uint32_t va, unsigned size) {
        if ((va & (size - 1)) || va >= 0xE0000000u || logger_ || tab.empty()) return nullptr;
        const uint32_t pa = va & 0x1FFFFFFFu;
        uint8_t* base = tab[pa >> kPageBits];
        return base ? base + (pa & ((1u << kPageBits) - 1)) : nullptr;
    }
    void invalidate_pages();
    void resolve_page(uint32_t page);              // fill rd_/wr_ for one page (or mark it slow)
    std::vector<uint8_t*> rd_, wr_;                // page -> storage of the page start, nullptr = slow/unresolved
    std::vector<uint8_t> page_state_;              // 0 = unresolved, 1 = resolved
    std::vector<uint16_t> dev_page_;               // page -> 1 + index of the device region that owns all of it, 0 = none
    std::vector<uint32_t> resolved_;               // pages resolved since the last invalidation (cheap reset)
    bool fast_on_ = true;
    uint64_t epoch_ = 1, table_epoch_ = 1, content_epoch_ = 1;
    std::vector<uint8_t> watch_;                   // per physical page: 1 = code page, writes go through access()

    std::vector<Region> regions_;
    BusDevice* p4_ = nullptr;
    BusStats stats_;
    std::function<void(const BusAccess&)> logger_;
    size_t last_ = 0;
    bool overlap_ = false;                       // some regions intersect: first mapped wins, no lookup cache
    void note_region(const Region& r);
};

}  // namespace rs7000lcd
