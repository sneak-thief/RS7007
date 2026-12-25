RS7007 @VERSION@ - CLAP and VST3 instrument for Windows (64-bit)
============================================================

An emulator of the Yamaha RS7000 music production studio as a plug-in instrument: it runs the unit's own firmware,
with the front panel in the plug-in's window.

Project page (source, updates, issues): https://github.com/sneak-thief/RS7007

No Yamaha code or data is included. You need dumps of your own unit's ROMs:
  - program flash IC37 + IC79 (4 MB), style ROM IC93 (2 MB), wave ROM IC65 + IC68 (16 MB).
  The ROM dumper reads them over the RS7000's serial console:
  https://github.com/sneak-thief/Motif-RS7000_ROM_dumper

Install (either format, or both)
  1. VST3:  copy the RS7007.vst3 folder to  C:\Program Files\Common Files\VST3\
     CLAP:  copy RS7007.clap               to  C:\Program Files\Common Files\CLAP\
  2. Rescan plug-ins in your host. It shows as an instrument "RS7007" by "RS7007" (stereo out, MIDI in and out).
  3. The first time, the window opens on Setup: choose the ROM files (and optionally a SmartMedia card folder and an
     SRAM file), then press "Apply and reboot".

To follow the host's play / stop and tempo: tick "Send the host's tempo and transport to MIDI IN as MIDI clock" in
Setup, and set UTILITY > MIDI SYNC to MIDI on the RS7000.

README_VST3.md has the details: the menu, the Piano Roll, saving, the SRAM file, MIDI.

Licences
  LICENSE.txt             RS7007's licence: the GNU General Public License version 3. You may copy, change
                          and pass these plug-ins on, also for money, under its terms (SOURCE.txt: the source).
  THIRD_PARTY_NOTICES.md  the code it includes, with their notices
  licenses/MinGW-w64.txt  the MinGW-w64 runtime linked into both binaries
  licenses/clap-juce-extensions.txt, licenses/CLAP.txt, licenses/clap-helpers.txt
                          MIT licences of the CLAP wrapper and SDK linked into RS7007.clap
  SOURCE.txt              where the source of these binaries is

VST is a trademark of Steinberg Media Technologies GmbH.# Native Windows build

The emulator, `smcard` and `scsidisk` build as ordinary 64-bit Windows programs. They need no WSL and no extra DLLs. Live sound goes straight to Windows' own audio system (WASAPI), so the 0.5-1 s delay of WSL's PulseAudio is gone.

Status: first version.

* **Tested so far:** I cross-compiled the build on Linux and ran it under Wine.
  * All the test programs pass (16 at the time; there are 21 now).
  * The OS boots and gives the same sound, LCD image and MIDI output as the Linux build, byte for byte.
  * The browser panel works, including the SmartMedia card.
  * `--audio wasapi` streamed to a virtual sound device and kept exact real-time pace.
  * The native panel window (`--panel-native`) passes the same mouse and keyboard checks as on Linux.
* **Not yet tested:** a real Windows PC with a real sound card or MIDI devices.

## Building it

### From WSL (simplest, using the same zip as the Linux build)

```bash
sudo apt install mingw-w64 g++ cmake ninja-build curl unzip libsdl2-dev libpulse0     # once
bash build_rs7000_windows.sh               # the newest rs7007*.zip in your Downloads folder: Windows programs to C:\RS7000, WSL programs to ~/rs7007
bash build_rs7000_windows.sh /mnt/c/Users/Admin/Downloads/rs7007-main-2026-11-02.zip   # or a given zip (a GitHub zip works too)
bash build_rs7000_windows.sh ZIP /mnt/c/RS7000 ~/rs7007   # or other folders: Windows, then WSL
bash build_rs7000_windows.sh --windows-only   # only the .exe files (--wsl-only: only the WSL ones)
```

