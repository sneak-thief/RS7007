# RS7000 knobs and MIDI control changes

The control change (CC) each front-panel knob sends on MIDI OUT A, and the CC it answers on MIDI IN.

I measured this on the RS7000 OS V1.22 running in the emulator, starting from a cold boot with default settings in pattern mode:

* **Sending:** I turned each knob (`--pot`) and recorded MIDI OUT A.
* **Receiving:** I sent every CC 0-127 to MIDI IN and checked which stored parameter changed.

It has not been checked on a real unit.

## Channels

* A knob sends on the **current track's channel**: track 1 sends on channel 1, track 2 on channel 2, and so on.
* A CC received on **channel n changes track n**, whichever track is selected.
* Knob messages go to OUT A only. OUT B carries only active sensing.

## The knobs

A knob **sends and answers the same CC**. A CC is answered whatever knob mode is selected. For example, CC 80 sets the FILTER EG attack while the AMP mode is selected. When a received CC changes a parameter of the selected track, the knob on the page moves to show the new value (knob sync).

| Knob | Slot | Knob mode | CC (sent and answered) | Parameter |
|---|---|---|---|---|
| TRACK VOLUME | 2 | – | **7** | volume |
| DRY ↔ VARI | 1 | – | **94** | variation send (see note 1) |
| DELAY/CHORUS send | 9 | – | **93** | chorus send |
| REVERB send | 17 | – | **91** | reverb send |
| CUTOFF | 5 | – | **74** | filter cutoff |
| RESONANCE | 13 | – | **71** | filter resonance |
| FILTER EG DEPTH | 21 | – | **19** | filter EG depth |
| LFO SPEED | 10 | – | **76** | LFO speed |
| LFO DEPTH | 18 | AMP | **16** | amplitude LFO depth |
| | | FILTER | **17** | filter LFO depth |
| | | PITCH | **77** | pitch LFO depth |
| EG ATTACK | 3 | AMP / FILTER / PITCH | **73** / **80** / – | attack time |
| EG DECAY | 11 | AMP / FILTER / PITCH | **75** / **81** / – | decay time |
| EG SUSTAIN | 19 | AMP / FILTER / PITCH | **18** / **82** / – | sustain level |
| EG RELEASE | 4 | AMP / FILTER / PITCH | **72** / **83** / – | release time |
| PITCH BEND | 12 | – | pitch bend (`En`), not a CC | pitch bend (see note 2) |
| PORTAMENTO TIME | 20 | – | **5** | portamento time |
| BEAT STRETCH / GATE TIME | 0 | SELECT 1 / 2 | – | not sent, not answered |
| CLOCK SHIFT / MIDI DELAY | 8 | SELECT 1 / 2 | – | not sent, not answered |
| SWING / VELOCITY | 16 | SELECT 1 / 2 | – | not sent, not answered |
| Master Effect 1-4 | 6, 14, 22, 7 | – | – | not sent, not answered |

The value is the knob's 7-bit position (0-127), except for the two notes below.

1. **DRY ↔ VARI (CC 94).** The knob raises VARI over its first half, then lowers DRY over its second half.
   * **Sent:** the VARI level, which is twice the knob position and stays at 127 for the whole second half. Turning DRY down sends nothing new.
   * **Received:** the knob position. Values 0-63 set VARI to twice the value, and 64-127 lower DRY.
   * So a CC 94 sent out and played back in does not land in the same place.
2. **PITCH BEND.** The knob sends a pitch bend message on the track's channel, with LSB 0 and MSB equal to the knob position. A received pitch bend moves it.
3. **PITCH mode.** The pitch EG (ATTACK / DECAY / SUSTAIN / RELEASE in PITCH mode) has no CC: it sends nothing and nothing changes it.

Other CCs that changed a stored track parameter in the sweep but belong to no knob: 10 (pan), 79 (an unknown parameter at voice-block offset 0x4F) and 126 (mono mode). The sweep only looked for stored parameters. CCs that act live, such as modulation or sustain, would not show up in it.

## MIDI in the web console

The **MIDI** box in the drawer (Hardware view) connects this browser's MIDI ports to the emulator. It uses Web MIDI, so it needs Chrome or Edge.

1. Click **Use MIDI ports** and allow MIDI access. The page remembers this.
2. Choose the ports:
   * **MIDI IN from:** your controller. Everything it sends goes to the RS7000's MIDI IN.
   * **OUT A to / OUT B to:** where the RS7000's MIDI output goes, for example a DAW or a synth.

Avoid sending OUT A back into the device you chose as MIDI IN if that device echoes MIDI.

## MIDI CC Pickup

The **MIDI CC Pickup** button (between LED test and Reset knobs) turns on soft takeover for the CCs in the table above.

With it on, a knob CC from your controller is **held back until the controller reaches the parameter's current value**. It also counts if two messages in a row cross that value. From then on, the parameter (and the knob on the page) follows the controller with no jump. The rest of the time the page's knob stays where it is.

* **Changed by something else:** if the parameter changes another way (you turn the knob on the page, or load another pattern), the controller has to pick it up again from the new value.
* **Which track:** pickup compares against the value of the track the CC goes to (channel n = track n), not only the selected track.
* **Not affected:** anything that is not one of these CCs passes through unchanged. That includes notes, other CCs, pitch bend, program changes, SysEx and clock.
* **Switching on:** turning the button on starts from scratch, so every knob CC must be picked up again.
* **Saved:** the page remembers the button's state and sends it to the emulator when it connects.

### Emulator command line

* `--midi-pickup` starts with pickup on.
* Pickup also applies to `--midi HEX@INSN`, but not to the `--midi-in` file.
* At exit, the emulator prints how many CCs were held back and picked up.
* The code is in `include/rs7000lcd/midi_pickup.hpp` and `src/midi_pickup.cpp`, with tests in `tests/midi_pickup_tests.cpp`.
