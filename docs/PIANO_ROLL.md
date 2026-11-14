# Piano Roll

Editing MIDI data is on the RS7000 can get tiresome so I added a Piano Roll option.

The browser panel's **Piano Roll** button (between Sound and MIDI CC Pickup) turns on a piano roll editor for the
phrases of the current pattern. The native panel window (`--panel-native`) has the same button and the same editor, in
a window of its own (README_NATIVE_PANEL.md, "Piano Roll"; below, "In the native window"). With it on, pressing **EDIT** on the RS7000 to edit the current track's events opens
a floating window. The window shows that track's phrase and lets you edit it with the mouse. Each change is written
into the RS7000's own pattern memory, so it plays, saves to card or SCSI and loads back like any other edit made on
the unit.

## The window

* **Moving and sizing:** drag the title bar to move it, and any edge or corner to resize it. The bar between the notes
  and the controller lanes sets how much room each gets. Position, size, snap and the visible lanes are remembered
  per browser.
* **Title:** pattern, section, track, phrase number and name, and the length in bars.
* **Toolbar:**
  * **Snap:** 1/4 to 1/64, triplets, or off.
  * **Zoom:** − and +, or Ctrl+wheel.
  * **Undo / Redo:** also Ctrl+Z / Ctrl+Y.
* **Status line:** what the emulator did with the last change, such as "saved to the pattern" or why it could not.

