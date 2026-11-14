# Yamaha RS7000 — front-panel I/O map, derived from firmware V1.22

Source: `0532OS_.PGM` (V1.22), the factory test program's name tables, and the key-scan / LED-refresh / ADC / GPIO code. Not yet checked against the real hardware or the panel schematic.

Confidence: **[F]** read directly from firmware code or tables · **[I]** inferred from firmware evidence · **[?]** unknown.

## 1. Switch matrix [F]

Scan task `task_PanelMonitor` (code at 0x6BCD8). For column c = 0..10 it writes `1<<c` (table at flash 0x35D934) to **SW-S** (CS5+0x180000 = 0xB4180000, 16-bit), waits via an OS call, then reads **SW-IN** (CS6+0x100000 = 0xB8100000, 8-bit). It compares with the previous read of that column; each changed bit posts an event whose code is `column*8 + row`. A bit reading **1 means pressed**.

The factory test program keeps a name table (flash 0x36FB60, 12-byte entries: 3 zero bytes, code, 7 characters, NUL). Those names are used below.

| Column (SW-S bit) | row 0 | row 1 | row 2 | row 3 | row 4 | row 5 | row 6 | row 7 |
|---|---|---|---|---|---|---|---|---|
| 0 (0x001) | KEY-BRD `00` | ARPEGG `01` | TRANSPS `02` | MUTE `03` | TR SEL `04` | A `05` | B `06` | C `07` |
| 1 (0x002) | 1 `08` | 2 `09` | 3 `0A` | 4 `0B` | 5 `0C` | 6 `0D` | 7 `0E` | 8 `0F` |
| 2 (0x004) | 9 `10` | 10 `11` | 11 `12` | 12 `13` | 13 `14` | 14 `15` | 15 `16` | 16 `17` |
| 3 (0x008) | D `18` | E `19` | F `1A` | G `1B` | H `1C` | I `1D` | J `1E` | TAP `1F` |
| 4 (0x010) | &lt;MEM&gt;3 `20` | &lt;MEM&gt;4 `21` | &lt;MEM&gt;5 `22` | EXIT `23` | SAVE `24` | LOAD `25` | JOB `26` | EDIT `27` |
| 5 (0x020) | STORE `28` | SCENE `29` | &lt;MEM&gt;1 `2A` | &lt;MEM&gt;2 `2B` | VOICE E `2C` | EFFECT `2D` | SETUP `2E` | MASTER `2F` |
| 6 (0x040) | OCT DWN `30` | OCT UP `31` | — `32` | — `33` | GROOVE `34` | PLAY FX `35` | MIDI DL `36` | MIXER `37` |
| 7 (0x080) | F1 `38` | F2 `39` | F3 `3A` | F4 `3B` | PATTERN `3C` | PATT CH `3D` | SONG `3E` | UTILITY `3F` |
| 8 (0x100) | SHIFT `40` | REC `41` | &lt; `42` | STOP `43` | PLAY `44` | &lt;&lt; `45` | &gt;&gt; `46` | — `47` |
| 9 (0x200) | ISOLAT `48` | D-FILTR `49` | CTRL DL `4A` | MULTI C `4B` | RING MD `4C` | V-DIST `4D` | LO-FI `4E` | SLICE `4F` |
| 10 (0x400) | PORT TP `50` | WAVE `51` | &lt;A/F/P&gt; `52` | SELECT `53` | LOOP RM `54` | SAMP ED `55` | STANDBY `56` | TYPE `57` |

Two more switches are read straight from GPIO [F]:

- Code `58` (0x58) **EFFECT**: PTD0 (`0xA4000126` bit 0). The test table has a second "EFFECT" at code 0x2D (the menu row VOICE E / EFFECT / SETUP / MASTER), so the two are different keys. [I] Code 0x58 is the one paired with the EFFECT LED (ID 0xA0, PTC5).
- Code `59` (0x59): PTC0 (`0xA4000124` bit 0). It has no name in the test table. [I] This is the SmartMedia card-detect line (PTC0 was traced to SM_INS on the schematic).

