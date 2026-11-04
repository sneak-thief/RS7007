"""Control table of the RS7000 front panel: where every control is on the stacked drawing (compose.py) and which
firmware object it is (switch code, LED id, analog slot, encoder number).

Positions were measured on the owner's two SVG drawings (path bounding boxes for buttons, knob rings and knob
pointers; image analysis of a high-resolution render for the LED rings, which are baked into big compound paths).
Bottom-drawing positions are converted with compose.to_unified().

Firmware facts (switch matrix, LED ids, pot slots, encoders, pads) come from docs/RS7000_panel_map.md, which is derived
from the V1.22 firmware: [F] read from code, [I] inferred.  The inferred ones are flagged in the comments.
"""
import math
from compose import to_unified, BOTTOM_SX, BOTTOM_SY

# --------------------------------------------------------------------------------------------------------------
# Switch matrix names (panel map section 1): column 0..10, row 0..7 -> code = column * 8 + row
SW_NAMES = [
    ["KEY-BRD", "ARPEGG", "TRANSPS", "MUTE", "TR SEL", "A", "B", "C"],
    ["1", "2", "3", "4", "5", "6", "7", "8"],
    ["9", "10", "11", "12", "13", "14", "15", "16"],
    ["D", "E", "F", "G", "H", "I", "J", "TAP"],
    ["<MEM>3", "<MEM>4", "<MEM>5", "EXIT", "SAVE", "LOAD", "JOB", "EDIT"],
    ["STORE", "SCENE", "<MEM>1", "<MEM>2", "VOICE E", "EFFECT", "SETUP", "MASTER"],
    ["OCT DWN", "OCT UP", "-", "-", "GROOVE", "PLAY FX", "MIDI DL", "MIXER"],
    ["F1", "F2", "F3", "F4", "PATTERN", "PATT CH", "SONG", "UTILITY"],
    ["SHIFT", "REC", "<", "STOP", "PLAY", "<<", ">>", "-"],
    ["ISOLAT", "D-FILTR", "CTRL DL", "MULTI C", "RING MD", "V-DIST", "LO-FI", "SLICE"],
    ["PORT TP", "WAVE", "<A/F/P>", "SELECT", "LOOP RM", "SAMP ED", "STANDBY", "TYPE"],
]

# LED ids -> names (panel map section 2)
LED_NAMES = {}
for i in range(8): LED_NAMES[i] = str(i + 1)
for i in range(8): LED_NAMES[0x10 + i] = str(i + 9)
LED_NAMES.update({0x20: "I", 0x21: "J", 0x22: "PATTERN", 0x23: "PATT CH", 0x24: "SONG", 0x25: "UTILITY"})
LED_NAMES.update({0x68: "LOOP RM", 0x69: "SAMP ED", 0x6A: "LFO SINE", 0x6B: "LFO TRI", 0x6C: "LFO SAW", 0x6D: "LFO PULSE",
                  0x6E: "LFO S&H", 0x6F: "LFO PGM"})
for i, n in enumerate("ABCDEFGH"): LED_NAMES[0x70 + i] = n
LED_NAMES.update({0x78: "STANDBY", 0x79: "MIDI IN", 0x7B: "SEL 1", 0x7C: "SEL 2", 0x7D: "FINGERED", 0x7E: "FULL TIME", 0x7F: "PORTA OFF"})
LED_NAMES.update({0x80: "MUTE", 0x83: "KEYBOARD", 0x84: "ARPEGGIO", 0x85: "SCENE M", 0x86: "MUTE M", 0x88: "MIDI OUT A",
                  0x89: "MIDI OUT B", 0x8D: "AMP", 0x8E: "FILTER", 0x8F: "PITCH"})
LED_NAMES.update({0x90: "F1", 0x91: "F2", 0x92: "F3", 0x93: "F4", 0x94: "REC", 0x95: "PLAY",
                  0x9A: "LPF24", 0x9B: "LPF18", 0x9C: "LPF12", 0x9D: "HPF", 0x9E: "BPF", 0x9F: "BEF", 0xA0: "EFFECT"})
