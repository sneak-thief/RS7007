# MAME driver for the RS7000

`mame_tree/src/mame/yamaha/ymrs7000.cpp` is a MAME driver (machine `rs7000`) that puts together
everything established so far. It is laid out as a MAME source tree so it can be copied over a checkout.

## Install and build
```
cp -r mame_tree/src  <mame>/            # adds ymrs7000.cpp and the SCIF device (sh7709s_scif.{h,cpp})
cd <mame>
git apply /path/to/mame_tree/0001-mame.lst-add-rs7000.patch        # adds "rs7000" to src/mame/mame.lst
git apply /path/to/mame_tree/0002-sh7709s-scif-core-changes.patch  # SH7709S core: SCIF and SCI devices, INTC wiring, cpu.lua
make SUBTARGET=rs7000 SOURCES=src/mame/yamaha/ymrs7000.cpp REGENIE=1 -j4
./rs7000 rs7000 -debug       # needs the ROM dumps; every region is NO_DUMP for now
```

## What was verified
* Written against MAME master as of 2026-10-10 (`b6b3f419`): `sh7709s_device`, `swp30_device`
  (cpu-based model, `AS_DATA` wave bus, `INPUT_LINE_RESET`), `sed1330_device`, `smartmedia_image_device`
  (`nand_device`), `nvram_device`, the SH3 port space (`SH3_PORT_x`).
* `g++ -std=c++20 -fsyntax-only` against that tree's headers: **no errors, and no warnings from the
  driver itself** (the warnings are in MAME's own headers). It has **not** been linked or run: there are no
  ROM dumps and a full MAME build was not attempted here.
* `ymrs7000.cpp` is the earlier untested draft (`rs7000.cpp`) with its API guesses checked and extended.

## What it models
| Part | In the driver |
|---|---|
| CPU | SH7709S, big-endian, 10 MHz x 8 = **80 MHz** (owner) |
| Memory | three CS0 ROMs (IC37, IC79, IC93, mirrored over the 8 MB block), 8 MB SDRAM, 128 KB battery SRAM (`nvram`) |
| SWP30B | registers at `0x14000000`, wave ROM (IC65 + IC68) and **64 MB sample RAM at chip words `0x1000000-0x1ffffff`** (2 x 32 MB SIMMs, soldered 4 MB ignored; firmware places RAM at the top of that window), reverb RAM = IC58 (the core's default) |
| SWP-RES | CPU PE6, **high = reset asserted** [I] (the real boot loader pulses it high ~32 ms, then programs the chip with it low), drives `INPUT_LINE_RESET` on the SWP30; running at power-up |
| LCD | MAME's `sed1330_device` on the low byte lane of CS5+0x80000 (+1 status/data, +3 data/command), 240x64, the project's panel colours |
| SmartMedia | `SMARTMEDIA` image slot, data port + control latch (ALE/CLE steer the port), port C status: bit1 present, bit2 busy, bit3 protect (firmware's reading) |
| Latches | LED-S, LED-D, SW-S, SW-IN, SMI, digital-audio control: logged stubs; SSI (IC57) register file with logging |
| GPIO | port C (SmartMedia), E (SWP-RES), F (encoders, idle), G (jack, DAC-RES), via `AS_IO` |

## What it does not do (and why)
* **MIDI is wired but unexercised.** See "SCIF in the SH7709S core" below; nothing has been run, because the
  OS never reaches the serial init without the kernel dump.
* Port C polarity: the schematic says PTC0-2 behind inverters, the firmware reads bits 1-3 high-active.
  The firmware's view is used (the owner's decision: do exactly what the firmware does).
* SSI meanings and the SMI's inner workings, panel scan, rotary encoders, AK4393 DAC control, the kernel.
* `MACHINE_NOT_WORKING | MACHINE_NO_SOUND` stay set.

## SCIF and SCI in the SH7709S core (`0002-...patch` + `sh7709s_scif.{h,cpp}` + `sh7709s_sci.{h,cpp}`)
MAME's SH3 core only had logging stubs for the two FIFO serial blocks, and they sit in the core's internal
map, which wins over anything a driver maps. They are now real devices, **in `sh7709s_device` only** (the
generic SH7709 and the stubs in `sh3_base_device` are untouched):

* `sh7709s_scif_device` (`device_t` + `device_serial_interface`): asynchronous mode, 7/8 data bits, parity,
  1/2 stop bits; bit time = 32 * 4^n * (N+1) peripheral clocks; 16-byte FIFOs with the SCFCR triggers,
  TFRST/RFRST, LOOP; SCSSR flags as latches cleared by read-then-write-0; the DR 15-bit-time time-out;
  ERI/RXI/BRI/TXI as a level mask (ER/FER/PER on framing/parity errors; BRK and DMA requests are not modelled).
  It is a port of this project's `Scif` (`src/sh3_scif.cpp`, `tests/scif_tests.cpp`), but the port is
  **compile-checked only**; the 75 checks run on the standalone model, not on the MAME device.
* Pphi is `DERIVED_CLOCK(1, 4)` from the CPU clock (20 MHz here), see README_STATUS.
* Interrupts: new exception ids `SH4_INTC_SCIF1ERI..SCIF2TXI` (SH7709S INTEVT 0x880/0x8a0/0x8c0/0x8e0 for the
  block at `0xA4000140`, 0x900/0x920/0x940/0x960 for `0xA4000150`; priorities from IPRE bits 11-8 and 7-4).
  The vector numbers and IPRE fields were taken from Linux's `setup-sh770x.c`, not from the manual. The core's
  loops over exceptions now run to `SH4_INTC_LAST`. SH3 interrupt entry in MAME's core is still marked
  "assume this to be wrong for now" by its author.
* The driver connects MIDI IN to SCIF1 RXD, OUT A to SCIF1 TXD, OUT B to SCIF2 TXD through `midi_port_device`
  (`midiin`/`midiout` slots).
* SCI0 (`0xFFFFFE80`, the console) is a device too (`sh7709s_sci.{h,cpp}`, a port of the standalone `Sci`): ERI/RXI/TXI/TEI use the existing
  `SH4_INTC_SCI1*` ids (INTEVT 0x4E0/0x500/0x520/0x540, now filled in the SH-3 INTEVT2 table; `iprb_w` now sets their priority from IPRB
  bits 7-4). Its serial line goes to an RS-232 port tagged `cns` in the driver. `SCSCMR` at +0xC stays the core's stub. Tested with the
  shim harness (62 checks, 5 injected bugs caught); the CPU/INTC wiring is compile-checked only. The SMI sample-RAM probe model is not
  ported: the driver's sample RAM stays a flat 64 MB.

## Relation to the standalone emulator
`rs7000_lcd_dev.{h,cpp}` (older) wraps this project's own LCD model as a `device_t`; the driver does not
need it because MAME already has a SED1335 in `sed1330_device`. It stays for A/B comparison.

## Saving state in MAME

The 128 KB battery SRAM is an `nvram` region, so MAME saves and restores it itself (`nvram/ymrs7000/`). IC37/IC79 are
still plain ROM regions in the driver: flash programming by the OS is not modelled in MAME (the standalone harness has
the `Flash` model and the `--flash-file` persistence). Modelling them as flash devices would need the intelfsh/AMD
flash device in the sparse checkout and the chip IDs confirmed first.
