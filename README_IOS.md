# RS7007 on iPad

An iPad app of the emulator, contributed by [charlesvestal](https://github.com/charlesvestal) (pull requests to this
repository, 2026). It has been tested on an iPad and runs the RS7000's own firmware there, with the same front panel as
the browser version.

## What it is

* **The app** (`ios/app/`): a standalone, landscape, full-screen iPad app.
  * The RS7000 runs inside the iPad's audio callback (`AVAudioEngine`, 44.1 kHz): the callback renders exactly the
    samples iPadOS asks for, so the only delay is the I/O buffer (128 frames, about 3 ms, when iPadOS grants it).
  * The front panel is the browser panel (`ui/dist/rs7000_panel.html`), bundled into the app, served on 127.0.0.1
    and shown in a web view. Touch, the menu (the icon left of MASTER EFFECT, as in every version), the Piano Roll and a hardware keyboard work as in a browser
    (`docs/PANEL_KEYS.md`); on a Magic Keyboard, which has no F keys, PgUp/PgDn/Home/End or forward Delete, Option
    stands in for them (Option+1 – Option+= = F1 – F12, Option+arrows = encoders 3 and 4, Option+Space = PAD 2).
  * **MIDI:** every CoreMIDI source (USB and Bluetooth MIDI devices, other apps) is connected to the RS7000's MIDI IN,
    and the app shows up as a MIDI destination called "RS7000" for other apps.
  * Sound keeps playing in the background, mixed with other apps.
* **The engine** (`ios/app/rs7k_engine.*`): the RS7000, the panel's connection and MIDI IN for an Apple audio
  callback. It is meant to be shared with an AUv3 plug-in version later.
* **The library** (`include/rs7000lcd/machine.hpp`, `src/machine.cpp`, CMake target `rs7000machine`): the whole
  RS7000, wired as `rs7000_boot` wires it for a cold boot, as one object a host drives block by block
  (`Machine::render(out, frames, midi)`). MIDI IN bytes land on their sample inside a block, and timing is exact for
  every chip access (`Swp30Port::set_exact_ops`, SCI0 kept in step), so the output does not depend on the block size
  the host uses. `rs7000_boot`'s own output is unchanged (exact timing is off there).
* **Tools:** `tools/machine_render.cpp` renders a session through the library in blocks of a given size, for checking
  block-size independence and timing a block on any platform (`machine_render flash.bin style.bin wave.bin seconds
  block out.wav [--midi-file F] [--swp-thread] [--no-jit]`). `ios/bench/` is the same as a headless iPad / iPhone app
  for measuring speed on the device.

**No JIT on iOS:** iPadOS does not let an app run code it generates, so the SH-3 is interpreted there
(`src/sh3_jit.cpp` builds without the JIT on iOS; `-DRS7000_NO_JIT` does the same elsewhere). The tone generator,
effects and everything else are the same code as on the desktop.

## Building it

You need a Mac with Xcode and CMake (3.16 or later), an Apple development team for code signing (your team ID), and
an iPad with iPadOS 16 or later.

```bash
cmake -S rs7007/ios/app -B build-ios-app -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_ARCHITECTURES=arm64 \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0 -DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM=<your team ID>
cmake --build build-ios-app --config Release --target rs7000 -- -allowProvisioningUpdates
```

To put it on the iPad, open `build-ios-app` in Xcode (the generated `.xcodeproj`), choose the `rs7000` scheme and your
iPad, and run it. The bundle identifier is `com.charlesvestal.rs7000`; change `MACOSX_BUNDLE_GUI_IDENTIFIER` /
`XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER` in `ios/app/CMakeLists.txt` if your team cannot sign that one.

The speed test app builds the same way from `ios/bench` (target `rs7k_bench`).

## Using it

* **ROMs (first launch):** the app asks for your ROM images. Tap **Import ROMs...** and pick all three: the 4 MB
  flash (IC37 + IC79), the 2 MB style ROM (IC93) and the 16 MB wave image. Any file names work; they are told apart by
  size. Or copy them into the app's folder in the Files app as `real.bin`, `ic93_style.bin` and `wave.bin`. As
  everywhere in this project, no Yamaha data is bundled; [Motif-RS7000_ROM_dumper](https://github.com/sneak-thief/Motif-RS7000_ROM_dumper) dumps them from your unit.
* **The app's folder** (Files > On My iPad > RS7000):

  | File | What |
  |---|---|
  | `real.bin`, `ic93_style.bin`, `wave.bin` | your ROM images |
  | `Card/` | the SmartMedia card: built from this folder at launch; what the RS7000 saves to the card is written back into it |
  | `sram.bin`, `flash_state.bin` | the battery SRAM and the flash as the OS last left it, saved every 5 minutes and when the app goes to the background |
  | `rs7k_diag.txt` | a diagnostics log (audio buffer, timing per audio block every 5 s, MIDI, card, saves) |

* The boot takes a few seconds ("Booting..."); then the panel appears.
