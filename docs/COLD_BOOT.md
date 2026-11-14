# Cold boot of the real dumps

Inputs (your own rom dumps; not part of this project):

| File | Chip | Content |
|---|---|---|
| `ic37_program1.bin` | IC37, flash 2 MB | `0x00000..0x1FFFF` boot loader + HI7700 kernel v1.10, `0x20000..` OS code (OS 1.22: the version string at `0x20000` reads "1.22", and the OS region is byte-for-byte the V1.22 update file's) |
| `ic79_program2.bin` | IC79, flash 2 MB | more OS code / data |
| `ic93_style.bin` | IC93, mask ROM | style / data ROM (data 1.20) at CS0 + `0x400000` |

```
cat ic37_program1.bin ic79_program2.bin > real.bin           # 4 MB, IC37 first
build/rs7000_boot real.bin --cold --style-rom ic93_style.bin --max 120000000 --png lcd.png --console
# with the SWP30 wave ROM (16 MB file wave_words_lo_hi.bin from the ROM dumper, https://github.com/sneak-thief/Motif-RS7000_ROM_dumper: big-endian 32-bit words, swapped on load; --swp-wave-le for an LE image) and a key press to close the battery dialog:
build/rs7000_boot real.bin --cold --style-rom ic93_style.bin --swp-wave-image wave.bin --max 400000000 --key 27@250M+3M --png lcd.png
# sound test: add  --key 00@330M+3M --key 08@360M+30M --swp-wav out.wav --max 460000000
scripts/cold_boot_check.sh build/rs7000_boot real.bin ic93_style.bin [wave.bin]
# a virtual SmartMedia card from a host folder (the files must have names the OS lists: ALL-DATA .R2A, songs .R2S, patterns .R2P ...):
build/rs7000_boot real.bin --cold --style-rom ic93_style.bin --card myfolder --card-mb 16 --max 400000000 --key 25@300M+10M --key 3B@335M+3M --png lcd.png
#   SAVE (0x24) shows the card's free space ("KB FREE", asterisks without a card); LOAD (0x25) then OK (F4, 0x3B) lists the files
scripts/card_check.sh build/rs7000_boot real.bin ic93_style.bin
```

`--cold` resets the CPU to `0xA0000000`, turns the peripheral interrupts on and skips every shortcut of the update-file
mode (no OS pre-copy, no fake kernel). 120 M instructions (about 3 s of emulated time, ~25 s of host time) reach the console
menu; 300 M show the splash and "Factory Set!" on the LCD. With the wave ROM the OS goes on to the "Backup Battery Low" dialog
(the emulated SRAM is empty), which a panel key closes; the main screen follows (about 400 M instructions).

## What happens, in order (all read from the dumps)

1. **Loader** (flash `0x0`): BSC init from a literal table, eight refresh compare matches awaited via RTCSR.CMF, the SDRAM
   mode-register write (SDMR window `0xFFFFD000..0xFFFFEFFF`), WDT/FRQCR/port control setup, PEDR writes (bit 6 = SWP-RES),
   a TMU delay, then a **DMAC channel 0 copy** of flash `0x20000` (`0xEF800` words) to SDRAM `0x8C010000` (CHCR `0x5448`:
   word transfers, auto request, interrupt enable), polling IRR1 bit 0 for completion.
2. **Kernel** (`0x8C000000`, VBR `0x8BFFFF00`): sets IPRA = `0x2910`, IPRB = `0x00F0`, IPRC = `0x0066`, IPRE = `0x6DD0`;
   TMU0 free-running (5000 ticks), TMU1 1.04 ms tick, TMU2 10 ms tick; its interrupt entry reads INTEVT2 as a longword.
3. **OS** (`0x8C010040`): console banner, SPM ("SRAM is destroyed", "Factory Set!"), LCD, DAC, MIDI, panel scanner, the module
   inits (`CDD`, `IBM`, `MUM`, `EMIDOS`, ...), 15 tasks, `[main] Bye!`, console menu.

OS address = flash address + `0x8BFF0000` (flash `0x20000` -> `0x8C010000`).

## Inferred pieces ([I] = read off the code, not from a manual)

* **INTEVT2 longword read** and **IRR1 DEI bits**: see README.md.
* **SCSI controller at CS5 + `0xC0000`** (now `include/rs7000lcd/scsi.hpp` with image-backed drives, see `docs/SCSI.md`; originally `spc_stub.hpp`): IC51 SPC7214F0B on the main board (schematic: `SPC-IRQ` -> IRQ1, `SPC-DREQ/DACK` to the DMAC, CN12 50-pin connector with 110 ohm termination, AD0..AD4 = MA1..MA5 so registers are 2 bytes apart with data on the low byte; Fujitsu MB8660x family). The driver is at flash `0x1111A0..0x112400`,
  ISR `0x11142C`, error decode `0x1115E4`, command runner `0x111D22`. Register use: `+0x00` INTS (write-1-to-clear),
  `+0x02` second status (read when INTS bit 4 is set, write-1-to-clear), `+0x16` bus status (b7 REQ, b4 SEL, b3 BSY, b2:0
  MSG/CD/IO), `+0x22` FIFO flags, `+0x24` FIFO, `+0x26` target mask, `+0x28` command (`0x0A` starts a selection, followed by
  the IDENTIFY byte and the CDB through the FIFO), `+0x38` control. The driver treats INTS bit 4 with `+0x02` bit 5 as its
  "no target" code `0xFDAF`; the stub produces exactly that after ~0.5 ms, which lets `scsi_init` finish its scan.
  The schematic notes (`docs/SSI_IC57.md`) name the line `SPC-IRQ` -> `IRQ1`, which matches the ISR the kernel installs. An open bus does *not* work: the driver spins on `+0x00` bit 5, so the chip must be present on this unit.
* **AIEB1**: the OS prints `AIEB1 is not exist` by itself (function at flash `0x124D70` samples PTC6 / PTG2 with an output
  pin toggled; with the pins at their latch values it answers "not exist"). No board is modelled.
* **SWP-RES polarity**: PE6 high = reset (see README_STATUS.md).
* **SWP30 `0x30F`** is a free-running sample-period counter (the OS delay at flash `0x193A66` counts it) except while `0x10E` = `0x7000`.
* **CS5 + `0x40000..0x7FFFF`**: the OS programs a second SWP30-style register file there and waits for a position that never comes; an all-ones read ends the wait, so the window is an open bus.
* **SCIF TDFE** is set again at the end of a frame when the FIFO is at or below the trigger (see README_STATUS.md, (i)).
* **"Backup Battery Low"**: shown because the battery-backed SRAM is empty ("SRAM is destroyed" / "Factory Set!"); a panel key press closes it.

![boot sequence](boot_sequence.png)

## Open

* Sound: KEYBOARD (`0x00`) then TRACK 1 / K (`0x08`) after the battery dialog gives a second SWP30 key-on and an output peak of ~13000 (`--swp-wav` writes it); the timbre has not been compared with the unit.
* SmartMedia has not been exercised in the full boot. SCSI targets and SCSI DMA have (2026-10-15, `docs/SCSI.md`).
* The IC93 checksum (`0x9cde`) differs from the value in a comment of the MAME driver (`0xaa55`).
