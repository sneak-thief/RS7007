# Memory expansion: more sample RAM, a bigger wave ROM, Motif waves

Notes for later. Nothing here is implemented; this is what was found (2026-10-29/30) and what each idea would take.
**[V]** = verified in firmware or code, **[I]** = inferred, **[?]** = open.

## 1. The SWP30B's address space

* The chip addresses 32 M words of 4 bytes = **128 MB** (25-bit word addresses, `m_address & 0x1ffffff` in the
  core). **[V]**
* RS7000 layout **[V]** (`docs/SWP30_MEMORY.md`, `docs/RS7000_sample_RAM_probe.md`):

| Word addresses | Size | RS7000 use |
|---|---|---|
| `0x0000000-0x03FFFFF` | 16 MB | wave ROM (IC65 + IC68) |
| `0x0400000-0x0FFFFFF` | 48 MB | **unused** |
| `0x1000000-0x1FFFFFF` | 64 MB | sample RAM window (RAM top-aligned: 4 / 12 / 20 / 36 / 64 MB) |

## 2. The A3000 shows the controller can do 128 MB

Source: Yamaha A3000 EPROM, firmware V2.00A (user's file `A3k_v2_EPROM.BIN`, 1 MB, 16-bit words stored
byte-swapped; SH-2, big-endian; reset vector PC = `0x524`, SP = `0x09002000`). Addresses below are in the
byte-swapped image. Personal analysis only; the image is not part of the project.

**Hardware addresses [V]**

| Device | A3000 | RS7000 |
|---|---|---|
| SWP30B registers | `0x0A240000` | `0xB4000000` |
| Sample-DRAM controller (SMI, D65621GF-028-3B9, 8 byte registers) | `0x02300000-07` | `0xB8040000-07` (IC63) |

The user reports the same SMI part on both boards; the A3000 drives four SIMM slots with it (up to 128 MB).

**Controller programming [V]**

| A3000 routine | What it does |
|---|---|
| `0x8E95C` | init: reg0 = 0, reg1 = 0, reg3 = 3, reg4-7 = 0, then sets the SWP30 size (below) |
| `0xCA9A4` (bank, size) | probe setup for one bank: bank 1: reg0 = `0x17` (size 32) or `0x09`, **reg4** = `0x0F` (32) or `0x05`; bank 2: reg0 = `0x17` or `0x16`, **reg5** = `0x0F` or `0x05` |
| `0xCAA08` (reg0, sizes[], x) | final setup: reg0 = arg, reg1-7 = 0; reg4 from bank 1's size, reg5 from bank 2's (`0x0F`, or `0x05` for sizes 4 and 16); unless reg0 = `0x17`: reg1 = (x << 4) \| (sizes[4] >> 2), reg3 = 3 |
| `0xCA94C` (n) | reg1 = n << 4, reg3 = 3, SWP30 size 1 / 2 / 4 for n = 0 / 1 / 2 |
| `0xCAE70` | the probe: per bank, writes and reads test words through the SWP30's wave-memory port (`0x8D754`); **bank 1 at word 0, bank 2 at word `0x1000000`** (halfword `0x2000000`); also tests +0x400 and +0x800 for aliasing, stores 8 or 32 per SIMM pair |

* **Two banks of 64 MB = 128 MB**, filling the chip's whole address space (the A3000 has no wave ROM). **[V]**
* The RS7000 programs its single bank exactly like the A3000's bank 1 (reg0 `0x09` / `0x17`, reg4 `0x05` / `0x0F`,
  reg3 = 3) and never writes reg5. Yet its RAM appears at word `0x1000000`: the RS7000 board only lets the
  controller see the top 64 MB, the bottom half going to the wave ROM. **Real RS7000 hardware is wired for 64 MB.** **[I]**

**SWP30 register 0x69C = RAM size [V]**

A3000 `0x8C480`: `0x69C = 0xD000 | (0x200 - 8*n)`, n clamped to 1..64. Every RS7000 value fits:

| RS7000 value | n | RAM |
|---|---|---|
| `0xD1F0` | 2 | 4 MB |
| `0xD1D0` | 6 | 12 MB |
| `0xD1B0` | 10 | 20 MB |
| `0xD170` | 18 | 36 MB |
| `0xD0F0` | 34 | 64 MB SIMMs (+4 MB on board, not visible) |

So n is the RAM size in 2 MB units; the A3000's maximum, 64, is 128 MB. What the chip does with it (refresh?) is
not known. **[I]**

