# RS7000 sample-RAM size probe: what the 12 MB and 20 MB branches need

Source: RS7000 OS v1.22 image. ROM addresses; runtime = ROM - 0x10000 + 0x8C000000.
Executable replica and checks: `ram_probe_model.py`.

## 1. What the "12 MB" and "20 MB" branches are
The probe (ROM 0x193C48, called from the init sequence, literal at ROM 0x14F170) ends in one of five
outcomes. It stores a flag byte at RAM 0x8C5B9348 and a RAM window (start, length in 32-bit dwords) at
0x8C5B934C / 0x8C5B9350:

| Flag | start (dword addr) | length (dwords) | = bytes | Meaning |
|---|---|---|---|---|
| 0x00 | 0x01F00000 | 0x100000 | **4 MB** | on-board RAM only, no SIMM |
| **0x04** | 0x01D00000 | 0x300000 | **12 MB** | 4 MB on-board + 8 MB SIMM |
| **0x08** | 0x01B00000 | 0x500000 | **20 MB** | 4 MB on-board + 16 MB SIMM |
| 0x10 | 0x01700000 | 0x900000 | 36 MB | 4 MB + 32 MB SIMM |
| 0x20 | 0x01000000 | 0x1000000 | 64 MB | 64 MB SIMM (window capped at 2^24 dwords) |

All windows end at 0x02000000, i.e. the RAM is top-aligned in a 64 MB (2^24 dword) window at
0x01000000-0x01FFFFFF, with the 4 MB on-board RAM at the very top. Your 12 MB and 20 MB are flags 0x04
and 0x08. The SIMM sizes (8 and 16 MB) follow from total minus 4 MB; the 72-pin-SIMM interpretation is my
inference. [ROM: table and region arithmetic]

## 2. The probe, exactly
Addresses are SWP30 dword addresses, accessed through the wave-memory read (ROM 0x1955CC) and write
(ROM 0x195650) routines that split the address into SWP30 registers 0xB400011C/011E. Every try starts by
programming the controller with `cfg(code)` (ROM 0x193BBC: registers 0xB8040000-07) and `swp(code)`
(ROM 0x193ADA: SWP30 register 0xB400069C). Patterns: **B** = dword 0xAA55,0x55AA, **A** = dword 0.

| Try | cfg/swp code | write B at P1 | write A at P0 | read |
|---|---|---|---|---|
| 1 | 32 | 0x01000000 | 0x00F00000 | T1: read P1 == B ?  then T2: read P1+0x400 == B ? |
| 2 (only if T1 failed) | 16 | 0x01800000 | 0x01700000 | T1: read P1 == B ?  then T2: read P1+0x400 == B ? |

P0 is always P1 minus 0x100000 dwords (4 MB). T2 reads an address that was never written: if it returns B,
address bit 10 (0x400 dwords) is not decoded, an alias.

| Outcome | Condition | Final cfg |
|---|---|---|
| **20 MB (0x08)** | try 1: T1 passes **and** T2 aliases | 8 |
| 64 MB (0x20) | try 1: T1 passes, T2 does not alias | 32 |
| **12 MB (0x04)** | try 1: T1 fails; try 2: T1 passes **and** T2 aliases | 4 |
| 36 MB (0x10) | try 1: T1 fails; try 2: T1 passes, T2 does not alias | 16 |
| 4 MB (0x00) | try 1: T1 fails; try 2: T1 fails | 0 |

Controller values written (ROM 0x193BBC / 0x193ADA), in case an emulator keys on them:

| code | 0xB8040000 | 0xB8040001 | 0xB8040004 | SWP30 0xB400069C |
|---|---|---|---|---|
| 0 | 0x00 | 0x10 | 0x00 | 0xD1F0 |
| 4 | 0x00 | 0x11 | 0x05 | 0xD1D0 |
| 8 | 0x02 | 0x12 | 0x0F | 0xD1B0 |
| 16 | 0x09 | 0x14 | 0x05 | 0xD170 |
| 32 | 0x17 | 0x18 | 0x0F | 0xD0F0 |