for d in range(4):                 # 7SEG1 = group 3 = rightmost digit ... 7SEG4 = group 6 = leftmost (owner's unit)
    for s, n in enumerate("ABCDEFG"): LED_NAMES[0x30 + 0x10 * d + s] = f"7SEG{d + 1} {n}"
    LED_NAMES[0x30 + 0x10 * d + 7] = f"7SEG{d + 1} DP"

# --------------------------------------------------------------------------------------------------------------
# helpers


def B(x, y):
    """bottom-drawing point -> unified"""
    return to_unified(x, y)


def btn(id, label, code, x, y, w, h, led=None, bottom=False, group=None):
    if bottom:
        x, y = to_unified(x, y)
        w, h = w * BOTTOM_SX, h * BOTTOM_SY
    return dict(id=id, label=label, code=code, x=round(x, 2), y=round(y, 2), w=round(w, 2), h=round(h, 2), led=led, group=group)


# --------------------------------------------------------------------------------------------------------------
# Buttons.  w/h = size of the drawn key (outer outline); the hit area is a little larger (done in build).
BUTTONS = []
add = BUTTONS.append
# --- upper panel (top drawing coordinates)
add(btn("effect_onoff", "EFFECT ON/OFF", 0x58, 96.4, 258.5, 17.1, 12.2, led=0xA0))              # GPIO PTD0, LED PTC5 (active low) [F]
add(btn("loop_remix", "REAL TIME LOOP REMIX", 0x54, 429.6, 261.9, 17.1, 12.2, led=0x68))
add(btn("sample_edit", "SAMPLE EDIT", 0x55, 456.1, 261.9, 17.1, 12.2, led=0x69))
add(btn("standby", "STANDBY START/STOP", 0x56, 488.5, 261.8, 21.5, 13.6, led=0x78))
add(btn("seq_select", "SEQUENCE PLAY FX SELECT", 0x53, 484.0, 313.7, 17.1, 12.2))
add(btn("afp", "AMP / FILTER / PITCH", 0x52, 491.5, 358.9, 17.1, 12.2))
add(btn("lfo_wave", "LFO WAVE", 0x51, 401.0, 368.3, 17.1, 12.2))
add(btn("porta_type", "PORTAMENTO TYPE", 0x50, 451.0, 419.8, 17.1, 12.2))
add(btn("filter_type", "FILTER TYPE", 0x57, 646.7, 420.1, 17.1, 12.2))
for k, x in enumerate((126.8, 181.0, 235.4, 289.6)):
    add(btn(f"f{k + 1}", f"F{k + 1}", 0x38 + k, x, 468.1, 17.1, 12.2, led=0x90 + k))
# --- lower panel (bottom drawing coordinates)
add(btn("shift", "SHIFT", 0x40, 182.1, 286.9, 15.4, 11.0, bottom=True))
add(btn("rec", "REC", 0x41, 225.2, 286.9, 20.7, 13.6, led=0x94, bottom=True))
add(btn("rtz", "RETURN TO ZERO", 0x42, 266.1, 286.9, 20.7, 13.6, bottom=True))              # [I]
add(btn("stop", "STOP", 0x43, 295.2, 286.9, 20.7, 13.6, bottom=True))
add(btn("play", "PLAY", 0x44, 324.2, 286.9, 20.7, 13.6, led=0x95, bottom=True))
add(btn("rew", "REWIND <<", 0x45, 356.5, 286.9, 15.4, 11.0, bottom=True))
add(btn("ff", "FAST FORWARD >>", 0x46, 380.2, 286.9, 15.4, 11.0, bottom=True))
add(btn("keyboard", "KEYBOARD", 0x00, 182.1, 324.3, 15.4, 11.0, led=0x83, bottom=True))
add(btn("arpeggio", "ARPEGGIO ON", 0x01, 205.9, 324.3, 15.4, 11.0, led=0x84, bottom=True))
add(btn("oct_down", "OCT DOWN", 0x30, 238.2, 324.3, 15.4, 11.0, bottom=True))
add(btn("oct_up", "OCT UP", 0x31, 262.0, 324.3, 15.4, 11.0, bottom=True))
for i, (nm, code, x) in enumerate((("STORE", 0x28, 320.1), ("SCENE", 0x29, 343.9), ("MEMORY 1", 0x2A, 367.7), ("MEMORY 2", 0x2B, 391.5),
                                   ("MEMORY 3", 0x20, 415.3), ("MEMORY 4", 0x21, 439.0), ("MEMORY 5", 0x22, 462.8), ("EXIT", 0x23, 486.6))):
    add(btn(nm.lower().replace(" ", ""), nm, code, x, 324.3, 15.4, 11.0, bottom=True))