The script builds the same package twice: the Windows programs (`rs7000_boot.exe`, `smcard.exe`, `scsidisk.exe`,
cross-compiled with MinGW-w64) and the Linux programs for WSL itself (`rs7000_boot`, `smcard`, `scsidisk`), each with
`rs7000_panel.html` and the READMEs. The WSL ones go to your WSL home on purpose: programs started from `/mnt/c` are
slow to start. Run them there, e.g. `~/rs7007/rs7000_boot real.bin --cold ... --panel-native --audio pulse` (WSLg shows
the window and plays the sound). Without `libsdl2-dev` the WSL build has no `--panel-native` window (the browser panel
still works); without `libpulse0` there is no `--audio pulse`.

The script prints which zip it builds from. (Until 2026-10-31 it only looked for `rs7007.zip`, so with dated zips it
kept rebuilding an older `rs7007.zip` if one was there.) Use the script from the new package: copy it out of the zip
first, or run `unzip -p rs7007-main-2026-11-02.zip rs7007/scripts/build_rs7000_windows.sh > build_rs7000_windows.sh`.

The script also downloads SDL2 (the library the panel window uses) the first time and links it into the `.exe`.

Or by hand (leave out `-DSDL2_DIR` to build without the panel window):

```bash
cmake -S rs7007 -B build-win -DCMAKE_TOOLCHAIN_FILE=rs7007/cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release \
      -DSDL2_DIR=$PWD/SDL2-2.30.9/x86_64-w64-mingw32/lib/cmake/SDL2
cmake --build build-win -j"$(nproc)"
```

The `.exe` files are in `build-win`. With Wine installed (`sudo apt install wine64`), `ctest` in `build-win` runs the tests as Windows programs.

### On Windows itself (MSYS2, not tried yet)

In the "MSYS2 UCRT64" shell, install the compiler, then build:

```bash
pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-SDL2
cmake -S rs7007 -B build-win -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXE_LINKER_FLAGS="-static"
cmake --build build-win
```

## Running it

Run it from PowerShell or a Command Prompt, in a folder with your images. Use Windows paths, and put quotes around paths that contain spaces.

With the panel in its own window (no browser):

```bat
rs7000_boot.exe real.bin --cold --style-rom ic93_style.bin --swp-wave-image wave.bin ^
    --panel-native --audio wasapi --audio-latency 40 ^
    --card card.smc --sram-file sram.bin --max 0
```

