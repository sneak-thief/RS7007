# IC57 "SSI" (gate array SLA512TH)

Sources: the schematic crop of IC57 supplied by the owner (pins read off the image), the owner's statement that
the part is a **gate array, SLA512TH**, and a survey of the firmware's accesses to its register window
(update file 0532OS_.PGM, flash image offsets). No datasheet exists for a customer-specific gate array, so
everything about what the registers *do* is inference. Tags: **[S]** read from the schematic, **[F]** seen in
the firmware, **[I]** inferred.

## What the pins say [S]

208 pins. The groups, with the CPU-side ones first:

| Group | Pins | Reading |
|---|---|---|
| CPU address `CA0-CA11` | 8-19 | wired to CPU address bits `CA[1]`-`CA[12]` (labels `CA[1]`..`CA[12]`): **halfword registers, 12 address bits = 8 KB window** |
| CPU data `CD0-CD15` | 22-29, 32-39 | 16-bit data bus, wired to `CD[0]`-`CD[15]` |
| `CSN`, `WRN`, `RDN` | 42, 43, 44 | chip select (the `/SSI` strobe at CS5 + 0x40000 [F]), `/CWR-S`, `/CRD-S` |
| `ICN` | 45 | the SWP-RES net (CPU PE6); reset [I]; the CPU side is high = asserted per the real boot (the pin may be inverted by this chip) |
| `IRQN` | 46 | **interrupt request output** to the CPU (the wire leaves to the left; the CPU pin is not in the crop) |
| `SCANEN`, `ATPGEN`, `TEST0-3`, `TSTEN` | 4, 5, 47-50, 63 | scan/test pins; tied off |
| `MCLK` | 72 | master clock from X5 (DS0751S, **33.8688 MHz** = 768 x 44.1 kHz) |
| `QCLK`, `QCLKN`, `MELI`, `MELO`, `SYID`, `SYDSMI`, `SSEL` | 56-62 | clocks and small serial links; `MELI[4]`/`MELO[0]` are nets (`R227`, `R221` 68 ohm in series); `SYDSMI` runs to a 68 ohm resistor `R372` and a net further down |
| `S1A S1B S1Y`, `S2B S2Y` | 66-71 | serial-audio selector pins (two A/B -> Y style selectors) |
| digital audio in | 200-206 | `DIR256`, `DIR64`, `DIRSYN`, `DIRDT` (a digital-audio receiver: 256 fs clock, 64 fs bit clock, word sync, data), `SWP256` (the SWP30's 256 fs clock) at `CK256`, `WCLKI`, `DACI` |
| digital audio out | 191-197 | `DACO` -> `DACOS`, `DACWCK`, `DACBCK`, `DAC256` (DAC serial feed), `MUTEN`/`OPMUTE`, `DIRERR` (receiver error in), `DITWCK` (digital transmit word clock) |
| memory side | 129-132, 135-152, 160-188, 75-91, 94-102, 110-128 | `HMA0-24` + `HMD0-15` and `LMA0-24` + `LMD0-15` (two 25-bit address buses with 16-bit data each) plus `MRASN`, `MCASN`, `MOEN`, `MWEN` (68 ohm series resistors `R368`-`R371`) |

Supplies: 3.3 V ("+3.3-F") on `LVDD`, 5 V on `HVDD` for the audio side. Tied-off NCs are not listed.

## What it appears to be [I]

1. **A CPU-bus slave** with 4096 halfword registers, a reset, and an interrupt output.
2. **A digital-audio router** between the SWP30B's serial output, a digital-audio receiver, the DAC(s) and the
   digital transmitter, with mute. This is what the name SSI ("serial something interface") and the `DIR*/DAC*/S1*`
   nets suggest. The AK4393 itself has its own control (see the to-do), and the MIDI pins are not here.
3. **A memory-side interface for the wave memories.** 25 address bits is exactly the SWP30B's wave-bus word-address
   width, and two 16-bit data halves make the 32-bit word; `MRASN`/`MCASN`/`MWEN`/`MOEN` are DRAM strobes. The
   straightforward reading is "H" = the high half-word memory (IC68 side) and "L" = the low half (IC65 side), which
   would also fit the wave-ROM interleave guess (IC65 low, IC68 high). The `H`/`L` split is an inference from the
   names; nothing in the crop shows what the buses connect to.

The firmware's register use (below) fits item 3 as well as item 2: it programs address/length pairs and waits for a
completion flag, like a block mover.

## Register window [F]

Window: `0x14040000` (accessed through the P2 alias `0xB4040000`), halfword registers; only offsets below `0x800` are
used. 0x20-byte-stride register groups are the same shape as the SWP30B's own wave-access registers (`+0x1C/+0x1E`,
`+0x3C/+0x3E` ... halves of one 32-bit value). Offsets found as literal-pool constants in the firmware:

| Offsets | Where used (flash offset) | Notes |
|---|---|---|
| `0x020-0x02E`, `0x040-0x04E`, `0x060-0x06E`, `0x080-0x08E` | `0x194240`-`0x194304` | **four banks of 8 halfwords**, written one after another from a RAM shadow table at `0x8C5B93xx` (a bulk "restore all parameters" routine) |
| `0x0A0-0x0AC`, `0x0C2-0x0CC` | `0x194334`-`0x1943AC`, `0x194624`-`0x194648` | two smaller groups, same shadow-copy style |
| `0x004`, `0x01C` | `0x193F20`-`0x193F28`, `0x1944C0`, `0x194688` | |
| `0x204`, `0x206`, `0x208`, `0x20C`, `0x20E`, `0x210`, `0x21C` | `0x193F30`-`0x193F70`, `0x10D2DC`... | control block; **`0x206` is a command register** (see below), `0x204` takes a value composed in a shadow word at `0x8C5B93B0` |
| `0x23C/E`, `0x25C/E` | `0x195B08`-`0x195B14` | 32-bit values as two halves |
| `0x27C/E`, `0x29C/E`, `0x2BC/E`, `0x2DC/E`, `0x2FC/E`, `0x31C/E` | `0x10D2E8`-`0x10D450`, `0x1958A0`-`0x1958C8`, `0x195B18`-`0x195B24` | **six 32-bit parameters** (high half written first, then low half) |
| `0x33C/E`, `0x35C/E`, `0x37C/E`, `0x39C/E`, `0x3E0-0x3E4` | `0x195E84`-`0x196158`, `0x1962E4`-`0x196304` | four more 32-bit parameters |
| `0x61C/E`, `0x63C/E` | `0x109ED0`, `0x109FD4`, `0x10D930`-`0x10D94C`, `0x195B2C`, `0x1959C4` | |
| `0x7FE` | `0x10D458`, `0x10D508`, `0x10D73C`, `0x10D824`, `0x10D998`, `0x1958D0`, `0x195B30` | **status register, polled** |

`0x14040080` (non-aliased, at `0x10DD94`) and a few `0x1404xxxx` values in later flash are probably data, not
addresses; they were not checked.

### The transfer routine at `0x10D2FC` [F]

Arguments: `r4` = a 24-bit address (masked with `0x00FFFFFF`, then shifted left once), `r5` = a length/flag value,
`r6` = a mode 0-3. It then:

1. builds a command word in the shadow at `0x8C5B93B0`: clears bits 13-12 (`& 0xCFFF`) and ORs `0x2000` for modes
   1 and 2, `0x3000` for mode 3 (mode 0 leaves them clear), and writes it to **`0x204`**;
2. writes 32-bit register pairs (high half first), chosen by mode: **`0x2BC/E` and `0x2DC/E`** for modes 0, 1 and 3,
   **`0x2FC/E` and `0x31C/E`** for mode 2 (the same value) and for mode 3 (the address plus `r5`). The values written
   are `r4` and `r5 >> 1`. Each halfword write is followed by a dummy read, see below;
3. writes **`0x1000` to `0x206`**, which looks like the start command;
4. **polls `0x7FE`**: for modes 2 and 3 it loops while bit 0 is **set** (waiting for it to clear); for the other
   modes it loops while bit 4 (`0x10`) is **set**.