# 2026-11-04 (the owner's redrawn panel): TRANSPOSE / CAPS moved up beside OCT UP, MUTE / SOLO up to where TRANSPOSE was
# (left of the SECTION keys), TRACK SELECT up to where MUTE / SOLO was (left of the TRACK keys).
add(btn("transpose", "TRANSPOSE / CAPS", 0x02, 290.3, 324.4, 15.4, 11.0, bottom=True))
add(btn("mute", "MUTE / SOLO", 0x03, 182.1, 366.9, 15.4, 11.0, led=0x80, bottom=True))
add(btn("track_select", "TRACK SELECT", 0x04, 182.1, 409.0, 15.4, 11.0, bottom=True))
# sections A..J and TAP (20.1 x 23.8 keys)
for n, x, code, led in (("A", 246.8, 0x05, 0x70), ("B", 271.8, 0x06, 0x71), ("C", 296.8, 0x07, 0x72), ("D", 347.5, 0x18, 0x73),
                        ("E", 372.5, 0x19, 0x74), ("F", 422.5, 0x1A, 0x75), ("G", 447.6, 0x1B, 0x76), ("H", 472.7, 0x1C, 0x77),
                        ("I", 522.9, 0x1D, 0x20), ("J", 547.9, 0x1E, 0x21)):
    add(btn("sec_" + n.lower(), "SECTION " + n, code, x, 360.5, 20.1, 23.8, led=led, bottom=True))
add(btn("tap", "TAP / PAD ASSIGN", 0x1F, 585.6, 360.5, 20.1, 23.8, bottom=True))
# 16 tracks (codes 0x08..0x17, LEDs 0x00..0x07 and 0x10..0x17)
TRACK_X = [209.2, 234.3, 259.4, 284.5, 309.6, 334.6, 359.7, 384.8, 409.9, 435.0, 460.1, 485.2, 510.3, 535.4, 560.4, 585.5]
TRACK_CHARS = "K! L# M$ N% O& P' Q( R) S- T@ U^ V_ W{ X} Y~ Z".split()
for t in range(16):
    add(btn(f"track{t + 1}", f"TRACK {t + 1}  ({TRACK_CHARS[t]})", 0x08 + t, TRACK_X[t], 402.8, 20.1, 23.8,
            led=(t if t < 8 else 0x10 + t - 8), bottom=True))
