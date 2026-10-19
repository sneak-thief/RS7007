# Limiter: true peak at or under 0 dBTP on the live output

`include/rs7000swp/limiter.hpp` (`TruePeakLimiter`), `audio_tests` "true-peak limiter".

The RS7000's output is a 16-bit word, so its samples never pass full scale. The waveform a DAC rebuilds between the
samples can, though: a clipped or full-scale sound reads up to +3 dB or more between samples (inter-sample peaks), and
a converter or a later stage may clip there. The limiter keeps the **true peak** of the main output at or under 0 dBTP.

* **Switch:** the **Limiter On / Limiter Off** button right of LCD Contrast on the page (remembered in the browser,
  sent to the emulator on connect), the Limiter button in the panel window's toolbar (`limiter=` in
  `rs7000_panel.ini`), or `--limiter` to start with it on. Off by default.
* **Where:** on the live output, after MASTER VOLUME: what `--audio` plays and what the page's sound plays. Not on
  `--swp-wav` captures, and not inside the OS (resampling records the unit's own signal, as on the real one).
* **Latency:** 95 samples (2.2 ms), the same on and off, so switching it on or off is seamless. Off, or with the
  signal under the ceiling, the samples pass through unchanged.

## How it works

1. **Detection:** 16x oversampling of both channels, a Kaiser-windowed sinc with 64 taps per phase, cut off at the
   Nyquist frequency. It is flat to about 20.8 kHz. A first version with 24 taps rolled off below 20 kHz and let a
   19 kHz tone through 0.6 dB over.
2. **Gain needed** per sample: ceiling / true peak of the intervals on both sides of it. The ceiling is -0.1 dBTP
   inside, the margin for the detector.
3. **Release:** the gain recovers with a 100 ms time constant, and snaps to exactly 1 once it is within 0.001 dB.
4. **Lookahead:** a sliding minimum, then a moving average, both over 64 samples. The average of the minima is never
   above the gain a sample needs, so with the signal delayed by the window, the gain is fully down when the peak
   arrives. It changes by less than 1 % per sample, so there are no clicks.
5. Both channels get the same gain, so the stereo image does not shift.

Cost: about 7 % of one core while it is on; nothing while it is off.

## Checked

The output was measured with an independent reference meter: 32x oversampling with long filters (scipy's
`resample_poly`, and a 256-tap Blackman sinc in `audio_tests`), with the edges of each test signal left out.

| Signal | In | Out |
|---|---|---|
| +,+,-,- at full scale (fs/4, worst case between samples) | +3.01 dBTP | -0.10 dBTP |
| saw clipped 12 dB | +2.05 | -0.20 |
| 1 kHz square at full scale | +2.05 | -0.21 |
| noise clipped 20 dB | +5.83 | -0.66 |
| clipped drum-like hits | +4.88 | -0.33 |
| silence, then the +,+,-,- burst, then the hits (attack from rest) | +4.29 | -0.08 |
| full-scale tones, 11 to 21.5 kHz | 0.00 | -0.10 (turned down by the 0.1 dB margin only) |
| sine at -6 dBFS | -6.02 | -6.02, bit for bit |

Switching on and off mid-stream: no step larger than 1 % per sample, and bit-exact again about 1 s after it is
switched off.
