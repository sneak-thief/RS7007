# The front panel in its own window (no browser)

`rs7000_boot --panel-native` (or `--window`) opens the RS7000 front panel in a window of its own. It shows the same artwork as the browser panel, and the clicks, drags and keys work the same way. Everything runs in one program, with no browser, WebSocket or Web MIDI involved. It builds for Windows and Linux. It uses SDL2, a small library for windows and input, which the Windows build includes.

```bat
rs7000_boot.exe real.bin --cold --style-rom ic93_style.bin --swp-wave-image wave.bin --panel-native --audio wasapi --card card.smc --sram-file sram.bin --max 0
```

* **Closing the window** ends the run and saves the SRAM, card and flash files, like Ctrl+C.
* **The browser panel** still works. `--panel-port` and `--panel-native` can be used together.
* **Knob sync** works as in the browser: the knobs show the values of the current track and knob mode.

## Using it

| Control | How |
|---|---|
| Keys | Click to press, hold the mouse button to hold. **Right-click** or **Alt+click** latches a key (orange outline). Click it again with the right button to release it. For SHIFT + key, hold Shift on the computer keyboard (or latch SHIFT) and click the key, as on the unit. |
| Knobs | Drag up/down or scroll. **Alt** = fine. **Double-click** = back to the drawn position. A bubble shows the parameter and value. |
| Encoders | Drag in any direction: once you drag, the mouse pointer is held so it never hits the screen edge, and faster = more steps. **Press and hold** without moving to spin: right half up, left half down, speeding up. Scroll = one step. **Click** = the F key above it. For steps of 10, hold SHIFT, as on the unit. |
| Effect type selector | Click a position, drag round, or scroll. |
| Pads | The click height sets the velocity: bottom = soft, top = hard. Space / Delete play them at velocity 100. |
| Keyboard | The same map as the browser panel (`docs/PANEL_KEYS.md`): Q-P = SECTION A-J, A-L and Z-M = TRACK 1-16, Shift = SHIFT, Ctrl = TRACK SELECT, `[` `]` `\` = RETURN TO ZERO / STOP / PLAY, arrows, PgUp / PgDn / Home / End for the encoders. **Keys** in the menu lists them all; Alt stands in for missing F / PgUp / Home keys. |

The menu (2026-11-04): the drawn icon left of the MASTER EFFECT bar opens it, as on the page: Piano Roll, MIDI CC
Pickup, LCD Contrast, Limiter, Card (insert / eject, needs `--card`: the redrawn panel has no card slot), Keys and
**Emulator setup...**. A click elsewhere or Esc closes it. A naming page shows **ABC** beside the icon. There is no
connection status (the emulator runs in this program).

* **Piano Roll** turns on the piano roll editor. Press **EDIT** on the RS7000 to edit the current track's events and it
  opens in a window of its own, beside the panel (see "Piano Roll" below).
* **MIDI CC Pickup** turns on soft takeover for the knob CCs coming in on MIDI IN (README_MIDI.md).
* **LCD Contrast** opens the page's popup:
  * **Contrast** (0–100, 50 = normal; double-click = 50).
  * **Hue** (0–90 turns the colour round the colour circle at the same lightness, 90–100 fades to a white panel; double-click = 0). The swatch shows the colour.
  * **INV**: light dots on a dark background.
  * **reset** returns to 50, green and normal.
  * The mouse wheel moves a slider by 1. A click outside the popup or Esc closes it (Esc does not press EXIT while it is open).
* **ABC keys** appears while a naming page is shown.
* **Limiter On / Off** switches the main output's limiter.
* **Keys** shows the keyboard help.

The browser's Sound and Hardware view buttons are not in the window: it plays through the emulator's own `--audio`, and its MIDI ports are set with `--midi-in-port` and so on. LED test and Reset knobs left the page's bar too (double-click a knob to reset it).

The LCD looks as on the page: the same colours, and a line between the dots of 1/8 of the dot pitch. It is drawn at the size it is shown, in screen pixels, each pixel getting the exact share of dot and line it covers, so the lines stay fine and even at any window size.

With `--panel-port N` as well, the browser page can connect while the window is open. Both drive the same panel, and the window's knob pointers follow knobs turned elsewhere (the page, MIDI CCs).

The window can be resized and maximised, and the panel scales to fit. Some settings are kept in `rs7000_panel.ini` in the folder you start the emulator from:

* the window size;
* the MASTER and REC VOLUME knobs;
* MIDI CC Pickup and Limiter on or off;
* the effect type position;
* the LCD contrast, hue and INV (`lcd_contrast`, `lcd_hue`, `lcd_inv`);
* the Piano Roll: on or off, its window's place and size, the note / controller split, the snap and the lanes shown
  (`proll`, `proll_x` ... `proll_lanes`).

## Piano Roll

The browser panel's Piano Roll (`docs/PIANO_ROLL.md`) as a window of its own, so it can sit beside the panel or on
another screen. It talks to the emulator with the page's messages, so everything about the RS7000's side is the same:
edits are written into the pattern memory, heard on the next pass while the pattern plays, kept when you save, and a
preset phrase opens read only.

* **Opening:** turn **Piano Roll** on in the menu, then press **EDIT** (Enter) on the RS7000 in pattern mode. The
  window follows the current track, section and pattern.
* **Closing:** the window's close box turns the menu item off; turning it on again brings the window straight
  back on the same phrase. Closing the panel window ends the run as before, the Piano Roll open or not.
* **The window:** the title names the pattern, section, track, phrase and length. Move and size it like any window;
  drag the bar between the notes and the controller lanes to share the height. Scroll bars, or the wheel (Shift =
  across, Ctrl = zoom).
* **Toolbar:** Snap (1/4 ... 1/64, triplets, off), zoom - and +, Undo and Redo, and the status (what the emulator did
  with the last change).
* **Mouse and keys:** as on the page (`docs/PIANO_ROLL.md`, "Mouse and keys"): double-click = new note, drag = move,
  drag the right end = length, Alt+drag = copy, right-click = delete, drag on empty space = select; Delete / Backspace,
  Ctrl+A, Esc, Ctrl+Z / Ctrl+Y. Click the keyboard on the left to hear a key (it goes to the RS7000's MIDI IN on the
  track's channel).
* **Lanes:** the chips under the split show or hide a lane (Velocity, each CC in the phrase, Pitch Bend, Channel and
  Poly AT); **+ CC lane** adds one for any controller. Click or drag to draw, right-click or Alt+drag to erase.
* **The panel's keys** still work while the Piano Roll has the focus, except the ones it uses itself (as on the page):
  Space plays PAD 1, `\` is PLAY and so on.
* **Play head:** a blue line follows the sequencer while the pattern plays, where the sound being heard is.

## MIDI

Without a browser there is no Web MIDI. The emulator opens the computer's MIDI ports itself:

```bat
rs7000_boot.exe --midi-list
rs7000_boot.exe ... --panel-native --midi-in-port "UM-ONE" --midi-out-a-port "UM-ONE"
```

* **Choosing a port:** give its number from `--midi-list` or part of its name.
* **Windows** uses its MIDI devices.
* **Linux** uses the ALSA raw MIDI devices (`/dev/snd/midiC*D*`).
* **Without the window:** these options also work with the browser panel or with no panel at all.

## How it is made

**Vector artwork (2026-10-25).** The window draws the panel from SVG at its own pixel size, so it is sharp at any
window size and on high-DPI screens. Before, it scaled one 1956 × 1629 picture.

* **`ui/native_assets.py`** loads the browser panel in headless Chromium and writes `src/native_panel_assets.cpp`:
  * **The panel as plain SVG** (zlib-compressed, 190 KB).
    * The page's CSS is baked into presentation attributes with the computed styles, so no CSS is needed.
    * The colour filters of unlit LEDs (brightness, saturation) are applied to their colours.
    * The 1-pixel LCD outline becomes a 1/3-unit stroke.
    * The small glow of lit 7-segment digits is left out.
  * **181 states:** one per LED, segment, key or pad pressed, and the card. Each is the attribute changes that show it, plus its box.
  * **The positions of every control,** as before.
  * **DejaVu Sans, cut down to ASCII** (10 KB).
* **At run time** (`src/native_panel.cpp`):
  * **lunasvg** (MIT, `third_party/lunasvg`, with its rasteriser plutovg) draws the panel, everything dark and up, at the window's size. It takes 50–200 ms, done once the size has stayed the same for 120 ms; while the window is being resized, the last drawing is scaled.
  * **A second thread with its own copy of the document** draws each state's box with its changes. It keeps the pixels that differ from the dark panel, about 9 ms each. A state the window needs before then is drawn first; until it is ready, that LED or key shows its dark look for a moment.
  * **On top:** the LCD (its 240 × 64 dot grid, area-averaged at the window's pixel size), and the knob pointers and encoder marks as smooth lines.
  * **Text:** the menu, readouts and help come from the font through stb_truetype at the size asked for.
  * **Placement:** the panel is placed on whole pixels and drawn 1:1.
* **Compared with Chromium,** lunasvg's drawing at 1956 × 1629 differs by more than 48 levels in 0.07 % of the pixels: anti-aliasing on thin lines.
* **After changing the panel artwork** (`ui/build_ui.py`), run `python3 ui/native_assets.py`. `--png DIR` also saves the baked SVG and Chromium's picture, to compare.
* `include/rs7000lcd/native_panel.hpp`, `src/native_panel.cpp`: the window runs on its own thread. The emulator thread applies the user's input and publishes the LEDs, LCD, card and knob moves (`NativePanel::service()`).
* `include/rs7000lcd/midi_ports.hpp`, `src/midi_ports.cpp`: the MIDI ports (`tests/midi_ports_tests.cpp`).
* **Building on Linux:** `sudo apt install libsdl2-dev` before running CMake. Without SDL2 the emulator builds anyway, and `--panel-native` says why it is missing.

Tested in a virtual X display on Linux, and the Windows build under Wine. Driven by simulated mouse and keyboard input:

* keys, latching, knob drags;
* encoder scroll, drag and hold;
* pad velocity, the keyboard, the effect selector;
* the menu and the emulator setup;
* closing the window.

The MIDI ports were tested on Linux with a pipe in place of a device. The Windows MIDI ports and real hardware are not tested yet.

## Emulator setup

The menu's **Emulator setup...** (the window and the browser page served by rs7000_boot) shows and changes:

* **ROM files:** the flash image, the style ROM and the wave ROM, and whether the wave image is
  little-endian (`--swp-wave-le`). **Browse...** opens the system's file dialog (Windows; macOS through osascript;
  Linux through zenity or kdialog, else use the page's Browse). **Apply** with new ROM files saves the SRAM, the flash
  and the card as at Ctrl+C and starts rs7000_boot again with the same command line (the window opens again, a page
  connects again by itself).
* **Audio output:** the devices the system lists (WASAPI devices on Windows, PulseAudio sinks on Linux, CoreAudio's
  default on macOS), no device, or another spec (`--audio` syntax). Switched at once.
* **MIDI IN / OUT A / OUT B:** the computer's MIDI ports (`--midi-list`). Switched at once.

The choices are written to `rs7007_setup.ini` in the folder rs7000_boot runs in (next to `rs7000_panel.ini`); only what
actually opened is kept, so a device that failed is not tried at the next start. A key in that file wins over the same
option on the command line (the flash path, `--style-rom`, `--swp-wave-image`, `--swp-wave-le`, `--audio`,
`--midi-in-port`, `--midi-out-a-port`, `--midi-out-b-port`): the menu was used last. Delete a line (or the file) to let
the command line decide again, or start with `--no-setup-file`. With the file, `rs7000_boot --cold --panel-native` needs
no ROM paths at all.# The front panel in its own window (no browser)

`rs7000_boot --panel-native` (or `--window`) opens the RS7000 front panel in a window of its own. It shows the same artwork as the browser panel, and the clicks, drags and keys work the same way. Everything runs in one program, with no browser, WebSocket or Web MIDI involved. It builds for Windows and Linux. It uses SDL2, a small library for windows and input, which the Windows build includes.

```bat
rs7000_boot.exe real.bin --cold --style-rom ic93_style.bin --swp-wave-image wave.bin --panel-native --audio wasapi --card card.smc --sram-file sram.bin --max 0
```

* **Closing the window** ends the run and saves the SRAM, card and flash files, like Ctrl+C.
* **The browser panel** still works. `--panel-port` and `--panel-native` can be used together.
* **Knob sync** works as in the browser: the knobs show the values of the current track and knob mode.

## Using it

| Control | How |
|---|---|
| Keys | Click to press, hold the mouse button to hold. **Right-click** or **Alt+click** latches a key (orange outline). Click it again with the right button to release it. For SHIFT + key, hold Shift on the computer keyboard (or latch SHIFT) and click the key, as on the unit. |
| Knobs | Drag up/down or scroll. **Alt** = fine. **Double-click** = back to the drawn position. A bubble shows the parameter and value. |
| Encoders | Drag in any direction: once you drag, the mouse pointer is held so it never hits the screen edge, and faster = more steps. **Press and hold** without moving to spin: right half up, left half down, speeding up. Scroll = one step. **Click** = the F key above it. For steps of 10, hold SHIFT, as on the unit. |
| Effect type selector | Click a position, drag round, or scroll. |
| Pads | The click height sets the velocity: bottom = soft, top = hard. Space / Delete play them at velocity 100. |
| Keyboard | The same map as the browser panel (`docs/PANEL_KEYS.md`): Q-P = SECTION A-J, A-L and Z-M = TRACK 1-16, Shift = SHIFT, Ctrl = TRACK SELECT, `[` `]` `\` = RETURN TO ZERO / STOP / PLAY, arrows, PgUp / PgDn / Home / End for the encoders. **Keys** in the menu lists them all; Alt stands in for missing F / PgUp / Home keys. |

The menu (2026-11-04): the drawn icon left of the MASTER EFFECT bar opens it, as on the page: Piano Roll, MIDI CC
Pickup, LCD Contrast, Limiter, Card (insert / eject, needs `--card`: the redrawn panel has no card slot), Keys and
**Emulator setup...**. A click elsewhere or Esc closes it. A naming page shows **ABC** beside the icon. There is no
connection status (the emulator runs in this program).

* **Piano Roll** turns on the piano roll editor. Press **EDIT** on the RS7000 to edit the current track's events and it
  opens in a window of its own, beside the panel (see "Piano Roll" below).
* **MIDI CC Pickup** turns on soft takeover for the knob CCs coming in on MIDI IN (README_MIDI.md).
* **LCD Contrast** opens the page's popup:
  * **Contrast** (0–100, 50 = normal; double-click = 50).
  * **Hue** (0–90 turns the colour round the colour circle at the same lightness, 90–100 fades to a white panel; double-click = 0). The swatch shows the colour.
  * **INV**: light dots on a dark background.
  * **reset** returns to 50, green and normal.
  * The mouse wheel moves a slider by 1. A click outside the popup or Esc closes it (Esc does not press EXIT while it is open).
* **ABC keys** appears while a naming page is shown.
* **Limiter On / Off** switches the main output's limiter.
* **Keys** shows the keyboard help.

The browser's Sound and Hardware view buttons are not in the window: it plays through the emulator's own `--audio`, and its MIDI ports are set with `--midi-in-port` and so on. LED test and Reset knobs left the page's bar too (double-click a knob to reset it).

The LCD looks as on the page: the same colours, and a line between the dots of 1/8 of the dot pitch. It is drawn at the size it is shown, in screen pixels, each pixel getting the exact share of dot and line it covers, so the lines stay fine and even at any window size.

With `--panel-port N` as well, the browser page can connect while the window is open. Both drive the same panel, and the window's knob pointers follow knobs turned elsewhere (the page, MIDI CCs).

The window can be resized and maximised, and the panel scales to fit. Some settings are kept in `rs7000_panel.ini` in the folder you start the emulator from:

* the window size;
* the MASTER and REC VOLUME knobs;
* MIDI CC Pickup and Limiter on or off;
* the effect type position;
* the LCD contrast, hue and INV (`lcd_contrast`, `lcd_hue`, `lcd_inv`);
* the Piano Roll: on or off, its window's place and size, the note / controller split, the snap and the lanes shown
  (`proll`, `proll_x` ... `proll_lanes`).

## Piano Roll

The browser panel's Piano Roll (`docs/PIANO_ROLL.md`) as a window of its own, so it can sit beside the panel or on
another screen. It talks to the emulator with the page's messages, so everything about the RS7000's side is the same:
edits are written into the pattern memory, heard on the next pass while the pattern plays, kept when you save, and a
preset phrase opens read only.

* **Opening:** turn **Piano Roll** on in the menu, then press **EDIT** (Enter) on the RS7000 in pattern mode. The
  window follows the current track, section and pattern.
* **Closing:** the window's close box turns the menu item off; turning it on again brings the window straight
  back on the same phrase. Closing the panel window ends the run as before, the Piano Roll open or not.
* **The window:** the title names the pattern, section, track, phrase and length. Move and size it like any window;
  drag the bar between the notes and the controller lanes to share the height. Scroll bars, or the wheel (Shift =
  across, Ctrl = zoom).
* **Toolbar:** Snap (1/4 ... 1/64, triplets, off), zoom - and +, Undo and Redo, and the status (what the emulator did
  with the last change).
* **Mouse and keys:** as on the page (`docs/PIANO_ROLL.md`, "Mouse and keys"): double-click = new note, drag = move,
  drag the right end = length, Alt+drag = copy, right-click = delete, drag on empty space = select; Delete / Backspace,
  Ctrl+A, Esc, Ctrl+Z / Ctrl+Y. Click the keyboard on the left to hear a key (it goes to the RS7000's MIDI IN on the
  track's channel).
* **Lanes:** the chips under the split show or hide a lane (Velocity, each CC in the phrase, Pitch Bend, Channel and
  Poly AT); **+ CC lane** adds one for any controller. Click or drag to draw, right-click or Alt+drag to erase.
* **The panel's keys** still work while the Piano Roll has the focus, except the ones it uses itself (as on the page):
  Space plays PAD 1, `\` is PLAY and so on.
* **Play head:** a blue line follows the sequencer while the pattern plays, where the sound being heard is.

## MIDI

Without a browser there is no Web MIDI. The emulator opens the computer's MIDI ports itself:

```bat
rs7000_boot.exe --midi-list
rs7000_boot.exe ... --panel-native --midi-in-port "UM-ONE" --midi-out-a-port "UM-ONE"
```

* **Choosing a port:** give its number from `--midi-list` or part of its name.
* **Windows** uses its MIDI devices.
* **Linux** uses the ALSA raw MIDI devices (`/dev/snd/midiC*D*`).
* **Without the window:** these options also work with the browser panel or with no panel at all.

## How it is made

**Vector artwork (2026-10-25).** The window draws the panel from SVG at its own pixel size, so it is sharp at any
window size and on high-DPI screens. Before, it scaled one 1956 × 1629 picture.

* **`ui/native_assets.py`** loads the browser panel in headless Chromium and writes `src/native_panel_assets.cpp`:
  * **The panel as plain SVG** (zlib-compressed, 190 KB).
    * The page's CSS is baked into presentation attributes with the computed styles, so no CSS is needed.
    * The colour filters of unlit LEDs (brightness, saturation) are applied to their colours.
    * The 1-pixel LCD outline becomes a 1/3-unit stroke.
    * The small glow of lit 7-segment digits is left out.
  * **181 states:** one per LED, segment, key or pad pressed, and the card. Each is the attribute changes that show it, plus its box.
  * **The positions of every control,** as before.
  * **DejaVu Sans, cut down to ASCII** (10 KB).
* **At run time** (`src/native_panel.cpp`):
  * **lunasvg** (MIT, `third_party/lunasvg`, with its rasteriser plutovg) draws the panel, everything dark and up, at the window's size. It takes 50–200 ms, done once the size has stayed the same for 120 ms; while the window is being resized, the last drawing is scaled.
  * **A second thread with its own copy of the document** draws each state's box with its changes. It keeps the pixels that differ from the dark panel, about 9 ms each. A state the window needs before then is drawn first; until it is ready, that LED or key shows its dark look for a moment.
  * **On top:** the LCD (its 240 × 64 dot grid, area-averaged at the window's pixel size), and the knob pointers and encoder marks as smooth lines.
  * **Text:** the menu, readouts and help come from the font through stb_truetype at the size asked for.
  * **Placement:** the panel is placed on whole pixels and drawn 1:1.
* **Compared with Chromium,** lunasvg's drawing at 1956 × 1629 differs by more than 48 levels in 0.07 % of the pixels: anti-aliasing on thin lines.
* **After changing the panel artwork** (`ui/build_ui.py`), run `python3 ui/native_assets.py`. `--png DIR` also saves the baked SVG and Chromium's picture, to compare.
* `include/rs7000lcd/native_panel.hpp`, `src/native_panel.cpp`: the window runs on its own thread. The emulator thread applies the user's input and publishes the LEDs, LCD, card and knob moves (`NativePanel::service()`).
* `include/rs7000lcd/midi_ports.hpp`, `src/midi_ports.cpp`: the MIDI ports (`tests/midi_ports_tests.cpp`).
* **Building on Linux:** `sudo apt install libsdl2-dev` before running CMake. Without SDL2 the emulator builds anyway, and `--panel-native` says why it is missing.

Tested in a virtual X display on Linux, and the Windows build under Wine. Driven by simulated mouse and keyboard input:

* keys, latching, knob drags;
* encoder scroll, drag and hold;
* pad velocity, the keyboard, the effect selector;
* the menu and the emulator setup;
* closing the window.

The MIDI ports were tested on Linux with a pipe in place of a device. The Windows MIDI ports and real hardware are not tested yet.

## Emulator setup

The menu's **Emulator setup...** (the window and the browser page served by rs7000_boot) shows and changes:

* **ROM files:** the flash image, the style ROM (optional) and the wave ROM, and whether the wave image is
  little-endian (`--swp-wave-le`). **Browse...** opens the system's file dialog (Windows; macOS through osascript;
  Linux through zenity or kdialog, else use the page's Browse). **Apply** with new ROM files saves the SRAM, the flash
  and the card as at Ctrl+C and starts rs7000_boot again with the same command line (the window opens again, a page
  connects again by itself).
* **Audio output:** the devices the system lists (WASAPI devices on Windows, PulseAudio sinks on Linux, CoreAudio's
  default on macOS), no device, or another spec (`--audio` syntax). Switched at once.
* **MIDI IN / OUT A / OUT B:** the computer's MIDI ports (`--midi-list`). Switched at once.

The choices are written to `rs7007_setup.ini` in the folder rs7000_boot runs in (next to `rs7000_panel.ini`); only what
actually opened is kept, so a device that failed is not tried at the next start. A key in that file wins over the same
option on the command line (the flash path, `--style-rom`, `--swp-wave-image`, `--swp-wave-le`, `--audio`,
`--midi-in-port`, `--midi-out-a-port`, `--midi-out-b-port`): the menu was used last. Delete a line (or the file) to let
the command line decide again, or start with `--no-setup-file`. With the file, `rs7000_boot --cold --panel-native` needs
no ROM paths at all.