A second routine (ending at `0x10D2C2`) loads `0x27C/E` and `0x29C/E` the same way and writes **`0x0100` to `0x206`**.
A third one (`0x10D490`) waits on `0x7FE` for a caller-supplied bit to become **set**, then for bit `0x0100` to become
**set**, then writes `0` to `0x206`, `0x8080` (via a shadow at `0x8C5B93BA`) to `0x20E`, and clears bit 11 of a CPU
register at `0xFFFFFF66`.

Between every register write the code does a dummy halfword read of **`0xB400021E`**, the SWP30B's wave-bus busy
register (`+0x21E`), and stores the result in RAM. That looks like a bus-settling delay or a deliberate stall until the
SWP30B is not busy; either way it ties the two chips' accesses together.

## Consequences for the emulation

* The current harness and driver treat the window as a plain read-back latch (the driver logs). **That can hang the
  OS**: one poll waits for bits in `0x7FE` to become *set* (`0x0100` and a caller-supplied bit), others wait for bit 0
  or bit 4 to clear. A latch that reads back zero satisfies the clear-polls but never the set-polls. When the OS gets
  that far, `0x7FE` needs a "done" value (at least `0x0100` set, bits 0 and 4 clear) until the real meanings are
  known.
* Do not model the audio routing before the DAC path matters. A plain "ready" status is enough to run the OS.
* The transfer engine is the part worth modelling if the OS shows it moving real data (look at what the source and
  destination addresses are once the kernel is running; they could be the wave memories, the sample RAM or the CPU's
  own SDRAM).

## Open questions (what would settle them)

1. ~~Where `IRQN` goes on the CPU~~ answered below (IC29 pin 17, then the CPU net `IRQ0`); still open: which CPU pin the
   `IRQ0` net is on (IRQ0 or IRL0 mode, ICR1) and what the firmware does with it.
2. What `HMA`/`HMD`/`LMA`/`LMD` connect to on the far side (the SWP30B's wave-bus pins, or the wave ROM, or the SIMM
   sockets): crops of IC65/IC68 (wave ROM) and the SIMM sockets.
3. The bit meanings of `0x206` and `0x7FE`: a run of the OS to the first poll with the access trace
   (`--swp-trace` style logging for this window is not wired yet).
4. Whether the 4 x 8-halfword banks at `0x020`-`0x08E` are per-channel audio-routing/volume values (their shadow table
   in RAM would show the initial contents).

## IRQN and the IC29 buffer [S, owner + crop]

The owner states that **IRQN (IC57 pin 46) goes to pin 17 of IC29**, an HD74LV245AT octal bus transceiver on 3.3 V
("BUFFER" on the schematic). In the crop of IC29:

* `T/R` (pin 1) and `OE` (pin 19) are both tied to ground (the net also carries the decoupling capacitor C99 and
  the GND pin), so the part is **always enabled and passes B to A** (inputs on the B pins, outputs on the A pins).
* **B1 (pin 17) is the flag `SSI-IRQ` (active low)**, so the interrupt travels B1 -> **A1 (pin 3)** -> one 100 ohm
  element of the resistor array RA30 -> the net **`IRQ0`**, a CPU interrupt input. That makes the SSI's interrupt the
  CPU's IRQ0 (level, active low as long as the SH7709S pin is in its default state; `ICR1`/`IRR0` decide level or edge).
* All eight pairs, with the owner's answers to the open points (**the left-hand thick bus is the CPU pins; `LP` is on B3,
  `SPC-IRQ` on B2, `SSI-IRQ` on B1, and B0 is `RES-A`**):

