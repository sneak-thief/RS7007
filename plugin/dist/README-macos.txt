RS7007 @VERSION@ - AU, CLAP and VST3 instrument for macOS (Apple silicon and Intel)
=============================================================================

An emulator of the Yamaha RS7000 music production studio as a plug-in instrument: it runs the unit's own firmware,
with the front panel in the plug-in's window.

Project page (source, updates, issues): https://github.com/sneak-thief/RS7007

No Yamaha code or data is included. You need dumps of your own unit's ROMs:
  - program flash IC37 + IC79 (4 MB), style ROM IC93 (2 MB, optional), wave ROM IC65 + IC68 (16 MB).
  The ROM dumper reads them over the RS7000's serial console:
  https://github.com/sneak-thief/Motif-RS7000_ROM_dumper

Install (any of the formats)
  1. AU:    copy RS7007.component  to  ~/Library/Audio/Plug-Ins/Components/
     VST3:  copy RS7007.vst3       to  ~/Library/Audio/Plug-Ins/VST3/
     CLAP:  copy RS7007.clap       to  ~/Library/Audio/Plug-Ins/CLAP/
  2. The plug-ins are signed ad hoc, not notarised, so macOS blocks them after a download. Clear that once in
     Terminal, for the ones you copied:
       xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/Components/RS7007.component
       xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/RS7007.vst3
       xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/CLAP/RS7007.clap
  3. Rescan plug-ins in your host (for Logic and GarageBand, logging out and in is the sure way). It shows as an
     instrument "RS7007" by "RS7007" (stereo out, MIDI in and out).
  4. The first time, the window opens on Setup: choose the ROM files (and optionally a SmartMedia card folder and an
     SRAM file), then press "Apply and boot". Settings are kept in
     ~/Library/Application Support/RS7007/RS7007.settings.

Requirements: macOS 11 or newer.

To follow the host's play / stop and tempo: tick "Send the host's tempo and transport to MIDI IN as MIDI clock" in
Setup, and set UTILITY > MIDI SYNC to MIDI on the RS7000. Logic and GarageBand do not pass an instrument's MIDI
output on to other tracks; hosts that route plug-in MIDI (Ableton Live, Bitwig, Reaper, Cubase) do.

README_VST3.md has the details: the menu, the Piano Roll, saving, the SRAM file, MIDI.

Licences
  LICENSE.txt             the emulator's own code (BSD 3-Clause)
  THIRD_PARTY_NOTICES.md  the code it includes, with their notices
  licenses/GPL-3.0.txt    the binaries link JUCE 7 (and the VST3 one the Steinberg VST3 SDK), used under the GNU
                          GPLv3, so the binaries are distributed under the GPLv3
  licenses/clap-juce-extensions.txt, licenses/CLAP.txt, licenses/clap-helpers.txt
                          MIT licences of the CLAP wrapper and SDK linked into RS7007.clap
  SOURCE.txt              where the source of these binaries is

VST is a trademark of Steinberg Media Technologies GmbH. Audio Units is a trademark of Apple Inc.
