# RS7007: an RS7000 emulator

<img src="images/RS7007-emulator.jpg" alt="RS7007 Emulator">

## PROJECT DESCRIPTION
RS7007 is a software emulation of the RS7000 music production studio. It runs the RS7000 firmware (boot loader, HI7700
kernel and OS) on an emulated SH-3 CPU alongside models of the RS7000's chips:
* the SWP30B tone generator;
* the SED1335 LCD;
* the front panel;
* MIDI, the SmartMedia card and SCSI drives;
* AIEB2 output expander;
* battery SRAM and flash.

It also adds:
* Piano-roll in a pop-up window 
* loading/saving up to 30x faster;
* CPU speedup option to reduce glitching with heavy MIDI effects or changing styles (plugins only).

The current version compiles for Linux x64, Windows x64 and macOS (standalone, VST3 and CLAP, plus AU on macOS) and for iPad (standalone). The standalone versions use either a web browser panel or a native UI.

**Downloads:** the compiled plug-ins for Windows, macOS and Linux are on the [Releases page](https://github.com/sneak-thief/RS7007/releases).

**No, I won't do any firmware modifications. Please don't bother asking.**

**No Yamaha code or data is included. You supply [your own dumps](https://github.com/sneak-thief/Motif-RS7000_ROM_dumper) of the unit's ROMs.**

> **Technical Info:** build, run & in-depth emulation details are in [README_TECHNICAL.md](README_TECHNICAL.md).

> **Status:** project status, findings and the to-do list are in [README_STATUS.md](README_STATUS.md).



## Quick start (plug-in)

1. Get your ROM dumps (program flash IC37 + IC79, wave ROM IC65 + IC68, and the style ROM IC93): see [the dumper](https://github.com/sneak-thief/Motif-RS7000_ROM_dumper).
2. Download the zip for your system from [Releases](https://github.com/sneak-thief/RS7007/releases) and copy the plug-in to your plug-ins folder (the README.txt inside says where). Rescan plug-ins in your host.
3. Load **RS7007** as an instrument (stereo out, MIDI in and out).
4. The first time, the window opens on Setup: choose the ROM files, then press **Apply and reboot**.
5. Play it from the panel or send it MIDI. To follow the host's tempo and transport, tick the MIDI clock option in Setup and set UTILITY > MIDI SYNC to MIDI.
6. Save your project in the host: it keeps the whole machine, patterns included. To keep your patterns, songs and settings outside a project, choose a battery SRAM file in Setup.

## Intro
My RS7000 stopped booting. Just a blank screen. When I opened it up I spotted 10 leaky 47μF 16V SMD capacitors. As I removed some of them, the PCB underneath was quite damaged. This is unsurprising for gear made in the early 2000's, namely due to the [Capacitor Plague](https://en.wikipedia.org/wiki/Capacitor_plague).

Sadly, most RS7000's are also likely to experience the same fate over time. There were already similar reports a decade ago. Thus began the long and meticulous process of trying to emulate a piece of gear that helped me produce seventeen 12" records and tour the world for over a decade. Remember when some lunatic shoved a [Nord Micromodular in an RS7000](https://sneak-thief.com/nordrs7000)? Or [chopped 4kg out](https://www.modwiggler.com/forum/viewtopic.php?p=1327617&hilit=rs7000#p1327617) to make it easier to carry? Yeah, that was me lol.

Aphex Twin once said in an [interview](https://www.syrobonkers.com/interview): "rs7000's are dope btw yamaha please release the source code for that ffs you b***tards!"

Sure, it may just be a rompler, but the powerful and unique sequencer makes this machine worthy of archiving.

*...shameless plug: if you appreciate this emulator, [check out my music](https://involucija.bandcamp.com/album/katalit).*


## Research Phase

* Dumping the roms:

  Instead of buying an XGecu T76 to dump the TSOP48 roms, I traced the schematics and found an unpopulated header that led to TXD0/RXD0 serial ports. Disassembling the firmware revealed a full serial console on those ports so I soldered on wires and connected a USB-serial adapter. The console commands let me dump all 5 roms chips. Want to dump your own roms? Here's how: [Motif-RS7000_ROM_dumper](https://github.com/sneak-thief/Motif-RS7000_ROM_dumper) (it also covers the Motif and Motif ES).

* Analyzing the schematics:

  I spent a lot of time tracing the SH-3 cpu bus functions and uploading relevant schematic parts to help Claude create a mame harness. tarboh's [S-MU2000](https://github.com/tarboh/S-MU2000) emulator was an invaluable starting point as it uses a somewhat similar architecture and builds on the (currently incomplete) SWP30B mame emulation. More work needs to be done to create a perfect SWP30B emulation. All other peripherals were emulated, including the optional AIEB2 digital & analog output expander.

* Matching the voices:

  Many, many hours were spent modelling the filter responses and matched many recordings from my h/w unit, including LFO and EG offsets. Various previously unknown SWP30B registers were then guesstimated. The SH-3 emulation was then ported to use jit.

* Look-and-Feel:

  The RS7000 UI was painstakingly recreated and colour-matched and the behaviour was tested and compared extensively to the original hardware. Big thanks to [charlesvestal](https://github.com/charlesvestal) who transformed my utilitarian UI into something beautiful. I took the liberty of adding a Piano Roll midi editor because the tracker-style editing can be tedious.

<img src="images/RS7007_piano-roll.jpg" alt="RS7007 Piano roll">

 Now comes the even more boring part...


## Yes, it works!

* **Booting:** a cold boot from the reset vector to the main screen using the real firmware (OS 1.22, kernel 1.10).
* **Playing:** patterns and styles all play through the emulated SWP30B. The filters, LFO, voice EQ and output level were calibrated against recordings of a real RS7000 ([docs/FILTERS.md](docs/FILTERS.md)).
* **Front panel:** every key, knob, encoder, pad and LED, plus the LCD and the BPM display.
  * You can use it in the browser (`ui/`) or in a native window (`--panel-native`, [README_NATIVE_PANEL.md](README_NATIVE_PANEL.md)).
  * Computer keyboard shortcuts: [docs/PANEL_KEYS.md](docs/PANEL_KEYS.md).
  * The knobs mirror the OS's values for the current track ([docs/KNOB_SYNC.md](docs/KNOB_SYNC.md)).

  <img src="images/RS7007-keyboard-shortcuts.jpg" alt="RS7007 Keyboard shortcuts">

* **MIDI IN, OUT A and OUT B** connect to your computer's MIDI ports or the browser's Web MIDI.
  * Live MIDI OUT is scheduled to keep steady timing ([docs/TIMING.md](docs/TIMING.md)).
  * Knob CCs, with optional soft takeover: [README_MIDI.md](README_MIDI.md).
* **Storage:**
  * A SmartMedia card backed by a folder or an image file; the OS mounts it, and LOAD and SAVE work on it.
  * SCSI hard disks, removable disks and CD-ROMs from image files.
  * Battery SRAM and flash are kept between sessions.
* **Sampling** works: from the SAMPLING INPUT, fed from a sound card, another program, a WAV file or a test tone (`--audio-in`, [docs/AUDIO_INPUT.md](docs/AUDIO_INPUT.md)), and by resampling the stereo output. In the plug-in (VST3 / CLAP / AU) the host's audio goes to the SAMPLING INPUT through an optional "Audio In" side-chain input, so you can sample from a DAW track ([README_VST3.md](README_VST3.md)).
* **The AIEB2 I/O board:** its assignable and digital outputs.
* **Extras:**
  * a Piano Roll editor for the current track ([docs/PIANO_ROLL.md](docs/PIANO_ROLL.md));
  * a true-peak limiter on the live output ([docs/LIMITER.md](docs/LIMITER.md));
  * fast LOAD and SAVE ([docs/FAST_IO.md](docs/FAST_IO.md)) ...because waiting 9 minutes to load 64mb sucks.
* **Speed:** the SH-3 runs as compiled x86-64 or arm64 code, interrupt handling and the C library's division included,
  and the tone generator renders on a second core ([docs/SH3_JIT.md](docs/SH3_JIT.md), [docs/SWP30_THREAD.md](docs/SWP30_THREAD.md)). On iPad it is
  interpreted (iPadOS allows no JIT).
* **Builds:** standalone on Linux, Windows ([README_WINDOWS.md](README_WINDOWS.md)) and macOS; plug-ins for all three (VST3 and CLAP, plus AU on macOS: [README_VST3.md](README_VST3.md)); and an **iPad app** ([README_IOS.md](README_IOS.md)), contributed by [charlesvestal](https://github.com/charlesvestal) and tested on an
  iPad: the RS7000 rendered in the iPad's audio callback, the browser panel in a web view, CoreMIDI for MIDI IN.

## Files you need that I'll never provide

* **The firmware:** dumps of IC37 and IC79 (program flash, concatenated into one 4 MB file, called `rs7000_program_merged.bin` below)
  and IC93 (the style ROM, `ic93_style.bin`).
  **IC93 or IC43:** in the service manual schematic, either IC43 or IC93 can contain the styles and it says IC93 is not
  installed. On my unit IC93 was installed and IC43 wasn't, and everything here was tested with an IC93 dump. Although a unit with IC43
  fitted instead is untested, the emulator takes the style ROM by file (`--style-rom`) and the dumper reads CPU address 0x400000
  rather than a chip, so an IC43 dump should work the same way if IC43 shares IC93's chip select.
  The dumper's `carve` step checks the style ROM against the OS's own test (sum 0xAA55); if it passes, the dump is the style ROM
  whichever chip it came from. If you have IC43, please say how it went in an issue (see the
  [dumper's README](https://github.com/sneak-thief/Motif-RS7000_ROM_dumper)).
* **The wave ROM:** a dump of IC65 + IC68 as one image (`wave_words_lo_hi.bin` below; the format is under "SWP30B tone
  generator").
* **Dumping the ROMs:** the RS7000 has a serial console on an unpopulated header (CN23) that can read every ROM,
  with no chip removed. [Motif-RS7000_ROM_dumper](https://github.com/sneak-thief/Motif-RS7000_ROM_dumper) does it with a 3.3 V USB-serial adapter and three wires.



## Contributors

* [charlesvestal](https://github.com/charlesvestal): created the skeuomorphic UI, made the iPad port (`ios/`), added the `rs7000machine` library that (`include/rs7000lcd/machine.hpp`) and implemented block-size-exact timing for the SWP30B, IC57 and SCI0, and `tools/machine_render.cpp` ([README_IOS.md](README_IOS.md)).

## License

RS7007 is free software, released under the GNU General Public License version 3 ([LICENSE](LICENSE)): you may use,
copy, change and pass it on, also for money, as long as whatever you pass on stays under the GPLv3 with its full source
code. The plug-ins (VST3, AU, CLAP) are GPLv3 too; they link JUCE, which is used under the same licence.

Parts that came from elsewhere keep their own licences, all of which allow their use in a GPLv3 program (below and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).

## Third-party code

`third_party/s-mu2000/` is from tarboh's [S-MU2000](https://github.com/tarboh/S-MU2000) (BSD-3-Clause; [LICENSE](third_party/s-mu2000/LICENSE) and [NOTICE.md](third_party/s-mu2000/NOTICE.md) in that folder).
`src/sh3_jit.cpp` is a port of S-MU2000's SH-2 JIT under the same license. The MAME driver and devices in `mame/` are
BSD-3-Clause, as MAME requires. `third_party/lunasvg/` is MIT, `third_party/stb/` is public domain (or MIT), and the
Windows build downloads SDL2 (zlib). The plug-in build downloads JUCE (GPLv3) and, for CLAP, clap-juce-extensions
(MIT). Their notices are collected in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md);
keep it with binary releases.

Yamaha's firmware, wave ROM and style data are not part of this project and are not covered by its license.
Yamaha and RS7000 are trademarks of Yamaha Corporation; this project is not affiliated with or endorsed by Yamaha.