# MODE and SUB MODE keys (4 x 4)
MODE_X = [516.4, 540.2, 564.0, 587.7]
MODE_Y = [255.0, 278.1, 301.2, 324.3]
MODE_KEYS = [
    [("PATTERN", 0x3C, 0x22), ("PATT CHAIN", 0x3D, 0x23), ("SONG", 0x3E, 0x24), ("UTILITY", 0x3F, 0x25)],
    [("GROOVE  (7)", 0x34, None), ("PLAY FX  (8)", 0x35, None), ("MIDI DELAY  (9)", 0x36, None), ("MIXER  (+/-)", 0x37, None)],
    [("VOICE EDIT  (4)", 0x2C, None), ("EFFECT  (5)", 0x2D, None), ("SETUP  (6)", 0x2E, None), ("MASTER  (0)", 0x2F, None)],
    [("SAVE  (1)", 0x24, None), ("LOAD  (2)", 0x25, None), ("JOB  (3)", 0x26, None), ("EDIT / ENTER", 0x27, None)],
]
for r in range(4):
    for c in range(4):
        nm, code, led = MODE_KEYS[r][c]
        add(btn(nm.split("  (")[0].lower().replace(" ", "_").replace("/_", ""), nm, code, MODE_X[c], MODE_Y[r], 15.4, 11.0, led=led, bottom=True))

# --------------------------------------------------------------------------------------------------------------
# Knobs.  slot = analog input slot 0..23 (bank*8 + channel) of the firmware's scan; None = not in the CPU path.
# ptr = index of the knob's pointer path in the top drawing's path list (found by shape); ang = the angle it is drawn at.
# (2026-11-02: 12 lower than before; the new top drawing has no Yamaha logo, paths 121-132, ahead of them.)
SEL_NAMES = {0: ("BeatStrtch", "GateTime"), 8: ("ClockShift", "MidiDelay"), 16: ("Swing", "VeloOffset")}
EG_NAMES = {3: "Attack", 4: "Release", 11: "Decay", 19: "Sustain"}
FIXED_NAMES = {1: "Vari.Send", 2: "Tr Volume", 5: "Cutoff", 9: "DelaySend", 10: "LFO Speed", 12: "PitchBend", 13: "Resonance",
               17: "ReverbSend", 20: "Porta.Time", 21: "FegDepth", 6: "Master Effect 1", 14: "Master Effect 2",
               22: "Master Effect 3", 7: "Master Effect 4"}
KNOBS = [
    # id, label, cx, cy, slot, pointer path index, drawn angle (deg, math convention), kind
    ("me1", "MASTER EFFECT knob 1", 126.8, 257.5, 6, 801, -135, "pot"),
    ("me2", "MASTER EFFECT knob 2", 181.1, 257.5, 14, 777, -135, "pot"),
    ("me3", "MASTER EFFECT knob 3", 235.4, 257.5, 22, 753, -135, "pot"),
    ("me4", "MASTER EFFECT knob 4", 289.6, 257.5, 7, 729, -134, "pot"),
    ("rec_vol", "REC VOLUME", 553.1, 257.5, None, 285, -135, "vol"),
    ("master_vol", "MASTER VOLUME", 651.3, 257.5, None, 332, -135, "vol"),
    ("beat", "BEAT STRETCH / GATE TIME", 371.5, 313.8, 0, 224, 90, "pot"),
    ("clock", "CLOCK SHIFT / MIDI DELAY", 411.1, 313.8, 8, 272, 90, "pot"),
    ("swing", "SWING / VELOCITY", 450.8, 313.8, 16, 248, 90, "pot"),
    ("dryvari", "DRY <-> VARI", 532.4, 313.8, 1, 572, -134, "pot"),
    ("delay", "DELAY / CHO", 572.0, 313.8, 9, 596, -134, "pot"),
    ("reverb", "REVERB", 611.7, 313.8, 17, 620, -135, "pot"),
    ("trvol", "TRACK VOLUME", 651.3, 313.8, 2, 644, -135, "pot"),
    ("lfo_speed", "LFO SPEED", 371.5, 368.2, 10, 428, -135, "pot"),
    ("lfo_depth", "LFO DEPTH", 450.7, 368.2, 18, 404, -135, "pot"),
    ("attack", "EG ATTACK", 532.4, 368.2, 3, 476, -135, "pot"),
    ("decay", "EG DECAY", 572.0, 368.2, 11, 524, -135, "pot"),
    ("sustain", "EG SUSTAIN", 611.7, 368.2, 19, 668, -135, "pot"),
    ("release", "EG RELEASE", 651.3, 368.2, 4, 692, -135, "pot"),
    ("pitch_bend", "PITCH BEND", 371.5, 419.5, 12, 380, 90, "pot"),
    ("porta_time", "PORTAMENTO TIME", 411.2, 419.5, 20, 452, -134, "pot"),
    ("cutoff", "FILTER CUTOFF", 532.4, 419.5, 5, 500, -134, "pot"),
    ("resonance", "FILTER RESONANCE", 572.1, 419.5, 13, 548, -135, "pot"),
    ("env_depth", "FILTER ENV.DEPTH", 611.7, 419.5, 21, 356, 90, "pot"),
]
# Travel of a pot: 300 degrees from 7 o'clock (240 deg) clockwise to 5 o'clock (-60 deg), measured on the printed scale ticks.
POT_MIN_DEG, POT_MAX_DEG = 240.0, -60.0


