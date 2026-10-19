# BPM LEDs in bar / beat mode

`include/rs7000lcd/led_beat_sync.hpp` (`LedBeatSync`), `led_beat_sync_tests`.

UTILITY, F4, encoder 4 clockwise sets the four-digit LEDs to show the bar and beat instead of the tempo. In the
emulator the LED digits changed 0 to about 120 ms after the bar on the LCD. The owner's RS7000 shows no lag.

## What the OS does (V1.22, found with RAM write watches and a PC histogram while TEST3 played)

* **The LCD** follows the sequencer's tick count (`0x8C524DB4`, copied to `0x8C527B84`), as the notes do. Its bar
  changes with the first note of the bar, within a millisecond.
* **The LED digits** are written by the display routine `0x8C03C280` (digits at `0x8C5068E4`), every ~23 ms, but only
  when the flag `0x8C5068A5` is set.
* **That flag** is set by the clock-pulse handler (`0x8C0DD3C4`; 24 pulses per quarter note, called by the sequencer
  task). The handler counts down, among others:
  * `0x8C524DAC`: pulses to the next beat. PLAY resets it, and the beat length `0x8C524DE0` (24 in x/4) is added when
    it runs out.
  * `0x8C524DB0`: pulses to the next sixteenth. It is reloaded with +6 when it runs out, and only then is the LED flag
    set. Nothing resets it, PLAY neither.

So the LED digits are refreshed on a sixteenth-note grid whose phase against the bar is whatever the free-running
pulse count had when PLAY was pressed. Measured: with PLAY pressed one pulse later each time, the lag was 68, 43, 23
and 108 ms, and stayed so for the whole run. Whatever lines this up on the unit is not in the firmware's code paths
looked at, so it is done here.

## The fix

Every 1 M instructions the emulator sets the sixteenth countdown to the beat countdown modulo 6 when they disagree.
Both count the same pulses, so they stay in step from then on. This applies only when the beat is a whole number of
sixteenths. `--no-led-beat-sync` turns it off.

Measured again (TEST3, 120 BPM, the same four PLAY moments): the LED digits now change 2 to 22 ms after the LCD
(the display routine's own interval), at every bar.

`--led-log` prints each LED word change and each LCD change with the instruction count (that is how this was
measured).
