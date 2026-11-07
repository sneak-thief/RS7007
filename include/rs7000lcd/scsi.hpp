// SCSI: the RS7000's protocol controller (IC51 "SPC7214F0B" at CS5 + 0xC0000) and emulated SCSI devices backed by
// image files on the host, so the OS can mount drive images (hard disk, Zip/MO-style removable disk, CD-ROM).
//
// The controller is modelled from the OS's own driver (RAM 0x8C1011EC..0x8C102400 once the OS is loaded, ISR at
// 0x8C101454, phase sequencer at 0x8C117820); every register meaning below is how that driver uses it [I] unless
// marked otherwise.  Registers are 16 bits apart by 2 bytes (AD0..AD4 = MA1..MA5) with the data on the low byte.
//
//   +0x00 INTS  b7 command complete, b6 (returned raw), b5 BUSY (a command is running; read-only), b4 complete with
//               error (cause in +0x02), b3 bus event (cause in +0x04).  Write 1 to clear; IRQ1 while any of b7/b6/b4/b3.
//   +0x02 cause of b4: 0x20 selection time-out, 0x08 the target released the bus (bus free: how every command ends,
//         after COMMAND COMPLETE and the release of ACK), 0x80 / 0x04 / 0x40 / 0x10 / 0x02 / 0x01 errors.
//   +0x04 event cause: 0x40 = target disconnected (bus free), 0x02 = reselected (reselecting ID in +0x1E b7:4).
//   +0x16 PSNS  b7 ACK held after the last byte of a transfer (command 0x11 releases it), b4 REQ, b3 BSY,
//               b2:0 phase (b0 C/D, b1 I/O, b2 MSG: 0 DATA OUT, 1 COMMAND, 2 DATA IN, 3 STATUS, 5 MSG OUT, 7 MSG IN).
//   +0x1E target ID (b2:0) for a selection.
//   +0x22 FIFO: write 4 = clear; read b1 full, b0 empty.
//   +0x24 DREG FIFO data.
//   +0x26 transfer count for programmed-I/O commands (<= 255).
//   +0x28 command:
//         0x0A select target +0x1E with ATN, send +0x26 message bytes (IDENTIFY) from the FIFO, then, once the target
//              asks for the command, send the CDB bytes written to the FIFO (+0x26 reloaded with the CDB length);
//              completes (b7) after the last CDB byte, or with b4 / cause 0x20 if nobody answers.
//         0x11 release ACK (after the last byte of a phase; after COMMAND COMPLETE the target then goes bus free).  0x12 / 0x14 / 0x16 / 0x18 / 0x19: PIO send command / send data / receive data /
//         receive message / send message, +0x26 bytes.  0x13 / 0x15: DMA send / receive data, 24-bit count in
//         +0x32 / +0x34 / +0x36, through the DMA data port at CS5 + 0x1C0000 (SPC-DREQ -> the CPU's DMAC).
//         0x1A receive status + message (two bytes into the FIFO).  0x04 SCSI bus reset.  0x01 abort.
//
// Devices never disconnect, so reselection never happens.  Not modelled: synchronous transfers, parity, target mode.
#pragma once

#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "rs7000lcd/sh3_bus.hpp"
#include "rs7000lcd/sh3_intc.hpp"

namespace rs7000lcd { class StateIO; }
namespace rs7000lcd {

// ------------------------------------------------------------------------------------------------ target side
class ScsiDevice {
public:
    virtual ~ScsiDevice() = default;
    // A CDB has arrived.  The device fills `data_in` (bytes for the initiator) or sets `data_out_len` (bytes it wants
    // from the initiator, delivered to data_out()), and `status` (0 good, 2 check condition).
    struct Result {
        std::vector<uint8_t> data_in;
        uint32_t data_out_len = 0;
        uint8_t status = 0;
    };
    virtual Result command(int lun, const uint8_t* cdb, int len) = 0;
    virtual uint8_t data_out(int /*lun*/, const uint8_t* /*cdb*/, const std::vector<uint8_t>& /*data*/) { return 0; }
    virtual std::string describe() const = 0;
    uint64_t commands = 0;
};

// A direct-access disk (type 0) or a CD-ROM (type 5) on an image file: raw sectors, 512 bytes (disk) or 2048 bytes
// (CD-ROM, ISO 9660 image).  Writes go straight to the file unless read-only.
class ScsiDisk : public ScsiDevice {
public:
    enum class Kind { Disk, Removable, Cdrom };
    ~ScsiDisk() override;
    bool open(const std::string& path, Kind kind, bool read_only, std::string* err);
    Result command(int lun, const uint8_t* cdb, int len) override;
    uint8_t data_out(int lun, const uint8_t* cdb, const std::vector<uint8_t>& data) override;
    std::string describe() const override;
    uint32_t block_size() const { return bsize_; }
    uint64_t blocks() const { return blocks_; }
    uint64_t bytes_read = 0, bytes_written = 0;
    int log = 0;                                   // print the first N commands
    // the identity INQUIRY reports
    std::string vendor = "EMULATED", product, revision = "1.0";

private:
    Result check(uint8_t key, uint8_t asc, uint8_t ascq = 0);
    void set_sense(uint8_t key, uint8_t asc, uint8_t ascq = 0) { sense_key_ = key; asc_ = asc; ascq_ = ascq; }
    bool rw(bool write, uint64_t lba, uint32_t n, uint8_t* buf);
    std::FILE* f_ = nullptr;
    std::string path_;
    Kind kind_ = Kind::Disk;
    bool ro_ = false;
    uint32_t bsize_ = 512;
    uint64_t blocks_ = 0;
    uint8_t sense_key_ = 0, asc_ = 0, ascq_ = 0;
    bool unit_attention_ = true;                   // first command after power-on reports "power on / reset"
};

// ------------------------------------------------------------------------------------------------ controller
class Spc : public BusDevice {
public:
    void state(rs7000lcd::StateIO& s);         // save / restore (state_io.hpp)
    static constexpr uint32_t kRegBase = 0x140C0000, kRegSize = 0x40;
    static constexpr uint32_t kDmaBase = 0x141C0000, kDmaSize = 0x10000;   // DMA data port (decode window [I])
    static constexpr int kOwnId = 6;

