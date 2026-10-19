# Piano Roll

The browser panel's **Piano Roll** button (between Sound and MIDI CC Pickup) turns on a piano roll editor for the
phrases of the current pattern. With it on, pressing **EDIT** on the RS7000 to edit the current track's events opens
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
* **Read-only tracks:** a track with no phrase, or with one of the RS7000's preset phrases, opens read-only. The
  preset phrases' data is in the RS7000's ROM, not in pattern memory. To get a user phrase, record or copy one on the
  RS7000 first.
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

`--piano-roll` turns it on without a page and prints every message. `--proll-edit FILE@INSN` applies a
`proll_edit` message from a file (for tests).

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
* **Not done:** songs (only patterns are handled). The native panel window (`--panel-native`) has no piano roll yet;
  it is in the browser panel.
* **Not tested:** a real RS7000, meters other than 4/4, and running out of pattern memory.