Printed panel labels (from your photo of the MODE and keypad area) [F]: SAVE/LOAD/JOB/EDIT double as 1/2/3/ENTER, VOICE EDIT/EFFECT/SETUP/MASTER as 4/5/6/0, and GROOVE/PLAY FX/MIDI DELAY/MIXER as 7/8/9/+-. So the "[ENTER]" in the test screens is code 0x27 (EDIT). The "EFFECT" at 0x2D is this menu key, not the dedicated EFFECT button (code 0x58). PATTERN, PATT CHAIN, SONG and UTILITY (0x3C..0x3F) each have a mode LED above them (LED IDs 0x22..0x25). The small printed dots beside each key are, I think, legends for how many step LEDs light in its pages, but I have not checked that. [?]

Notes: codes 0x32, 0x33 and 0x47 have no name in the test table, and the full panel drawing shows no button for them (see 3c). [I] F3/F4 (0x3A/0x3B) act as [-1]/[+1] in the value-select dialog (decrement / increment compares at 0xCD550/0xCD564). [F]

## 2. LEDs [F] for the protocol, [I] for strobe-line assignment

Refresh routine at 0x4C304, called repeatedly. It keeps 16-bit words `w[g]` at RAM 0x8C5068DE and cycles a phase g = 0..9. Each phase: write `0xFFFF` to **LED-S** (CS5+0x100000 = 0xB4100000, 16-bit) and `0` to **LED-D** (CS5+0x140000 = 0xB4140000, 16-bit) (blank), then write **LED-S = ~strobe[g]** (table at 0x35BD8C: `401 802 1004 2008 10 20 440 880 1100 2200`) and **LED-D** = the data for that phase. So LED-S is active low (14 lines, 2 lit per phase for g = 0–3 and g = 6–9) and LED-D is active high (16 lines).

