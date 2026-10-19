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
| SmartMedia slot | Click to insert or eject (insert needs `--card`). |
| Keyboard | The same map as the browser panel (`docs/PANEL_KEYS.md`): Q-P = SECTION A-J, A-L and Z-M = TRACK 1-16, Shift = SHIFT, Ctrl = TRACK SELECT, `[` `]` `\` = RETURN TO ZERO / STOP / PLAY, arrows, PgUp / PgDn / Home / End for the encoders. **Keys** in the toolbar lists them all. |

Toolbar:

* **LED test** lights every LED.
* **MIDI CC Pickup** turns on soft takeover for the knob CCs coming in on MIDI IN (README_MIDI.md).
* **Reset knobs** puts every knob back where the drawing shows it.
* **Keys** shows the keyboard help.
* On the right, the toolbar shows the MIDI ports in use.

The window can be resized and maximised, and the panel scales to fit. Some settings are kept in `rs7000_panel.ini` in the folder you start the emulator from:

* the window size;
* the MASTER and REC VOLUME knobs;
* MIDI CC Pickup on or off;
* the effect type position.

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

* `ui/native_assets.py` draws the browser panel's SVG once, with headless Chromium, into `src/native_panel_assets.cpp`. It holds:
  * the whole panel with everything dark and up;
  * for each LED, segment and key, a small patch of the pixels that change when it is lit or pressed;
  * the positions of every control;
  * a text font (DejaVu Sans).
* At run time the window draws:
  * the base picture;
  * the patches for what is lit or pressed;
  * the LCD as its 240 × 64 dot grid;
  * the knob pointers and encoder marks as smooth lines.

  So it looks like the browser panel without needing a browser. Rerun the script after changing the panel artwork (`ui/build_ui.py`).
* `include/rs7000lcd/native_panel.hpp`, `src/native_panel.cpp`: the window runs on its own thread. The emulator thread applies the user's input and publishes the LEDs, LCD, card and knob moves (`NativePanel::service()`).
* `include/rs7000lcd/midi_ports.hpp`, `src/midi_ports.cpp`: the MIDI ports (`tests/midi_ports_tests.cpp`).
* **Building on Linux:** `sudo apt install libsdl2-dev` before running CMake. Without SDL2 the emulator builds anyway, and `--panel-native` says why it is missing.

Tested in a virtual X display on Linux, and the Windows build under Wine. Driven by simulated mouse and keyboard input:

* keys, latching, knob drags;
* encoder scroll, drag and hold;
* pad velocity, the keyboard, the effect selector;
* the card slot, the toolbar;
* closing the window.

The MIDI ports were tested on Linux with a pipe in place of a device. The Windows MIDI ports and real hardware are not tested yet.
