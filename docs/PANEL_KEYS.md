# Computer keyboard on the panel

The panel page (`ui/web/panel.js`) and the panel window (`--panel-native`, `src/native_panel.cpp`) share one key map.
The **Keys** button lists it on the page; the window shows it from its own Keys button.

## Normal map

The letter rows follow the panel's layout: the top letter row plays the SECTION keys, the two lower rows the TRACK
keys.

| Keys | RS7000 |
|---|---|
| Q W E R T Y U I O P | SECTION A – J |
| A S D F G H J K L | TRACK 1 – 9 |
| Z X C V B N M | TRACK 10 – 16 |
| 1 – 9, 0, - | SAVE, LOAD, JOB, VOICE EDIT, EFFECT, SETUP, GROOVE, PLAY FX, MIDI DELAY, MASTER, MIXER |
| Enter / Esc | EDIT/ENTER / EXIT |
| F1 – F4 | F1 – F4 (clicking an encoder does the same) |
| F5, F6, F7 | MUTE/SOLO, STORE, SCENE (MUTE/SCENE) |
| F8 – F12 | MEMORY 1 – 5 |
| Backspace | TRANSPOSE (CAPS on the naming pages) |
| Tab | PATT CHAIN |
| Shift / Ctrl | SHIFT / TRACK SELECT, held while the key is held |
| [ ] \ | RETURN TO ZERO, STOP, PLAY |
| ; ' | << REWIND, >> FAST FORWARD |
| = | REC |
| , . ` | OCT DOWN, OCT UP, TAP |
| Space / Delete | PAD 1 / PAD 2 (velocity from the Pad velocity slider) |
| ← → / ↑ ↓ / PgUp PgDn / Home End | encoders 1 – 4, one detent per press (key repeat works) |

For keyboards without F-keys, PgUp/PgDn/Home/End or a forward Delete (a laptop, the iPad's Magic Keyboard), **Alt**
(Option) stands in for them:

| Key | RS7000 key |
|---|---|
| Alt+1 – Alt+4 | F1 – F4 |
| Alt+5 Alt+6 Alt+7 | MUTE/SOLO, STORE, SCENE (F5 – F7) |
| Alt+8 Alt+9 Alt+0 Alt+- Alt+= | MEMORY 1 – 5 (F8 – F12) |
| Alt+↑ Alt+↓ / Alt+→ Alt+← | encoder 3 (PgUp PgDn) / encoder 4 (Home End) |
| Alt+Space | PAD 2 (Delete) |

Encoders have no x10 modifier any more: holding SHIFT on the RS7000 already gives steps of 10. Ctrl used to be that
modifier (and the knobs' fine adjust); it is now TRACK SELECT, and the knobs' fine adjust is **Alt** (drag or wheel).

## Naming pages: alphabetical letters

On the pages where a name is typed, the letters go back to the characters printed under the RS7000's keys:
A – J = SECTION A – J, K – Z = TRACK 1 – 16. These pages are:

| Page | OS page byte (`0x8C507803`) |
|---|---|
| JOB 26 PHRASE NAME | `0x4B` |
| JOB 36 STYLE NAME | `0x55` |
| SAVE, FILE NAME (after OK on the SAVE page) | `0x1C` |

The emulator reads that byte every 1 M instructions (25 ms of CPU time) and tells the page `{"t":"naming","on":B}`
when it changes, and on connect (`PanelBridge::set_naming`); the window is told directly (`NativePanel::set_naming`).
The page shows an **ABC** badge beside the menu icon (left of the MASTER EFFECT bar) while the letters are alphabetical, and so do the window and the plug-in.
A key held while the map changes is released as the key it pressed.

Found by stepping the OS to each page and reading the byte: Job List `0x30`, SAVE page `0x1B`, Setup `0xBA`. Checked
end to end: on JOB 26, typing A then K on the page gives "ak" in the name, and the badge goes off after EXIT.

## Browser limits

A browser keeps a few Ctrl combinations for itself, so on the page these cannot be played with Ctrl as TRACK SELECT:
Ctrl+N (TRACK 15), Ctrl+T (SECTION E) and Ctrl+Tab. Ctrl+W (SECTION B) would close the tab, so while Ctrl is held the
page asks before the tab is closed. Some browsers also keep F11 (full screen) or F12 (developer tools). The panel
window has none of these limits. Cmd (macOS), and Alt with any other key, are left to the browser.

On the iPad app the keys do not go through WebKit's own keyboard handling (which hands a page only some of them, with
no key repeat and without the Alt and Cmd flags): the app takes each key press and gives the page a keyboard event,
with key repeat of its own, at the focused element (`ios/app/main.mm`). A text field with the focus gets its keys the
normal way.