## 3. More sample RAM in the emulator (up to 112 MB)

* 128 MB is impossible while the factory waves stay mapped; **112 MB** fits (RAM at words `0x0400000-0x1FFFFFF`).
* The RS7000 OS's probe (ROM `0x193C48`) stores a **fixed** window per outcome: flag at RAM `0x8C5B9348`, start /
  length (words) at `0x8C5B934C` / `0x8C5B9350`; for 64 MB it writes start `0x1000000`, length `0x1000000`
  directly (ROM `0x193CF0`). **[V]**
* The window is read in ~11 places (start: ROM `0x17BCFC`, `0x180428`, `0x1805FC`, `0x183178`, `0x185234`,
  `0x196518`, `0x1968A4`, `0x197188`, `0x19761C`, ...; length: `0x180424`, `0x1805F8`, `0x183180`, `0x197618`, ...).
  Whether any of them assumes RAM starts at `0x1000000` or fits in 64 MB is **not traced yet** [?].

**Proposed experiment (no firmware changes):** a test switch that (1) maps emulated RAM at `0x0400000-0x1FFFFFF`,
(2) sets the window to start `0x0400000`, length `0x1C00000` right after the probe (code hook), (3) checks that the
OS reports ~112 MB free and that samples loaded into the low part play. If it works, a proper patch is small; if
not, the failures show where the 64 MB assumptions are.

## 4. A bigger wave ROM (up to 64 MB)

* The ROM half (words `0x0000000-0x0FFFFFF`) has 48 MB free; a 64 MB ROM fits exactly without touching the RAM
  window. On real hardware it depends on the ROM sockets' address lines and chip selects [?].
* Emulator: a larger `--swp-wave-image` is a small change (check the port's size assumptions, e.g.
  `kWaveRomWords`).
* **The OS is the obstacle.** It plays waves only through its own tables in the firmware (waveform start, length,
  loop, format, key ranges; voices with names, categories, element settings, bank/program numbers). New samples
  need new table entries, room in the 4 MB program flash (or an extra emulated region), voice lists beyond the
  factory count and a numbering scheme for them. Files using new voices would not load correctly on a real unit.

**Without OS changes:**
1. **Replace factory waves in place**: a modified 16 MB image with other sample data at the same addresses,
   lengths and loop points. Works with the emulator today; needs the wave table map (step 2 below) to do well.
2. **Samples in RAM** (64 MB), loaded from the card as usual.

## 5. Motif wave ROMs and voices

Idea: the original Motif's six 64 Mbit wave mask ROMs (48 MB) above the RS7000's 16 MB (= the 64 MB ROM half),
plus its voices converted from the Motif's program ROM. The user owns a Motif; dumps and anything converted from
them are for personal use and stay out of the repo and packages (the project would only hold the converter and the
patch mechanism).

**Gate [?]: does the SWP30B play the Motif's samples?** It reads 16 / 12 / 8-bit linear and its compressed 8-bit
format. Which tone generator chip the Motif uses, and in which format its waves are, is not known here. "84 MB"
quoted for 48 MB of ROM suggests compression or reduced bit depth; if that is a later chip's format, the waves
would have to be decoded and re-encoded (and would no longer fit in 48 MB).

**What to collect**
* Board photo with the tone generator chip(s) and wave ROM part numbers.
* The six wave ROMs, one raw file each, named by IC number (mask ROMs: read off-board or with a clip/socket
  adapter; a Yamaha-marked part usually reads as the generic 64 Mbit mask ROM of the same package).
* Their wiring (schematic / service manual): which chips pair into 32-bit words, address line order.
* The program ROM / flash (OS, voice and wave tables), or Yamaha's official Motif OS update file if it holds the
  same data (to be confirmed).
* Later: recordings of single notes of known voices (filters open, effects off) to check the conversion.

**Plan**
1. **Format check** with one ROM: decode a known waveform with the SWP30 core and listen.
2. **Map the RS7000's wave and voice tables** (V1.22 firmware). Needed for every route here, including in-place
   replacement.
3. Map the Motif's wave and voice formats (program ROM). Motif voices have up to four elements, velocity / key
   splits, other filter types and EGs: some will only be approximated.
4. Converter: Motif waves and voices into RS7000 table entries addressed in the new 48 MB.
5. RS7000 OS patches (larger tables, voice lists, numbering) and a 64 MB wave image option in the emulator.

Steps 1 and 2 decide whether the rest is worth it; each later step is weeks of reverse engineering, not hours.
