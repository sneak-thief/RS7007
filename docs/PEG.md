# Pitch EG speed

The emulator's pitch EG ran four times too slowly. Found and fixed 2026-11-03 against the owner's RS7000 (OS V1.22).

## The test

Pattern PEG (the owner's), track 13 on 012 TriSineA: system exclusive `F0 43 10 6A 10 0C 2B vv F7` (PEG ATTACK of
track 13, `vv` = 0x40 + value) sets attack 0, 10, 20, 30 and 63 in turn, and each is followed by C1 and C3, one bar
each. The internal sequencer's system exclusive does not reach the internal tone generator, so on the unit:

1. UTILITY twice, F4: TG PARAM OUT = OUT A.
2. A cable from MIDI OUT A to MIDI IN.
3. Track 13, SETUP four times: OUT CHANNEL OFF (otherwise every note plays twice: from the track and back through
   the cable).

The take is a resampling (`PEG.WAV`, 44.1 kHz). The emulator does the same with `--midi-thru-a` (the cable) and
these keys after the pattern is loaded:

```
--key 3F@1320M+3M --key 3F@1340M+3M --enc 3-@1350M           UTILITY x2; ECHO BACK THRU A -> OFF (see below)
--key 3B@1360M+3M --enc 0+@1380M                             F4; TG PARAM OUT OFF -> OUT A
--key 3C@1400M+3M --key 04@1410M+20M --key 14@1418M+4M       PATTERN; track 13 (TRACK SELECT held)
--key 2E@1440M+3M ... x4, --enc 3-@1520M ... x13             SETUP x4; OUT CHANNEL 13 -> OFF
--key 3C@1620M+3M --key 44@1640M+3M --midi-thru-a            PATTERN, PLAY
```

**ECHO BACK:** a cold-booted emulator has UTILITY > MIDI Setup 1/2 > ECHO BACK = THRU A, which sends what comes in
back out of OUT A; with the cable that is an endless loop of the first message. The owner's unit evidently has it
OFF, so the emulator run turns it off.

## What the OS writes

Per voice (TriSineA uses two), before the key-on the start level `0x3F56` (-170, -199 cents; 1024 to the octave) into
slot 0x10, after it the target 0 and the rate into slot 0x0B:

| PEG ATTACK | 0 | 10 | 20 | 30 | 63 |
|---|---|---|---|---|---|
| slot 0x0B | `0xC800` (no start offset) | `0xBB00` | `0xA300` | `0x8B00` | `0x8000` |
| rate (bits 14-8) | 0x48 | 0x3B | 0x23 | 0x0B | 0x00 |

Bit 15 is set on every rate OS V1.22 writes, the release rate `0xFF00` included.

## The fix

The core (S-MU2000) steps the pitch EG through the volume EG's table 16 steps down, a quarter of the speed, tuned on
MU2000 voices. With bit 15 set it now uses the table as it is (RS7000 patch 16 in `third_party/s-mu2000`). The climb
from -199 cents:

| PEG ATTACK | 10 | 20 | 30 | 63 |
|---|---|---|---|---|
| before | 44 ms | 356 ms | 2.84 s | 7.85 s |
| now | 11 ms | 89 ms | 711 ms | 1.96 s |

Pitch against time on the unit and the emulator, cents from C1 / C3, ten notes, 0-1200 ms: **0.3 cents rms** now,
53 cents before. For example PEG ATTACK 30, C3:

| ms | 10 | 100 | 300 | 600 | 800 |
|---|---|---|---|---|---|
| unit | -194 | -170 | -114 | -31 | 0 |
| before | -197 | -191 | -177 | -157 | -143 |
| now | -193 | -169 | -113 | -31 | +1 |

`swp_tests` "pitch EG rate range bit" checks 89 ms with bit 15 and four times that without.

Open: whether the MU2000's OS writes bit 15 too; if it does, S-MU2000's -16 would want a second look.