(0xB8040002 = 0, 0xB8040003 = 3, 0xB8040005-07 = 0 in every case. 0xB8040001 is 0x10 plus a one-hot size bit;
in 0xB400069C one of bits 8..5 is cleared per size, bit 5 for code 4 up to bit 8 for code 32. What these
registers do inside the hardware is not in the firmware.)

## 3. What aliasing is needed
Reaching **20 MB (0x08)** under cfg 32:
- read-back of P1 = 0x01000000 returns B although 0x00F00000 was written with zeros afterwards, and
- 0x01000400 returns B as well (address bit 10 ignored).

Reaching **12 MB (0x04)**:
- under cfg 32, P1 = 0x01000000 must **not** read back B (open bus, garbage, or the zero write at
  0x00F00000 destroyed it), and then
- under cfg 16, 0x01800000 reads back B, 0x01700000 (zeros) does not clobber it, and 0x01800400 returns B.

Two things follow:
1. **T2 is a column-address test.** Bit 10 is only ignored if the SIMM has at most 10 column lines while the
   controller is set up for more. The probe tells the SIMM types apart by the column width they show at that bit.
2. **12 MB cannot be produced by aliasing alone.** I swept over 100 000 combinations of controller and SIMM
   row/column geometry in which unconnected address lines are simply ignored: they only ever end in 4 MB,
   20 MB or 64 MB. Whenever any SIMM answers at all, T1 under cfg 32 passes, so try 2 is never reached.
   (`python3 ram_probe_model.py` re-runs the sweep.) For 12 MB (and 36 MB) the 8 MB (and 32 MB) SIMM has to
   be *invisible* in the cfg-32 geometry, a decode or chip-select mismatch rather than an alias. In
   standard DRAM terms the SIMMs that read back under cfg 32 (16 MB, 64 MB: 22 and 24 address bits) are the
   "symmetric" ones and those that do not (8 MB, 32 MB: 21 and 23 bits) are the "asymmetric" ones, which is
   suggestive but not proven.

## 4. What I could not determine
- The real aliasing of an RS7000 SIMM: it depends on the SWP30's address multiplexing and the SIMM, neither of which
  is in the OS image or the schematic pages I have. The model's controller-geometry table (`ctrl`) is an
  assumption, and with my guessed table an 8 MB SIMM lands on 20 MB and a 32 MB SIMM on 64 MB, the wrong
  branches.
- Whether a write to 0x00F00000 (outside the 0x01000000 RAM window) is ignored, aliases into RAM, or hits wave ROM space.
- Whether RAM 0x8C5B9348 is zero before the probe (it is OR-ed into, so BSS zero is assumed).

## 5. How to find out on a real unit
- **Read the result**: with the console, `db` at 0x8C5B9348 shows the flag byte (0x04, 0x08, ...) and the
  next 8 bytes the window start and length. That tells you which branch your SIMM reached, with no inference.
- **Probe leftovers**: `wd` at 0x01000000, 0x01000400, 0x00F00000 (or 0x01800000, 0x01800400, 0x01700000)
  shows what is in those SWP addresses after boot. The probe leaves B at P1 and zeros at P0, but the controller is
  then in the *final* config, not the one the probe used, and the firmware may have overwritten the area, so treat
  this as a hint only.
- **For an emulator**: implement the SWP-visible RAM so that the (cfg, installed SIMM) pairs behave as in the table in
  section 2, keyed on the value last written to 0xB8040001 (0x18 = cfg 32, 0x14 = 16, 0x12 = 8, 0x11 = 4,
  0x10 = 0). For 12 MB: cfg 32 reads back garbage at 0x01000000; cfg 16 stores B at 0x01800000 and 0x01800400
  returns the same data. For 20 MB: cfg 32 stores B at 0x01000000 and 0x01000400 returns the same data.