def default_value(kind, ang):
    if kind == "vol":
        return 0.0
    a = ang % 360.0
    if a > 240.0 + 30.0:            # angles between 5 o'clock and the 7 o'clock end stop belong to the "past the end" side
        a = a - 360.0
    v = (POT_MIN_DEG - a) / (POT_MIN_DEG - POT_MAX_DEG)
    return max(0.0, min(1.0, v))


# Rotary type selector (MASTER EFFECT): 8 contacts of matrix column 9 [I], pointer drawn on the first one.
SELECTOR = dict(id="fx_type", label="MASTER EFFECT TYPE", x=371.5, y=257.5, ptr=304, ang0=197.0, step=30.57,
                names=["ISOLATION", "D-FILTER", "CTRL DELAY", "MULTI COMP", "RING MOD", "V-DIST", "LO-FI", "SLICE"], code0=0x48)
# Rotary encoders under the display (PTF, A = PTF(7-k), B = PTF(3-k)) [F]; order k0..k3 left to right [I]
ENCODERS = [dict(id=f"enc{k + 1}", k=k, label=f"ENCODER {k + 1}", x=x, y=430.1, r=16.3) for k, x in enumerate((126.8, 181.1, 235.3, 289.6))]

# Pads: PTH3 / PTH4, note 60 / 61 [F]; keycaps SPACE / DEL
_p1, _p2 = B(634.7, 380.1), B(678.3, 380.1)
PADS = [dict(id="pad1", n=0, label="PAD 1  (SPACE)", x=round(_p1[0], 2), y=round(_p1[1], 2), w=round(37.5 * BOTTOM_SX, 2), h=round(47.5 * BOTTOM_SY, 2)),
        dict(id="pad2", n=1, label="PAD 2  (DEL)", x=round(_p2[0], 2), y=round(_p2[1], 2), w=round(37.5 * BOTTOM_SX, 2), h=round(47.5 * BOTTOM_SY, 2))]

# --------------------------------------------------------------------------------------------------------------
# LEDs: (id, x, y, interior radius, drawing).  Rings were found by image analysis of the drawings.
LEDS = []


def led(id, x, y, r, bottom=False):
    if bottom:
        x, y = to_unified(x, y)
        r = r * (BOTTOM_SX + BOTTOM_SY) / 2
    LEDS.append(dict(id=id, name=LED_NAMES.get(id, hex(id)), x=round(x, 2), y=round(y, 2), r=round(r, 2)))