LED IDs are `(g<<4)|bit`. Set/clear = `w[g] |= / &= ~(1<<bit)` (functions 0x4C840 / 0x4C870). For g = 0..3 the data word is `(w[g+6] & 0xFC00) | (w[g] & 0xFF)`; for g >= 4 it is `w[g]`. (An earlier version of this file said `w[g+12]`: the instruction is `mov.w @(12,r12),r0`, whose displacement is in bytes, so it is word g+6. Running the OS routine against the emulated panel showed it. Words 6..9 therefore reach the panel twice, bits 15..10 in phases 0..3 and the whole word in phases 6..9, always with the same value for those bits. The strobe table's first four entries (0x401 ...) light S lines g and 10 together, which is the same pairing.)

Strobe-line assignment: g <= 5 -> S line g; g = 6..9 with bit < 8 -> S line g; g = 6..9 with bit >= 8 -> S line g+4. [I] The last rule fits the firmware grouping of LEDs into panel sections but cannot be proven without the panel schematic: g = 6..9 each light two strobe lines at once and the firmware never separates them.

| ID | Name | g | bit | LED-S line | LED-D line |
|---|---|---|---|---|---|
| 0x00 | 1 | 0 | 0 | 0 | 0 |
| 0x01 | 2 | 0 | 1 | 0 | 1 |
| 0x02 | 3 | 0 | 2 | 0 | 2 |
| 0x03 | 4 | 0 | 3 | 0 | 3 |
| 0x04 | 5 | 0 | 4 | 0 | 4 |
| 0x05 | 6 | 0 | 5 | 0 | 5 |
| 0x06 | 7 | 0 | 6 | 0 | 6 |
| 0x07 | 8 | 0 | 7 | 0 | 7 |
| 0x10 | 9 | 1 | 0 | 1 | 0 |
| 0x11 | 10 | 1 | 1 | 1 | 1 |
| 0x12 | 11 | 1 | 2 | 1 | 2 |
| 0x13 | 12 | 1 | 3 | 1 | 3 |
| 0x14 | 13 | 1 | 4 | 1 | 4 |
| 0x15 | 14 | 1 | 5 | 1 | 5 |
| 0x16 | 15 | 1 | 6 | 1 | 6 |
| 0x17 | 16 | 1 | 7 | 1 | 7 |
| 0x20 | I | 2 | 0 | 2 | 0 |
| 0x21 | J | 2 | 1 | 2 | 1 |
| 0x22 | PATTERN | 2 | 2 | 2 | 2 |
| 0x23 | PATT CH | 2 | 3 | 2 | 3 |
| 0x24 | SONG | 2 | 4 | 2 | 4 |
| 0x25 | UTILITY | 2 | 5 | 2 | 5 |
| 0x30 | 7SEG 1A | 3 | 0 | 3 | 0 |
| 0x31 | 7SEG 1B | 3 | 1 | 3 | 1 |
| 0x32 | 7SEG 1C | 3 | 2 | 3 | 2 |
| 0x33 | 7SEG 1D | 3 | 3 | 3 | 3 |
| 0x34 | 7SEG 1E | 3 | 4 | 3 | 4 |
| 0x35 | 7SEG 1F | 3 | 5 | 3 | 5 |
| 0x36 | 7SEG 1G | 3 | 6 | 3 | 6 |
| 0x37 | 7SEG1DT | 3 | 7 | 3 | 7 |
| 0x40 | 7SEG 2A | 4 | 0 | 4 | 0 |
| 0x41 | 7SEG 2B | 4 | 1 | 4 | 1 |
| 0x42 | 7SEG 2C | 4 | 2 | 4 | 2 |
| 0x43 | 7SEG 2D | 4 | 3 | 4 | 3 |
| 0x44 | 7SEG 2E | 4 | 4 | 4 | 4 |
| 0x45 | 7SEG 2F | 4 | 5 | 4 | 5 |
| 0x46 | 7SEG 2G | 4 | 6 | 4 | 6 |
| 0x47 | 7SEG2DT | 4 | 7 | 4 | 7 |
| 0x50 | 7SEG 3A | 5 | 0 | 5 | 0 |
| 0x51 | 7SEG 3B | 5 | 1 | 5 | 1 |
| 0x52 | 7SEG 3C | 5 | 2 | 5 | 2 |
| 0x53 | 7SEG 3D | 5 | 3 | 5 | 3 |
| 0x54 | 7SEG 3E | 5 | 4 | 5 | 4 |
| 0x55 | 7SEG 3F | 5 | 5 | 5 | 5 |
| 0x56 | 7SEG 3G | 5 | 6 | 5 | 6 |
| 0x57 | 7SEG3DT | 5 | 7 | 5 | 7 |
| 0x60 | 7SEG 4A | 6 | 0 | 6 | 0 |
| 0x61 | 7SEG 4B | 6 | 1 | 6 | 1 |
| 0x62 | 7SEG 4C | 6 | 2 | 6 | 2 |
| 0x63 | 7SEG 4D | 6 | 3 | 6 | 3 |
| 0x64 | 7SEG 4E | 6 | 4 | 6 | 4 |
| 0x65 | 7SEG 4F | 6 | 5 | 6 | 5 |
| 0x66 | 7SEG 4G | 6 | 6 | 6 | 6 |
| 0x67 | 7SEG4DT | 6 | 7 | 6 | 7 |
| 0x68 | LOOP RM | 6 | 8 | 10 | 8 |
| 0x69 | SAMP ED | 6 | 9 | 10 | 9 |
| 0x6A | &lt;SINE&gt; | 6 | 10 | 10 | 10 |
| 0x6B | &lt;TRI&gt; | 6 | 11 | 10 | 11 |
| 0x6C | &lt;SAW&gt; | 6 | 12 | 10 | 12 |
| 0x6D | &lt;PULSE&gt; | 6 | 13 | 10 | 13 |
| 0x6E | S&amp;H | 6 | 14 | 10 | 14 |
| 0x6F | PGM | 6 | 15 | 10 | 15 |
| 0x70 | A | 7 | 0 | 7 | 0 |
| 0x71 | B | 7 | 1 | 7 | 1 |
| 0x72 | C | 7 | 2 | 7 | 2 |
| 0x73 | D | 7 | 3 | 7 | 3 |
| 0x74 | E | 7 | 4 | 7 | 4 |
| 0x75 | F | 7 | 5 | 7 | 5 |
| 0x76 | G | 7 | 6 | 7 | 6 |
| 0x77 | H | 7 | 7 | 7 | 7 |
| 0x78 | STANDBY | 7 | 8 | 11 | 8 |
| 0x79 | IN | 7 | 9 | 11 | 9 |
| 0x7B | &lt;SEL 1&gt; | 7 | 11 | 11 | 11 |
| 0x7C | &lt;SEL 2&gt; | 7 | 12 | 11 | 12 |
| 0x7D | FINGERD | 7 | 13 | 11 | 13 |
| 0x7E | FULL TM | 7 | 14 | 11 | 14 |
| 0x7F | OFF | 7 | 15 | 11 | 15 |
| 0x80 | MUTE | 8 | 0 | 8 | 0 |
| 0x83 | KEY-BRD | 8 | 3 | 8 | 3 |
| 0x84 | ARPEGG | 8 | 4 | 8 | 4 |
| 0x85 | SCENE M | 8 | 5 | 8 | 5 |
| 0x86 | MUTE M | 8 | 6 | 8 | 6 |
| 0x88 | OUT A | 8 | 8 | 12 | 8 |
| 0x89 | OUT B | 8 | 9 | 12 | 9 |
| 0x8D | AMP | 8 | 13 | 12 | 13 |
| 0x8E | FILTER | 8 | 14 | 12 | 14 |
| 0x8F | PITCH | 8 | 15 | 12 | 15 |
| 0x90 | F1 | 9 | 0 | 9 | 0 |
| 0x91 | F2 | 9 | 1 | 9 | 1 |
| 0x92 | F3 | 9 | 2 | 9 | 2 |
| 0x93 | F4 | 9 | 3 | 9 | 3 |
| 0x94 | REC | 9 | 4 | 9 | 4 |
| 0x95 | PLAY | 9 | 5 | 9 | 5 |
| 0x9A | LPF24 | 9 | 10 | 13 | 10 |
| 0x9B | LPF18 | 9 | 11 | 13 | 11 |
| 0x9C | LPF12 | 9 | 12 | 13 | 12 |
| 0x9D | HPF | 9 | 13 | 13 | 13 |
| 0x9E | BPF | 9 | 14 | 13 | 14 |
| 0x9F | BEF | 9 | 15 | 13 | 15 |
| 0xA0 | EFFECT | — | — | GPIO PTC5 (`0xA4000124` bit 5), **active low** [F] | — |

Segment order of each digit: A,B,C,D,E,F,G,DP on bits 0..7. Digits: 7SEG1 = g3, 7SEG2 = g4, 7SEG3 = g5, 7SEG4 = g6; **7SEG1 (g3) is the rightmost digit and 7SEG4 (g6) the leftmost** [F] (owner, 2026-10-15: pitch bend fully down must read 8192 and read 2918 with the opposite order; the boot BPM then reads 120.0).

Selection groups driven as radio buttons (function 0x78FF4) [F]: SEL 1/2 (LED 0x7B..0x7C), filter type (0x9A..0x9F), portamento mode (0x7D..0x7F), AMP/FILTER/PITCH (0x8D..0x8F), LFO wave (0x6A..0x6F), MUTE M/SCENE M (0x85..0x86).

## 3. Analog controls (pots) [F] for structure, [I] for names

The 8 A/D inputs AN0..AN7 sit behind an analog multiplexer selected by **PTC7:PTC6** (`0xA4000124` bits 7:6; routine 0x36664). The scan task reads bank 0, 1 and 2 (mux = 0, 1, 2), each as 8 channels, into RAM 0x8C5046FA + 8*bank + channel (8-bit). So there are 24 slots, `slot = bank*8 + channel`. A slot is re-reported when it moves by more than 3 counts (hysteresis in routine 0x358D8); the value is halved to 7 bits through the table at 0x338BE4.

The slot-to-parameter table is in routine 0x36250. Two state bytes change the result: **SEL** (1/2, LEDs SEL 1/SEL 2) and **A/F/P** (1 = AMP, 2 = FILTER, 3 = PITCH). The parameter names below come from the string table at 0x36E030, which has exactly the 31 entries the routine can return.

| Slot | Bank | AN | Panel control | Firmware parameter |
|---|---|---|---|---|
| 0 | 0 | AN0 | SEQUENCE PLAY FX: BEAT STRETCH / GATE TIME | SEL 1: BeatStrtch / SEL 2: GateTime |
| 1 | 0 | AN1 | EFFECT SEND: DRY<->VARI | Vari.Send |
| 2 | 0 | AN2 | EFFECT SEND: TRACK VOLUME | Tr Volume |
| 3 | 0 | AN3 | EG: ATTACK | AMP: AegAttack / FILTER: FegAttack / PITCH: PegAttack |
| 4 | 0 | AN4 | EG: RELEASE | AMP: AegRelease / FILTER: FegRelease / PITCH: PegRelease |
| 5 | 0 | AN5 | FILTER: CUTOFF | Cutoff |
| 6 | 0 | AN6 | MASTER EFFECT knob 1 [I] | aux controller 0 (param 31) |
| 7 | 0 | AN7 | MASTER EFFECT knob 4 [I] | aux controller 3 (param 34) |
| 8 | 1 | AN0 | SEQUENCE PLAY FX: CLOCK SHIFT / MIDI DELAY | SEL 1: ClockShift / SEL 2: MidiDelay |
| 9 | 1 | AN1 | EFFECT SEND: DELAY/CHO | DelaySend |
| 10 | 1 | AN2 | LFO: SPEED | LFO Speed |
| 11 | 1 | AN3 | EG: DECAY | AMP: AegDecay / FILTER: FegDecay / PITCH: PegDecay |
| 12 | 1 | AN4 | PITCH: PITCH BEND | PitchBend |
| 13 | 1 | AN5 | FILTER: RESONANCE | Resonance |
| 14 | 1 | AN6 | MASTER EFFECT knob 2 [I] | aux controller 1 (param 32) |
| 15 | 1 | AN7 | (internal) pad velocity | (not a knob) pad velocity, read from RAM 0x8C504709 when a pad interrupt arrives. The reading falls as the hit gets harder [F]: on the cold-booted OS (default settings) 255 plays velocity 12, 254 -> 18, 248 -> 40, 232 -> 64, 200 -> 93, 168 -> 117, 152 and below -> 127 (note-on on MIDI OUT A; `Panel::kPadReading` inverts it) |
| 16 | 2 | AN0 | SEQUENCE PLAY FX: SWING / VELOCITY | SEL 1: Swing / SEL 2: VeloOffset |
| 17 | 2 | AN1 | EFFECT SEND: REVERB | ReverbSend |
| 18 | 2 | AN2 | LFO: DEPTH | AMP: LFO AMod / FILTER: LFO FMod / PITCH: LFO PMod |
| 19 | 2 | AN3 | EG: SUSTAIN | AMP: AegSustain / FILTER: FegSustain / PITCH: PegSustain |
| 20 | 2 | AN4 | PITCH: PORTAMENTO TIME | Porta.Time |
| 21 | 2 | AN5 | FILTER: ENV.DEPTH | FegDepth |
| 22 | 2 | AN6 | MASTER EFFECT knob 3 [I] | aux controller 2 (param 33) |
| 23 | 2 | AN7 | backup battery (BATT) | (not a knob) IC9 2X = BATT [F]: cell BT1 via R88 10k and analog switch IC22 (TC7S66F, on while PE2 is low) into R82 10k, i.e. half the cell voltage. Measured at power-on by the state machine at 0x8C025114 (four AN7 conversions averaged into 0x8C50472C); 104..133 is accepted, anything else shows "Backup Battery Low". In the normal scan IC22 is off and this slot reads 0 |

Bank 3 (PTC7:6 = 3) selects IC9's 3Y / 3X, both tied to 3.3 V [F] (the A/D reference, so AN6 / AN7 read full scale); the firmware switches to it between scans and does not store it.

Not covered: master volume and the record-gain control, which are most likely analog-only and never reach the CPU. [?]

## 3b. Panel cross-reference (from your panel drawing) [F]/[I]

- **All 18 labelled knobs in the right-hand sections match the firmware slot table exactly**, including the dual-function ones: BEAT STRETCH/GATE TIME, CLOCK SHIFT/MIDI DELAY and SWING/VELOCITY follow the SELECT LEDs (SEL 1 = top name), and the EG and LFO DEPTH knobs follow the AMP/FILTER/PITCH LEDs.
- **The four MASTER EFFECT knobs** are the four slots the firmware treats as auxiliary controllers 0..3 (params 31..34). Left-to-right order is inferred.
- **The MASTER EFFECT type selector** (ISOLATION, D-FILTER, CTRL DELAY, MULTI COMP, RING MOD, V-DIST, LO-FI, SLICE) is not analog. It is eight contacts on matrix column 9 (codes 0x48..0x4F), one closed at a time. [I]
- **Other buttons, now placed:** EFFECT ON/OFF = 0x58 (LED 0xA0), REAL TIME LOOP REMIX = LOOP RM 0x54 (LED 0x68), SAMPLE EDIT = SAMP ED 0x55 (LED 0x69), STANDBY START/STOP = STANDBY 0x56 (LED 0x78), SEQUENCE PLAY FX SELECT = 0x53 (LEDs 0x7B/0x7C), LFO WAVE = 0x51 (LEDs 0x6A..0x6F), the AMP/FILTER/PITCH arrow button = 0x52 (LEDs 0x8D..0x8F), PORTAMENTO TYPE = PORT TP 0x50 (LEDs 0x7D..0x7F), FILTER TYPE = 0x57 (LEDs 0x9A..0x9F), F1..F4 buttons = 0x38..0x3B (LEDs 0x90..0x93), MIDI IN / OUT A / OUT B LEDs = 0x79 / 0x88 / 0x89.
- **Not in the CPU analog path:** REC VOLUME and MASTER VOLUME are most likely audio-path pots. [I] The four encoders under the display, lined up with F1..F4, are the Encoder-1..4 of the test program.

## 3c. Complete switch-to-panel table (from the full panel drawing) [F]/[I]

Every printed button on the panel is accounted for, and no button lacks a firmware code. Codes 0x32, 0x33 and 0x47 therefore belong to no panel button (unpopulated or unused). [I]

| Code | Panel button | Own LED (ID) |
|---|---|---|
| 0x00 | KEYBOARD | 0x83 |
| 0x01 | ARPEGGIO ON | 0x84 |
| 0x02 | TRANSPOSE / CAPS | — |
| 0x03 | MUTE / SOLO | 0x80 |
| 0x04 | TRACK SELECT | — |
| 0x05 | SECTION A (ALL) | 0x70 |
| 0x06 | SECTION B (1~8) | 0x71 |
| 0x07 | SECTION C (9~16) | 0x72 |
| 0x08 | TRACK 1 (K!) | 0x00 |
| 0x09 | TRACK 2 (L#) | 0x01 |
| 0x0A | TRACK 3 (M$) | 0x02 |
| 0x0B | TRACK 4 (N%) | 0x03 |
| 0x0C | TRACK 5 (O&amp;) | 0x04 |
| 0x0D | TRACK 6 (P') | 0x05 |
| 0x0E | TRACK 7 (Q() | 0x06 |
| 0x0F | TRACK 8 (R)) | 0x07 |
| 0x10 | TRACK 9 (S-) | 0x10 |
| 0x11 | TRACK 10 (T@) | 0x11 |
| 0x12 | TRACK 11 (U^) | 0x12 |
| 0x13 | TRACK 12 (V_) | 0x13 |
| 0x14 | TRACK 13 (W{) | 0x14 |
| 0x15 | TRACK 14 (X}) | 0x15 |
| 0x16 | TRACK 15 (Y~) | 0x16 |
| 0x17 | TRACK 16 (Z) | 0x17 |
| 0x18 | SECTION D (TR-) | 0x73 |
| 0x19 | SECTION E (TR+) | 0x74 |
| 0x1A | SECTION F | 0x75 |
| 0x1B | SECTION G | 0x76 |
| 0x1C | SECTION H | 0x77 |
| 0x1D | SECTION I | 0x20 |
| 0x1E | SECTION J | 0x21 |
| 0x1F | TAP / PAD ASSIGN | — |
| 0x20 | MEMORY 3 | — |
| 0x21 | MEMORY 4 | — |
| 0x22 | MEMORY 5 | — |
| 0x23 | EXIT | — |
| 0x24 | SAVE / 1 | — |
| 0x25 | LOAD / 2 | — |
| 0x26 | JOB / 3 | — |
| 0x27 | EDIT / ENTER | — |
| 0x28 | STORE | — |
| 0x29 | SCENE | 0x85 |
| 0x2A | MEMORY 1 | — |
| 0x2B | MEMORY 2 | — |
| 0x2C | VOICE EDIT / 4 | — |
| 0x2D | EFFECT / 5 | — |
| 0x2E | SETUP / 6 | — |
| 0x2F | MASTER / 0 | — |
| 0x30 | OCT DOWN | — |
| 0x31 | OCT UP | — |
| 0x34 | GROOVE / 7 | — |
| 0x35 | PLAY FX / 8 | — |
| 0x36 | MIDI DELAY / 9 | — |
| 0x37 | MIXER / +- | — |
| 0x38 | F1 | 0x90 |
| 0x39 | F2 | 0x91 |
| 0x3A | F3 | 0x92 |
| 0x3B | F4 | 0x93 |
| 0x3C | PATTERN | 0x22 |
| 0x3D | PATT CHAIN | 0x23 |
| 0x3E | SONG | 0x24 |
| 0x3F | UTILITY | 0x25 |
| 0x40 | SHIFT | — |
| 0x41 | REC | 0x94 |
| 0x42 | RETURN TO ZERO (first transport key) [I] | — |
| 0x43 | STOP | — |
| 0x44 | PLAY | 0x95 |
| 0x45 | &lt;&lt; (rewind) | — |
| 0x46 | &gt;&gt; (fast forward) | — |
| 0x48 | MASTER FX: ISOLATION | — |
| 0x49 | MASTER FX: D-FILTER | — |
| 0x4A | MASTER FX: CTRL DELAY | — |
| 0x4B | MASTER FX: MULTI COMP | — |
| 0x4C | MASTER FX: RING MOD | — |
| 0x4D | MASTER FX: V-DIST | — |
| 0x4E | MASTER FX: LO-FI | — |
| 0x4F | MASTER FX: SLICE | — |
| 0x50 | PORTAMENTO TYPE | — |
| 0x51 | LFO WAVE | — |
| 0x52 | AMP/FILTER/PITCH arrows | — |
| 0x53 | SEQ PLAY FX SELECT | — |
| 0x54 | REAL TIME LOOP REMIX | 0x68 |
| 0x55 | SAMPLE EDIT | 0x69 |
| 0x56 | STANDBY START/STOP | 0x78 |
| 0x57 | FILTER TYPE | — |
| 0x58 | EFFECT ON/OFF | 0xA0 |
| 0x59 | SmartMedia card detect [I] | — |

Other LEDs not tied to one button: MUTE MEMORY and SCENE MEMORY indicators 0x86 / 0x85, ALL-SECTION group, the four BPM 7-segment digits (7SEG1..4, right to left, with decimal points) [F], MIDI IN 0x79, OUT A 0x88, OUT B 0x89, portamento/filter/LFO/EG groups as in section 3b.
Pads: PAD 1 and PAD 2 (character-entry labels SPACE and DEL) feed PTH3/PTH4 and the pad velocity input. The track buttons double as character entry (K! L# M$ N% ... Z). The dots printed beside the sub-mode keys are legend marks for their pages, not LEDs.

## 4. Rotary encoders [F] for decode and hardware, [I] for the numbering

Hardware (from the panel schematic you sent): four Alps **EC16B24204** encoders EC1..EC4, each with A, B and a common tied to GND, plus two frame-ground lugs. There is no push switch on them. They connect through **CN1 (PH8P)**: pin 1 = 4B, 2 = 4A, 3 = 3B, 4 = 3A, 5 = 2B, 6 = 2A, 7 = 1B, 8 = 1A. Because the common is grounded, the main board must pull the A/B lines up.

Firmware: the four encoders are on PTF (`0xA400012A`), sampled in an interrupt handler (0x6AD5C). Encoder k (0..3) uses phase A = PTF(7-k) and phase B = PTF(3-k): k0 = PTF7/PTF3, k1 = PTF6/PTF2, k2 = PTF5/PTF1, k3 = PTF4/PTF0. On an A transition, B high calls 0x440E4(k) and B low calls 0x4546A(k). The test program labels them Encoder-1..4, so k0..k3 are very likely EC1..EC4, but that rests on the naming only. The CPU-page nets (RE1A..RE4B to PTF pins) would confirm it; that page is not among the files saved in this session. Which direction counts as clockwise is also unconfirmed.

## 5. Pads and foot input [F] for decode, [I] for names

PTH3 (`0xA400012E` bit 3) and PTH4 (bit 4) are the two pad triggers. Each hit selects mux bank 1 and posts a MIDI-style note-on (status 0x90) with note 60 for the first and 61 for the second, velocity from bank 1 AN7 (RAM 0x8C504709). The test program calls them Pad1/Pad2. A foot switch exists in the test list ("FootSw") but its input pin was not traced. [?]

## 6. Other GPIO seen [F]

- PTC5: EFFECT LED (active low). PTC6/7: analog mux select. PTC0: card-detect switch (code 0x59).
- PTD0: EFFECT switch.
- PTH3/PTH4: pad triggers. PTF0..7: encoders.

## 6b. How the emulator models it (checked by running the OS routines, `tools/panel_probe.cpp`)

- Switch scan 0x6BCD8: SW-S 0xB4180000 / SW-IN 0xB8100000 as above; the routine restarts its event count (context +0) on every pass and queues the codes of that pass from context +4. PTD0 (0x6BC2C): pin high = pressed, event 0x58. PTC0 (0x6BC70): the routine posts event 0x59 when the pin changes and sets its flag byte (+0x1C5) to 1 when the pin is **low**; the emulator takes low = card in (an assumption; `--card-detect-high` flips it).
- Analog 0x366D4(bank): writes PTC7:6 = bank, starts the A/D converter twice (ADCSR CH = 3, then CH = 7; the emulator reads CH2 as the AN0..3 / AN4..7 group select) and copies ADDRAH, BH, CH, DH (0xA4000080/84/88/8C, one byte each) to RAM 0x8C5046FA + bank*8 (+4 for the second group). So slot = bank*8 + channel, as listed in section 3, and the stored value is the full 8-bit high byte.
- Encoders (0x6AD5C): the handler runs when any of PTF7..4 is high; for each k it takes PTF(7-k) high as "encoder k moved" and PTF(3-k) as the direction (high calls 0x440E4(k), low calls 0x4546A(k)), then pulses PE0 (PEDR bit 0 low, then high). The emulator therefore models A as a latched pulse that the PE0 pulse clears, and B as the direction level. Which of the two calls is "clockwise" is still open (`--invert-encoders`).
- Pads (0x35390): PHDR bit 3 / bit 4 **high** = pad struck; after two equal samples the OS selects mux bank 1 (PTC7:6 = 01) for the velocity read. PTH5 (also read by the OS, 0x2019C and 0x11130C) is not modelled; it reads as written.

## 7. Still to resolve

- Physical panel positions of the knobs, LEDs and keys beyond the MODE/keypad area and the encoder connector CN1; the other panel connectors are not yet seen.
- Which strobe line each g = 6..9 LED with bit >= 8 uses (the emulator does not need it: it decodes the words, not the lines). There are no LED groups 12..15 (see the g+6 note in section 2).
- The order of the four MASTER EFFECT knobs, switch codes 0x32/0x33/0x47/0x59, and the foot-switch input. More panel photos would settle the rest.
- **The FOOT SW jack (2026-11-14, OS V1.22 in the emulator, not modelled yet):** the OS reads PTG1..0 (`0xA400012C`,
  two separate reads) about nine times a second. Changing either pin changes one byte each (`0x8C520945` for PTG0,
  `0x8C520944` for PTG1) and their sum at `0x8C520948`, and queues a message for the sound task; PTH5 changes nothing.
  So PTG1..0 is very likely the jack (a TRS jack would give two contacts). But no level, press or release tried (all
  sixteen idle / pressed combinations, presses of 0.3 to 1.5 s, held and released twice) made the sequencer start
  with UTILITY FOOT SWITCH = SEQ START, or sent CC 64 with SUSTAIN. Wiring it needs the jack's schematic (which pins,
  pulled which way) or a trace of what the OS does with that message.