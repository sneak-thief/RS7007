// SCSI controller (Spc) + image-backed devices (ScsiDisk).  The register sequences below are the ones the RS7000 OS's
// driver issues (RAM 0x8C1011EC..0x8C102400, phase sequencer 0x8C117820), so a pass here means the driver's view of
// the chip holds together: selection + IDENTIFY + CDB via command 0x0A, ACK release 0x11, PIO data 0x16 / 0x14, DMA
// data 0x15 / 0x13 through the data port, status 0x1A, and the bus-free interrupt (INTS b4, cause 0x08) at the end.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "rs7000lcd/scsi.hpp"

using namespace rs7000lcd;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; auto va = (a); auto vb = (b); if (!(va == vb)) { ++g_fail; \
    std::printf("  FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, (long long)va, (long long)vb); } } while (0)

static std::string temp_image(const char* name, size_t bytes, bool pattern) {
    const char* dir = std::getenv("TMPDIR");
    std::string p = std::string(dir ? dir : "/tmp") + "/" + name;
    std::FILE* f = std::fopen(p.c_str(), "wb");
    std::vector<uint8_t> b(bytes);
    for (size_t i = 0; i < bytes; ++i) b[i] = pattern ? uint8_t((i / 512) * 7 + i) : 0;
    std::fwrite(b.data(), 1, b.size(), f);
    std::fclose(f);
    return p;
}

struct Rig {
    Spc spc;
    uint64_t now = 1000;
    bool irq1 = false;
    std::vector<uint8_t> dma_buf;                  // what a DMAC channel moved
    size_t dma_pos = 0;
    bool dma_enabled = true;
    Rig() {
        spc.insn = [this] { return now; };
        spc.irq = [this](IntSrc s, bool level) { if (s == IntSrc::IRQ1) irq1 = level; };
        spc.dreq = [this] {                         // one 16-bit unit per request, like the OS's channel 0 (TS = word)
            if (!dma_enabled) return false;
            if (dma_send_) {
                if (dma_pos + 2 > dma_buf.size()) return false;
                spc.dma_port.write(0, 2, (uint32_t(dma_buf[dma_pos]) << 8) | dma_buf[dma_pos + 1]);
            } else {
                const uint32_t v = spc.dma_port.read(0, 2);
                dma_buf.push_back(uint8_t(v >> 8)); dma_buf.push_back(uint8_t(v));
            }
            dma_pos += 2;
            return true;
        };
    }
    bool dma_send_ = false;
    uint8_t rd(uint32_t r) { return uint8_t(spc.read(r, 2)); }
    void wr(uint32_t r, uint8_t v) { spc.write(r, 2, v); }
    // run until an interrupt is pending (or give up), then do what the ISR does: read INTS (+ cause) and write it back
    uint8_t wait_irq(uint8_t* cause = nullptr) {
        for (int i = 0; i < 1000 && !irq1; ++i) { now += 100; spc.advance(); }
        const uint8_t ints = rd(0x00) & 0xDF;
        if (cause) *cause = rd(0x02);
        wr(0x02, rd(0x02));
        wr(0x00, ints);
        return ints;
    }
    void release_ack() { CHECK(rd(0x16) & 0x80); wr(0x28, 0x11); CHECK(!(rd(0x16) & 0x80)); }
    // selection + IDENTIFY + CDB, as 0x8C101D4A does it
    bool select(int id, const std::vector<uint8_t>& cdb, int lun = 0) {
        wr(0x22, 4);
        wr(0x1E, uint8_t(id));
        wr(0x26, 1);
        wr(0x28, 0x0A);
        wr(0x24, uint8_t(0xC0 | lun));
        for (int i = 0; i < 100 && (rd(0x16) & 7) != 1; ++i) { now += 1000; spc.advance(); if (irq1) return false; }
        if ((rd(0x16) & 7) != 1) return false;
        CHECK(rd(0x22) & 1);                       // the message byte has gone
        CHECK(rd(0x16) & 0x10);                    // REQ
        wr(0x26, uint8_t(cdb.size()));
        for (uint8_t b : cdb) wr(0x24, b);
        CHECK_EQ(wait_irq(), 0x80);
        release_ack();
        CHECK(rd(0x16) & 0x08);                    // BSY
        return true;
    }
    std::vector<uint8_t> pio_in(uint32_t n) {
        std::vector<uint8_t> v;
        while (n) {
            const uint8_t chunk = uint8_t(n > 255 ? 255 : n);
            wr(0x26, chunk);
            wr(0x28, 0x16);
            for (int i = 0; i < chunk; ++i) { CHECK(!(rd(0x22) & 1)); v.push_back(rd(0x24)); }
            CHECK_EQ(wait_irq(), 0x80);
            n -= chunk;
        }
        release_ack();
        return v;
    }
    void pio_out(const std::vector<uint8_t>& d) {
        wr(0x26, uint8_t(d.size()));
        wr(0x28, 0x14);
        for (uint8_t b : d) wr(0x24, b);
        CHECK_EQ(wait_irq(), 0x80);
        release_ack();
    }
    void set_dma_count(uint32_t n) { wr(0x32, uint8_t(n >> 16)); wr(0x34, uint8_t(n >> 8)); wr(0x36, uint8_t(n)); }
    // status + message, ACK release, bus free
    uint8_t finish() {
        CHECK_EQ(rd(0x16) & 7, 3);
        wr(0x28, 0x1A);
        CHECK_EQ(wait_irq(), 0x80);
        const uint8_t status = rd(0x24), msg = rd(0x24);
        CHECK_EQ(msg, 0);
        release_ack();
        uint8_t cause = 0;
        CHECK_EQ(wait_irq(&cause), 0x10);          // the target let go of the bus
        CHECK_EQ(cause, 0x08);
        CHECK_EQ(rd(0x16), 0);
        return status;
    }
};

static void test_no_target() {
    Rig r;
    r.wr(0x1E, 2); r.wr(0x26, 1); r.wr(0x28, 0x0A); r.wr(0x24, 0x80);
    CHECK(r.rd(0x00) & 0x20);                      // busy while selecting
    uint8_t cause = 0;
    CHECK_EQ(r.wait_irq(&cause), 0x10);
    CHECK_EQ(cause, 0x20);                         // selection time-out -> the driver's 0xFDAF
    CHECK_EQ(r.rd(0x00), 0);
    CHECK(!r.irq1);
    CHECK_EQ(r.spc.stats().timeouts, 1u);
}

static void test_inquiry_and_sense(const std::string& img) {
    Rig r;
    auto d = std::make_shared<ScsiDisk>();
    CHECK(d->open(img, ScsiDisk::Kind::Disk, false, nullptr));
    r.spc.attach(0, d);
    CHECK(r.select(0, {0x12, 0, 0, 0, 36, 0}));
    CHECK_EQ(r.rd(0x16) & 7, 2);                   // DATA IN
    auto inq = r.pio_in(36);
    CHECK_EQ(inq.size(), 36u);
    CHECK_EQ(inq[0], 0x00);                        // direct access
    CHECK(std::memcmp(&inq[8], "EMULATED", 8) == 0);
    CHECK_EQ(r.finish(), 0);
    // first command after power-on: unit attention, then REQUEST SENSE (allocation 14, as the OS asks)
    CHECK(r.select(0, {0x00, 0, 0, 0, 0, 0}));
    CHECK_EQ(r.finish(), 2);
    CHECK(r.select(0, {0x03, 0, 0, 0, 14, 0}));
    auto sense = r.pio_in(14);
    CHECK_EQ(sense[2], 6);
    CHECK_EQ(sense[12], 0x29);
    CHECK_EQ(r.finish(), 0);
    CHECK(r.select(0, {0x00, 0, 0, 0, 0, 0}));
    CHECK_EQ(r.finish(), 0);
    // READ CAPACITY: 2048 blocks of 512
    CHECK(r.select(0, {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0}));
    auto cap = r.pio_in(8);
    CHECK_EQ((cap[0] << 24) | (cap[1] << 16) | (cap[2] << 8) | cap[3], 2047);
    CHECK_EQ((cap[6] << 8) | cap[7], 512);
    CHECK_EQ(r.finish(), 0);
    // LUN 1 does not exist
    CHECK(r.select(0, {0x12, 0x20, 0, 0, 36, 0}, 1));
    auto inq1 = r.pio_in(36);
    CHECK_EQ(inq1[0], 0x7F);
    CHECK_EQ(r.finish(), 0);
    // out of range
    CHECK(r.select(0, {0x28, 0, 0, 0, 0x08, 0x00, 0, 0, 1, 0}));
    CHECK_EQ(r.finish(), 2);
    CHECK(r.select(0, {0x03, 0, 0, 0, 18, 0}));
    sense = r.pio_in(18);
    CHECK_EQ(sense[2], 5);
    CHECK_EQ(sense[12], 0x21);
    CHECK_EQ(r.finish(), 0);
    CHECK_EQ(r.rd(0x00), 0);
    CHECK(!r.irq1);
}

static void test_dma_read_write(const std::string& img) {
    Rig r;
    auto d = std::make_shared<ScsiDisk>();
    CHECK(d->open(img, ScsiDisk::Kind::Disk, false, nullptr));
    r.spc.attach(5, d);
    CHECK(r.select(5, {0x00, 0, 0, 0, 0, 0}));     // swallow the unit attention
    r.finish();
    // READ(10) 3 blocks at LBA 10 by DMA (the OS: count in +0x32/+0x34/+0x36, command 0x15)
    CHECK(r.select(5, {0x28, 0, 0, 0, 0, 10, 0, 0, 3, 0}));
    CHECK_EQ(r.rd(0x16) & 7, 2);
    r.set_dma_count(3 * 512);
    r.wr(0x28, 0x15);
    CHECK_EQ(r.wait_irq(), 0x80);
    r.release_ack();
    CHECK_EQ(r.dma_buf.size(), 3u * 512);
    bool same = true;
    for (size_t i = 0; i < r.dma_buf.size(); ++i) { const size_t f = 10 * 512 + i; same &= r.dma_buf[i] == uint8_t((f / 512) * 7 + f); }
    CHECK(same);
    CHECK_EQ(r.finish(), 0);
    // WRITE(10) 2 blocks at LBA 100 by DMA (0x13), the channel not ready at first: the transfer waits for it
    r.dma_buf.assign(1024, 0);
    for (size_t i = 0; i < 1024; ++i) r.dma_buf[i] = uint8_t(0xA5 ^ i);
    r.dma_pos = 0;
    r.dma_send_ = true;
    r.dma_enabled = false;
    CHECK(r.select(5, {0x2A, 0, 0, 0, 0, 100, 0, 0, 2, 0}));
    CHECK_EQ(r.rd(0x16) & 7, 0);                   // DATA OUT
    r.set_dma_count(1024);
    r.wr(0x28, 0x13);
    r.now += 10000; r.spc.advance();
    CHECK(!r.irq1);
    CHECK(r.rd(0x00) & 0x20);
    r.dma_enabled = true;
    CHECK_EQ(r.wait_irq(), 0x80);
    r.release_ack();
    CHECK_EQ(r.finish(), 0);
    r.dma_send_ = false;
    // read it back by PIO
    CHECK(r.select(5, {0x28, 0, 0, 0, 0, 100, 0, 0, 2, 0}));
    auto back = r.pio_in(1024);
    CHECK_EQ(r.finish(), 0);
    CHECK(back.size() == 1024 && std::memcmp(back.data(), r.dma_buf.data(), 1024) == 0);
    CHECK_EQ(d->bytes_written, 1024u);
    // and in the file
    std::FILE* f = std::fopen(img.c_str(), "rb");
    std::vector<uint8_t> raw(1024);
    std::fseek(f, 100 * 512, SEEK_SET);
    CHECK_EQ(std::fread(raw.data(), 1, 1024, f), 1024u);
    std::fclose(f);
    CHECK(std::memcmp(raw.data(), r.dma_buf.data(), 1024) == 0);
    // WRITE(6) by PIO, one block
    std::vector<uint8_t> blk(512, 0x3C);
    CHECK(r.select(5, {0x0A, 0, 0, 7, 1, 0}));
    r.pio_out(std::vector<uint8_t>(blk.begin(), blk.begin() + 255));
    r.pio_out(std::vector<uint8_t>(blk.begin() + 255, blk.begin() + 510));
    r.pio_out(std::vector<uint8_t>(blk.begin() + 510, blk.end()));
    CHECK_EQ(r.finish(), 0);
    CHECK(r.select(5, {0x08, 0, 0, 7, 1, 0}));
    back = r.pio_in(512);
    CHECK_EQ(r.finish(), 0);
    CHECK(back == blk);
}

static void test_read_only_and_cdrom(const std::string& img, const std::string& iso) {
    Rig r;
    auto d = std::make_shared<ScsiDisk>();
    CHECK(d->open(img, ScsiDisk::Kind::Disk, true, nullptr));
    auto cd = std::make_shared<ScsiDisk>();
    CHECK(cd->open(iso, ScsiDisk::Kind::Cdrom, false, nullptr));
    CHECK_EQ(cd->block_size(), 2048u);
    r.spc.attach(1, d);
    r.spc.attach(4, cd);
    r.spc.attach(6, d);                            // the RS7000's own ID: refused
    CHECK(r.spc.device(6) == nullptr);
    CHECK(r.select(1, {0x00, 0, 0, 0, 0, 0})); r.finish();
    CHECK(r.select(1, {0x2A, 0, 0, 0, 0, 0, 0, 0, 1, 0}));
    CHECK_EQ(r.finish(), 2);                       // write protected
    CHECK(r.select(1, {0x03, 0, 0, 0, 14, 0}));
    auto sense = r.pio_in(14);
    r.finish();
    CHECK_EQ(sense[2], 7);
    CHECK(r.select(1, {0x1A, 0, 0x3F, 0, 0xFF, 0}));   // MODE SENSE: WP bit
    auto ms = r.pio_in(255);
    r.finish();
    CHECK(ms[2] & 0x80);
    CHECK(r.select(4, {0x12, 0, 0, 0, 36, 0}));
    auto inq = r.pio_in(36);
    r.finish();
    CHECK_EQ(inq[0], 0x05);
    CHECK(inq[1] & 0x80);
    CHECK(r.select(4, {0x00, 0, 0, 0, 0, 0})); r.finish();
    CHECK(r.select(4, {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0}));
    auto cap = r.pio_in(8);
    r.finish();
    CHECK_EQ((cap[0] << 24) | (cap[1] << 16) | (cap[2] << 8) | cap[3], 15);
    CHECK_EQ((cap[6] << 8) | cap[7], 2048);
    CHECK(r.select(4, {0x43, 0, 0, 0, 0, 0, 0, 0, 20, 0}));   // READ TOC
    auto toc = r.pio_in(20);
    r.finish();
    CHECK_EQ(toc[1], 18);
    CHECK_EQ(toc[16] << 24 | toc[17] << 16 | toc[18] << 8 | toc[19], 16);   // lead-out
    CHECK(r.select(4, {0x15, 0x10, 0, 0, 12, 0}));  // MODE SELECT (the OS sends one to a CD-ROM): taken
    r.pio_out(std::vector<uint8_t>(12, 0));
    CHECK_EQ(r.finish(), 0);
}

int main() {
    const std::string img = temp_image("scsi_tests_disk.img", 2048 * 512, true);
    const std::string img2 = temp_image("scsi_tests_disk2.img", 2048 * 512, true);
    const std::string iso = temp_image("scsi_tests_cd.iso", 16 * 2048, false);
    test_no_target();
    test_inquiry_and_sense(img);
    test_dma_read_write(img2);
    test_read_only_and_cdrom(img, iso);
    std::remove(img.c_str()); std::remove(img2.c_str()); std::remove(iso.c_str());
    std::printf("scsi_tests: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
