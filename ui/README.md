# RS7000 front panel (UI)

A browser front panel built from the two drawings of the unit (`src/panel_top.svg`, `src/panel_bottom.svg`). The model
badge at the top right is the RS7007 artwork from `src/logo_rs7007.svg`, placed into `panel_top.svg` as paths `rs7007_*`.
Open `dist/rs7000_panel.html` (one self-contained file, no server needed).

```
python3 ui/build_ui.py          # rebuilds dist/rs7000_panel.html and dist/controls.json
python3 ui/tests/panel_test.py  # headless-Chromium test (needs `pip install playwright` and a Chromium); 142 checks
python3 ui/tests/e2e_emulator.py build/rs7000_boot flash.bin   # the real emulator + the page in Chromium; 24 checks
```

## What it is

The page models the panel's electronics the way the firmware sees them (`docs/RS7000_panel_map.md`, from V1.22):

| Panel | Firmware object | In the page |
|---|---|---|
| 78 keys | switch matrix: 11 columns x 8 rows, code = column * 8 + row; `SW-S` (CS5+0x180000) selects a column, `SW-IN` (CS6+0x100000) returns the rows, 1 = pressed | click, hold, latch (right-click / Alt+click), keyboard (`docs/PANEL_KEYS.md`) |
| EFFECT key, SmartMedia card | GPIO `PTD0` (code 0x58), `PTC0` (code 0x59, card detect; polarity unknown) | key; the menu's Card item inserts / ejects the card |
| 24 knobs / pots | 8-bit analog slots 0..23 (`bank * 8 + channel`), read through the PTC7:6 multiplexer | drag, scroll, arrow keys; Alt = fine; double-press resets |
| Master effect type selector | eight contacts on column 9 (codes 0x48..0x4F), one closed at a time | click / drag / scroll |
| 4 encoders under the LCD | `PTF` quadrature, A = PTF(7-k), B = PTF(3-k) | drag (pointer lock, speed-accelerated; touch: turn around the centre), press-and-hold auto-spin (right half up, left half down), scroll, keys; a click = the F1..F4 key above it (no x10 modifier: SHIFT on the RS7000 gives steps of 10). The emulator queues detents, so fast input is not lost |
| 2 pads | `PTH3`, `PTH4`; velocity read from slot 15 | click, Space / Delete; click height sets the velocity (below); the slider sets the velocity for Space / Delete |
| 68 LEDs + 4 x 7 segments | LED ids `g << 4 | bit` (`LED-S` strobes, `LED-D` data) | lit by the host (or by the demo logic) |
| LCD | SED1335, 240 x 64 | canvas inside the drawing's window, same colours as `virtual_lcd` |
| REC VOLUME, MASTER VOLUME | analog audio path, not seen by the CPU | knobs; sent as `vol` messages |

**The menu** (2026-11-04, the owner's redrawn panel): the drawn icon left of the MASTER EFFECT bar (`controls.MENU`,
the SVG hit area `data-kind="menu"`) opens it, in every view, the iPad app included: Sound, Piano Roll, MIDI CC Pickup,
LCD Contrast, Limiter, Card (insert / eject: the panel has no card slot any more), Keys, Hardware view, Full screen and,
when the page is served by rs7000_boot, **Emulator setup...** (below). The connection status is the menu's first line
and a dot at the icon's corner (neither in the iPad app, which is always connected); a naming page shows **ABC** beside
the icon. A click elsewhere or Esc closes the menu. The menu is drawn at a fixed, readable size (`web/panel.css` `.menu`).

**Emulator setup** (the page served by rs7000_boot): rs7000_boot's ROM files (flash, style ROM, wave ROM and its byte
order), its audio output and its MIDI ports, as `{"t":"setup",...}` when the page connects. **Browse...** lists folders
on the emulator's computer (`{"t":"ls","dir":D}`). **Apply** sends `{"t":"setup_apply",...}`: MIDI ports and the audio
output switch at once; new ROM files make rs7000_boot save (SRAM, flash, card) and start again, and the page connects
again by itself. The choices are kept in `rs7007_setup.ini` (README_NATIVE_PANEL.md, "Emulator setup").