    std::function<uint64_t()> insn = [] { return uint64_t(0); };
    std::function<void(IntSrc, bool)> irq;
    std::function<uint32_t()> pc = [] { return 0u; };
    // SPC-DREQ: ask the CPU's DMAC for one transfer unit; returns false if no channel took it.
    std::function<bool()> dreq;
    uint32_t timeout_delay = 20000;                // instructions (25 ns each) until a selection times out
    uint32_t op_delay = 200;                       // instructions until a command completes
    int log = 0;                                   // print the first N register accesses
    int trace = 0;                                 // print the first N bus-level events (selection, CDBs, phases)

    void attach(int id, std::shared_ptr<ScsiDevice> dev) { if (id >= 0 && id < 8 && id != kOwnId) dev_[id] = std::move(dev); }
    ScsiDevice* device(int id) const { return id >= 0 && id < 8 ? dev_[id].get() : nullptr; }

    uint32_t read(uint32_t off, unsigned size) override;
    void write(uint32_t off, unsigned size, uint32_t v) override;
    // DMA data port (mapped separately at kDmaBase).
    class DmaPort : public BusDevice {
    public:
        explicit DmaPort(Spc& s) : s_(s) {}
        uint32_t read(uint32_t off, unsigned size) override;
        void write(uint32_t off, unsigned size, uint32_t v) override;
    private:
        Spc& s_;
    };
    DmaPort dma_port{*this};

    void advance();                                // complete timed events; call from the main loop
    uint64_t next_event() const { return due_; }
    // Fast I/O (src/fast_io.cpp): complete now an event that would have come within the next n instructions.
    void skip_ahead(uint64_t n) { if (due_ != UINT64_MAX && due_ <= insn() + n) due_ = insn(); advance(); }

    struct Stats { uint64_t selections = 0, timeouts = 0, commands = 0, bytes_in = 0, bytes_out = 0, dma_units = 0; };
    const Stats& stats() const { return stats_; }
    uint64_t selections = 0;                       // same as stats().selections (kept for the old stub's users)

private:
    enum class Op { None, SelMsg, SelCmd, SendCmd, SendData, RecvData, DmaSend, DmaRecv, RecvMsg, SendMsg, Status, Generic };
    enum Phase : uint8_t { DataOut = 0, Command = 1, DataIn = 2, StatusPh = 3, MsgOut = 5, MsgIn = 7 };
    void start(uint8_t cmd);
    void put_fifo_byte(uint8_t b);                 // DREG written
    uint8_t get_fifo_byte();                       // DREG read
    void target_byte_out(uint8_t b);               // initiator -> target in the current phase
    void complete(uint8_t ints_bits, uint32_t delay);
    void after_cdb();
    void enter(uint8_t phase);
    void bus_free();
    void refill();                                 // DATA IN / message bytes into the FIFO for the running command
    void pump_dma();
    void set_irq();
    void note(bool w, uint32_t off, unsigned size, uint32_t v);
    void tr(const char* fmt, ...);
    uint32_t dma_count() const { return (uint32_t(reg_[0x32 >> 1]) << 16) | (uint32_t(reg_[0x34 >> 1]) << 8) | reg_[0x36 >> 1]; }

    std::shared_ptr<ScsiDevice> dev_[8];
    uint8_t reg_[32] = {};
    uint8_t ints_ = 0, err_ = 0, evt_ = 0;
    bool irq_on_ = false;
    // pending timed completion
    uint64_t due_ = UINT64_MAX;
    uint8_t due_ints_ = 0, due_err_ = 0;
    bool due_busfree_ = false;
    // bus / transfer state
    Op op_ = Op::None;
    bool busy_ = false;
    int target_ = -1, lun_ = 0;
    bool connected_ = false, ack_ = false;
    uint8_t phase_ = 0;
    uint32_t remaining_ = 0;                       // bytes left in the running command
    std::deque<uint8_t> fifo_;
    std::vector<uint8_t> cdb_;
    ScsiDevice::Result res_;
    size_t in_pos_ = 0;
    std::vector<uint8_t> out_buf_;
    uint8_t status_ = 0;
    bool selecting_ = false;
    bool release_after_ack_ = false;
    Stats stats_;
};

}  // namespace rs7000lcd