| Colour (panel palette) | Events |
|---|---|
| lime `#83F600` | notes (brighter = higher velocity) and the velocity lane |
| yellow `#FFDA00` | control change (one lane per controller number) |
| red `#FF462A` | pitch bend |
| LCD green `#B7BD0D` | channel aftertouch |
| panel grey `#B0ACA3` | polyphonic aftertouch (also marked on its note's row) |

Program changes, RPN/NRPN, system exclusive and tempo events are not shown. They stay in the phrase unchanged.

### Mouse and keys

| Where | What |
|---|---|
| empty note area | **double-click** = new note: the length of the last note drawn or touched, the velocity of the last one set in the velocity lane; **drag** = select a rectangle |
| a note | **click** = select (Shift / Ctrl add); **drag** = move in time and pitch (snapped; selected notes move together); **drag its right end** = length; **Alt+drag** = copy; **right-click** = delete |
| keys | **Delete** / **Backspace** = delete the selected notes, **Ctrl+A** = select all, **Esc** = select none |
| the keyboard on the left | click a key to hear it (sent to the RS7000's MIDI IN on the track's channel) |
| lane chips (bottom) | click to show or hide a lane; **+ CC lane** adds a lane for any controller number |
| a controller lane | **click / drag** = draw values, one per snap step. They replace **every** value the lane has in the snap cells the pointer crosses, wherever it sits in the cell (snap off: 3 px either side). Values recorded on the RS7000 are not on the grid; they used to be replaced only at the exact snap tick, so they stood up between the drawn points and could not be clicked. **right-click / Alt+drag** = erase, the same way |
| velocity lane | drag a stem up or down (the selected notes at that time, or all notes there) |
| poly AT lane | values belong to the selected note (or the key played last) |
| wheel | scroll up and down; **Shift+wheel** = left and right; **Ctrl+wheel** = zoom |

## Play head

While the window shows a phrase, a vertical line (`#ADC5FF`) marks where playback is, across the ruler, the notes
and the lanes. It moves smoothly while the RS7000 plays and stays where it stopped. RETURN TO ZERO puts it at the
start. A phrase shorter than the pattern repeats in it, so the line wraps with the phrase.

* **From the OS (V1.22), found by sampling RAM while TEST3 played:**
  * `0x8C527B84`: a 32-bit count of ticks from the top, mirrored at `0x8C524DB4`. It runs at 960 ticks per second at
    120 BPM. STOP holds it, PLAY carries on, RETURN TO ZERO sets it to -1, and FAST FORWARD moves it to one tick before
    the next bar. It does not wrap at the pattern's end.
  * `0x8C527B88`: a 16-bit bar within the pattern. It wraps (TEST3: 0..7).
* **Position in the phrase:** bar × bar length + (ticks mod bar length), then mod the phrase length.
* **Messages:** the emulator sends `{"t":"proll_pos"}` every 25 ms of CPU time while the position moves, and once
  when it stops (`PianoRoll::position`). It includes the measured rate in ticks per second and the sound queued in
  the emulator's `--audio` output.
* **On the page:** the line is drawn every frame from the last report and the rate. It is placed where the sound being
  heard is: the emulator's queued sound and the page's own sound buffer (when its Sound button is on) are taken off.

## How it works with the RS7000

* **Opening:** the emulator watches the OS. The window opens when EDIT takes the RS7000 into its phrase edit pages
  (Edit Change, Edit Insert, View Filter) in pattern mode. It then follows the current track, section and pattern.
* **Closing:** the × button hides the window and turns the Piano Roll button off. Turning the button on again brings
  the window straight back, still on the same phrase, so the button shows and hides the window as you like. The
  window also closes when the RS7000 leaves pattern mode, and the next EDIT opens it again.
* **The RS7000's own edit pages:** while one of them is open, the RS7000 plays its own working copy of the phrase,
  and writes that copy back when you leave the page. So the first change you make in the window leaves that page for
  you, as if you had pressed EXIT. Whatever you had changed in the RS7000's own event list is kept. After that, every
  change is heard the next time the phrase starts. Pressing EDIT again goes back into the RS7000's pages, and the
  window shows what they saved.
* **Read-only tracks:** a track with no phrase opens empty and read-only. A track that plays one of the RS7000's
  preset phrases shows that phrase, read-only (the title names it: `preset nnnn` and its name). Its data is in the
  style/data ROM, not in pattern memory. To edit it, copy it to a user phrase on the RS7000 first.
* **Where the preset phrases are** (style/data ROM IC93, at CS0 + `0x400000`; found from the sequencer's cursors
  while the owner's AUTOLD played, whose tracks 8, 12, 14 and 15 use presets):
  * The section record gives each track a kind byte and a number (`0xF8` = user phrase, `0xFE` = none, anything
    else = a preset).
  * `0x430100`: a u16 (big-endian) per kind, the index of that kind's first preset.
  * `0x430300`: 6001 u32 addresses, one per preset (index = first index of the kind + number).
  * At the address: the same 28-byte header (the 12-byte name first, e.g. `BkTrnA08`) and event stream as a user
    phrase. The OS points its own variables at these tables when it starts (`0x8C5265CC`, `0x8C5265D0`).
  * Without `--style-rom` the addresses are not there, and the track opens empty and read-only as before.
* **Phrase length:** the phrase keeps its length. Events can't be placed after its end, which is shaded.

## How the emulator finds and writes a phrase

All addresses are for OS V1.22. They were read off the firmware and checked in RAM dumps.

* **Pattern memory:** a heap of 128-byte blocks at `0x8C400000`. Block *n* is at `0x8C400000 + n × 0x80`. The u16 at
  `0x8C50CC50 + 2n` names the next block of its chain: `0xFFFF` = last, `0xFEFE` = free. The firmware's
  `slb_GetFcbMemAdrs` (flash `0x9C034`) is that address rule.
* **The current pattern:** its working copy is at `0x8C526C8A`. It has the same layout as the 0xD00-byte trailer of an
  `.R2P` file:
  * `+0x34`: the first block of each of the 256 user phrases.
  * `+0x258 + 0x42 × section`: the section records. A cell with kind `0xF8` plays user phrase *n*.
* **Each pattern's stored copy:** a chain whose first block is the u16 at `0x8C525C58 + 4 × pattern`.
* **Current position:** pattern `0x8C527B09`, section `0x8C527B0A`, track `0x8C527B0E`. Pattern mode is
  `0x8C52652A` = 0.
* **The edit pages:** the OS's page byte `0x8C507803` is `0xC6`, `0xC7` or `0xC8`, and the LCD's title shows the
  word EDIT. The page byte alone is not enough, because `0xC6` is also the pattern play page after power-on. The
  window also opens when EDIT is pressed while the OS is already on one of those pages.
* **A phrase:** a 28-byte header, then the event stream in the `.R2P` grammar (480 ticks per quarter note,
  `README_old_pattern_midi.md` §3), up to `F2`. Its length is the time of the `F2`.

Writing a change works like the OS's own edit:
1. Encode the phrase: the window's notes and controllers, plus the events it does not show, at their old times.
2. Write it to a new chain of free blocks.
3. Point the phrase table in the working copy and in the pattern's stored copy at it.
4. Move a track that is playing the old chain to the same time in the new one ("While it plays", below).
5. Free the previous chain once nothing reads it, if the piano roll had made it. The OS keeps its own old copies,
   for its UNDO.

## While it plays

The sequencer reads each playing track's phrase through a stream cursor. It looks the phrase up in the phrase table
only when the pattern starts again. Found by sampling RAM while TEST3 and the owner's AUTOLD played (OS V1.22):

* **Cursors:** 69 entries of 8 bytes at `0x8C50CA28`: u16 first block of the chain, u16 current block, u32 read
  address. Track *t* (0..15) of the playing section uses entry 16 + *t*. A preset phrase reads from flash, with blocks
  `0xFFFF`. Unused entries have the first block `0xFEFE`; the OS leaves its last block and address in them.
* **Countdown:** u16 at `0x8C524D30 + 2t`, the ticks before the track reads on from the cursor. The cursor stands just
  after the last delta it read, at the events that are due next.

Two faults followed from this, and both are fixed:

* **An edit was heard only on the next pass:** the track went on reading the old chain until the pattern started
  again. Now, when a phrase is written, every track whose cursor is on the old chain is moved:
  * from the old stream and the countdown, the phrase time it is at (*now*) and the last events it has played;
  * then into the new stream, to the first place whose events have not played, with the countdown set to the time
    still to wait.

  If the OS's sequencer was in the middle of its work and wrote the old cursor back, the next poll moves it again.
* **Edits during playback could hang the voice:** the replaced chain was freed at once, so a track still reading it
  read freed blocks. Its cursor then pointed at block `FEFE`, address `0x00000062`, and it stayed silent until the
  section changed. Now a replaced chain is kept until no cursor in use (first block not `FEFE`) touches it, then
  freed.

Checked on the real OS with AUTOLD, track 16, PLAY, and `--proll-edit` messages at set times (CC 74 = 10 in bars 3-4
and 120 in bars 5-6, written while bar 1 played):

| | pkg42 | now |
|---|---|---|
| Track 16's cutoff (T+49) in bars 3 and 5, same pass | 64, 64 (the old phrase) | 10, 120 |
| Edits again during the next pass (the piano roll's own chain playing) | cursor at block `FEFE`, address `0x62`: the voice hangs, also after the pattern loops | the values follow at once (50, 118), and the next pass plays the newest chain |
| Cursor time against the song position, after four edits | | within one tick |
| Blocks in use at the end | 1888 | 1888 (no leak) |

`piano_roll_tests` "an edit while the track plays" checks the same on the memory model.

### Out of time after editing, and edits in the middle of a tick (fixed 2026-10-20)

The owner reported that after some CC edits during playback, a track's notes went out of time and stayed so,
even across STOP / PLAY, until RETURN TO ZERO.

**Cause: the sequencer keeps a second record of time per track.** The countdown is not all of it. For each cursor
*c* there are 12 bytes at `0x8C5256F4 + 12c`. The values in the table were found by sampling during playback, and
they agree with the code of the delta reader `0x8C0DEB5C`.

| Offset | Content |
|---|---|
| +0 | u16: the time in the bar at which the countdown runs out (position in the bar + countdown) |
| +6 | u16: the song tick of that bar's start |
| +8 | u8: that time's sixteenth in the bar, `(t + 60) / 120`, used by the groove |

The delta reader computes each new countdown from these, not by adding the delta to what is left. When an edit
moved a track to an earlier event of the new phrase (a new CC between "now" and the old next event), the countdown
was right but this record still held the old event's time. From then on every delta was counted from the wrong
time.

Reproduced on a sparse phrase (a note every beat, 80 CC edits during playback): without the fix the track went
236 ticks late at the first such edit and stayed late. Now the record is moved with the cursor: +0 shifts by the
difference between the old and new event times, then +0, +6 and +8 are normalised to the bar. 0 of 126 notes were
off by more than 20 ticks, and 0 of 287 with 400 rapid edits. AUTOLD's track 16 never showed the fault, because
its pitch bend every 15 ticks puts an event at almost every time.

**Edits wait for the sequencer's tick.** An edit used to be written between two of the emulator's chunks of
instructions, which can fall in the middle of the sequencer's per-tick work, with a cursor or countdown held in its
registers. The sequencer would then write its stale copy back over the edit. Now, while the pattern plays, an edit
is held until the start of the next tick:
* the per-tick routine in pattern mode is `0x8C0E09D8`, called every 2 ms, and a native hook there calls
  `PianoRoll::on_tick()`;
* the hook first checks the routine's first 24 bytes, so another OS version is not held back;
* the newest edit replaces one still waiting, since each edit carries the whole phrase;
* freeing replaced chains (`collect()`) also runs there.

With no tick for 100 ms (stopped), an edit is written at once.

The countdown routine `0x8C0E1508` subtracts the elapsed ticks from each track's countdown, skips tracks whose bit
is set in `0x8C5256EE`, and calls the event reader `0x8C0DBD38` when a countdown goes below 0.

### A new phrase (fixed 2026-10-20)

A phrase number that has no chain yet (phrase table entry `0xFEFE`, e.g. a new phrase chosen for the track) could
not be read. While its edit page is open, the OS keeps a working copy of it, as the RAM dumps show:
* the copy is a chain that a cursor points at (cursor 37) and that no phrase table entry names;
* it starts with 12 spaces and the header `07 1C 40 00 03 7F 00 03 94 00 00 00 04 B0 F0 00`;
* then come the deltas to the section's length and `F2`.

The piano roll takes the header and the length from that working copy and opens an empty, editable phrase
(`"new":true` in the message). The first edit creates the phrase like any other edit.

**Letting the track into play.** The OS left that track out of play when the section was set up: bit *t* of
`0x8C5256EE`, cursor unused. Re-selecting the section would bring it in. Instead, the piano roll clears the bit and
sets the track's cursor, countdown and time record at the place in the new phrase that matches the section's time:
* the section's time is bar `0x8C527B88` × bar length `0x8C524DDA` + the position in the bar `0x8C527B8E`;
* at the top it is the phrase's start.

Checked: created while stopped, the new phrase plays from PLAY in time. Created while playing, it starts on the next
beat in time. Before the time record was set, it ran 208 ticks late after its first note.

**Several pages:** the Piano Roll is on while any connected page wants it (2026-10-25). A page sends its button state
when it connects, and that used to switch off the Piano Roll another client had switched on. All get every message and
any can edit.

`--piano-roll` turns it on without a page and prints every message. `--proll-edit FILE@INSN` applies a
`proll_edit` message from a file (for tests).

## In the native window

`src/native_piano_roll.hpp` / `.inl`: the page's `ui/web/pianoroll.js` ported to an SDL window of its own, opened by
the native panel's toolbar button (2026-10-30). It is one more client of the same messages: the harness sends it every
`{"t":"proll"}` and `{"t":"proll_pos"}` it sends the pages, applies its `{"t":"proll_edit"}`, sends the keys it plays to
MIDI IN, and passes the window's panel keys to `PianoRoll::key()` (so EDIT opens it). The piano roll is on while a page
or the window wants it. Its state, place, split, snap and lanes are kept in `rs7000_panel.ini`.

What differs from the page: the window's own title bar carries the title (moving and sizing are the system's), scroll
bars are drawn by the window, the snap and "+ CC lane" choices are small menus. On X11 the saved place is the frame's
(window managers place the frame but report the inside), so it does not creep from session to session.

`ui/tests/native_piano_roll_test.py` drives it with the owner's AUTOLD (21 checks; also with the Windows build under
Wine): opening on EDIT with track 16's 134 notes and its controllers, the title, adding, deleting (and undoing),
dragging a note, two lanes shown and one drawn in, each edit written and sent back by the emulator, the panel's keys
still working from the Piano Roll window, the close box and the button, ending the run by closing the panel window,
and the settings.

## In the VST3 plug-in

`plugin/source/PianoRollView.cpp`: the native window's Piano Roll drawn with JUCE (2026-11-07). The logic (messages,
editing, undo, layout, drawing, the mouse) is `native_piano_roll.inl`'s, kept line for line; the window, text,
rectangles, clip, cursors, wheel and keys are JUCE's. The processor runs `PianoRoll` on the audio thread with the
machine (the same hook and cadence as `rs7000_boot`) and swaps messages with the editor through `PanelLink`; the keys
the window plays go to MIDI IN at the start of the next block. The panel's menu has the Piano Roll item. The project
keeps the on/off state, the window's place and size, the split, the snap, the lanes and the Size (README_VST3.md).
The window is drawn at twice the panel's scale (the editor's width / 1100) times the toolbar's **Size** (75 % - 300 %), so
on a large display it grows with the panel; the view itself works in unscaled units (`PianoRollHolder` applies the
scale). The menu item is a check mark that stays on; the window's close box only closes it (`PianoRoll::close()`),
and the next EDIT opens it again.

