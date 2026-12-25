# RS7007 as a plug-in instrument (Windows CLAP and VST3, macOS VST3 and AU, Linux CLAP and VST3)

`plugin/` builds the emulator as an instrument plug-in with [JUCE](https://juce.com) 7: one emulated RS7000 per
plug-in instance, played by the host's audio callback, with the front panel in the plug-in's window. Windows: VST3
and CLAP.
macOS: VST3 and Audio Unit, one universal binary each for Apple silicon and Intel (see "macOS" below). Linux (x86-64):
CLAP and VST3 (see "Linux" below).

**No Yamaha code or data is included.** You choose your own ROM dumps once (the same files as for `rs7000_boot`);
[Motif-RS7000_ROM_dumper](https://github.com/sneak-thief/Motif-RS7000_ROM_dumper) reads them from the unit over its serial console.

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

Add `-DRS7007_CLAP=ON` and the target `RS7007_CLAP` for `RS7007.clap` as well (clap-juce-extensions, as on Linux
below); install it in `C:\Program Files\Common Files\CLAP\`. Checked 2026-11-14 under Wine with a minimal CLAP host:
it loads, reports 0.9.4, activates and processes.

**GitHub Actions (all three systems):** `.github/workflows/plugins.yml` builds the plug-ins for Windows (CLAP and
VST3, MinGW-w64), macOS (AU, CLAP and VST3, universal) and Linux (CLAP and VST3, clang) on GitHub's machines. Start it
from the repository's **Actions** tab ("Plug-ins", **Run workflow**, with a tick for each system to build), or push a
tag `v...` to build all three. Each system's plug-ins are packed with their licences, `README.txt` and `SOURCE.txt`
(`scripts/package_plugins.sh`, texts in `plugin/dist/`, the version from `plugin/CMakeLists.txt`) into
`RS7007-<version>-<system>.zip`, kept as the run's **RS7007-Windows-x64**, **RS7007-macOS** and **RS7007-Linux-x64**
artifacts; for a tag they are also attached to the tag's release (made as a draft if there is none yet). The three
build at the same time; a run takes roughly 20-30 minutes.

JUCE 7.0.12 is fetched with git at configure time (`-DRS7007_JUCE_DIR=...` uses a checkout instead). JUCE 8 does not build
with Ubuntu's MinGW-w64 (its Direct2D renderer needs newer Windows headers than MinGW ships; llvm-mingw or MSVC have
them); the plug-in's code is plain CMake and works with either toolchain. JUCE's big source files take about 1.5 GB of
memory each to compile, so keep `-j` modest. JUCE first builds its helper tool `juceaide` for the Linux machine
itself, so the cross-build also needs the Linux X11 and font headers (`sudo apt install mingw-w64 libx11-dev
libxext-dev libxrandr-dev libxinerama-dev libxcursor-dev libfreetype-dev libfontconfig1-dev`). The `.vst3` is one DLL with nothing next to it (the C++ runtime is linked
in).

## macOS (VST3 and AU)

macOS plug-ins have to be built on a Mac (Apple's SDK and tools). Two ways:

**GitHub Actions (no Mac needed):** the "Plug-ins" workflow (`.github/workflows/plugins.yml`, see "GitHub Actions"
above; tick only macOS for a Mac build alone) builds the AU, VST3 and CLAP on GitHub's macOS machines, signs them ad
hoc, checks the AU with Apple's `auval`, and keeps them as the run's **RS7007-macOS** artifact. It sets
`MACOSX_DEPLOYMENT_TARGET=11.0` for the whole configure: JUCE builds its helper tool `juceaide` in a CMake run of its
own, which otherwise targets the runner's macOS 15, where JUCE 7's `CGWindowListCreateImage` call no longer compiles.
On a private repository macOS minutes count ten times against the free allowance.

**On a Mac** (Xcode or its command line tools, and CMake 3.22 or newer, e.g. `brew install cmake`):

```
export MACOSX_DEPLOYMENT_TARGET=11.0
cmake -S . -B build-mac -G Xcode -DRS7007_PLUGIN=ON -DRS7007_CLAP=ON "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"
cmake --build build-mac --config Release --target RS7007_VST3 RS7007_AU RS7007_CLAP
# -> build-mac/plugin/RS7007_artefacts/Release/VST3/RS7007.vst3 and .../AU/RS7007.component
codesign --force --deep --sign - build-mac/plugin/RS7007_artefacts/Release/VST3/RS7007.vst3
codesign --force --deep --sign - build-mac/plugin/RS7007_artefacts/Release/AU/RS7007.component
codesign --force --deep --sign - build-mac/plugin/RS7007_artefacts/Release/CLAP/RS7007.clap
```

**Installing:** copy `RS7007.vst3` to `~/Library/Audio/Plug-Ins/VST3/` and `RS7007.component` to
`~/Library/Audio/Plug-Ins/Components/` (and `RS7007.clap` to `~/Library/Audio/Plug-Ins/CLAP/`), then let the host rescan (for Logic, GarageBand and other AU hosts, logging
out and in is the sure way). Files that came from a download are quarantined by macOS; clear that once with

```
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/RS7007.vst3 ~/Library/Audio/Plug-Ins/Components/RS7007.component
```

The builds are signed ad hoc, not with an Apple Developer ID, so they are not notarised; to give them to other people
without these steps, they need a Developer ID signature and notarisation.

On macOS 11 or newer. The settings are kept in `~/Library/Application Support/RS7007/RS7007.settings`. Everything
else is as on Windows. Two things that differ:

* **Speed:** the emulator translates the RS7000's code into native code (arm64 or x86-64) while it runs. A host that
  does not allow that (Apple's hardened runtime without the "allow JIT" entitlement) makes it fall back to its
  interpreter, as on the iPad: it still runs, at a higher CPU load.
* **MIDI out in AU hosts:** the AU sends MIDI out, but Logic and GarageBand do not pass an instrument's MIDI output
  on to other tracks; the VST3 in hosts that route plug-in MIDI (Ableton Live, Bitwig, Reaper, Cubase) does.

**Status:** the AU and the VST3 from the GitHub workflow are tested as working on a Mac (2026-11-14). The macOS CLAP
has not been tested yet.

## Linux (CLAP and VST3)

Built natively on Linux (x86-64, GCC or clang, CMake 3.22 or newer). JUCE 7 has no CLAP format of its own; with
`-DRS7007_CLAP=ON`, free-audio's [clap-juce-extensions](https://github.com/free-audio/clap-juce-extensions) (pinned to
one commit, fetched with git at configure time; `-DRS7007_CLAP_EXT_DIR=...` uses a checkout with its submodules) wraps
the same processor and editor as a CLAP plug-in.

```
sudo apt install build-essential cmake git ninja-build libasound2-dev libx11-dev libxext-dev libxrandr-dev \
     libxinerama-dev libxcursor-dev libfreetype-dev libfontconfig1-dev
cmake -S . -B build-linux -G Ninja -DRS7007_PLUGIN=ON -DRS7007_CLAP=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-linux --target RS7007_CLAP RS7007_VST3
# -> build-linux/plugin/RS7007_artefacts/Release/CLAP/RS7007.clap and .../VST3/RS7007.vst3
```

With clang, JUCE's link-time optimisation needs LLVM's archiver and linker (`sudo apt install clang llvm lld`, then add
`-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_AR=/usr/bin/llvm-ar -DCMAKE_RANLIB=/usr/bin/llvm-ranlib
-DCMAKE_MODULE_LINKER_FLAGS=-fuse-ld=lld`); with binutils' `ar` and `ld` alone the link fails with undefined
references to JUCE (`juce::String::~String()` and so on). GCC needs nothing extra. The GitHub workflow uses clang.

**Installing:** copy `RS7007.clap` to `~/.clap/` (or `/usr/lib/clap/` for everyone) and the `RS7007.vst3` folder to
`~/.vst3/` (or `/usr/lib/vst3/`), then let the host rescan (Bitwig, Reaper, Ardour, Qtractor and others load CLAP).
The CLAP shows as an instrument (features: instrument, synthesizer, sampler, stereo) with one stereo output, a MIDI
note port in and one out; its ID is `io.github.sneak-thief.rs7007`.

The C++ runtime is linked in; the plug-in needs glibc, X11, FreeType, ALSA's library and zlib from the system. A
binary needs a glibc at least as new as the one it was built with: the 0.9.x builds (Ubuntu 24.04, glibc 2.39 libraries,
symbols up to 2.38) runs on Ubuntu 24.04, Debian 13, Fedora 39 and newer; for older systems, build on the oldest one
you want to support. The settings are kept in `~/RS7007/RS7007.settings`. Everything else is as on Windows.

**Status:** built and checked here 2026-11-09 with `rs7007_clap_host` and `rs7007_vst3_host` (Tests, below) under a
virtual X display; not yet tried in a DAW.

## Installing (Windows)

Copy the **`RS7007.vst3` folder** to `C:\Program Files\Common Files\VST3\` and let the host rescan. It shows as an
instrument, "RS7007" by "RS7007", with a stereo output, MIDI in and MIDI out, and an optional stereo "Audio In" (the sampling input, below).

The first time, the plug-in window opens on **Setup** (later: the menu's **Setup...**): choose

| | |
|---|---|
| Flash | the 4 MB dump of IC37 + IC79 (`real.bin`; the ROM dumper's `rs7000_program_merged.bin`) |
| Style ROM | the 2 MB dump of IC93 (`ic93_style.bin`; a unit with IC43 instead is untested, see README.md) |
| Wave ROM | the 16 MB wave image, as the ROM dumper writes it (`wave_words_lo_hi.bin`; tick "little-endian" for a `--swp-wave-le` image) |
| SmartMedia card folder | optional: a folder the card is built from (as `--card`) |
| Battery SRAM file | optional: a 128 KB file the SRAM is kept in (as `--sram-file`); takes effect as soon as it is chosen (no Apply): a new name is made at once from the running machine's SRAM, an existing file is loaded after you confirm (the machine restarts from it) |

and press **Apply and reboot**. The paths are kept for every instance and project in
`%APPDATA%\RS7007\RS7007.settings`. The boot takes a few seconds; the LCD says "Booting ..." until the machine runs.
(For tests, the environment variable `RS7007_ROMS` can name a folder with `real.bin`, `ic93_style.bin` and `wave.bin`;
it is used when no flash file is set.)

## What it does

* **Audio:** the RS7000's stereo output. The machine runs at its own 44.1 kHz and the output is taken to the host's
  rate through the model of the output DAC (below), or with it off resampled plainly (Lagrange; none at 44.1 kHz). The
  MASTER VOLUME knob on the panel scales it, as in `rs7000_boot`.
* **Audio in (sampling):** the plug-in has an optional stereo input, "Audio In", off until the host routes something to it
  (a side-chain / aux input in most hosts: in Reaper add a send or the plug-in's input pins, in Bitwig and Cubase pick
  the side-chain source, in Logic the side chain). It is the RS7000's SAMPLING INPUT (the A/D converter), so you can
  sample into the RS7007: on the RS7000, SAMPLING > SOURCE = A/D INPUT, choose TYPE, OK, then STANDBY. The host's audio
  is taken to 44.1 kHz (a windowed-sinc converter; none at 44.1 kHz) and goes to the converter only while the OS has the
  A/D input open, as on the unit; the input is also heard on the outputs while that page is open (as `rs7000_boot`
  does), so mute or lower the source track if you route the plug-in's own output back. There is no INPUT knob: the
  host track's fader and the plug-in's input level set the level, and **TRIGGER LEVEL 64 means half of full scale**
  (-6 dBFS), so a quiet source needs a lower trigger level or MANUAL. docs/AUDIO_INPUT.md. Not tried in a DAW yet:
  only through the host test and `machine_audio_in`.
* **MIDI in:** the host's MIDI goes to the RS7000's MIDI IN at its sample position. With **MIDI CC Pickup** (the
  menu) knob CCs wait until they reach the parameter's value (README_MIDI.md).
* **MIDI out:** MIDI OUT A goes to the host's MIDI output (Setup: off, OUT A, OUT B or both). Note the RS7000's own
  UTILITY > MIDI Setup > ECHO BACK (THRU A after a cold boot): it sends what arrives at MIDI IN back out, so a host
  that routes the plug-in's MIDI output back to its input makes a loop.
* **Host clock (Setup, off by default):** the host's tempo and transport as MIDI clock at MIDI IN (Start / Continue
  with Song Position, Stop, a relocate when the host jumps). Set UTILITY > MIDI SYNC to MIDI on the RS7000 for it to
  follow (UTILITY twice, then F1 one step clockwise). A VST3 or AU plug-in gets no MIDI clock from the host by
  itself, so without this box ticked the RS7000 does not follow the host's play and stop. Works in Cubase and
  Maschine 3 (the owner's hosts).
* **CPU speed (Setup: 1x, 2x, 4x; 4x by default since 2026-11-14):** how fast the emulated SH-3 runs. 1x is the
  RS7000's own speed; 4x with the two options below gives the tightest notes (0.14 ms RMS, 1.2 ms at most with 16
  tracks playing, `docs/TIMING.md`) for less host CPU than plain 1x. Projects saved with another speed keep it. Changing styles while playing stalls the sequencer while the OS sets up every track's voice, as on the
  hardware, so the new style's first notes come late; 2x and 4x give the OS more time per millisecond, while timers,
  MIDI, the sound chip and the card keep real time. Measured with two of the owner's styles (140 and 120 BPM, six
  changes, against a 16x reference): the new style's first notes came up to 24-29 ms late at 1x, 15-18 ms at 2x and
  7-8 ms at 4x; about 7 ms is the OS's own scheduling and does not shrink further (8x gained nothing). Host cost while
  playing, one core: about 11 % at 1x, 15 % at 2x, 23 % at 4x (2026-11-13). Takes effect at once; saved with the
  project.
* **Lower CPU use (Setup, on by default):** the OS keeps its CPU busy even when it has nothing to do (its idle task
  keeps waking the sequencer). With this on, the time between interrupts in which nothing new can happen is skipped
  instead of run (`docs/IDLE.md`): about half of the emulated CPU's instructions while a pattern plays, about 19 % less
  host time with the JIT. The notes come at the same time measured from the MIDI clock. Takes effect at once; saved
  with the project.
* **Tighter timing (Setup, on by default):** between MIDI clocks the OS wakes its sequencer only when nothing else
  is running, so a display redraw can hold notes back by up to about 3 ms, as on the unit. With this on, every
  sequencer tick wakes it (`docs/TIMING.md`). Measured against a straight grid, drums alone at 1x: RMS 0.28 -> 0.23 ms,
  largest deviation 2.9 -> 1.7 ms (the unit: 0.25 / 2.7 ms). With all 16 tracks playing, 2x gives 0.23 / 1.7 ms and 4x
  0.14 / 1.2 ms. No extra host CPU. Takes effect at once; saved with the project.
* **Model the output DACs (Setup, on by default):** the sound reaches the host as the unit's AK4393 DAC and analogue
  stage put it on the jacks (`plugin/source/DacModel.h`):
  * the DAC's filter: linear phase, flat to 0.4535 fs, at least 82 dB down from 0.546 fs (the datasheet: 75 dB), with the
    chip's own 28/fs delay (0.63 ms at 44.1 kHz). At 48 and 96 kHz nothing above -108 dB folds back below 20 kHz;
    the plain resampler's images reach -4.5 dB at 20 kHz (-16 dB at 15 kHz).
  * the analogue stage (IC87, a differential 2nd-order low-pass, and IC88's gain stage): +0.09 dB at 10 kHz,
    -0.21 dB at 20 kHz.
  * the output mute: IC57's MUTEN (pin 195, `0x004` bit 4, `docs/SSI_IC57.md`) mutes the AK4393 (its soft mute:
    1024 frames, 23 ms, each way) and shorts the outputs through TR6 / TR7 and TR14 / TR15 (at once). The OS mutes the
    outputs for about 20 ms around every change of IC57's routing (the sampling SOURCE, the start of a recording), and
    they stay muted until IC57 is set up at power-on.

  It runs at 44.1 kHz too (the filter's passband edge and the analogue curve, as on the unit). Takes effect at once;
  saved with the project. Off: the plain resampler and no mutes, as before.
* **Saving:** the project keeps the whole machine: the CPU and its peripherals, the SDRAM (the patterns you are
  working on), the battery SRAM, the sample memory with its samples, the SWP30's voices and effects, the LCD and the
  panel. Opening the project goes on exactly where it was saved, with no boot and no load from the card (a test
  checks that the restored machine plays the same samples as one that was never stopped). Most of the memory is
  empty and compresses well: about 6.5 MB with a pattern file loaded, more with samples. Saving while it plays does
  not mute it: the plug-in keeps a copy of the sample memory up to date as the chip writes it, so the machine is held
  for only a few milliseconds, right after an audio block. (A save just after the OS wrote to the card also copies the
  card, which can make one block late.) The project also keeps the SRAM, the flash if the OS changed it, the
  knob positions, the effect type, MIDI CC Pickup, Setup's MIDI options, the LCD's look and the Piano Roll's
  settings; if the saved machine does not fit (another flash file, another sample memory size) it boots from the
  SRAM as before and Setup says so. **Apply and reboot** (Setup) starts afresh from the SRAM. The card is built from its folder
  when the project opens: if that is not the card the machine was saved with (the OS wrote to it, or you changed the
  folder), the OS sees it taken out and put back in a second later, so it reads the folder as it is now.
* **The card** is 64 MB, or 128 MB (the largest SmartMedia) when the folder holds more. A folder that does not fit
  on 128 MB boots with the slot empty; Setup's last line says so (or how many files went onto the card).
* **Card write-back:** what the OS writes to the card goes back into its folder by itself, about a second or two after
  the OS stops writing (the card is copied a piece at a time between audio blocks), and also when the project is saved,
  on a reboot and when the plug-in is removed. Setup's last line says how many files were written.
* **The SRAM file (Setup, optional):** the running machine's battery SRAM (patterns, songs, settings) is written to it
  every 10 s when it changed, when the project is saved, on a reboot and when the plug-in is
  removed. A new instance (one without a project) starts from it; a project starts from the machine it saved and
  then keeps the file up to date. Choosing an existing file in Setup asks, then loads it (the machine's SRAM goes to
  the old file first); Clear stops the writing. The file is a setting of the plug-in, not of the project: every
  project and instance on the computer uses it. The MASTER EFFECT knobs and the effect type (the OS does not keep them in the SRAM) are kept in the settings
  file at the same times, and a new instance starts with them too.
* **Apply and reboot** (Setup) restarts the machine with the settings shown and keeps the SRAM. While the machine runs it
  asks first: samples that are only in sample memory are lost.
* **Loading and saving run fast (I/O turbo, as in `rs7000_boot`):** while the OS reads or writes the card (or SCSI,
  or the sample memory), a worker thread runs the machine as fast as it goes and the plug-in plays silence; real time
  resumes when the transfer stops. A load that takes 36 s on a real RS7000 takes about a fifth of that. Not while the
  host renders offline (it already runs the machine unpaced).

* **Second processor core (Setup, off by default):** the SWP30 renders on a thread of its own, in parallel with the
  SH-3; the sound is the same sample for sample (docs/SWP30_THREAD.md). On a 2-core Linux machine the median time of a
  paced 512-sample block fell by about 15%, or 5% with the other core busy, but the number of late blocks did not go
  down, so try it and compare the counts below. It takes effect at once and is a setting of the computer (kept in the
  plug-in's settings file), not of the project.
* **Dropout counts (Setup):** since the plug-in was loaded or **Reset counts**: blocks that took longer than they play
  for, blocks left silent because the machine was busy, and the longest block as a percentage of its time; also the
  blocks muted on purpose while loading or saving (the I/O turbo above). Offline renders are not timed. They count
  only what the plug-in sees: a late driver or another plug-in in the chain can still click with all counts at 0.

## The panel

The native panel window's artwork, finish and gestures (README_NATIVE_PANEL.md, ui/README.md), drawn with JUCE: the rendered knob
pictures turn with the knobs, keys sink when pressed; click keys (right-click or
Alt+click latches), drag or scroll the knobs (Alt = fine, double-click = the drawn default), drag the encoders in any
direction (the pointer is captured), press and hold to spin, click an encoder for F1 - F4, the pad's click height is the
velocity. The window resizes with the panel's aspect ratio.

The menu: the icon left of the MASTER EFFECT bar opens it, as in the other versions: Piano Roll, MIDI CC Pickup, LCD Contrast,
Card (insert / eject: the panel has no card slot), Keys and **Setup...** (ROM files, card folder, host clock, MIDI out;
the host does the audio), then **RS7007 on GitHub** (opens the project's page in the browser) and the plug-in's
version. The version and the page are set at the top of `plugin/CMakeLists.txt` (`RS7007_VERSION`, now 0.9.7, which
is also the version the host sees; `RS7007_HOMEPAGE`).

The computer keyboard map is the native panel's (**Keys** in the menu shows it), Alt stand-ins for laptops included
(docs/PANEL_KEYS.md). Hosts keep some keys for
themselves (space for transport, for instance); click the panel first so it has the keyboard focus. Some hosts never
pass keys to plug-ins.

## The Piano Roll

**Piano Roll** in the menu turns it on (docs/PIANO_ROLL.md). With it on, pressing **EDIT** on the panel to edit the
current track's events opens it in a window of its own, over the host's windows: the phrase's notes on a keyboard
grid, lanes for velocity, CCs, pitch bend and aftertouch, and the play head while the pattern plays. Edits are written
into the RS7000's memory as you make them (undo and redo included), and the keys you click on the keyboard go to MIDI
IN. It is the native panel window's Piano Roll (`src/native_piano_roll.inl`) drawn with JUCE
(`plugin/source/PianoRollView.cpp`), so the mouse and keys are the same. Keys the window does not use go to the panel,
so EXIT, EDIT and the rest still work from it. **Piano Roll** in the menu is a check mark that stays on: the close box
only closes the window, and every EDIT into the phrase pages opens it again. Unticking it turns it off. The project keeps whether it is
on, the window's place and size, the split, the snap and the visible lanes. Closing the plug-in's editor hides the
window; opening the editor again brings it back with the next EDIT.

**Size:** the Piano Roll is scaled with the panel. At the editor's default width (1100 pixels) and Size 100 % it is
drawn twice as big as in the native panel window; make the plug-in's window twice as wide and the Piano Roll's rows,
text and buttons are twice as big again, and its window grows
with it so it keeps showing the same bars and notes. **Size** in its toolbar (75 % - 300 %) scales it further,
relative to the panel. Making its window bigger shows more, at the same size.

Not in the plug-in yet: the Limiter, sampling input (the plug-in has no audio input bus), the
browser panel, and SCSI disks.

## Tests

`-DRS7007_PLUGIN_TESTS=ON` builds these programs (run on Windows or under Wine; `rs7007_clap_host` on Linux):

* `rs7007_vst3_host PLUGIN.vst3 OUT.wav [seconds] [rate] [block] [wait] [two]` loads the `.vst3` through JUCE's VST3
  hosting, renders to a WAV file with notes on MIDI channel 1 from 10 s on, prints the MIDI it got back, saves the state
  and loads it into a second instance, and plays the same 4 s with the same notes on both: at 44.1 kHz they must be
  identical; with a 7th argument it also plays two instances side by side.
* With `RS7007_TEST_INPUT=1` the same program switches the "Audio In" bus on and feeds it a 1 kHz sine; the sound must be
  unchanged (the OS only listens while its record page has SOURCE = A/D INPUT).
* `machine_audio_in flash.bin style.bin wave.bin [--swp-thread] [--block N]` (the main build, needs ROM dumps) opens the
  A/D input the way the OS does, queues a sine through `Machine::audio_input` and checks it reaches the outputs while
  the A/D input is open and not when it is closed, at any block size and with the SWP30 on a second thread.
* `machine_state_test` (the main build, not the plug-in's) does the same with `Machine` directly, and also the case
  of another card folder (tests/machine_state_test.cpp).
* `rs7007_editor_shot PREFIX [width] [seconds]` runs the processor and the editor in one program, presses UTILITY and
  writes PNG pictures of the editor. With `RS7007_PROLL_TEST=1` (and `RS7007_CARD` set to a folder with the pattern
  files) it also turns the Piano Roll on from the menu, selects track 16, presses EDIT, checks the window and its
  title, adds a note with a double click and closes the window; `RS7007_PROLL_LOG=1` prints the Piano Roll's actions.
* `rs7007_clap_host RS7007.clap [seconds]` (Linux, with `-DRS7007_CLAP=ON`) is a host made only of the CLAP headers:
  it checks the entry, factory and descriptor, the note and audio ports, opens the editor embedded in an X11 window of
  its own (set parent, show, hide, destroy), plays at 44.1 kHz with notes from halfway, counts the MIDI that comes
  back, saves the state, loads it into a second instance and plays on. Exit code 0 when every check passes. Under a
  virtual display: `xvfb-run -a rs7007_clap_host RS7007.clap 40` (it creates the window manager's atoms a bare display
  lacks).

Checked under Wine 2026-11-03 (with the owner's ROM dumps): boot to the main page, UTILITY opens System 1/4, notes
sound and come back on MIDI OUT A (ECHO BACK), the 48 kHz render has the 44.1 kHz render's spectrum (band levels within
the 0.37 dB the window lengths give), the state (128 KB SRAM) loads into another instance, two instances play at once,
and the machine runs about 13 times faster than real time there.

The whole machine in the project, checked 2026-11-07: saved 45 s into a session with AUTOLD_1 loaded and a pattern
playing, restored into a new machine, the next 10 s are the same sample for sample, as are the instruction count,
SDRAM, SRAM and the state saved after both runs (Linux, `machine_state_test`); through the plug-in under Wine the
second instance plays the first one's next 4 s identically; the project is 6.5 MB. The MASTER EFFECT knobs turned to
170 come back at 170 on the reopened panel, also when the editor is open while the project restores
(`RS7007_MFX_PROJECT_TEST`; before the fix the panel showed them at 0 although the machine had them). Setup's CPU
speed menu starts at 4x, and the speed picked in it reaches the processor and is saved and restored with the project
(`RS7007_SPEED_TEST=2`). A project saved
with the Piano Roll on opens it on the first EDIT (`RS7007_PROLL_PRESET`; before the fix the item was ticked but the
machine had not been told, when the editor opened while the machine was still booting), also when the host makes a
second editor before it deletes the first (`RS7007_TWO_EDITORS`; deleting the first used to turn the Piano Roll off).

Piano Roll, checked under Wine 2026-11-07 with the owner's AUTOLD_1: the menu item turns it on, EDIT on track 16 opens
the window on its phrase (134 notes, 1021 controllers) with the title "Pattern 01 | Section A | Track 16 | phrase 001
BkTrnA16 | 8 bars", a double click adds a note that the machine writes and sends back (135 notes, "saved to the
pattern"), and the close box hides the window and turns the item off. 2026-11-07, later: the close box keeps the item
on and the next EDIT opens the window again; the SRAM file is created by one run and the next new instance starts with
the MASTER EFFECT knobs and effect type the first one left.

CLAP on Linux, checked 2026-11-09 (with the owner's ROM dumps and AUTOLD_1, under Xvfb): every check passes; the
editor opens at 640 x 473; silence before the notes, peak 0.23 with them; 80 MIDI messages back on the note port;
a 4.9 MB state that a second instance loads and plays on from (peak 0.18). The Linux VST3, the same day, through
`rs7007_vst3_host` at 44.1 kHz: notes sound and come back as MIDI, and the second instance's next 4 s are identical to
the first's (0 samples differ); `rs7007_editor_shot` draws the panel, the menu and Setup natively. The menu's last line
names the format the plug-in was loaded as (VST3, AU or CLAP).

## Licence

RS7007 is GPLv3 (LICENSE), the plug-in included. It links JUCE 7 and the VST3 SDK it ships, both used under the GPLv3;
the CLAP build also links clap-juce-extensions and the CLAP SDK (MIT). `plugin/` is kept apart so the other programs
are built without JUCE. See THIRD_PARTY_NOTICES.md.
