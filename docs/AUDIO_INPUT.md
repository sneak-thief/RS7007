# Sampling input (A/D INPUT)

The RS7000's SAMPLING INPUT can now be fed from the computer, so sampling with SOURCE = A/D INPUT records real sound.
Added 2026-10-31. **[V]** = checked in the emulator or the firmware, **[I]** = inferred, **[?]** = open.

## Use

```
rs7000_boot ... --audio-in SOURCE [--audio-in-gain DB] [--audio-in-monitor 0|1] [--audio-in-through]
```

| SOURCE | What |
|---|---|
| `wasapi` / `wasapi:NAME` | Windows: the default recording device, or the first one whose name contains NAME (a name that matches nothing prints the list) |
| `wasapi-loopback` / `wasapi-loopback:NAME` | Windows: what an output device plays (sample another program). Not with the device the emulator itself plays to, or it records itself |
| `pulse` / `pulse:SOURCE` | Linux / WSL2: PulseAudio or PipeWire recording stream, default or named source (`pactl list short sources`; `<sink>.monitor` records what a sink plays) |
| `cmd:COMMAND` | Linux / WSL2: raw signed 16-bit little-endian stereo 44.1 kHz from COMMAND's stdout, e.g. `cmd:arecord -q -f S16_LE -r 44100 -c 2`, or `"cmd:ffmpeg -loglevel quiet -re -i song.mp3 -f s16le -ar 44100 -ac 2 -"` |
| `wav:FILE` / `wav:FILE,loop` | A WAV file (PCM 8/16/24/32-bit or float, mono or stereo, any rate; converted to 44.1 kHz). It starts from the beginning each time the A/D input opens, then plays once (silence after the end) or loops. One file frame per emulated sample: exact and repeatable, at any emulator speed |
| `sine:HZ[,DB[,L\|R]]` | A test tone, default 440 Hz at -12 dBFS, on both sides or one |
| `null` | Silence |

* `--audio-in-gain DB` (default 0, -60..+40) stands in for the unit's analog INPUT knob.
* `--audio-in-monitor 1` (default) plays the input on the outputs while the A/D input is open, as the OS routed it
  (TYPE = Mono L: left only, and so on). `0` turns that off, e.g. when recording from a loopback of the same device. [?]
* By default the input is only fed while the A/D input is open. `--audio-in-through` feeds it all the time: V1.22 also
  mixes MELI 0/1 into the normal output (about -24 dB) and the effects outside the record page [V: the OS's mixer
  settings; whether the unit really passes its input through is not known].
* **Live sources** (wasapi, pulse, cmd) need a real-time run: an `--audio` output (it paces the run), `--realtime`, or
  a panel page playing the sound. The input keeps about `--audio-latency` queued; when the emulator falls behind,
  old input is skipped, when it runs ahead, the input reads as silence. Both are counted in the summary at exit
  (`audio-in: ... frames read, captured, missing, skipped`).

**Sampling:** SAMPLING > SOURCE = A/D INPUT, choose TYPE (Stereo / Mono L+R / Mono R / Mono L), OK, then STANDBY.
The meters show the input. With TRIGGER MODE = LEVEL, recording starts when the input goes over the level: **the
level is compared with the meter's top 7 bits, so 64 means half of full scale** (-6 dBFS); a quieter source needs a
lower level, `--audio-in-gain`, or MANUAL trigger. With `wav:` the file restarts when the record page opens; give it
a second of silence at the start (time to press STANDBY), or use `,loop`.

## In the plug-in (RS7007 VST3 / CLAP / AU)