## Checked

* **Unit tests:** `piano_roll_tests` decode and encode phrases, and write them into a model of the OS's memory.
  * **Round trip:** given the owner's pattern files, every phrase in them comes back as the same events. That is all
    21 of `ALL-DATA.R2A`, 13 of `AUTOLD_1.R2A` and 16 of `BADTIMES.R2P`. Most come back byte for byte (15, 13 and
    13). The others differ only where the OS had split one gap into several delta events, which the encoder writes
    as one.
  * **Edits:** each changes exactly what it should.
* **The RS7000's own event list:** after an edit with a 7-bar gap, it shows the two notes at 001:1-000 and
  008:1-000 with the right gates and velocities.
* **Through the page:** `ui/tests/piano_roll_test.py` runs the emulator with the owner's AUTOLD_1 and drives the window
  with the mouse in headless Chromium:
  * opening on EDIT, and the title and contents;
  * the colours;
  * moving and resizing the window;
  * adding, moving, lengthening and deleting notes;
  * drawing a CC lane, undo, and lane toggles;
  * closing, and reopening with the edits read back from the OS's memory.
* **In RAM and in the sound:**
  * The phrase in RAM decodes to exactly the edited events.
  * Removing track 16's notes made the pattern's output quieter, both with the edit applied before playing and
    while playing.

Not done or not tested:
* **Not done:** songs (only patterns are handled).
* **Not tested:** a real RS7000, meters other than 4/4, and running out of pattern memory.
