#include "rs7000lcd/scsi.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstring>

namespace rs7000lcd {

// ================================================================================================ ScsiDisk
ScsiDisk::~ScsiDisk() { if (f_) std::fclose(f_); }

bool ScsiDisk::open(const std::string& path, Kind kind, bool read_only, std::string* err) {
    if (f_) { std::fclose(f_); f_ = nullptr; }
    kind_ = kind;
    ro_ = read_only || kind == Kind::Cdrom;
    bsize_ = kind == Kind::Cdrom ? 2048 : 512;
    f_ = std::fopen(path.c_str(), ro_ ? "rb" : "r+b");
    if (!f_) { if (err) *err = "cannot open " + path + (ro_ ? "" : " for reading and writing"); return false; }
    std::fseek(f_, 0, SEEK_END);
    const long long size = std::ftell(f_);
    if (size < (long long)bsize_) { if (err) *err = path + ": image is smaller than one block"; std::fclose(f_); f_ = nullptr; return false; }
    blocks_ = uint64_t(size) / bsize_;
    path_ = path;
    if (product.empty()) product = kind == Kind::Cdrom ? "CD-ROM" : kind == Kind::Removable ? "REMOVABLE DISK" : "HARD DISK";
    unit_attention_ = true;
    return true;
}

std::string ScsiDisk::describe() const {
    char b[512];
    std::snprintf(b, sizeof b, "%s %s, %llu blocks of %u bytes (%.1f MB)%s",
                  kind_ == Kind::Cdrom ? "CD-ROM" : kind_ == Kind::Removable ? "removable disk" : "disk", path_.c_str(),
                  (unsigned long long)blocks_, bsize_, double(blocks_) * bsize_ / 1048576.0, ro_ && kind_ != Kind::Cdrom ? ", read-only" : "");
    return b;
}

ScsiDevice::Result ScsiDisk::check(uint8_t key, uint8_t asc, uint8_t ascq) {
    set_sense(key, asc, ascq);
    Result r;
    r.status = 2;
    return r;
}

bool ScsiDisk::rw(bool write, uint64_t lba, uint32_t n, uint8_t* buf) {
    if (!f_ || lba + n > blocks_) return false;
    if (std::fseek(f_, long(lba * bsize_), SEEK_SET) != 0) return false;
    const size_t bytes = size_t(n) * bsize_;
    if (write) { if (std::fwrite(buf, 1, bytes, f_) != bytes) return false; std::fflush(f_); bytes_written += bytes; }
    else { if (std::fread(buf, 1, bytes, f_) != bytes) return false; bytes_read += bytes; }
    return true;
}

static void put_be(std::vector<uint8_t>& v, size_t at, uint64_t x, int n) { for (int i = 0; i < n; ++i) v[at + i] = uint8_t(x >> (8 * (n - 1 - i))); }

ScsiDevice::Result ScsiDisk::command(int lun, const uint8_t* c, int len) {
    ++commands;
    const uint8_t op = c[0];
    if (log > 0) {
        --log;
        std::printf("  scsi disk: lun %d CDB", lun);
        for (int i = 0; i < len; ++i) std::printf(" %02X", c[i]);
        std::printf("\n");
    }
    Result r;
    // allocation-length commands return exactly the requested length (zero-padded), as a target that stays in
    // DATA IN for the whole transfer would; the OS's driver programs the transfer from the allocation length
    auto alloc = [&](std::vector<uint8_t> data, uint32_t n) { data.resize(n); r.data_in = std::move(data); return r; };
    if (lun != 0) {
        if (op == 0x12) {                                   // INQUIRY on a LUN that does not exist: qualifier 3
            std::vector<uint8_t> d(36, 0);
            d[0] = 0x7F;
            return alloc(d, c[4]);
        }
        if (op == 0x03) { std::vector<uint8_t> d(18, 0); d[0] = 0x70; d[2] = 5; d[7] = 10; d[12] = 0x25; return alloc(d, c[4]); }
        return check(5, 0x25);                              // LOGICAL UNIT NOT SUPPORTED
    }
    if (op == 0x03) {                                       // REQUEST SENSE
        std::vector<uint8_t> d(18, 0);
        d[0] = 0x70; d[2] = sense_key_; d[7] = 10; d[12] = asc_; d[13] = ascq_;
        set_sense(0, 0);
        return alloc(d, c[4]);
    }
    if (op == 0x12) {                                       // INQUIRY
        std::vector<uint8_t> d(36, ' ');
        d[0] = kind_ == Kind::Cdrom ? 0x05 : 0x00;
        d[1] = kind_ == Kind::Disk ? 0x00 : 0x80;           // RMB
        d[2] = 0x02; d[3] = 0x02; d[4] = 31; d[5] = d[6] = d[7] = 0;
        auto put = [&](size_t at, const std::string& s, size_t n) { for (size_t i = 0; i < n; ++i) d[at + i] = i < s.size() ? uint8_t(s[i]) : ' '; };
        put(8, vendor, 8); put(16, product, 16); put(32, revision, 4);
        if (c[1] & 1) return check(5, 0x24);                // EVPD not supported
        return alloc(d, c[4]);
    }
    if (unit_attention_) { unit_attention_ = false; return check(6, 0x29); }   // POWER ON, RESET OR BUS DEVICE RESET OCCURRED
    switch (op) {
    case 0x00: return r;                                    // TEST UNIT READY
    case 0x01: return r;                                    // REZERO UNIT
    case 0x04: return r;                                    // FORMAT UNIT (the image is already "formatted")
    case 0x0B: case 0x2B: return r;                         // SEEK
    case 0x1B: case 0x1E: case 0x35: case 0x2F: case 0x1D: return r;   // START STOP, PREVENT ALLOW, SYNC CACHE, VERIFY, SEND DIAGNOSTIC
    case 0x25: {                                            // READ CAPACITY
        std::vector<uint8_t> d(8, 0);
        put_be(d, 0, std::min<uint64_t>(blocks_ - 1, 0xFFFFFFFFu), 4);
        put_be(d, 4, bsize_, 4);
        r.data_in = d;
        return r;
    }
    case 0x1A: case 0x5A: {                                 // MODE SENSE (6) / (10)
        const bool ten = op == 0x5A;
        const uint8_t page = c[2] & 0x3F;
        const bool dbd = c[1] & 8;
        std::vector<uint8_t> d(ten ? 8 : 4, 0);
        if (ro_) d[ten ? 3 : 2] = 0x80;                     // WP
        if (!dbd) {
            d[ten ? 7 : 3] = 8;
            std::vector<uint8_t> bd(8, 0);
            put_be(bd, 0, std::min<uint64_t>(blocks_, 0xFFFFFF), 4);
            bd[0] = 0;
            put_be(bd, 5, bsize_, 3);
            d.insert(d.end(), bd.begin(), bd.end());
        }
        auto add_page = [&](uint8_t p) {
            std::vector<uint8_t> pg;
            if (p == 0x01) pg = {0x01, 0x0A, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};                        // error recovery
            else if (p == 0x03) { pg.assign(24, 0); pg[0] = 0x03; pg[1] = 0x16; put_be(pg, 10, 63, 2); put_be(pg, 12, bsize_, 2); }   // format
            else if (p == 0x04) {                                                                    // rigid disk geometry
                pg.assign(24, 0); pg[0] = 0x04; pg[1] = 0x16;
                const uint64_t cyl = std::max<uint64_t>(1, blocks_ / (16 * 63));
                put_be(pg, 2, cyl, 3); pg[5] = 16; put_be(pg, 20, 5400, 2);
            } else if (p == 0x08) pg = {0x08, 0x0A, 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF};  // caching
            d.insert(d.end(), pg.begin(), pg.end());
        };
        if (page == 0x3F) { add_page(0x01); add_page(0x03); add_page(0x04); add_page(0x08); }
        else if (page == 0x01 || page == 0x03 || page == 0x04 || page == 0x08) add_page(page);
        else if (page != 0x00) return check(5, 0x24);
        if (ten) put_be(d, 0, d.size() - 2, 2); else d[0] = uint8_t(d.size() - 1);
        return alloc(d, ten ? (uint32_t(c[7]) << 8 | c[8]) : c[4]);
    }
    case 0x15: case 0x55:                                   // MODE SELECT: take the parameters, ignore them
        r.data_out_len = op == 0x15 ? c[4] : (uint32_t(c[7]) << 8 | c[8]);
        return r;
    case 0x08: case 0x28: case 0x0A: case 0x2A: case 0x2E: {   // READ / WRITE (6) / (10), WRITE AND VERIFY
        uint64_t lba; uint32_t n;
        if (op == 0x08 || op == 0x0A) { lba = (uint32_t(c[1] & 0x1F) << 16) | (uint32_t(c[2]) << 8) | c[3]; n = c[4] ? c[4] : 256; }
        else { lba = (uint32_t(c[2]) << 24) | (uint32_t(c[3]) << 16) | (uint32_t(c[4]) << 8) | c[5]; n = (uint32_t(c[7]) << 8) | c[8]; }
        if (lba + n > blocks_) return check(5, 0x21);       // LOGICAL BLOCK ADDRESS OUT OF RANGE
        const bool write = op == 0x0A || op == 0x2A || op == 0x2E;
        if (write) {
            if (ro_) return check(7, 0x27);                 // WRITE PROTECTED
            r.data_out_len = n * bsize_;
            return r;
        }
        r.data_in.resize(size_t(n) * bsize_);
        if (n && !rw(false, lba, n, r.data_in.data())) { r.data_in.clear(); return check(3, 0x11); }   // UNRECOVERED READ ERROR
        return r;
    }
    case 0x43: {                                            // READ TOC (CD-ROM): one data track
        if (kind_ != Kind::Cdrom) return check(5, 0x20);
        const bool msf = c[1] & 2;
        std::vector<uint8_t> d = {0, 18, 1, 1,  0, 0x14, 1, 0, 0, 0, 0, 0,  0, 0x14, 0xAA, 0, 0, 0, 0, 0};
        auto addr = [&](size_t at, uint64_t lba) {
            if (msf) { lba += 150; d[at + 1] = uint8_t(lba / 4500); d[at + 2] = uint8_t(lba / 75 % 60); d[at + 3] = uint8_t(lba % 75); }
            else put_be(d, at, lba, 4);
        };
        addr(8, 0); addr(16, blocks_);
        return alloc(d, (uint32_t(c[7]) << 8) | c[8]);
    }
    default:
        return check(5, 0x20);                              // INVALID COMMAND OPERATION CODE
    }
}

uint8_t ScsiDisk::data_out(int, const uint8_t* c, const std::vector<uint8_t>& data) {
    const uint8_t op = c[0];
    if (op == 0x0A || op == 0x2A || op == 0x2E) {
        uint64_t lba; uint32_t n;
        if (op == 0x0A) { lba = (uint32_t(c[1] & 0x1F) << 16) | (uint32_t(c[2]) << 8) | c[3]; n = c[4] ? c[4] : 256; }
        else { lba = (uint32_t(c[2]) << 24) | (uint32_t(c[3]) << 16) | (uint32_t(c[4]) << 8) | c[5]; n = (uint32_t(c[7]) << 8) | c[8]; }
        std::vector<uint8_t> buf(data);
        buf.resize(size_t(n) * bsize_);
        if (!rw(true, lba, n, buf.data())) { set_sense(3, 0x0C); return 2; }   // WRITE ERROR
    }
    return 0;
}

// ================================================================================================ Spc
void Spc::tr(const char* fmt, ...) {
    if (trace <= 0) return;
    --trace;
    std::printf("  scsi: ");
    va_list ap;
    va_start(ap, fmt);
    std::vprintf(fmt, ap);
    va_end(ap);
    std::printf(" (insn %llu)\n", (unsigned long long)insn());
}

void Spc::note(bool w, uint32_t off, unsigned size, uint32_t v) {
    if (log <= 0) return;
    --log;
    std::printf("  spc %c%u %08X %s %0*X pc=%08X insn=%llu\n", w ? 'W' : 'R', size, kRegBase + off, w ? "<-" : "->", size * 2, v, pc(), (unsigned long long)insn());
}

void Spc::set_irq() {
    const bool on = (ints_ & 0xD8) != 0;
    if (on != irq_on_) { irq_on_ = on; if (irq) irq(IntSrc::IRQ1, on); }
}

uint32_t Spc::read(uint32_t off, unsigned size) {
    advance();
    const uint32_t r = off & 0x3E;
    uint32_t v = 0;
    switch (r) {
    case 0x00: v = ints_ | (busy_ ? 0x20 : 0); break;
    case 0x02: v = err_; break;
    case 0x04: v = evt_; break;
    case 0x16: v = connected_ ? (0x08 | 0x10 | (ack_ ? 0x80 : 0) | phase_) : 0; break;
    case 0x22: v = (fifo_.empty() ? 1 : 0) | (fifo_.size() >= 8 ? 2 : 0); break;
    case 0x24: v = get_fifo_byte(); break;
    default: v = reg_[r >> 1]; break;
    }
    if (size == 1 && (off & 1) == 0) v = 0;                 // 16-bit bus: the register sits in the odd (low) byte lane
    note(false, off, size, v);
    return v;
}

void Spc::write(uint32_t off, unsigned size, uint32_t v) {
    advance();
    note(true, off, size, v);
    if (size == 1 && (off & 1) == 0) return;
    const uint32_t r = off & 0x3E;
    v &= 0xFF;
    switch (r) {
    case 0x00: ints_ = uint8_t(ints_ & ~(v & 0xDF)); set_irq(); return;
    case 0x02: err_ = uint8_t(err_ & ~v); return;
    case 0x04: evt_ = uint8_t(evt_ & ~v); return;
    case 0x22: reg_[r >> 1] = uint8_t(v); if (v & 4) fifo_.clear(); return;
    case 0x24: put_fifo_byte(uint8_t(v)); return;
    case 0x26:
        reg_[r >> 1] = uint8_t(v);
        if (op_ == Op::SelCmd) remaining_ = v;              // CDB length after the selection's message
        return;
    case 0x28: reg_[r >> 1] = uint8_t(v); start(uint8_t(v)); return;
    default: reg_[r >> 1] = uint8_t(v); return;
    }
}

void Spc::complete(uint8_t bits, uint32_t delay) {
    due_ = insn() + delay;
    due_ints_ = bits;
}

void Spc::advance() {
    if (op_ == Op::DmaRecv || op_ == Op::DmaSend) pump_dma();
    if (due_ == UINT64_MAX || insn() < due_) return;
    due_ = UINT64_MAX;
    busy_ = false;
    op_ = Op::None;
    if (due_err_) { err_ |= due_err_; due_err_ = 0; }
    if (due_busfree_) { due_busfree_ = false; bus_free(); }
    ints_ |= due_ints_;
    due_ints_ = 0;
    set_irq();
}

void Spc::bus_free() {
    if (connected_) tr("ID %d: bus free", target_);
    connected_ = false;
    ack_ = false;
    phase_ = 0;
    selecting_ = false;
    target_ = -1;
    release_after_ack_ = false;
}

void Spc::enter(uint8_t ph) {
    static const char* const names[8] = {"DATA OUT", "COMMAND", "DATA IN", "STATUS", "?4", "MESSAGE OUT", "?6", "MESSAGE IN"};
    if (ph != phase_) tr("ID %d: %s phase", target_, names[ph & 7]);
    phase_ = ph;
}

void Spc::after_cdb() {
    ScsiDevice* d = device(target_);
    if (!d || cdb_.empty()) { status_ = 2; enter(StatusPh); return; }
    if (trace > 0) {
        char b[128]; int n = 0;
        for (size_t i = 0; i < cdb_.size() && n < 120; ++i) n += std::snprintf(b + n, sizeof b - n, " %02X", cdb_[i]);
        tr("ID %d LUN %d: CDB%s", target_, lun_, b);
    }
    ++stats_.commands;
    res_ = d->command(lun_, cdb_.data(), int(cdb_.size()));
    in_pos_ = 0;
    out_buf_.clear();
    status_ = res_.status;
    if (!res_.data_in.empty()) enter(DataIn);
    else if (res_.data_out_len) enter(DataOut);
    else enter(StatusPh);
}

void Spc::target_byte_out(uint8_t b) {
    switch (phase_) {
    case MsgOut:
        if (selecting_ && (b & 0x80)) lun_ = b & 7;          // IDENTIFY
        else if (b == 0x06 || b == 0x0C) { tr("ID %d: message %02X (abort / reset)", target_, b); due_busfree_ = true; }
        break;
    case Command:
        cdb_.push_back(b);
        break;
    case DataOut:
        out_buf_.push_back(b);
        ++stats_.bytes_out;
        if (out_buf_.size() >= res_.data_out_len) {
            ScsiDevice* d = device(target_);
            if (d) { const uint8_t s = d->data_out(lun_, cdb_.data(), out_buf_); if (s) status_ = s; }
            enter(StatusPh);
        }
        break;
    default:
        break;                                              // the target is not taking bytes in this phase
    }
}

void Spc::put_fifo_byte(uint8_t b) {
    switch (op_) {
    case Op::SelMsg:
        if (remaining_) {
            target_byte_out(b);
            if (--remaining_ == 0) {                        // message sent: the target asks for the command
                selecting_ = false;
                cdb_.clear();
                op_ = Op::SelCmd;
                enter(Command);
            }
        }
        return;
    case Op::SelCmd:
    case Op::SendCmd:
        if (remaining_) {
            target_byte_out(b);
            if (--remaining_ == 0) { ack_ = true; after_cdb(); complete(0x80, op_delay); }
        }
        return;
    case Op::SendData:
    case Op::SendMsg:
        if (remaining_) {
            target_byte_out(b);
            if (--remaining_ == 0) { ack_ = true; complete(0x80, op_delay); }
        }
        return;
    default:
        fifo_.push_back(b);
        return;
    }
}

uint8_t Spc::get_fifo_byte() {
    if (fifo_.empty()) return 0;
    const uint8_t b = fifo_.front();
    fifo_.pop_front();
    return b;
}

void Spc::refill() {
    // DATA IN: everything the command asked for goes into the FIFO at once (the FIFO depth is not modelled)
    while (remaining_ && phase_ == DataIn && in_pos_ < res_.data_in.size()) {
        fifo_.push_back(res_.data_in[in_pos_++]);
        --remaining_;
        ++stats_.bytes_in;
    }
    if (phase_ == DataIn && in_pos_ >= res_.data_in.size()) enter(StatusPh);
}

void Spc::pump_dma() {
    if (!dreq) return;
    for (int guard = 0; remaining_ && guard < (1 << 20); ++guard) {
        const uint32_t before = remaining_;
        if (!dreq()) break;
        ++stats_.dma_units;
        if (remaining_ == before) break;                    // the channel moved something that is not ours
    }
    if (remaining_ == 0 && due_ == UINT64_MAX && (op_ == Op::DmaRecv || op_ == Op::DmaSend)) { ack_ = true; complete(0x80, op_delay); }
}

uint32_t Spc::DmaPort::read(uint32_t, unsigned size) {
    Spc& s = s_;
    uint32_t v = 0;
    for (unsigned i = 0; i < size; ++i) {
        uint8_t b = 0;
        if (s.op_ == Op::DmaRecv && s.remaining_ && s.phase_ == DataIn && s.in_pos_ < s.res_.data_in.size()) {
            b = s.res_.data_in[s.in_pos_++];
            --s.remaining_;
            ++s.stats_.bytes_in;
            if (s.in_pos_ >= s.res_.data_in.size()) s.enter(StatusPh);
        }
        v = (v << 8) | b;                                   // big-endian: the first byte is the high byte
    }
    return v;
}

void Spc::DmaPort::write(uint32_t, unsigned size, uint32_t v) {
    Spc& s = s_;
    for (unsigned i = 0; i < size; ++i) {
        const uint8_t b = uint8_t(v >> (8 * (size - 1 - i)));
        if (s.op_ == Op::DmaSend && s.remaining_ && s.phase_ == DataOut) { s.target_byte_out(b); --s.remaining_; }
    }
}

void Spc::start(uint8_t cmd) {
    const uint32_t count = reg_[0x26 >> 1];
    switch (cmd) {
    case 0x0A: {                                            // select with ATN, message out, command
        ++selections; ++stats_.selections;
        busy_ = true;
        const int id = reg_[0x1E >> 1] & 7;
        if (!device(id)) {
            ++stats_.timeouts;
            op_ = Op::Generic;
            due_err_ = 0x20;
            complete(0x10, timeout_delay);
            return;
        }
        tr("ID %d: selected", id);
        target_ = id;
        lun_ = 0;
        connected_ = true;
        selecting_ = true;
        ack_ = false;
        op_ = Op::SelMsg;
        remaining_ = count ? count : 1;
        enter(MsgOut);
        while (!fifo_.empty() && op_ == Op::SelMsg) { const uint8_t b = fifo_.front(); fifo_.pop_front(); put_fifo_byte(b); }
        return;
    }
    case 0x11:                                              // release ACK
        ack_ = false;
        if (release_after_ack_) {                           // the last byte was COMMAND COMPLETE: the target lets go of
            release_after_ack_ = false;                     // the bus, which the chip reports as INTS b4 with cause 0x08
            due_busfree_ = true;
            due_err_ = 0x08;
            complete(0x10, op_delay);
        }
        return;
    case 0x12:                                              // send command bytes
        busy_ = true; op_ = Op::SendCmd; remaining_ = count; cdb_.clear();
        if (!connected_ || phase_ != Command) { tr("command 12 outside COMMAND phase"); }
        break;
    case 0x14: case 0x19:                                   // PIO send data / message
        busy_ = true; op_ = cmd == 0x14 ? Op::SendData : Op::SendMsg; remaining_ = count;
        break;
    case 0x13:                                              // DMA send data
        busy_ = true; op_ = Op::DmaSend; remaining_ = dma_count();
        tr("ID %d: DMA send %u bytes", target_, remaining_);
        pump_dma();
        return;
    case 0x15:                                              // DMA receive data
        busy_ = true; op_ = Op::DmaRecv; remaining_ = dma_count();
        tr("ID %d: DMA receive %u bytes", target_, remaining_);
        pump_dma();
        return;
    case 0x16:                                              // PIO receive data
        busy_ = true; op_ = Op::RecvData; remaining_ = count;
        refill();
        ack_ = true;
        complete(0x80, op_delay);
        return;
    case 0x18:                                              // receive message bytes
    case 0x1A: {                                            // receive status + message
        busy_ = true; op_ = cmd == 0x1A ? Op::Status : Op::RecvMsg;
        if (cmd == 0x1A) {
            if (phase_ != StatusPh) tr("command 1A outside STATUS phase");
            fifo_.push_back(status_);
            tr("ID %d: status %02X, message 00 (command complete)", target_, status_);
        }
        fifo_.push_back(0x00);                              // COMMAND COMPLETE
        enter(MsgIn);
        ack_ = true;                                        // the bus is released once the driver lets go of ACK (0x11)
        release_after_ack_ = true;
        complete(0x80, op_delay);
        return;
    }
    case 0x04:                                              // SCSI bus reset
        tr("bus reset");
        busy_ = true; op_ = Op::Generic;
        bus_free();
        fifo_.clear();
        complete(0x80, op_delay);
        return;
    case 0x01:                                              // abort
        tr("abort");
        busy_ = true; op_ = Op::Generic;
        due_busfree_ = true;
        complete(0x80, op_delay);
        return;
    default:
        tr("command %02X (completes without bus activity)", cmd);
        busy_ = true; op_ = Op::Generic;
        complete(0x80, op_delay);
        return;
    }
    // send commands: bytes already in the FIFO go first
    while (!fifo_.empty() && remaining_) { const uint8_t b = fifo_.front(); fifo_.pop_front(); put_fifo_byte(b); }
}

}  // namespace rs7000lcd