**Full screen** (the iPad app starts in it) is laid out for touch: it shows the panel from the MASTER EFFECT / SAMPLING
bars (with the menu icon) down to the TRANSPOSE(-)/(+) print (`FULL_TOP` / `FULL_BOTTOM` in `web/panel.js`); a screen
with height to spare (a 13-inch iPad) shows more of the panel above and below instead of bars. The panel's surface runs
on to the screen's edges (a light line along the left edge, a dark one along the right); **Hardware view** is hidden. (Until 2026-11-04 full screen also moved TRACK SELECT and hid the badge's small
print; the redrawn panel has TRACK SELECT left of the TRACK keys and no small print, everywhere.)

**The redrawn panel** (2026-11-04): TRANSPOSE / CAPS moved up beside OCT UP, MUTE / SOLO (with its LED) up to the left of
the SECTION keys, TRACK SELECT up to the left of the TRACK keys; the strip above MASTER EFFECT (the old toolbar) and the
SmartMedia slot at the bottom are gone (`compose.VIEW`). The case's outline lines are not drawn in any view (the drawings keep them only to line the
top and bottom halves up), so the panel's surface runs to its edges, as in Charles's full screen.

**The finish** (`build_ui.py`, "Satin finish" and after): the drawing is given some depth, with nothing taken from a
photograph:

- the surface: light from above, a faint brushed streak and fine grain (noise tiles generated with a fixed seed);
- the knobs, the effect selector and the encoders are pictures: `knob_render.py` renders the RS7000's rubber knob from
  straight above (a flat notched top, grooved sides, a flared skirt, lit from the upper left, its shadow on the panel)
  turned through one notch period (22.5 degrees) in 16 frames, into `src/knob_frames.png`; each knob shows the frame
  for its angle (`knobFrame` in `web/panel.js`), so the notches turn while the light and the shadow stay. The encoders
  turn 7.5 degrees a detent (a third of a notch: the hardware's 15 read as a step backwards). The PNG is committed;
  re-render it after changing the knob: `python3 ui/knob_render.py` (needs numpy and Pillow);
- keys and pads: a short shadow (stacked translucent shapes) and a domed face; a pressed key sinks a little, its shadow
  pulls in and its top goes into shade;
- the two lines across the panel are V-grooves moulded into it, as photos of the unit show: the upper one in segments
  broken by the columns of lines under the MASTER EFFECT knobs, each with chamfered ends; the middle one with rounded
  bends. The BPM window sits in a chamfered opening.

No SVG filters are used (the native window's renderer, lunasvg, has none; `native_assets.py` bakes everything else).

**Tap zones:** each key also has an invisible tap zone (`#zones`, under the hit areas), grown towards its neighbours by
half the gap (at most 9 panel units a side; `tap_zones` in `build_ui.py`, listed in `controls.json` as `zones`, and as
`zones_full` for full screen's layout). The
drawn keys are about 17 x 12 panel units with 26 between them, so a touch only has to land in the key's share of that
space: in full screen on an iPad mini the smallest zone is about 42 pt across (59 of the 78 keys get 44 pt or more), on an
11-inch iPad 47 pt.

`dist/controls.json` is the control table (positions in the panel's coordinate system and the firmware ids).
`controls.py` is where it is written down; `compose.py` stacks the two drawings (the lower one is the same unit at
about 0.9 scale, measured and mapped onto the upper one).

## Colours

All colours are set in `build_ui.py` (top: `BODY`, `LCD_GREEN`, `RED/LIME/YELLOW`, `FACE_*`, `BLACK_BUTTONS`, `GRAY_BUTTONS`,
`LED_LIME`, `LED_YELLOW`) and `web/panel.css`; the LCD pixel colours are `LCD_BG/LCD_GAP` in `web/panel.js`.

| Item | Colour |
|---|---|
| Body | `#B0ACA3` |
| LCD background | `#B7BD0D` (grid lines `#A5AA0C`, 1/8 of the dot pitch: about 0.065 mm on the real 0.52 mm pitch); lit dots `#182210` at the normal contrast. The LCD Contrast button has two sliders and a checkbox, all remembered per browser: Contrast (0-100, 50 = normal); Hue (0 = this green; 0-90 goes once round the colour circle at the same perceived lightness, in OKLCH, with the chroma cut back where sRGB runs out; 90-100 fades to a white display `#F0F1EC`); INV (inverted: the dots in the light colour on the dark one) |
| Printing (text and lines) | `#242935`; the case outline stays black; no Yamaha logo |
| Box round the LCD | `#242935`, its 8 bars of lines `#62686F` |
| Red LEDs | `#FF462A` (the glow of every LED at half strength) |
| 7-segment digits | `#EC0823` |
| Lime LEDs: EFFECT ON/OFF, LOOP REMIX, SAMPLE EDIT, MIDI OUT A/B, KEYBOARD, ARPEGGIO ON, PLAY, PATTERN, PATT CHAIN, SONG, UTILITY | `#83F600` |
| Yellow LEDs: PLAY FX SELECT, WAVE, AMP/FILTER/PITCH, PORTAMENTO TYPE, FILTER TYPE | `#FFDA00` |
| Pots and encoders | black caps (the encoder's outer ring is left as drawn, unfilled); pots have a white indicator line |
| Black buttons (A-J, KEYBOARD, ARPEGGIO, TRANSPOSE, MUTE/SOLO, TRACK SELECT, MUTE/SCENE, MEMORY 1-5, MIXER, GROOVE, PLAY FX, MIDI DELAY, VOICE EDIT, EFFECT, SETUP, MASTER, SAVE, LOAD, JOB, EDIT, EFFECT ON/OFF, LOOP REMIX, SAMPLE EDIT) | `#000000`, pressed `#1C1C1C` |
| White buttons (STANDBY, PATTERN, PATT CHAIN, SONG, UTILITY, SHIFT, REC, RESTART, STOP, PLAY, FFWD, RWD, OCT DOWN/UP, STORE, EXIT, TAP, tracks 5-8 and 13-16) | `#FFFFFF`, pressed `#BFBFBF` (25 % darker) |
| Gray buttons (tracks 1-4 and 9-12, PAD 1, PAD 2) | `#63645F`, pressed `#4E4F4B` (about 20 % darker) |

Not in the colour list and therefore left white (pressed `#BFBFBF`): F1-F4, SEQUENCE PLAY FX SELECT, AMP/FILTER/PITCH,
LFO WAVE, PORTAMENTO TYPE, FILTER TYPE. An unlit LED shows a dark lens of its own colour. The SUB MODE chart, the label boxes
and other white print in the drawings were left white.

## Protocol

JSON text frames over a WebSocket (`?ws=ws://127.0.0.1:8765` in the page URL, or the Emulator link box).
The page works without a connection too: it then drives its own LEDs ("demo") so the panel can be tried out.

Page to emulator:

| Message | Meaning |
|---|---|
| `{"t":"hello","ui":"rs7000-panel","v":1}` | sent on connect, followed by `state` |
| `{"t":"state","pots":[24 x 0..255],"sw":[11 column bytes],"gpio":{"effect":false,"card":false},"fx":0,"vol":{"master":0.8,"rec":0.5}}` | full state on connect. The emulator takes the switch columns, EFFECT and the pad velocity (slot 15) from it but **not the knob positions**: the firmware treats any analog change as a knob being turned, so applying the page's knobs on connect would set TRACK VOLUME, CUTOFF etc. to wherever the page draws them. Knobs reach the firmware only through `pot` (the user turning one), as on the real unit. The exception is the four MASTER EFFECT knobs (slots 6, 14, 22, 7): the page remembers them, and the emulator turns them back to the reported positions once the OS is ready (`docs/MASTER_EFFECT_RESTORE.md`). |
| `{"t":"sw","code":68,"down":true}` | a switch changed; `code` is the matrix code (0x44 = PLAY); 0x58 / 0x59 are the GPIO switches |
| `{"t":"pot","slot":5,"v":128}` | analog slot 0..23, 8-bit (the firmware keeps 7 bits) |
| `{"t":"naming","on":true}` | the OS shows a page where a name is typed (JOB 26 PHRASE NAME, JOB 36 STYLE NAME, the SAVE FILE NAME page): the letter keys are alphabetical until `"on":false` (`docs/PANEL_KEYS.md`). Sent when it changes and on connect |
| `{"t":"enc","k":0,"d":1}` | encoder k (0..3), `d` = number of detents, -64..64 (sign = direction; which way is clockwise is unconfirmed); the emulator queues them and hands the firmware one per read |
| `{"t":"pad","n":0,"down":true,"vel":100}` | pad 0 / 1; a `pot` for slot 15 is sent first (`vel` x 2). A mouse click sets `vel` from the click height, measured from the bottom edge of the pad (bottom = softest, top = hardest): 5 % = 1, 90 % = 127, linear in between, clamped outside (constants `PAD_Y_LO` / `PAD_Y_HI` in `panel.js`). Space / Delete use the slider value The emulator converts `vel` into the pad circuit's reading for slot 15, which FALLS as the hit gets harder (firmware curve measured on MIDI OUT: 255 = velocity 12, the softest the firmware produces; 152 = 127; table `Panel::kPadReading`), so the slot-15 value the page sends before is overridden. |
| `{"t":"card","inserted":true}` | SmartMedia card in / out |
| `{"t":"vol","which":"master","v":0.8}` | master / rec volume knob, 0..1 (MASTER scales the emulator's live audio) |
| `{"t":"audio","on":true}` | start (`false`: stop) the live audio stream to this page; sent by the SOUND button |
| `{"t":"midi","b":[176,74,10]}` | bytes for the emulator's MIDI IN (from the MIDI IN port chosen in the drawer's MIDI box, or `RS7000Panel.midi(bytes)`) |
| `{"t":"pickup","on":true}` | the MIDI CC Pickup button (also sent on connect): soft takeover for the CCs the knobs answer (README_MIDI.md) |
| `{"t":"limiter","on":true}` | the Limiter button (also sent on connect, remembered in the browser): the true-peak brickwall limiter on the emulator's live output (docs/LIMITER.md) |
| `{"t":"proll","on":true}` | the Piano Roll button (also sent on connect): watch for EDIT and send the phrase (`docs/PIANO_ROLL.md`) |
| `{"t":"proll_edit","key":"0.0.15.0","rev":3,"ev":[[t,"n",note,vel,gate],[t,"c",cc,v],[t,"b",v14],[t,"a",v],[t,"p",note,v],...]}` | the window's complete list of notes, CC, pitch bend (0..16383, 8192 = centre), channel and poly aftertouch after an edit; `t` in ticks (480 per quarter note). The emulator keeps the phrase's other events (program change, RPN/NRPN, sysex, tempo) and writes the phrase |
| `{"t":"proll_close"}` | the window was closed; it opens again with the next EDIT |

Emulator to page:

| Message | Meaning |
|---|---|
| `{"t":"led","id":34,"on":true}` | one LED by id (0x22 = PATTERN) |
| `{"t":"ledw","g":9,"w":33}` | the 16 bits of group g (ids `g << 4 | 0..15`) |
| `{"t":"leds","on":[34,124]}` | the complete set of lit LEDs |
| `{"t":"seg","text":"120.0"}` | the four digits (shortcut for the 0x30..0x67 LEDs) |
| `{"t":"audio","on":true,"rate":44100,"ch":2,"fmt":"s16le"}` | confirms an audio request |
| `{"t":"midi","port":"A","b":[176,7,100]}` | what the OS sent on MIDI OUT A / B; the page passes it to the output chosen for that port |
| binary message `"RSA1"` | 10 ms of audio: bytes 0-3 `RSA1`, 4-7 rate (u32 LE), 8-9 channels, 10-11 0, 12-15 block number (u32 LE), then interleaved s16le. A page that falls behind (socket backlog > 64 KB) has blocks skipped, never queued |
| `{"t":"pot","slot":5,"v":128}` / `{"t":"pots","v":[24 x 0..255]}` | the emulator moved a knob itself (knob sync: the value the OS holds for the current track and knob mode, see `docs/KNOB_SYNC.md`) / all 24 positions, sent on connect. The page redraws the knob and does not send it back |
| `{"t":"proll_pos","tick":4212,"bar":2,"play":true,"rate":1120.0,"delay":0.080}` | the Piano Roll's play head: ticks from the top (-1 = at the top), the bar within the pattern, playing, ticks per second, seconds of sound queued in the emulator (`docs/PIANO_ROLL.md` "Play head") |
| `{"t":"proll","open":true,"key":"0.0.15.0","rev":3,"pattern":0,"section":0,"track":15,"ch":15,"phrase":0,"name":"BkTrnA16","len":15360,"bar":1920,"beat":480,"ev":[...]}` | the phrase of the current track for the Piano Roll window (same `ev` format as `proll_edit`); `applied` after an edit was written, `error` if it was not, `readonly` + `why` for a preset phrase or an empty track, `osedit` while the RS7000 is on its own edit page. `{"t":"proll","open":false}` closes the window |
| `{"t":"lcd","w":240,"h":64,"fmt":"1bpp","data":"<base64>"}` | a frame; `1bpp` = rows padded to whole bytes, MSB = leftmost pixel, 1 = dark (1920 bytes); `8bpp` = one byte per pixel, non-zero = dark |

A page that embeds this one can use `window.RS7000Panel` (`on(fn)`, `receive(msg)`, `setLed`, `setLedWord`,
`setSegText`, `lcdFrame`, `press`, `release`, `setPot`, `connect`).

## Connecting the emulator

```
build/rs7000_boot flash.bin --panel-port 8765 --panel-html ui/dist/rs7000_panel.html [--panel-log]
```

then open `http://127.0.0.1:8765/` (a plain GET is redirected to `/?ws=ws://127.0.0.1:8765/`, so the page connects by
itself). Without `--panel-html`, open the file and type `ws://127.0.0.1:8765/` into the Emulator box. The server listens on
127.0.0.1 only (`--panel-host` to change that) and refuses WebSocket connections from web pages that are not on
localhost, so another site cannot press your keys. The panel stays up after the CPU stops; Ctrl-C ends the run.

What the emulator does with the messages: `sw` sets a matrix position (0x58 = EFFECT on PTD0; 0x59 is ignored, the
card has its own message); `pot` sets an analog slot; `enc` latches a pulse for that encoder with B high for +1; `pad`
raises PTH3 / PTH4; `card` inserts or ejects the SmartMedia card (only if the harness has one, `--card`; otherwise
the emulator puts it back and says why). On connect the emulator ignores the `gpio.card` flag of `state` and sends its
own `{"t":"card","inserted":...}` (the page accepts that message and does not echo it), then `leds`, `pots`, `naming` and one
`lcd` frame. After that it sends `ledw` for each LED word that changes and an `lcd` frame whenever the picture changes
(at most 20 per second).

## Not done yet / unverified

* The emulator side is `Panel` + `PanelBridge` + `WsServer` (see "Connecting the emulator"). The OS only drives the LEDs
  so far: the scan task needs the RTOS kernel, which is not in the update file, and the encoder / pad interrupts are not
  delivered (their INTC lines are unknown).
* From the panel map and not confirmed: which direction is clockwise on the encoders, the left-to-right order of the
  four MASTER EFFECT knobs (slots 6, 14, 22, 7), the order of the selector contacts, the card-detect polarity, and
  the strobe assignment behind the LED words.
* Knob travel (7 o'clock to 5 o'clock, 300 degrees) was measured on the printed scale; the knobs start where the
  drawing shows them.
* The page uses the owner's drawings as they are, including the Yamaha logo; keep it for personal use.