| IC29 | B side (pin) | A side (pin) -> series resistor -> CPU net |
|---|---|---|
| 0 | 18: **`RES-A`** (system reset) | 2 -> RA30 -> **`RESETP`** (CPU power-on reset input) |
| 1 | 17: **`SSI-IRQ`** (IC57 IRQN, active low) | 3 -> RA30 -> **`IRQ0`** |
| 2 | 16: **`SPC-IRQ`** (active low) | 4 -> RA30 -> **`IRQ1`** |
| 3 | 15: **`LP`** (the LCD controller's line pulse) | 5 -> RA30 -> **`IRQ2`** |
| 4 | 14: `PTE5` (CPU port E bus) | 6 -> RA31 -> not connected |
| 5 | 13: `PTE4` | 7 -> RA31 -> not connected |
| 6 | 12: **`PTE7`** | 8 -> RA31 -> the flag **`DAC-RES`** ("to DM2/2 J-2") |
| 7 | 11: flag `DIRCDO` | 9 -> RA31 -> **`PTG3`** |

What this settles:

* **Interrupts:** `IRQ0` = the SSI (IC57), `IRQ1` = `SPC-IRQ` (whatever `SPC` is; most likely the other
  custom chip on the board), `IRQ2` = **the LCD line pulse**. `LP` is the SED1335's per-line latch pulse, so the CPU gets
  an interrupt for every LCD line, about 64 x the frame rate (roughly 4.5 kHz at 70 Hz), if the OS enables IRQ2. It may be
  the system's periodic time base. `RES-A` through B0/A0 is the power-on reset to the CPU's `RESETP`, so the reset
  buffer explanation is simply "reset passes through this part".
* **The earlier `PTG3 = DAC-RES` reading was wrong.** With `T/R` low the part passes B to A: **`DAC-RES` is driven by
  `PTE7`** (through B6/A6), and **`PTG3` is an input that reads `DIRCDO`** (B7/A7), not an output. `PTE4` and `PTE5`
  go in on B5/B4 but nothing is connected on A5/A4, so those two pins are used elsewhere on the bus (the firmware's
  PE4/5/7 bit-bang at flash `0x194700` may be a serial control port to the DAC module, with PE7 doubling as
  `DAC-RES`; unverified).
* The driver now says so: `DAC-RES` on PE7 (logged), `PTG3` an input (still reads high), the interrupts documented
  but not wired (the SSI has no model yet, and `sed1330_device` does not output `LP`; wiring `LP` to `IRQ2` needs a
  line-pulse source: 64 per frame, or derived from the screen's line timing).

The firmware side that is certain: it polls `0x7FE` rather than waiting for an interrupt in the routines surveyed above,
so the SSI interrupt may only be needed for audio or transfer completion later on.

## The wave-memory port (modelled, 2026-10-15)

Loading anything that contains samples (a pattern, an ALL file) hung at "Loading..." (and "Executing" after an abort)
because the window was an open bus: the OS's copy loop waits for a FIFO-full bit in `0x7FE` to clear. Read off the
OS's routines (RAM `0x8C1859D0` write, `0x8C185780` read, i.e. flash `0x1959D0` / `0x195780`) [F for the register use,
I for the meanings], and now modelled in `include/rs7000swp/ssi.hpp`:

| Register | Write session (`0x206` = `0x0100`) | Read session (`0x206` = `0x1000`) |
|---|---|---|
| stream A address / count | `0x23C/E` / `0x25C/E` | `0x2BC/E` / `0x2DC/E` |
| stream B address / count | `0x27C/E` / `0x29C/E` | `0x2FC/E` / `0x31C/E` |
| data A / B | `0x61C` / `0x61E` (16 bits per write) | `0x63C` / `0x63E` |
| status `0x7FE`, OS waits while set | b13 / b9 = A / B FIFO full | b4 / b0 = A / B FIFO empty |
| status `0x7FE`, OS waits until set | b12 / b8 = A / B finished | |

* `0x204` carries the mode (`0x0100`/`0x0200`/`0x0300` for writes, `0x1000`/`0x2000`/`0x3000` for reads; modes 1 = A,
  2 = B, 3 = both, alternating A then B). `0` to `0x206` ends the session.
* Addresses count 16-bit samples within the 64 MB DRAM window: sample address `h` is SWP30 word `0x1000000 + h/2`,
  the even sample in the low half. Counts are 32-bit words. A stereo block goes as A at `h` and B at `h + length`.
* Checked with the owner's `AUTOLD_1.R2A` / `.R3A` loaded from a SCSI image: 526 B-stream blocks, 1 814 842 samples,
  starting at address 0; every block is byte-for-byte the R3A's big-endian sample data; the voices of the loaded
  pattern then play from exactly those DRAM addresses (`0x10A8288`..`0x10BDA1B`). The load ends with "Completed".
* Outside a session every register reads all ones, as before (the boot-time position wait needs it), so the boot is
  byte-identical to the open-bus version.
* The FIFOs never fill or run dry in the model (each write lands at once). The audio-routing side of the chip, its
  interrupt and the other transfer modes are still not modelled.

## Recording (resampling)

The OS records the tone generator's output (STEREO OUT RESAMPLING) through IC57 (start RAM 0x8C185D34, poll
0x8C185EA4, stop 0x8C185F48; all [I]):

