# Virtual SmartMedia card: what is known and what is guessed

Source for the on-card format: `RS7000_SmartMedia_filesystem.md` (user supplied).
Bus wiring: firmware disassembly of the V1.22 image.

## Verified against the firmware image
* Data port `0xB8080000` and control latch `0xB80C0000` (uncached aliases of
  `0x18080000` / `0x180C0000`); latch values 2 idle, 1 data, 5 address, 9 command.
* Address phase: one zero column byte, then page address low and high byte, plus a
  third page byte when the "large device" flag is set (flash `0x14093C`).
  The model uses 3 cycles up to 32 MB and 4 from 64 MB, as the firmware flag suggests.
* Port C data register `0xA4000124` is read at `0x132C20`, `0x132C7C`, `0x140ABC`,
  `0x140EB8`: bits 1 and 3 = card present (both high with a card in), bit 2 = busy (high). The OS debounces
  bit 3 (three samples, `0x140DE0`) and bit 1 (eight samples, `0x140E68`); when either reads 0 every file operation
  answers error `0xFD54` ("Card/Disk Not Ready") without touching the chip (functions at `0x133108`, `0x132BF6`).
  An earlier version of the model had bit 3 as the write-protect flag, which produced exactly that error on LOAD.
  Write protect comes from bit 7 of the 0x70 status byte (0 = protected), not from port C.
* **Mounting (cold boot, 2026-10-16).** After reset the OS resets the chip (FF), reads the ID (90: EC 73 for the
  16 MB model), scans the spare area of every block (command 50, 2048 reads) and then reads page 0 of the first block
  whose block-address fields are 0x0000 (flash `0x134044`, test at `0x140432`: `spare[6]|spare[7] == 0` or
  `spare[11]|spare[12] == 0`; with 0xFFFF in both fields it rejects every block).  The CIS check (`0x13FA8C`) wants the ECC
  of both page halves to match and the first ten bytes of the page to equal its own copy at flash `0x3942DC`:
  `01 03 D9 01 FF 18 02 DF 01 20` (the standard SSFDC CIS).  The model's CIS page is the usual 0x80-byte structure.
* **ECC.** The OS routine `0x13F954` (table at flash `0x3941DC`) gives the same bytes as `ecc256()` for 31 test
  vectors (`ecc_probe`); the OS stores them at spare[13..15] (first 256 bytes) and spare[8..10] (second half) in the
  order the model uses, and its compare routine `0x13F9C8` accepts exactly that order.  (These two and the page check
  `0x13FAB4` were given 0x28 too low here and in `ecc_probe` before 2026-10-17, which made the probe fail.)
* **Reads and ECC.** On LOAD the OS does not check the ECC of the file data it reads; ECC only runs when it writes
  (SAVE), two per page.  Fast I/O (`docs/FAST_IO.md`) runs the ECC routine, the page copies and the ready wait
  natively.
* **What the OS does with the card** (`scripts/card_check.sh`): the SAVE page shows the free space ("KB FREE") when the
  card is recognised and asterisks when it is not; LOAD then OK (F4) reads the boot sector (LBA 32 = page 0x40) and the
  root directory and lists the files whose extension belongs to the selected file type (default PATT: `.R2P`, `.R2A`;
  `.R1x`, `.MID`, `.WAV` are other types, so a card holding only those shows an empty list under PATT).

## Inferred, not confirmed
* **Port C bit meaning.** The MAME `rs7000.cpp` comment says PTC0-2 = INS/BUSY/PRT.
  The firmware reads bits 1-3. Check against the schematic before relying on either.
* **ECC for writes.** SAVE works: the ECC bytes the OS writes match the model's (`ecc_match`, no mismatches in a
  SAVE of ALL, 2026-10-17), and the files saved over the originals are byte-identical.
* **Layout default.** MBR with the partition at LBA 32 is the default and is what the OS mounts (boot sector read
  at page 0x40); `--layout flat` is untested.
* **CIS content beyond the first ten bytes** follows the common SSFDC layout; the OS only compares the first ten.
* **Geometry table** (ID bytes, pages per block, logical blocks per zone) comes from the
  supplied document and the SSFDC spec, not from a real card read.
* Chip timing (read 7 us, program 250 us, erase 2 ms) are typical datasheet values.
* The /WP bit of the control latch is not enforced; write protect is the `--card-ro` flag.

## Not done
* Saving to the card (SAVE then OK), formatting, loading a real RS7000 file from the card, a 64 MB+ card.
* No long file names, no FAT32.  The card can be inserted late with `--card-at N` (the OS then needs a LOAD/SAVE
  press to notice; the panel's card button does the same live).
* Debug options: `--card-trace N` (first N NAND bus events), `--ptc-log N` (first N port C reads), `--svc-log FROM TO`
  (kernel calls), `--hist-targets --hist-from/--hist-to` (branch-target profile of a window), `tools/ecc_probe`.