R_BIG, R_SMALL = 2.35, 1.5
led(0xA0, 86.9, 247.2, R_BIG)
led(0x68, 420.1, 250.6, R_BIG); led(0x69, 446.5, 250.6, R_BIG)
led(0x78, 488.6, 244.5, R_BIG)
led(0x79, 594.9, 248.8, R_BIG); led(0x88, 594.9, 257.6, R_BIG); led(0x89, 594.9, 266.4, R_BIG)
led(0x7B, 472.0, 330.7, R_SMALL); led(0x7C, 472.0, 338.0, R_SMALL)
for i, y in enumerate((353.8, 361.1, 368.4, 375.8, 383.1, 390.4)): led(0x6A + i, 417.4, y, R_SMALL)
for i, y in enumerate((371.9, 379.2, 386.6)): led(0x8D + i, 482.0, y, R_SMALL)
for i, y in enumerate((411.1, 420.0, 428.8)): led(0x7D + i, 467.4, y, R_SMALL)
for i, y in enumerate((405.6, 412.9, 420.2, 427.6, 434.9, 442.2)): led(0x9A + i, 663.1, y, R_SMALL)
for k, x in enumerate((117.2, 171.5, 225.8, 280.1)): led(0x90 + k, x, 456.9, R_BIG)
# lower panel (rings in bottom coordinates)
led(0x94, 225.2, 271.2, 2.12, True); led(0x95, 324.2, 271.2, 2.12, True)
led(0x83, 173.5, 314.2, 2.1, True); led(0x84, 197.2, 314.2, 2.1, True)
led(0x86, 335.6, 304.9, 2.1, True); led(0x85, 335.6, 314.2, 2.1, True)
led(0x80, 173.5, 356.8, 2.12, True)          # (moved with MUTE / SOLO, 2026-11-04)
for i, x in enumerate((246.9, 271.9, 297.0, 347.2, 372.4, 422.5, 447.6, 472.8)): led(0x70 + i, x, 342.2, 2.12, True)
led(0x20, 522.9, 342.2, 2.12, True); led(0x21, 548.0, 342.2, 2.12, True)
for i, x in enumerate((209.2, 234.2, 259.4, 284.5, 309.6, 334.6, 359.8, 384.9)): led(i, x, 384.6, 2.1, True)
for i, x in enumerate((410.0, 435.0, 460.1, 485.2, 510.4, 535.4, 560.5, 585.6)): led(0x10 + i, x, 384.6, 2.1, True)
for i, x in enumerate((507.8, 531.6, 555.4, 579.3)): led(0x22 + i, x, 244.8, 2.3, True)

# 7-segment BPM display: window of the drawing (bottom coordinates 409.4..478.1 x 271.1..297.5)
_w0 = B(409.4, 271.1)
_w1 = B(478.1, 297.5)
SEG_WINDOW = dict(x=round(_w0[0], 2), y=round(_w0[1], 2), w=round(_w1[0] - _w0[0], 2), h=round(_w1[1] - _w0[1], 2))

LCD = dict(x=113.2, y=325.6, w=190.1, h=55.2)                # the white window in the top drawing (path #310)
# The SmartMedia slot is not on the panel any more (2026-11-04): the menu's Card item inserts and ejects the card.
CARD = None
# The menu button: the drawn icon left of the MASTER EFFECT bar (top path45-7).
MENU = dict(x=78.44, y=227.2, w=7.97, h=8.52)

# Knob / pot helpers for the page ------------------------------------------------------------------------------


def pot_names(slot):
    """firmware parameter name of an analog slot for SEL 1/2 and AMP/FILTER/PITCH states"""
    if slot in SEL_NAMES: return {"sel": list(SEL_NAMES[slot])}
    if slot in EG_NAMES: return {"afp": [f"{p}{EG_NAMES[slot]}" for p in ("Aeg", "Feg", "Peg")]}
    if slot == 18: return {"afp": ["LFO AMod", "LFO FMod", "LFO PMod"]}
    return {"fixed": FIXED_NAMES.get(slot, "")}


def knob_json():
    out = []
    for id, label, cx, cy, slot, ptr, ang, kind in KNOBS:
        val = {"rec_vol": 0.5, "master_vol": 0.8}.get(id, default_value(kind, ang))
        k = dict(id=id, label=label, x=cx, y=cy, r=13.0, slot=slot, kind=kind, ptr=ptr, ang=ang, value=round(val, 3))
        if slot is not None: k["param"] = pot_names(slot)
        out.append(k)
    return out