| Register | Use |
|---|---|
| `0x33C/E`, `0x35C/E` | stream A: start sample address, count in 32-bit words (2 samples each). Reading `0x33C/E` gives the current address |
| `0x37C/E`, `0x39C/E` | stream B, the same |
| `0x204` bits 1-0 | `10` stereo (A = MELO 0 left, B = MELO 1 right), `01` B only, `00` A only |
| `0x206` bit 0 | run; the addresses are taken when it is set |
| `0x206` bit 1 | loop: wrap at the end (the pre-trigger ring); without it the recording stops at start + 2 x count |
| `0x3E0` / `0x3E2` / `0x3E4` | sample of the largest size since the last read (signed) of A (or of B when B records alone) / of B's input / of the mix; the OS uses their size for the meters and the level trigger (the trigger compares the top 7 bits with TRIGGER LEVEL) |

At power-on the OS records 221 words (442 frames) at sample address 0x01FFFE00 and waits for the end address
(0x8C16F0F8). While it waits for a trigger it keeps a 2205-word stereo ring at A = 0, B = 0x00FFFF00 (`0x0003`);
when the trigger comes it starts the real recording one-shot.

### Channels and mono types (2026-10-31)

IC57 records the SWP30B's **MELO 0 / 1** with either source: with A/D INPUT the OS routes the A/D converter (MELI 0/1)
there through the chip's mixer, with STEREO OUT RESAMPLING the whole tone generator. The TYPE is set by that routing,
not in IC57. Stream A = MELO 0, B = MELO 1; `0x3E0` = the peak of A, or of B when B records alone; `0x3E2` = B's
input. Mono L and Mono L+R record A alone (`0x2290`), Mono R B alone (`0x2291`), and the OS reads `0x3E0` for the meter
and LEVEL trigger of every mono type.

The OS decides which stream is left with a test at power-on (A alone records the test signal on MELO 0, or not; RAM
`0x8C5B6870`) and adapts everything to the result. See `docs/AUDIO_INPUT.md` ("Channels"). Until 2026-10-30 the
emulator made that test fail, which led the OS to the swapped wiring and Mono L to the silent side; the 2026-10-30 fix
followed the swapped wiring, the 2026-10-31 model makes the test pass.

### Resampling source (0x004)

| 0x004 | When |
|---|---|
| `0x002E` | normal play, and after leaving sampling |
| `0x006E` | record page, SOURCE = A/D INPUT |
| `0x0A6E` | record page, SOURCE = STEREO OUT RESAMPLING |

Bit 4 (0x0010) is **MUTEN** (pin 195, active low, to OPMUTE: the AK4393's SMUTE and the shunt transistors at the jacks)
[F, I]. The OS's routing routine (flash `0x1943B0`) sets it (`0x003E`), waits about 10 ticks, writes the new routing to
`0x01C` with interrupts masked, waits about 10 ticks again and writes the new source bits with bit 4 clear; the start of a
recording (`0x196160`) sets it too, and the next routing change clears it. IC57's first write at power-on (`0x002E`)
leaves it clear. That bit 4 drives pin 195 itself (and not some internal gate) is inferred from this use, not measured.
`Ssi::muten()` reads it (a 0x004 still 0, before IC57's first write, counts as muted), and the plug-in's output DAC model
(README_VST3.md, `Machine::set_output_mutes`) mutes the outputs with it.

With bit 11 set the OS mixes the tone generator to MELO 0/1 (the DAC pair from the MEG goes silent); IC57 records
that pair and sends it on to the outputs. The emulator treats bit 11 as "MELO 0/1 to the outputs and the recorder".