The plug-in has an optional stereo input bus, "Audio In" (off until the host routes something to it; an aux / side-chain
input, because the plug-in is an instrument). Each block, the host's input is taken to 44.1 kHz (`plugin/source/AdcIn.h`: a
Blackman-windowed sinc with its pass band at 0.454 fs, as the DAC model's; a 44.1 kHz host passes straight through) and queued with
`Machine::audio_input`. The machine gives the A/D converter one frame per sample period while the OS has the A/D input open
(IC57 `0x004` = `0x0040` bits, `Ssi::ad_input()`: the record page with SOURCE = A/D INPUT), starting from the newest frames
when it opens, and plays it on the outputs meanwhile (`Machine::set_audio_monitor`, on; `rs7000_boot`'s `--audio-in-monitor 1`).
No frames queued: the last frame dies away. More than about 190 ms queued: the oldest are dropped. The input is not
fed in normal play (the `--audio-in-through` case) and is not part of the saved machine state. Unity gain: full scale in the host
is full scale at the converter; TRIGGER LEVEL 64 is half of it.

## How it is wired [V: from the OS's register writes]

The A/D converter enters the SWP30B as serial input **MELI 0 (left) / MELI 1 (right)**. On the record page with A/D
INPUT the OS writes IC57 `0x004 = 0x006E` and routes MELI 0/1 through the chip's mixer to **MELO 0/1** according
to TYPE (SWP30 mixer registers of inputs 0x50 / 0x51, i.e. 0x870 / 0x8F0, route to output 0):

| TYPE | MELI 0 (left) | MELI 1 (right) | MELO 0 | MELO 1 | IC57 `0x204` |
|---|---|---|---|---|---|
| Stereo | `0x00FF`: to MELO 0 | `0xFF00`: to MELO 1 | L | R | `0x2292`, A + B |
| Mono L+R | `0x1010`: both, -6 dB | `0x1010`: both, -6 dB | (L+R)/2 | (L+R)/2 | `0x2290`, A alone |
| Mono L | `0x00FF` | muted | L | - | `0x2290`, A alone |
| Mono R | muted | `0xFF00` | - | R | `0x2291`, B alone |

IC57 records MELO 0/1, the same pair it records when resampling (`0x0A6E`, where the OS mixes the whole tone
generator to MELO 0/1). The emulator gives MELI the 16-bit input shifted left by 5, the scale at which the recorder
takes MELO back, so a full-scale input routed without attenuation records at full scale [I: the unit's analog input
level is set by its INPUT knob anyway].

The emulator calls `Swp30Port::on_input` before every sample to fill MELI; `rs7000_boot` puts the input there.

## Channels: the power-on wiring test [V]

Which stream is left is not fixed in the OS. At power-on (RAM `0x8C182EE4`) it sends a test signal out on MELO 0,
records 442 frames with stream A alone, and reads them back. If A got anything, RAM `0x8C5B6870` = 0 and it takes
**A = left (MELO 0), B = right (MELO 1)**; if A recorded silence it sets the flag and assumes the opposite wiring
everywhere: which stream a mono TYPE records (RAM `0x8C183480`), which peak register its meters read (`0x8C183AEA`:
`0x3E0` / `0x3E2`) and the meters' left/right in stereo.

The emulator now models the first case: A = MELO 0, B = MELO 1; `0x3E0` = the peak of A, or of B when B records alone;
`0x3E2` = B's input; `0x3E4` = the mix. With it the test passes (flag 0) and every TYPE records the right channel from
both sources. Until 2026-10-30 stream A alone recorded (L + R) / 2 of the DAC output, where the test signal does not
appear: the OS took the swapped wiring and Mono L read and recorded the silent side (the Mono L resampling bug). The
2026-10-30 fix made the emulator follow that swapped wiring instead; it worked for resampling, but this is the
simpler and more likely model (the test is written to pass on it).

Checked (2026-10-31, AUTOLD card, LEVEL trigger 64):

| Source | Stereo | Mono L+R | Mono R | Mono L |
|---|---|---|---|---|
| WAV (L 440 Hz at 30000, R 1 kHz at 20000) | A 440 Hz, B 1 kHz | A both (peak 24908) | B 1 kHz | A 440 Hz |
| Resampling (pattern playing) | records | records | records | records |
| `cmd:` live generator, Linux | A 440 Hz, B 1 kHz; heard on the output while open | | | |
| `pulse:gen.monitor` (null sink), Linux | | | B 1 kHz | |
| `wasapi` under Wine (PulseAudio) | | | | A 440 Hz |

The meters showed the right sides in each case (stereo: L louder, as in the file). `wasapi-loopback` and WASAPI on a
real Windows machine are not tested yet.

## Tests

* `audio_tests`: WAV reading (16-bit stereo, 24-bit mono, float, 48 kHz converted), `wav:` once / loop / restart,
  `sine:` level and side, `null`, `cmd:` (ring, restart, a program that ends).
* `machine_audio_in` (by hand, needs ROM dumps): `Machine::audio_input` reaches the outputs while the A/D input is open,
  not when it is closed; checked at 44.1 kHz blocks of 480 and 137 frames, with the SWP30 on a second thread and without
  (the same level). `rs7007_vst3_host` with `RS7007_TEST_INPUT=1`: the plug-in with its input bus on and fed leaves the
  normal sound unchanged.
* `swp_tests` "IC57 recording": A alone, B alone and stereo channels and peak registers; `ad_input()`.
