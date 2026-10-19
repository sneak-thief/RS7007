# SWP30B sample memory: what the firmware tells us

Source: V1.22 OS image (flash 0x193C5C, "sample RAM probe"), run on the emulated SH-3 against the
SWP30 model with `build/swp_probe flash.bin --simm 0,8,16,32,64`. Schematic page: IC58.

## IC58 is not the sample RAM
IC58 is an OKI M514260C-60J (schematic says "DRAM 4M 70ns"; the fitted part is the 60 ns grade), a 4 Mbit fast-page-mode DRAM, 40-pin SOJ, 16 bits wide (DQ1-16 = RD[2]-RD[17], LCAS/UCAS tied),
address RA[0]-RA[8] multiplexed: 256K x 16 = **512 KB, 18 address bits**. That is exactly the
chip's *reverb/effects RAM* (`m_reverb_ram`, 18-bit space of 16-bit words, 512 KB; also the
default in the MAME driver). Sample RAM is a different, larger memory (see below). No schematic
page for it has been seen yet.

## How the firmware sizes the sample RAM
Wave memory is reached through chip registers (byte offsets from 0x14000000):
`0x11C/0x11E` address hi/lo, `0x19C/0x19E` word count, `0x21C` command (`0x9000` read, `0x5000`
write), `0x21E` busy, `0x29C/0x29E` data. `0x69C` is a DRAM configuration register, written with
`0xD1F0 / D1D0 / D1B0 / D170 / D0F0` for configurations 0 / 4 / 8 / 16 / 32 (one of bits 5-8
cleared). The routine writes a pattern to a word address, writes another one 0x100000 words
below it, reads back, and tests the neighbour 0x400 words up. Its result goes to
`[0x8C5B934C]` (start, in chip words) and `[0x8C5B9350]` (size, in chip words), and the OS
later computes `start + size + 0xFF00` (`flash 0x180402`) as the end pointer. In every case
start + size = **0x2000000**, the top of the 25-bit space:

| outcome | flag `[8C5B9348]` | start | size (words) | size (bytes) |
|---|---|---|---|---|
| default / nothing found | 0x00 | 0x1F00000 | 0x100000 | 4 MB |
| config 4 | 0x04 | 0x1D00000 | 0x300000 | 12 MB |
| config 8 | 0x08 | 0x1B00000 | 0x500000 | 20 MB |
| config 16 | 0x10 | 0x1700000 | 0x900000 | 36 MB |
| config 32 | 0x20 | 0x1000000 | 0x1000000 | 64 MB |

So the DRAM window is chip words 0x1000000-0x1FFFFFF (the MAME model's own comment says the
same), and **sample RAM sits at the top of it: start = 0x2000000 - size/4**. The old assumption
(RAM at 0x1000000 whatever its size) was wrong for everything but 64 MB.

## The unit's actual configuration (from the owner)
4 MB soldered on (IC74 + IC77) and two SIMM slots. With 2 x 32 MB (64 MB) installed the soldered
RAM is ignored, which matches the firmware's 64 MB outcome (flag 0x20, `0x1000000` / 4 x 16M
bytes) being a whole-window result. The other outcomes then read naturally as the soldered 4 MB
plus a smaller SIMM set: 4 + 8 = 12, 4 + 16 = 20, 4 + 32 = 36 MB (inferred, not verified).
The emulator defaults to this unit: `Swp30Port` starts with `set_sample_memory(4, 64)`; the boot
tool takes `--swp-simm MB` (0, 8, 16, 32, 64) and `swp_probe` takes `--simm MB,...`.

## Check against the model
With the sample RAM top-aligned, the unmodified firmware routine reaches its own recorded values
for no SIMMs (4 MB soldered only, default branch), 32 MB of SIMMs (flag 0x10, `0x1700000` /
`0x900000`) and 64 MB (flag 0x20, `0x1000000` / `0x1000000`). With a flat overlay alone it cannot reach the 12 MB and 20 MB outcomes (8 and 16 MB SIMM sets).

### Update: the SMI-keyed view (all five outcomes reached)
The owner's analysis (`RS7000_sample_RAM_probe.md`, `tools/ram_probe_model.py`) pins down what the probe needs: it
reprograms the sample-DRAM controller (IC63, the "SMI", byte registers at `0xB8040000-07`, register 1 = `0x10` | one-hot
size bit; verified against flash `0x193BBC`) before each try, writes a pattern at P1 and zeros 4 MB below, reads P1 back
(T1) and reads P1 + 0x400 words (T2, an alias test). 20 MB = T1 passes and T2 aliases under geometry 32; 12 MB = T1 fails
under 32, then passes with an alias under 16. Aliasing alone cannot make 12 MB (swept over 100 000 geometry
combinations): the 8 MB and 32 MB SIMMs have to be invisible under geometry 32.
`Swp30Port` therefore keeps the RAM flat while the SMI geometry matches the installed RAM, shows a small scratch view
in which word-address bit 10 is not decoded for (20 MB, geometry 32) at `0x01000000` and (12 MB, geometry 16) at
`0x01800000`, and shows nothing for every other mismatch. This is the behaviour the probe needs, not a model of the
real controller or SIMM. `swp_probe` (the real routine on the emulated SH-3) now gives flag 0x00 / 0x04 / 0x08 / 0x10 /
0x20 for 0 / 8 / 16 / 32 / 64 MB of SIMMs, each with the window start and length of the table above. The MAME driver
is not changed (flat 64 MB, which gives 0x20).

## Still open
* The 12 / 20 MB combinations (8 / 16 MB SIMM sets) are inferred, and the alias/hidden views are behavioural, not derived from the real controller.
* Whether a write to 0x00F00000 (outside the DRAM window) is ignored, aliased or reaches wave-ROM space.
* The register meaning of `0x69C` is inferred from the values only.