Here `real.bin`, `ic93_style.bin`, `wave.bin`, `card.smc` and `sram.bin` stand for your own files (the ROM images come from
[Motif-RS7000_ROM_dumper](https://github.com/sneak-thief/Motif-RS7000_ROM_dumper)). README_NATIVE_PANEL.md describes the window. Closing it ends the run and saves, like Ctrl+C. Add `--midi-in-port` / `--midi-out-a-port` for MIDI (see below).

With the browser panel instead: replace `--panel-native` with `--panel-port 8765 --panel-html rs7000_panel.html`, then open `http://127.0.0.1:8765/` in Chrome or Edge. Both can be used at once.

* **Ctrl+C** stops the emulator and saves the SRAM, card and flash files, as on Linux. Under Wine this worked; on real Windows it is not tried yet.
* **First run:** Windows SmartScreen or Defender may warn about an unsigned program. Choose "More info, Run anyway".
* **Firewall:** the emulator only listens on 127.0.0.1, so Windows Firewall should not ask. If it does, local access is enough.

### Sound

| Option | What it does |
|---|---|
| `--audio wasapi` | Plays to the default Windows output device. |
| `--audio "wasapi:Speakers"` | Plays to the first device whose name contains that text (case-insensitive). A name that matches nothing prints the list of devices. |
| `--audio-also DEV` | Plays the same sound on another device too; repeat it for more. Some drivers show an interface's line out and its headphones as two separate stereo devices; both are reached with `--audio "wasapi:<line out device>" --audio-also "wasapi:<headphone device>"`. `--audio wasapi:?` prints the device names. Only the first device paces the run. |
| `--audio-outs 1-2,3-4` | For a device that shows several output pairs as one multi-channel device: sends the mix to these pairs. (Drivers that show each pair as its own device do not; use `--audio-also`.) The default is 1-2 (plain stereo). |
| `--audio-latency MS` | The total queue, 100 ms by default. Half of it sits in the Windows device buffer, half in the emulator. 20-40 ran without dropouts in testing (after start-up). If you hear crackles, raise it. |
| `--audio null` | No sound, but the emulator still runs in real time. |
| `--audio-in wasapi` | Feeds the SAMPLING INPUT from the default recording device (`wasapi:NAME`: the first matching one). `--audio-in wasapi-loopback[:NAME]` records what an output device plays, e.g. another program; `wav:FILE` and `sine:HZ` work too. Sample with SOURCE = A/D INPUT. See `docs/AUDIO_INPUT.md`. |

* **Pacing:** with `--audio wasapi`, the emulator runs on the sound card's clock, so there is no drift.
* **Start-up dropouts are normal:** a few underruns while the OS boots are reported once as "while starting up". Only later ones mean your PC is not keeping up.
* **Timing on Windows:** the emulator asks Windows for 1 ms timer precision and runs its audio thread in Windows' "Pro Audio" scheduling class. Without the 1 ms timers, every short wait lasted up to 15.6 ms. That emptied small audio queues, and it was why anything under about 70 ms broke up.
* **Rate conversion:** Windows converts the 44.1 kHz output to your device's rate (usually 48 kHz).
* **Don't use both outputs at once:** use either `--audio wasapi` or the page's Sound button. Both together play the sound twice: the page's copy goes through the browser and arrives a little later.
* **`pulse` and `cmd:` don't exist on Windows.**

### MIDI

`rs7000_boot.exe --midi-list` prints the computer's MIDI ports. Connect them with these options, giving the number or part of the name:

| Option | Connects |
|---|---|
| `--midi-in-port "UM-ONE"` | that port to the RS7000's MIDI IN. MIDI CC Pickup applies to it. |
| `--midi-out-a-port 1` | the RS7000's MIDI OUT A to that port. |
| `--midi-out-b-port ...` | MIDI OUT B to that port. |

A port another program has open (a DAW, for example) can't be opened.

### Cards and disks

These work the same as on Linux:

```bat
smcard.exe new MyFolder card.smc --mb 64
scsidisk.exe new MyFolder disk.img --mb 500 --label RS7000
rs7000_boot.exe ... --card card.smc --scsi 0=disk.img
```

Windows file names ignore case. On Linux, two host folders called `SONG` and `song` stay separate on the card (the second becomes `SONG~1`). On Windows they are the same folder.

### "port ... is in use" (bind error 10048)

Something is already listening on the `--panel-port`:
* **Most often, an earlier `rs7000_boot.exe` is still running.** End it in Task Manager. `netstat -ano | findstr :8765` shows the process ID.
* **Up to pkg72, also for up to 4 minutes after a run ended:** the panel port was bound with `SO_EXCLUSIVEADDRUSE`, which keeps a port blocked while any of the last run's connections is in TIME_WAIT. From pkg73 it uses Windows' default, which allows the new run (other users' programs still cannot take the port).
* **Or use another port:** `--panel-port 8766` (and that port in the page's Emulator box).

## What changed for Windows

* **Sockets:** the WebSocket server (`src/ws_server.cpp`) uses Winsock on Windows. The rest of the code is unchanged.
* **Sound:** `src/audio_out.cpp` has a new `wasapi` output (shared mode, event-driven).
* **Small portability fixes:**
  * time functions (`include/rs7000lcd/portable_time.hpp`);
  * a `copy_code` for the JIT's executable memory (in the S-MU2000 `exec_mem.h`);
  * test adjustments for Windows file rules: you can't delete an open file, names ignore case, and there are no shell pipes.
* **JIT:** the SH-3 JIT already supported the Windows x64 calling convention, so it runs unchanged and passes its tests.
* **Build:** `cmake/mingw-w64-x86_64.cmake` is the cross-compile toolchain file.
