# Filter and volume glides

On the SWP30B a new filter cutoff or voice volume does not take effect at once: the chip glides to it at a rate the
OS writes beside the value. The OS picks each rate from how far the value has to go, and to know that it asks the chip
where the glide is now. This note records how that was found and what the emulator does (SWP30 core change 18,
`third_party/s-mu2000/README.md`; the cutoff glide itself is change 17, from tarboh's MU2000 measurements).

All of it was traced with OS V1.22 in the emulator, the AUTOLD pattern playing, using `RS7000_SWP_RECORD` (every
register access the chip gets, in order) while the FILTER CUTOFF and TRACK VOLUME knobs were swept (pot slots 5 and 2,
a new value every 50 ms for 8 s).

## What the OS reads

Before a cutoff or volume change the OS writes `0x100`, `0x200` or `0x300` plus the voice number to register 0x4E
(slot 01, register 0x0E, the internal-port address) and reads register 0x4F twice. In one 30 s recording it did so
21,340 times for port 1, 21,390 for port 2 and 21,390 for port 3, besides ports 0 and 4 (the envelope and the pitch
EG, already answered). The core answered ports 1–3 with 0.

## What the OS makes of the answer

The core was built once more with ports 1–3 answering a fixed value, and the sweep repeated. For each port read, the
next writes to that voice give the new value and the glide code the OS chose:

| Port 2 answers | Cutoff target where the code is smallest | Codes away from it |
|---|---|---|
| 0 | 2047 (the top) | 71–97, growing as the target falls |
| `0x1FF8` | 1024 | growing on both sides of 1024 |
| `0x0FF8` | 1536 | growing on both sides of 1536 |

So the OS reads ports 2 and 3 as **2047 − (value >> 3)**: the cutoff, inverted, in the top 11 of 14 bits. Port 3
behaves the same for filter 2 (slot 02 target, slot 03 code). Port 1 answering `0x2000` puts the smallest volume codes
at a target of 128: the OS compares **bits 6..13** with the new volume (slot 09's low byte), so port 1 is the volume
on the same 14-bit attenuation scale as port 0's envelope level.

## The OS's tables

With the answer fixed, each change gives one (distance, code) pair. The 118 distinct pairs for the cutoff fit one
256-byte table, indexed by distance / 8, and exactly one place in the flash dump holds all of them: offset
**0x30FABC**. The volume pairs (code in slot 05's bits 8..11) match the 256 bytes at **0x30FCBC** (124 of 125 pairs;
the pairing in the recording is noisier there).

With tarboh's measured cutoff glide rate, (8 + m) << (e + 2) / 65536 of a cutoff step per sample for code e.m, every
entry of the cutoff table arrives in about **7–12 ms**: 9.3 ms for the smallest distances, 6.6–8 ms in the middle,
12.4 ms for the largest. The RS7000 aims for the same ~10 ms as the MU2000. For the volume table, a rate of
2^(code − 8) of the 14-bit attenuation per sample makes every entry arrive in about **5–9 ms**; that rate is the
emulator's assumption.

## Before and after

With ports 1–3 answering 0, the OS saw every cutoff at the top and every volume at full: it picked codes for much
larger distances than the real ones, and each change arrived in about 0.1–1 ms. On the same knob sweep the cutoff
codes were 71–97 and the volume codes 11–13; with the ports answered they are 47–77 and 6–12.

## What the emulator does now

* Ports 1, 2 and 3 return where the volume and the two cutoff glides are.
* The global volume glides to a newly written value at the slot 05 rate (inferred, above), starting from the written
  value at key-on. Code 0, which the RS7000 never writes, keeps the jump.
* Filter 2 keeps tarboh's 1.5 times filter 1's rate (measured on a MU2000).

## Open

* **A recording of the unit:** a held note at full resonance with fast cutoff knob moves, and a quick TRACK VOLUME
  move on a held note. It would confirm the ~10 ms, the volume rate and filter 2's factor (the OS picks filter 2's
  code from the same table as filter 1's, which suggests the same rate).
* Bit 15 of port 1 (reads 0), and slot 05's bits 7, 14 and 15, which the OS always sets.
