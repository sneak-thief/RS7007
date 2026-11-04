# RS7007 as a VST3 instrument (Windows)

`plugin/` builds the emulator as a VST3 instrument with [JUCE](https://juce.com) 7: one emulated RS7000 per plug-in
instance, played by the host's audio callback, with the front panel in the plug-in's window. macOS (VST3 and AU) is
planned; the code is written for it but not built yet.

**No Yamaha code or data is included.** You choose your own ROM dumps once (the same files as for `rs7000_boot`).

## Building (WSL / Linux, MinGW-w64)

```
bash scripts/build_rs7000_windows.sh --vst3            # the Windows programs and RS7007.vst3, into /mnt/c/RS7000
bash scripts/build_rs7000_windows.sh --vst3-only       # only RS7007.vst3
```

or by hand:

```
cmake -S . -B build-vst3 -DRS7007_PLUGIN=ON -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-vst3 -j4 --target RS7007_VST3
# -> build-vst3/plugin/RS7007_artefacts/Release/VST3/RS7007.vst3
```

JUCE 7.0.12 is fetched with git at configure time (`-DRS7007_JUCE_DIR=...` uses a checkout instead). JUCE 8 does not build
with Ubuntu's MinGW-w64 (its Direct2D renderer needs newer Windows headers than MinGW ships; llvm-mingw or MSVC have
them); the plug-in's code is plain CMake and works with either toolchain. JUCE's big source files take about 1.5 GB of
memory each to compile, so keep `-j` modest. The `.vst3` is one DLL with nothing next to it (the C++ runtime is linked
in).

## Installing

Copy the **`RS7007.vst3` folder** to `C:\Program Files\Common Files\VST3\` and let the host rescan. It shows as an
instrument, "RS7007" by "RS7007", with a stereo output, MIDI in and MIDI out.

The first time, the plug-in window opens on **Setup** (later: the menu's **Setup...**): choose

| | |
|---|---|
| Flash | the 4 MB dump of IC37 + IC79 (`real.bin`) |
| Style ROM | the 2 MB dump of IC93 (optional) |
| Wave ROM | the 16 MB wave image, as rs7kdump writes it (tick "little-endian" for a `--swp-wave-le` image) |
| SmartMedia card folder | optional: a folder the card is built from (as `--card`) |

and press **Apply and boot**. The paths are kept for every instance and project in
`%APPDATA%\RS7007\RS7007.settings`. The boot takes a few seconds; the LCD says "Booting ..." until the machine runs.
(For tests, the environment variable `RS7007_ROMS` can name a folder with `real.bin`, `ic93_style.bin` and `wave.bin`;
it is used when no flash file is set.)

## What it does

* **Audio:** the RS7000's stereo output. The machine runs at its own 44.1 kHz; at other host rates the output is
  resampled (Lagrange). The MASTER VOLUME knob on the panel scales it, as in `rs7000_boot`.
* **MIDI in:** the host's MIDI goes to the RS7000's MIDI IN at its sample position. With **MIDI CC Pickup** (the
  menu) knob CCs wait until they reach the parameter's value (README_MIDI.md).
* **MIDI out:** MIDI OUT A goes to the host's MIDI output (Setup: off, OUT A, OUT B or both). Note the RS7000's own
  UTILITY > MIDI Setup > ECHO BACK (THRU A after a cold boot): it sends what arrives at MIDI IN back out, so a host
  that routes the plug-in's MIDI output back to its input makes a loop.
* **Host clock (Setup, off by default):** the host's tempo and transport as MIDI clock at MIDI IN (Start / Continue
  with Song Position, Stop, a relocate when the host jumps). Set UTILITY > MIDI SYNC to MIDI on the RS7000 for it to
  follow. Not yet tested against a real host's transport.
* **Saving:** the project keeps the battery SRAM (the RS7000's patterns, songs and settings), the flash only if the OS
  has changed it, the knob positions, the effect type, the MASTER EFFECT knobs (put back as `MfxRestore` does), MIDI CC
  Pickup, Setup's MIDI options and the LCD's look. Loading a project boots the machine again from its SRAM.
* **The card** is 64 MB, or 128 MB (the largest SmartMedia) when the folder holds more. A folder that does not fit
  on 128 MB boots with the slot empty; Setup's last line says so (or how many files went onto the card).
* **Card write-back:** what the OS writes to the card goes back into its folder when the project is saved, when the plug-in
  is removed, and on **Write card back** (Setup). Taking the copy costs the audio thread a moment.
* **Cold boot** (Setup) restarts the machine and keeps the SRAM.

## The panel

The native panel window's artwork, finish and gestures (README_NATIVE_PANEL.md, ui/README.md), drawn with JUCE: the rendered knob
pictures turn with the knobs, keys sink when pressed; click keys (right-click or
Alt+click latches), drag or scroll the knobs (Alt = fine, double-click = the drawn default), drag the encoders in any
direction (the pointer is captured), press and hold to spin, click an encoder for F1 - F4, the pad's click height is the
velocity. The window resizes with the panel's aspect ratio.

The menu: the icon left of the MASTER EFFECT bar opens it, as in the other versions: MIDI CC Pickup, LCD Contrast,
Card (insert / eject: the panel has no card slot), Keys and **Setup...** (ROM files, card folder, host clock, MIDI out;
the host does the audio).

The computer keyboard map is the native panel's (**Keys** in the menu shows it), Alt stand-ins for laptops included
(docs/PANEL_KEYS.md). Hosts keep some keys for
themselves (space for transport, for instance); click the panel first so it has the keyboard focus. Some hosts never
pass keys to plug-ins.

Not in the plug-in yet: the Piano Roll window, the Limiter, sampling input (the plug-in has no audio input bus), the
browser panel, and SCSI disks.

## Tests

`-DRS7007_PLUGIN_TESTS=ON` builds two programs (run on Windows or under Wine):

* `rs7007_vst3_host PLUGIN.vst3 OUT.wav [seconds] [rate] [block] [wait] [two]` loads the `.vst3` through JUCE's VST3
  hosting, renders to a WAV file with notes on MIDI channel 1 from 10 s on, prints the MIDI it got back, saves the state
  and loads it into a second instance; with a 7th argument it also plays two instances side by side.
* `rs7007_editor_shot PREFIX [width] [seconds]` runs the processor and the editor in one program, presses UTILITY and
  writes PNG pictures of the editor.

Checked under Wine 2026-11-03 (with the owner's ROM dumps): boot to the main page, UTILITY opens System 1/4, notes
sound and come back on MIDI OUT A (ECHO BACK), the 48 kHz render has the 44.1 kHz render's spectrum (band levels within
the 0.37 dB the window lengths give), the state (128 KB SRAM) loads into another instance, two instances play at once,
and the machine runs about 13 times faster than real time there.

## Licence

The plug-in links JUCE 7 and the VST3 SDK it ships, both under the GPLv3 (or commercial licences). A binary of the
plug-in that you pass on is therefore covered by that licence; the emulator's own code stays under its licence
(LICENSE), and `plugin/` is kept apart so the other programs are built without JUCE. See THIRD_PARTY_NOTICES.md.
