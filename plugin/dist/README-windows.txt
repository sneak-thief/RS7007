RS7007 @VERSION@ - CLAP and VST3 instrument for Windows (64-bit)
============================================================

An emulator of the Yamaha RS7000 music production studio as a plug-in instrument: it runs the unit's own firmware,
with the front panel in the plug-in's window.

Project page (source, updates, issues): https://github.com/sneak-thief/RS7007

No Yamaha code or data is included. You need dumps of your own unit's ROMs:
  - program flash IC37 + IC79 (4 MB), style ROM IC93 (2 MB, optional), wave ROM IC65 + IC68 (16 MB).
  The ROM dumper reads them over the RS7000's serial console:
  https://github.com/sneak-thief/Motif-RS7000_ROM_dumper

Install (either format, or both)
  1. VST3:  copy the RS7007.vst3 folder to  C:\Program Files\Common Files\VST3\
     CLAP:  copy RS7007.clap               to  C:\Program Files\Common Files\CLAP\
  2. Rescan plug-ins in your host. It shows as an instrument "RS7007" by "RS7007" (stereo out, MIDI in and out).
  3. The first time, the window opens on Setup: choose the ROM files (and optionally a SmartMedia card folder and an
     SRAM file), then press "Apply and boot".

To follow the host's play / stop and tempo: tick "Send the host's tempo and transport to MIDI IN as MIDI clock" in
Setup, and set UTILITY > MIDI SYNC to MIDI on the RS7000.

README_VST3.md has the details: the menu, the Piano Roll, saving, the SRAM file, MIDI.

Licences
  LICENSE.txt             the emulator's own code (BSD 3-Clause)
  THIRD_PARTY_NOTICES.md  the code it includes, with their notices
  licenses/GPL-3.0.txt    both binaries link JUCE 7 (and the VST3 one the Steinberg VST3 SDK), used under the GNU
                          GPLv3, so the binaries are distributed under the GPLv3
  licenses/MinGW-w64.txt  the MinGW-w64 runtime linked into both binaries
  licenses/clap-juce-extensions.txt, licenses/CLAP.txt, licenses/clap-helpers.txt
                          MIT licences of the CLAP wrapper and SDK linked into RS7007.clap
  SOURCE.txt              where the source of these binaries is

VST is a trademark of Steinberg Media Technologies GmbH.
