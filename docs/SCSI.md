# SCSI: controller model and drive images

`include/rs7000lcd/scsi.hpp`, `src/scsi.cpp`, `tools/scsidisk.cpp`, `tests/scsi_tests.cpp`.

The RS7000's SCSI port (CN12) is driven by IC51, an "SPC7214F0B" protocol controller at CS5 + `0xC0000`. The emulator
models that chip and puts emulated drives on the bus. Each drive is backed by an image file on the host. The OS
mounts the drives with its own driver and file system, so LOAD and SAVE work on them as on the real unit.

## Using it

```bash
# make a 100 MB FAT16 disk image holding the files of a folder (8.3 names, as the OS uses)
./build/scsidisk new myfolder disk.img --mb 100
./build/scsidisk ls disk.img                 # list it
./build/scsidisk export disk.img outfolder   # copy the files out (e.g. after saving on the RS7000)

./build/rs7000_boot flash.bin --cold --style-rom ic93.bin ... --scsi 0=disk.img
./build/rs7000_boot ... --scsi 0=disk.img --scsi 3=akai_cd.iso,cdrom --scsi 5=zip.img,removable
```

* `--scsi ID=IMAGE` puts a drive on SCSI ID 0..5 or 7. ID 6 is the RS7000 itself. You can give the option several
  times. Options after the file name:

  | Option | Drive |
  |---|---|
  | (none) | Hard disk, 512-byte sectors |
  | `,removable` | Removable disk (Zip / MO style), 512-byte sectors |
  | `,cdrom` | CD-ROM. Plain 2048-byte-sector image (`.iso`); always read-only |
  | `,ro` | Write-protected disk |

* Writes go straight into the image file, so keep a copy of anything you care about.
* An image is just the drive's sectors. An image read off a real drive with `dd` works, and so does one made by a PC
  tool, as long as it is FAT12/16 (the OS has no FAT32). `scsidisk new` writes an MBR with one FAT16 partition. Use
  `--layout flat` for a superfloppy layout with no partition table. Images can be up to 2000 MB.
* On the RS7000, press LOAD or SAVE, then press the SCSI/CARD button (F1 in LOAD, F4 in SAVE). The screen then shows
  the drive, for example "0:HARD D" or "3:CD-ROM", and SAVE shows the free space. With several drives, the screen
  showed the lowest ID. How to switch to another drive on the panel was not worked out (turning the encoder under the
  button did not do it), so put the drive you want on the lowest ID.
* `--scsi-trace N` prints the first N bus events (selections, CDBs, phases, DMA). `--scsi-log N` prints the first N
  commands each drive receives. `--console-in vs@1000M` types the console command `vs` (View SCSI Inquiry) at 1000 M
  instructions. Its output appears in the console log at exit.

### Checked on the real OS (cold boot of the owner's dumps)

**Boot scan.** The OS finds each drive: `vs` lists `0 EMULATED HARD DISK 1.0`. It then mounts the drive with
these commands:
- TEST UNIT READY, then REQUEST SENSE for the power-on unit attention
- READ CAPACITY
- READ(10) of the MBR, the boot sector and the root directory, using DMA

**SAVE, ALL type, to a 100 MB image.**
- The screen shows the right free space: 98 268 KB, which is 49 135 clusters of 2 KB.
- The file list shows the files already on the disk.
- Saving writes `ALL-DATA.R2A` and `ALL-DATA.R3A`. Multi-sector WRITE(10) commands send up to 15 872 bytes each by DMA.
- `scsidisk ls` and `scsidisk export` read both files back.

**LOAD of that file.** The OS shows "Loading..." and then "Completed".

**CD-ROM** (ISO 9660 image on ID 3). The OS shows "3:CD-ROM". It mounts the disc with these commands:
- INQUIRY, TEST UNIT READY / REQUEST SENSE
- READ TOC
- READ CAPACITY (2048-byte blocks)
- MODE SELECT
- READ(10) of the volume descriptor at block 16 and of the root directory

While the LOAD screen is open, it keeps polling with TEST UNIT READY / READ TOC, as for removable media.

**1000 MB image.** It mounts with 16 KB clusters and shows 1 023 712 KB free.

**No drive.** With no `--scsi`, the scan times out on every ID, as before. The boot's LCD picture and audio are
byte-identical to the previous release.

Not checked:
- Loading WAV/AIFF. The LOAD screen of this OS version offers PATT, ALL, ALL+System and SMPL. SMPL lists samples
  inside RS7000 files. The WAV/AIFF loader that the firmware contains was not reached from the panel in these tests.
- Formatting a blank disk on the RS7000. An all-zero image shows up as a drive with no free space. Use
  `scsidisk new`.
- AKAI-format CD-ROMs. The firmware has a reader for them ("CDF", `S1SMPL` / `S3SMPL`), but no image was tried.

## The controller, as the OS's driver uses it

The driver is at RAM `0x8C1011EC..0x8C102400` once the OS is loaded:

| Address | Routine |
|---|---|
| `0x8C101454` | ISR |
| `0x8C1016F4` | Wait for interrupt (event flags 12/13) |
| `0x8C101D4A` | Select + command |
| `0x8C101B00` / `0x8C101BC0` | PIO data out / in |
| `0x8C10186A` / `0x8C101960` | DMA data out / in |
| `0x8C10205E`, `0x8C1020EC`, `0x8C102160`, `0x8C1021E4` | COMMAND / MSG IN / MSG OUT / STATUS |
| `0x8C117820` | Phase sequencer |

Everything below is inferred from that code [I]. There is no data sheet for the chip in the project.

### Registers

There are 32 byte-wide registers, 2 bytes apart, with the data on the low byte lane.

| Offset | Use |
|---|---|
| `+0x00` INTS | b7 command complete; b5 busy (a command is running; the driver waits for it to clear before each command); b4 complete with error (cause in `+0x02`); b3 bus event (cause in `+0x04`). Write 1 to clear. IRQ1 is asserted while b7/b6/b4/b3 is set. |
| `+0x02` | Cause of b4. `0x20` = selection time-out (driver error `0xFDAF`). `0x08` = the target released the bus. |
| `+0x04` | Cause of b3. `0x40` = disconnected, `0x02` = reselected. |
| `+0x16` PSNS | b7 ACK held, b4 REQ, b3 BSY, b2:0 phase (b0 C/D, b1 I/O, b2 MSG). The values are 0 DATA OUT, 1 COMMAND, 2 DATA IN, 3 STATUS, 5 MSG OUT, 7 MSG IN. |
| `+0x1E` | Target ID |
| `+0x22` | FIFO. Write 4 to clear. Read b0 = empty, b1 = full. |
| `+0x24` | FIFO data |
| `+0x26` | PIO byte count (≤ 255) |
| `+0x28` | Command |
| `+0x32` / `+0x34` / `+0x36` | 24-bit DMA count |

### Commands

| Code | Command |
|---|---|
| `0x0A` | Select with ATN. Sends `+0x26` message bytes (IDENTIFY `0xC0 \| lun`). Then the driver waits for COMMAND phase with REQ, reloads `+0x26` with the CDB length and writes the CDB. Completion b7 comes after the last CDB byte. |
| `0x11` | Release ACK |
| `0x12` | Send command bytes |
| `0x14` | PIO send data |
| `0x16` | PIO receive data |
| `0x13` | DMA send data |
| `0x15` | DMA receive data |
| `0x18` | Receive message |
| `0x19` | Send message |
| `0x1A` | Receive status + message |
| `0x04` | Bus reset |
| `0x01` | Abort |

DMA goes through a data port at CS5 + `0x1C0000`, which the OS reads and writes at P2 `0xB41C0000`. The OS uses
DMAC channel 0 with these CHCR settings:
- `0x4049`: destination incremented, external request (SPC-DREQ), 16-bit units
- the first byte is the high byte

### How one command ends, and why it matters

After a phase, the driver releases ACK with `0x11`. After STATUS + COMMAND COMPLETE, the target then frees the bus,
and the chip reports it as INTS b4 with cause `0x08`. The ISR turns that into the flag (`0x8C546BD8`) the sequencer
treats as "finished". Without it, every command ends in error `0xFDB6`, even when the data has been transferred.

The emulated drives answer every allocation-length command with exactly the length asked for, zero-padded. The
driver sets up the DATA IN transfer from the allocation length, as a real target that fills the whole length does.

## Emulated drives (`ScsiDisk`)

| Group | Commands |
|---|---|
| Identification and status | TEST UNIT READY, REQUEST SENSE, INQUIRY (with LUN qualifier 3 for LUNs > 0), READ CAPACITY, MODE SENSE(6/10) (pages 1, 3, 4, 8, `0x3F`; WP bit when read-only) |
| Read and write | READ/WRITE(6/10), WRITE AND VERIFY, VERIFY, SEEK, SYNCHRONIZE CACHE |
| Accepted, no effect | MODE SELECT(6/10) (data taken and ignored), START STOP, PREVENT ALLOW, FORMAT UNIT, SEND DIAGNOSTIC, REZERO |
| CD-ROM only | READ TOC (one data track, LBA or MSF) |

- The first command after power-on returns unit attention ("power on or reset").
- Anything else returns CHECK CONDITION with ILLEGAL REQUEST. One example is the Iomega vendor command `0x06` that
  the OS sends to see whether a disk is a Zip.

## Not modelled

- Disconnect/reselect (drives never disconnect)
- Synchronous transfers, parity, target mode
- Media change while running (images are attached at start)
- Raw 2352-byte CD images
- The chip's FIFO depth: data appears in, or leaves, the FIFO at once

## Tests

`scsi_tests` drives the chip with the driver's own register sequences. It covers:
- selection time-out
- INQUIRY / unit attention / REQUEST SENSE / READ CAPACITY / LUN 1
- an out-of-range read
- DMA read and write through the data port (including a DMA channel that becomes ready late)
- PIO WRITE(6) in 255-byte chunks
- read-only disks, the CD-ROM's capacity and TOC, MODE SELECT
- the bus-free interrupt that ends every command

It was checked against planted bugs (DMA byte order, the bus-free cause).
