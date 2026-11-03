#!/usr/bin/env python3
"""Build the RS7000 front-panel page:  python3 ui/build_ui.py   ->  ui/dist/rs7000_panel.html (self-contained)
                                                                    ui/dist/controls.json   (the control table)"""
import json
import math
import re
import sys
from pathlib import Path

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE))
import artbox                   # noqa: E402
import compose as C            # noqa: E402
import controls as K           # noqa: E402

PAD = 0.6            # the drawn hit area (hover, focus, latch outline) is this much bigger than the key on every side
ZONE_CAP = 9.0       # a key's tap zone grows towards its neighbours by half the gap, at most this much on a side (below)


def f(v): return f"{v:.2f}".rstrip("0").rstrip(".")


# ---------------------------------------------------------------------------------------------------------------
# Colours (single place).  Faces: (colour up, colour down).  Black keys pressed = 25 % lighter (a quarter of the way to
# black only just lifted, #1C1C1C), white keys pressed = 25 % darker (#BFBFBF); gray keys and pads about 20 % darker
# (#63645F -> #4E4F4B).  (The pressed shading over the face, sat-face-down, darkens the top edge on top of this.)
# Knob pointers are white, REC VOLUME's is red (PTR_REC).
BODY = "#B0ACA3"
LCD_GREEN = "#B7BD0D"
RED, LIME, YELLOW = "#FF462A", "#83F600", "#FFDA00"
SEG_RED = "#EC0823"           # the 7-segment BPM digits (a different red from the LEDs)
SILK = "#242935"            # the printing on the panel (text and lines); the case outline stays black
LCD_BOX = "#242935"         # the box round the LCD
LCD_BARS = "#62686F"        # the 8 bars of horizontal lines above and below the LCD
FACE_BLACK = ("#000000", "#1C1C1C")
FACE_WHITE = ("#FFFFFF", "#BFBFBF")
PTR_REC = RED
FACE_GRAY = ("#63645F", "#4E4F4B")

# button ids (controls.py) per colour; anything not listed stays white (unspecified: F1-F4, SELECT, AMP/FILTER/PITCH,
# WAVE, PORTAMENTO TYPE, FILTER TYPE)
BLACK_BUTTONS = set(["sec_" + c for c in "abcdefghij"]) | {
    "keyboard", "arpeggio", "transpose", "mute", "track_select", "scene", "memory1", "memory2", "memory3", "memory4", "memory5",
    "mixer", "groove", "play_fx", "midi_delay", "voice_edit", "effect", "setup", "master", "save", "load", "job", "edit_enter",
    "effect_onoff", "loop_remix", "sample_edit"}
GRAY_BUTTONS = {f"track{n}" for n in (1, 2, 3, 4, 9, 10, 11, 12)} | {"pad1", "pad2"}

# LED id -> colour (default red)
LED_LIME = {0xA0, 0x68, 0x69, 0x88, 0x89, 0x83, 0x84, 0x95, 0x22, 0x23, 0x24, 0x25}
LED_YELLOW = ({0x7B, 0x7C}                                   # PLAY FX SELECT
              | set(range(0x6A, 0x70))                        # WAVE
              | {0x8D, 0x8E, 0x8F}                            # AMP / FILTER / PITCH
              | {0x7D, 0x7E, 0x7F}                            # PORTAMENTO TYPE
              | set(range(0x9A, 0xA0)))                       # FILTER TYPE
# paths of the drawing (compose.py ids, "t" = top drawing, "b" = bottom drawing)
LOGO = {f"path{n}" for n in range(121, 133)}                 # the Yamaha emblem (121-126) and the word YAMAHA (127-132): left out
CASE_OUTLINE = {("t", "path37"), ("t", "path39"), ("t", "path41"), ("t", "path42"),     # outer edge, inner border (+ the LCD box's
                ("b", "path57"), ("b", "path413"), ("b", "path414"),                    # outer edge), the step across the middle
                ("b", "path55")}                                                        # and the SmartMedia slot: stay black
# Full screen hides the case's outline lines (these paths): there the panel's surface runs to the screen's edges.
CASE_EDGE = {("t", "path37"), ("t", "path39-border"), ("b", "path413"), ("b", "path414")}
SIDE_EXT = 400.0           # how far the panel's surface runs on past the drawing on each side (full screen shows it)
LCD_BAR_PATHS = {f"path{n}" for n in range(133, 221)}         # 8 bars x 11 lines
LCD_BOX_D = "M 58.256,573.152 H 254.11 V 485.081 H 58.256 Z"  # the box's outer edge (the last part of top path39), drawing units
CAP_R = 11.0          # pot / selector cap radius in the drawing (stroked rings of 22.0 and 18.9)
LCD_SCALE = 1.33      # the whole LCD (backing + 240 x 64 canvas) is enlarged about its centre
# The toolbar (web/template.html #bar): the empty strip above the MASTER EFFECT / SAMPLING bars (they start at y 227.2),
# panel units x0, y0, x1, y1.  The buttons start at x0, the left edge of the MASTER EFFECT bar (top path45, x 78.46);
# the connection status ends at x1, left of the RS7007 badge's small print (x 619).
BAR = (78.46, 206.5, 614.0, 224.5)
# Full screen (body.full) folds the toolbar into a round button in the empty corner right of MASTER VOLUME: centre and
# radius, panel units.
HANDLE = (699.0, 230.05, 6.2)            # level with the middle of the RS7007 lettering (y 224.4 .. 235.7), right of it
# Full screen departs from the hardware layout in two places, so that it can leave out more of the panel's height: TRACK
# SELECT moves from under MUTE/SOLO to its left, in the empty margin (the key, its label and the lines round the label),
# and the RS7007 badge loses its small print (LOGO_SMALL_PRINT).  Both are
# drawn where the hardware has them and moved by CSS (body.full, full_css() below), so the normal view stays the
# hardware's; controls.json keeps the hardware positions.
TRACK_SELECT_AT = (83.0, 649.5)                                 # centre in full screen, panel units
TRACK_SELECT_ART = {"path142", "path143", "path348", "path349"}  # bottom drawing: label lines, key outline and face
TRACK_SELECT_LABEL = ("path187", (95, 682, 121, 696))           # its lettering is part of this path: the subpaths in this box
# The badge in full screen: the RS7007 lettering at its own size and place (in line with the MASTER EFFECT / SAMPLING
# bars), without the small print above it (MUSIC PRODUCTION STUDIO / Integrated Sampling Sequencer).
LOGO_SMALL_PRINT = ("t_rs7007_path260", "t_rs7007_path261")
LOGO_SHIFT = 1.5           # and a little to the right, away from the SAMPLING bar's end
_ts = next(b for b in K.BUTTONS if b["id"] == "track_select")
TS_DX, TS_DY = TRACK_SELECT_AT[0] - _ts["x"], TRACK_SELECT_AT[1] - _ts["y"]
LCD_PAD = 1.2         # the green backing and its 1 px outline extend this far (drawing units) beyond the pixel grid on the left and right


def led_color(i):
    return "lime" if i in LED_LIME else "yellow" if i in LED_YELLOW else "red"


def face_colors(id):
    return FACE_BLACK if id in BLACK_BUTTONS else FACE_GRAY if id in GRAY_BUTTONS else FACE_WHITE


def seg_polys(x, y, w, h, t):
    """Seven segments of one digit in a w x h box (segment thickness t); returns {name: points}.
    Each segment is a hexagon with 45-degree ends that point at the corner where it meets its neighbour (the centre lines
    of the segments meet there), and a gap g between neighbours, so no two segments overlap: an unlit segment never
    covers part of a lit one or its glow."""
    g = t * 0.18                                   # gap between neighbouring segments, along the segment
    h2 = t / 2
    xl, xr = x + h2, x + w - h2                    # centre lines of the vertical segments
    yt, ym, yb = y + h2, y + h / 2, y + h - h2     # centre lines of the horizontal segments
    def hor(yc):
        a, b = xl + g, xr - g                      # tips
        return [(a, yc), (a + h2, yc - h2), (b - h2, yc - h2), (b, yc), (b - h2, yc + h2), (a + h2, yc + h2)]
    def ver(xc, y0, y1):
        a, b = y0 + g, y1 - g
        return [(xc, a), (xc + h2, a + h2), (xc + h2, b - h2), (xc, b), (xc - h2, b - h2), (xc - h2, a + h2)]
    return {
        "A": hor(yt), "G": hor(ym), "D": hor(yb),
        "F": ver(xl, yt, ym), "B": ver(xr, yt, ym),
        "E": ver(xl, ym, yb), "C": ver(xr, ym, yb)}


def pointer_line(cx, cy, ang):
    """white indicator line from near the centre to the rim, drawn at angle `ang` (degrees, y up) - rotated about the centre by the page"""
    a = math.radians(ang)
    x1, y1 = cx + 3.6 * math.cos(a), cy - 3.6 * math.sin(a)
    x2, y2 = cx + 9.4 * math.cos(a), cy - 9.4 * math.sin(a)
    return f'<line x1="{f(x1)}" y1="{f(y1)}" x2="{f(x2)}" y2="{f(y2)}"/>'


def face_rects():
    """id -> (x0, y0, x1, y1, up, down) of every button and pad face (drawing coordinates)"""
    out = {}
    for b in K.BUTTONS:
        out[b["id"]] = (b["x"] - b["w"] / 2, b["y"] - b["h"] / 2, b["x"] + b["w"] / 2, b["y"] + b["h"] / 2) + face_colors(b["id"])
    for p_ in K.PADS:
        out[p_["id"]] = (p_["x"] - p_["w"] / 2, p_["y"] - p_["h"] / 2, p_["x"] + p_["w"] / 2, p_["y"] + p_["h"] / 2) + face_colors(p_["id"])
    return out


def recolor(src, pid, attrs):
    """Black printing -> SILK (the case outline and the card slot stay black); the LCD's bars -> LCD_BARS."""
    if (src, pid) in CASE_EDGE:                              # full screen draws the case's edge as a rim instead
        return 'class="case-line" ' + attrs
    if (src, pid) in CASE_OUTLINE:
        return attrs
    col = LCD_BARS if src == "t" and pid in LCD_BAR_PATHS else SILK
    return attrs.replace("fill:#000000", f"fill:{col}").replace("stroke:#000000", f"stroke:{col}")


def art_path(attrs, outer, faces):
    """One <path> of the drawing.  White-filled artwork lying inside a button / pad face (the bevels of the lower keys, the keys that sit
    in the black transport bar) would cover the coloured face, so it is tied to that face: it takes the face colour (data-faceart)."""
    if "fill:#ffffff" not in attrs:
        return f"<path {attrs}/>"
    x0, y0, x1, y1 = artbox.bbox(attrs, outer)
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    for id, (fx0, fy0, fx1, fy1, up, dn) in faces.items():
        if fx0 < cx < fx1 and fy0 < cy < fy1 and x1 - x0 <= fx1 - fx0 + 1 and y1 - y0 <= fy1 - fy0 + 1:
            attrs = attrs.replace("fill:#ffffff", f"--up:{up};--dn:{dn};fill:var(--up)", 1)
            return f'<path class="face-art" data-faceart="{id}" {attrs}/>'
    return f"<path {attrs}/>"


def tap_zones(lcd, full=False):
    """Each key's tap zone: the key grown on every side by half the gap to the nearest control in that direction (keys,
    knobs with their scales, the selector, encoders, pads, the LCD, the BPM display, the card slot), at most ZONE_CAP.
    The drawn keys are about 17 x 12 panel units, 26 apart: a touch only has to land in the key's share of that space.
    -> {id: (x, y, w, h)}"""
    buttons = [dict(b, x=TRACK_SELECT_AT[0], y=TRACK_SELECT_AT[1]) if full and b["id"] == "track_select" else b for b in K.BUTTONS]
    obst = [(b["x"] - b["w"] / 2, b["y"] - b["h"] / 2, b["x"] + b["w"] / 2, b["y"] + b["h"] / 2, b["id"]) for b in buttons]
    obst += [(k["x"] - k["r"] - 4, k["y"] - k["r"] - 4, k["x"] + k["r"] + 4, k["y"] + k["r"] + 4, k["id"]) for k in K.knob_json()]
    sel = K.SELECTOR
    obst.append((sel["x"] - 18, sel["y"] - 18, sel["x"] + 18, sel["y"] + 18, sel["id"]))
    obst += [(e["x"] - e["r"] - 2, e["y"] - e["r"] - 2, e["x"] + e["r"] + 2, e["y"] + e["r"] + 2, e["id"]) for e in K.ENCODERS]
    obst += [(p["x"] - p["w"] / 2, p["y"] - p["h"] / 2, p["x"] + p["w"] / 2, p["y"] + p["h"] / 2, p["id"]) for p in K.PADS]
    for nm, r, m in (("lcd", lcd, 6), ("seg", K.SEG_WINDOW, 0), ("card", K.CARD, 0)):
        obst.append((r["x"] - m, r["y"] - m, r["x"] + r["w"] + m, r["y"] + r["h"] + m, nm))
    zones = {}
    for b in buttons:
        x0, y0, x1, y1 = b["x"] - b["w"] / 2, b["y"] - b["h"] / 2, b["x"] + b["w"] / 2, b["y"] + b["h"] / 2
        el = er = et = eb = ZONE_CAP
        for a0, b0, a1, b1, oid in obst:
            if oid == b["id"]:
                continue
            if b0 < y1 + ZONE_CAP and b1 > y0 - ZONE_CAP:          # level with the key (give or take a zone): limits left / right
                if a1 <= x0: el = min(el, (x0 - a1) / 2)
                if a0 >= x1: er = min(er, (a0 - x1) / 2)
            if a0 < x1 + ZONE_CAP and a1 > x0 - ZONE_CAP:          # above or below it: limits up / down
                if b1 <= y0: et = min(et, (y0 - b1) / 2)
                if b0 >= y1: eb = min(eb, (b0 - y1) / 2)
        zones[b["id"]] = (round(x0 - el, 2), round(y0 - et, 2), round(x1 - x0 + el + er, 2), round(y1 - y0 + et + eb, 2))
    return zones


# ---------------------------------------------------------------------------------------------------------------
# Satin finish (the panel is a little less flat than the drawing): light from above, a faint brushed streak and fine
# grain in the panel, soft shadows under the knobs and keys, a glossy top light on the knobs, a domed key face, the
# raised top half's shadow across the step, the LCD set into the panel.  Everything is generated here (gradients,
# noise tiles from a fixed seed); no photographs.  The grain and brush are image tiles, not SVG noise filters, so a
# repaint (an LED, a key) costs nothing extra; the key shadows are small blurs of their own.
GRAIN_TILE, BRUSH_TILE = (40.0, 40.0), (160.0, 20.0)       # tile sizes, panel units
# The step across the middle (bottom path57, its lower line, panel units): left end, foot and top of the diagonal
STEP_EDGE = ((69.9, 486.4), (355.9, 486.4), (436.3, 450.3))
STEP_ART = "path57"        # the drawing's middle line (a double line with arrowhead ends): drawn as a groove instead
# The upper ridge: the raised strip of MASTER EFFECT / SAMPLING ends in a step across the panel (top path41 and the
# first subpaths of path42, a double line with arrowhead ends); drawn as a chamfer too.  path42 is otherwise the top
# drawing's copy of the middle step, so with the ridge it goes entirely.
RIDGE_ART = {"path41", "path42"}
RAIL_Y = (280.2, 283.5)
RAIL_TIP = 1.1             # how far a segment's pointed (chamfered) ends reach, panel units
RAIL_DROP = 1.2            # centred between the labels above (to y 278.2) and the section headers below (from 287.9)
RAIL_SEGMENTS = ((67.2, 116.4), (137.8, 170.2), (192.4, 224.1), (246.8, 278.4), (301.1, 699.4))
STEP_ROUND = 6.0           # the bends' radius, panel units
BPM_FRAME_ART = {"path258", "path260"}  # the BPM window's drawn frame: a chamfered opening instead (BPM_OUTER)
BPM_OUTER = (356.6, 503.4, 438.3, 534.2)
GROOVE_W = 4.0            # the middle groove's width, panel units (photos: about 3.6)
GROOVE_LEFT_TOP = 487.8    # its top edge on the left: photos put it ~5.8 units under the NUM box, ~10.5 over the transport
SURFACE = dict(light_top=0.14, light_bottom=0.12, brush=0.10, grain=0.09, vignette=0.16)


def png_data_uri(img):
    import base64, io
    b = io.BytesIO()
    img.save(b, "PNG", optimize=True)
    return "data:image/png;base64," + base64.b64encode(b.getvalue()).decode()


def png_data_uri_file(path):
    import base64
    return "data:image/png;base64," + base64.b64encode(Path(path).read_bytes()).decode()


def texture_tiles():
    """(grain, brush) as PNG data URIs: mid-grey noise, drawn over the panel at low opacity."""
    import random
    from PIL import Image
    rnd = random.Random(7000)
    g = Image.new("L", (128, 128))
    g.putdata([max(0, min(255, int(rnd.gauss(128, 46)))) for _ in range(128 * 128)])
    # brushed: each row a line of noise smoothed along x (a 31-pixel running mean that wraps, so the tile repeats)
    b = Image.new("L", (512, 64))
    rows = []
    for _ in range(64):
        base = rnd.gauss(128, 30)
        line = [base + rnd.gauss(0, 60) for _ in range(512)]
        rows.extend(max(0, min(255, int(sum(line[(i + d) % 512] for d in range(-15, 16)) / 31 * 1.0 + (rnd.gauss(0, 6))))) for i in range(512))
    b.putdata(rows)
    return png_data_uri(g), png_data_uri(b)


# The knobs are pictures: ui/knob_render.py renders the RS7000's rubber knob from above (lit from the upper left, its
# shadow on the panel) turned through one notch period in KNOB_FRAMES frames, into ui/src/knob_frames.png.  Each knob,
# the effect selector and each encoder shows one frame (panel.js picks the frame for its angle, so the notches turn while
# the light and the shadow stay); the pointer is drawn over it.  A frame is KNOB_MARGIN x the knob's diameter.
KNOB_STRIP = HERE / "src" / "knob_frames.png"
KNOB_FRAMES, KNOB_MARGIN = 16, 2.0
KNOB_BOX = 2 * KNOB_MARGIN * CAP_R           # one frame, panel units


def knob_bodies(tp):
    """{control id: [path ids]}: the rings of each knob, selector and encoder cap in the top drawing (both 18.9 / 22.0
    across), which turn with the knob; the printed scale round it does not."""
    ctrls = [(k["id"], k["x"], k["y"]) for k in K.knob_json()] + [(K.SELECTOR["id"], K.SELECTOR["x"], K.SELECTOR["y"])] \
            + [(e["id"], e["x"], e["y"]) for e in K.ENCODERS]
    out = {cid: [] for cid, _, _ in ctrls}
    for pid, a in tp:
        x0, y0, x1, y1 = artbox.bbox(a, (1, 0, 0, 1, 0, 0))
        if not 18 <= x1 - x0 <= 23:
            continue
        for cid, cx, cy in ctrls:
            if x0 >= cx - 12 and x1 <= cx + 12 and y0 >= cy - 12 and y1 <= cy + 12:
                out[cid].append(pid)
    return out


def rounded_step(x0, ly, dx0, dx1, ry, x1, r, dy=0.0):
    """The step's line (flat at ly from x0 to dx0, up the diagonal to dx1 at ry, flat to x1), offset dy, with its two
    bends rounded (radius r) as on a moulded part."""
    import math as m
    L = m.hypot(dx1 - dx0, ry - ly); ux, uy = (dx1 - dx0) / L, (ry - ly) / L
    ang = m.acos(max(-1, min(1, ux)))                       # the bend angle
    t = r * m.tan(ang / 2)                                   # how far each curve starts before the corner
    return (f"M{f(x0)} {f(ly + dy)}H{f(dx0 - t)}Q{f(dx0)} {f(ly + dy)} {f(dx0 + ux * t)} {f(ly + uy * t + dy)}"
            f"L{f(dx1 - ux * t)} {f(ry - uy * t + dy)}Q{f(dx1)} {f(ry + dy)} {f(dx1 + t)} {f(ry + dy)}H{f(x1)}")


def path_d(attrs): return re.search(r'\bd="([^"]+)"', attrs).group(1)
def with_d(attrs, d): return re.sub(r'\bd="[^"]+"', lambda m: f'd="{d}"', attrs)


def build_svg():
    tp, bp = C.raw_paths()
    ptr_idx = {k[5] for k in K.KNOBS} | {K.SELECTOR["ptr"]}
    skip = {tp[i][0] for i in ptr_idx}
    vx, vy, vw, vh = C.VIEW
    o = []
    o.append(f'<svg id="panel" xmlns="http://www.w3.org/2000/svg" viewBox="{vx} {vy} {vw} {vh}" role="group" aria-label="RS7000 front panel">')
    o.append("<defs>")
    o.extend(C.clip_defs())
    o.append('<clipPath id="botvis"><rect x="0" y="487" width="900" height="400"/><rect x="437" y="456.5" width="300" height="40"/></clipPath>')
    for nm, col in (("red", RED), ("lime", LIME), ("yellow", YELLOW)):
        o.append(f'<radialGradient id="glow-{nm}"><stop offset="0" stop-color="{col}" stop-opacity=".75"/><stop offset=".45" stop-color="{col}" stop-opacity=".28"/>'
                 f'<stop offset="1" stop-color="{col}" stop-opacity="0"/></radialGradient>')
    grain, brush = texture_tiles()
    gw, gh = GRAIN_TILE; bw_, bh_ = BRUSH_TILE
    o.append(f'<pattern id="sat-grain" patternUnits="userSpaceOnUse" width="{f(gw)}" height="{f(gh)}"><image href="{grain}" width="{f(gw)}" height="{f(gh)}" preserveAspectRatio="none"/></pattern>'
             f'<pattern id="sat-brush" patternUnits="userSpaceOnUse" width="{f(bw_)}" height="{f(bh_)}"><image href="{brush}" width="{f(bw_)}" height="{f(bh_)}" preserveAspectRatio="none"/></pattern>')
    o.append(f'<linearGradient id="sat-light" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#fff" stop-opacity="{SURFACE["light_top"]}"/>'
             f'<stop offset=".45" stop-color="#fff" stop-opacity="0"/><stop offset="1" stop-color="#000" stop-opacity="{SURFACE["light_bottom"]}"/></linearGradient>'
             f'<radialGradient id="sat-vig" cx=".5" cy=".42" r=".75"><stop offset=".6" stop-color="#000" stop-opacity="0"/>'
             f'<stop offset="1" stop-color="#000" stop-opacity="{SURFACE["vignette"]}"/></radialGradient>')
    # the knob pictures (KNOB_STRIP): one strip, shown a frame at a time by each knob's <use>
    o.append(f'<image id="knob-strip" href="{png_data_uri_file(KNOB_STRIP)}" width="{f(KNOB_BOX * KNOB_FRAMES)}" height="{f(KNOB_BOX)}" preserveAspectRatio="none"/>')
    # keys: a short soft shadow; a domed face (lit top edge, shaded bottom); pressed: the top edge in shade instead
    o.append('<linearGradient id="sat-face" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#fff" stop-opacity=".32"/>'
             '<stop offset=".18" stop-color="#fff" stop-opacity=".06"/><stop offset=".75" stop-color="#000" stop-opacity="0"/>'
             '<stop offset="1" stop-color="#000" stop-opacity=".22"/></linearGradient>'
             '<linearGradient id="sat-face-dark" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#fff" stop-opacity=".22"/>'
             '<stop offset=".22" stop-color="#fff" stop-opacity=".05"/><stop offset="1" stop-color="#fff" stop-opacity="0"/></linearGradient>'
             '<linearGradient id="sat-face-down" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#000" stop-opacity=".28"/>'
             '<stop offset=".25" stop-color="#000" stop-opacity=".06"/><stop offset="1" stop-color="#000" stop-opacity="0"/></linearGradient>'
             '<linearGradient id="sat-face-down-dark" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#000" stop-opacity=".16"/>'
             '<stop offset=".25" stop-color="#000" stop-opacity=".03"/><stop offset="1" stop-color="#000" stop-opacity="0"/></linearGradient>')
    # the grooves run on past the case for full screen (SIDE_EXT); elsewhere they stop at its inner border
    o.append(f'<clipPath id="case-clip"><rect x="64.6" y="{vy}" width="{f(702.0 - 64.6)}" height="{vh}"/></clipPath>')
    o.append("</defs>")
    # the panel's surface runs on past the drawing at the sides: full screen lets the SVG overflow to the screen's edges
    o.append(f'<rect class="body" x="{vx - SIDE_EXT}" y="{vy}" width="{vw + 2 * SIDE_EXT}" height="{vh}"/>')
    view = f'x="{vx - SIDE_EXT}" y="{vy}" width="{vw + 2 * SIDE_EXT}" height="{vh}"'
    o.append(f'<g id="surface" pointer-events="none"><rect {view} fill="url(#sat-light)"/><rect {view} fill="url(#sat-brush)" opacity="{SURFACE["brush"]}"/>'
             f'<rect {view} fill="url(#sat-grain)" opacity="{SURFACE["grain"]}"/><rect {view} fill="url(#sat-vig)"/></g>')
    # the box round the LCD, filled (its outline and bars are drawn over it with the artwork)
    lcd_attrs = re.sub(r'\bd="[^"]*"', f'd="{LCD_BOX_D}"', dict(tp)["path44"])
    bx0, by0, bx1, by1 = artbox.bbox(lcd_attrs, (1, 0, 0, 1, 0, 0))
    o.append(f'<rect class="lcd-box" x="{f(bx0)}" y="{f(by0)}" width="{f(bx1 - bx0)}" height="{f(by1 - by0)}" style="fill:{LCD_BOX}"/>')
    # colour faces under the line art: buttons, pads, black pot caps and encoder bodies (the art's outlines are hollow)
    # key and pad shadows: stacked translucent rounded rectangles, a little larger each (no blur filter: the native
    # window's renderer has none); data-press: they take .down / .held
    o.append('<g id="key-shadows" pointer-events="none">')
    for b in list(K.BUTTONS) + list(K.PADS):
        mv = " ts-move" if b["id"] == "track_select" else ""
        rx = 3 if b["id"].startswith("pad") else 1.2
        x, y, w, h = b["x"] - b["w"] / 2, b["y"] - b["h"] / 2, b["w"], b["h"]
        o.append(f'<g class="kshadow{mv}" data-press="{b["id"]}">' + "".join(
            f'<rect x="{f(x - g)}" y="{f(y - g)}" width="{f(w + 2 * g)}" height="{f(h + 2 * g)}" rx="{f(rx + g)}" opacity="{a}"/>'
            for g, a in ((.9, .05), (.45, .09), (0, .15))) + "</g>")
    o.append("</g>")
    o.append('<g id="faces">')
    for b in K.BUTTONS:
        up, dn = face_colors(b["id"])
        mv = " ts-move" if b["id"] == "track_select" else ""
        o.append(f'<rect class="face{mv}" data-face="{b["id"]}" style="--up:{up};--dn:{dn}" x="{f(b["x"] - b["w"] / 2)}" y="{f(b["y"] - b["h"] / 2)}" '
                 f'width="{f(b["w"])}" height="{f(b["h"])}" rx="1.2"/>')
    for p_ in K.PADS:
        up, dn = face_colors(p_["id"])
        o.append(f'<rect class="face pad-face" data-face="{p_["id"]}" style="--up:{up};--dn:{dn}" x="{f(p_["x"] - p_["w"] / 2)}" y="{f(p_["y"] - p_["h"] / 2)}" '
                 f'width="{f(p_["w"])}" height="{f(p_["h"])}" rx="3"/>')
    o.append("</g>")
    faces = face_rects()
    ident = (1, 0, 0, 1, 0, 0)
    badge = [(pid, a) for pid, a in tp if pid.startswith("rs7007")]
    bodies = knob_bodies(tp)
    in_body = {pid for ids in bodies.values() for pid in ids}
    tpd = dict(tp)
    # the drawn ridge and the top drawing's copy of the step go: chamfers replace them (step-edge, ridge-edge)
    tp = [(pid, a) for pid, a in tp if pid not in RIDGE_ART]
    # top path39 is the case's inner border and the LCD box's outer edge: split, so full screen can hide the border only
    split = []
    for pid, a in tp:
        if pid != "path39":
            split.append((pid, a)); continue
        subs = artbox.split_subpaths(path_d(a))
        lcd = [sd for sd in subs if artbox.bbox(with_d(a, sd), ident)[0] > 70]
        split += [(pid, with_d(a, " ".join(lcd))), ("path39-border", with_d(a, " ".join(sd for sd in subs if sd not in lcd)))]
    tp = split
    o.append('<g id="art-top">' + "".join(art_path(recolor("t", pid, a), ident, faces) for pid, a in tp
                                          if pid not in skip and pid not in LOGO and pid not in in_body and not pid.startswith("rs7007")) + "</g>")
    # knobs, the effect selector and the encoder tops: a picture each (KNOB_STRIP), in place of the drawing's two rings;
    # panel.js shows the frame for the knob's angle (#kb-<id>).  The black cap under it (a little inside the picture's
    # edge, so no dark fringe shows) is the knob's footprint.
    centres = [(k["id"], k["x"], k["y"], "") for k in K.knob_json()] + [(K.SELECTOR["id"], K.SELECTOR["x"], K.SELECTOR["y"], "")] \
              + [(e["id"], e["x"], e["y"], " enc-body") for e in K.ENCODERS]
    hb = KNOB_BOX / 2
    o.append('<g id="knobs" pointer-events="none">' + "".join(
        f'<circle class="cap{cls}" cx="{x}" cy="{y}" r="{f(CAP_R - .6)}"/>'
        f'<svg class="kbody" id="kb-{cid}" x="{f(x - hb)}" y="{f(y - hb)}" width="{f(KNOB_BOX)}" height="{f(KNOB_BOX)}" '
        f'viewBox="0 0 {f(KNOB_BOX)} {f(KNOB_BOX)}"><use href="#knob-strip"/></svg>' for cid, x, y, cls in centres) + "</g>")
    # the badge (full screen hides its small print: full_css)
    o.append('<g id="badge">' + "".join(f"<path {recolor('t', pid, a)}/>" for pid, a in badge) + "</g>")
    # the bottom drawing; TRACK SELECT's artwork in a group of its own, which full screen moves with the key (full_css)
    bm = (C.BOTTOM_SX, 0, 0, C.BOTTOM_SY, C.BOTTOM_TX, C.BOTTOM_TY)
    mm = bm
    stay, moved = [], []
    for pid, a in bp:
        if pid == STEP_ART or pid in BPM_FRAME_ART:           # drawn as moulded shapes instead (below)
            continue
        a = recolor("b", pid, a)
        if pid in TRACK_SELECT_ART:
            moved.append(art_path(a, mm, faces))
        elif pid == TRACK_SELECT_LABEL[0]:
            bx0, by0, bx1, by1 = TRACK_SELECT_LABEL[1]
            inside, outside = [], []
            for sd in artbox.split_subpaths(path_d(a)):
                x0, y0, x1, y1 = artbox.bbox(with_d(a, sd), bm)
                (inside if x0 > bx0 and y0 > by0 and x1 < bx1 and y1 < by1 else outside).append(sd)
            stay.append(f"<path {with_d(a, ' '.join(outside))}/>")
            label = with_d(a, " ".join(inside)).replace(f'id="b_{pid}"', f'id="b_{pid}_ts"')
            moved.append(f"<path {label}/>")
        else:
            stay.append(art_path(a, bm, faces))
    mat = lambda m: f'<g transform="matrix({m[0]},0,0,{m[3]},{m[4]},{m[5]})">'
    # the middle line's course: bottom path57, a line at y 486.4 on the left, up the diagonal, 450.3 on the right
    (lx, ly), (dx0, _), (dx1, ry) = STEP_EDGE[0], STEP_EDGE[1], STEP_EDGE[2]
    o.append('<g id="art-bottom" clip-path="url(#botvis)">' + mat(bm) + "".join(stay) + "</g>"
             + '<g class="ts-move">' + mat(mm) + "".join(moved) + "</g></g></g>")
    # The line across the middle is a V-groove moulded into the panel (as photos of the unit show), not a step: its upper
    # wall in shade, its lower wall catching the light, a crisp dark line along each edge.  Bends rounded.
    gw = GROOVE_W
    gy = GROOVE_LEFT_TOP - ly                                 # where photos put it on the left (below the NUM box)
    def edge(dy, left=gy):
        return rounded_step(vx - SIDE_EXT, ly + left, dx0, dx1, ry, vx + vw + SIDE_EXT, STEP_ROUND, dy)
    o.append(f'<g id="step-edge" pointer-events="none" fill="none" stroke-linecap="round" stroke-linejoin="round">'
             # (photos: a broad dark upper wall sloping away from the light, a thin bright lip along the bottom)
             f'<path d="{edge(gw * .2)}" stroke="#000" stroke-opacity=".12" stroke-width="{f(gw * .4)}"/>'
             f'<path d="{edge(gw * .4)}" stroke="#000" stroke-opacity=".14" stroke-width="{f(gw * .8)}"/>'
             f'<path d="{edge(gw * .84)}" stroke="#fff" stroke-opacity=".55" stroke-width="{f(gw * .32)}"/>'
             f'<path d="{edge(0)}" stroke="#000" stroke-opacity=".35" stroke-width=".3"/></g>')
    # the line under MASTER EFFECT / SAMPLING: a V-groove too, in segments broken by the columns of lines under the four
    # MASTER EFFECT knobs; each segment after the first starts in a point, as moulded (the drawing's arrowheads)
    y0, y1 = RAIL_Y
    y0 += RAIL_DROP; y1 += RAIL_DROP
    mid = (y0 + y1) / 2
    # each segment ends in a chamfered point at both ends (the outermost ends run on to the screen's edge instead)
    segs = [(vx - SIDE_EXT, RAIL_SEGMENTS[0][1], False, True)] + [(a, b, True, True) for a, b in RAIL_SEGMENTS[1:-1]] \
        + [(RAIL_SEGMENTS[-1][0], vx + vw + SIDE_EXT, True, False)]
    out = []
    for a, b, lt, rt in segs:
        la, rb = a - (RAIL_TIP if lt else 0), b + (RAIL_TIP if rt else 0)       # the tips
        top = f"M{f(la)} {f(mid)}L{f(a)} {f(y0)}H{f(b)}L{f(rb)} {f(mid)}"
        bot = f"M{f(la)} {f(mid)}L{f(a)} {f(y1)}H{f(b)}L{f(rb)} {f(mid)}"
        out.append(f'<path d="{top}L{f(b)} {f(y1)}H{f(a)}Z" fill="url(#rail-groove)"/>'
                   f'<path d="{top}" fill="none" stroke="#000" stroke-opacity=".5" stroke-width=".3"/>'
                   f'<path d="{bot}" fill="none" stroke="#fff" stroke-opacity=".55" stroke-width=".3"/>')
    o.append(f'<linearGradient id="rail-groove" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#000" stop-opacity=".34"/>'
             f'<stop offset=".68" stop-color="#000" stop-opacity=".16"/><stop offset=".74" stop-color="#fff" stop-opacity=".45"/>'
             f'<stop offset="1" stop-color="#fff" stop-opacity=".6"/></linearGradient>'
             '<g id="rail" pointer-events="none" stroke-linejoin="round">' + "".join(out) + "</g>")
    # key faces: the domed light over the face and its art (data-press: pressed keys swap it for a shaded top)
    o.append('<g id="key-gloss" pointer-events="none">')
    for b in list(K.BUTTONS) + list(K.PADS):
        mv = " ts-move" if b["id"] == "track_select" else ""
        dark = face_colors(b["id"]) != FACE_WHITE
        rx = 3 if b["id"].startswith("pad") else 1.2
        o.append(f'<rect class="kgloss{" dark" if dark else ""}{mv}" data-press="{b["id"]}" x="{f(b["x"] - b["w"] / 2)}" y="{f(b["y"] - b["h"] / 2)}" '
                 f'width="{f(b["w"])}" height="{f(b["h"])}" rx="{rx}"/>')
    o.append("</g>")

    # LCD window backing and the BPM display glass
    L = lcd_rect()
    o.append(f'<rect class="lcd-back" x="{round(L["x"] - LCD_PAD, 2)}" y="{L["y"]}" width="{round(L["w"] + 2 * LCD_PAD, 2)}" height="{L["h"]}"/>')
    S = K.SEG_WINDOW
    # the BPM window sits in a chamfered opening (as on the unit): the four walls slope in from the panel to the glass, the
    # top and left in shade, the bottom and right catching the light
    ox0, oy0, ox1, oy1 = BPM_OUTER
    ix0, iy0, ix1, iy1 = S["x"], S["y"], S["x"] + S["w"], S["y"] + S["h"]
    walls = ((f"M{ox0} {oy0}L{ox1} {oy0}L{f(ix1)} {f(iy0)}L{f(ix0)} {f(iy0)}Z", "#000", .30),     # top
             (f"M{ox0} {oy0}L{f(ix0)} {f(iy0)}L{f(ix0)} {f(iy1)}L{ox0} {oy1}Z", "#000", .20),     # left
             (f"M{ox1} {oy0}L{ox1} {oy1}L{f(ix1)} {f(iy1)}L{f(ix1)} {f(iy0)}Z", "#fff", .22),     # right
             (f"M{ox0} {oy1}L{f(ix0)} {f(iy1)}L{f(ix1)} {f(iy1)}L{ox1} {oy1}Z", "#fff", .40))     # bottom
    o.append('<g id="bpm-bezel" pointer-events="none">' + "".join(f'<path d="{d}" fill="{c}" fill-opacity="{a}"/>' for d, c, a in walls)
             + f'<rect x="{ox0}" y="{oy0}" width="{f(ox1 - ox0)}" height="{f(oy1 - oy0)}" fill="none" stroke="#000" stroke-opacity=".25" stroke-width=".25"/></g>')
    o.append(f'<rect class="seg-back" x="{f(S["x"])}" y="{f(S["y"])}" width="{f(S["w"])}" height="{f(S["h"])}" rx="1"/>')
    # four digits, slanted like the drawing; DP at the bottom right of each cell
    cw = (S["w"] - 5.0) / 4
    dw, dh, t = cw * 0.70, S["h"] - 7.0, 2.0
    o.append('<g id="seg">')
    for d in range(4):
        x0 = S["x"] + 3.0 + d * cw
        y0 = S["y"] + 3.5
        o.append(f'<g class="digit" transform="translate({f(x0 + dw / 2)} {f(y0 + dh)}) skewX(-7) translate({f(-(x0 + dw / 2))} {f(-(y0 + dh))})">')
        g = 3 - d                      # LED group 3 (0x30..) is the RIGHTMOST digit, group 6 the leftmost (owner's unit)
        for name, pts in seg_polys(x0, y0, dw, dh, t).items():
            led_id = 0x30 + 0x10 * g + "ABCDEFG".index(name)
            o.append(f'<polygon class="seg" data-led="{led_id}" points="{" ".join(f"{f(a)},{f(b)}" for a, b in pts)}"/>')
        o.append(f'<circle class="seg" data-led="{0x30 + 0x10 * g + 7}" cx="{f(x0 + dw + 1.9)}" cy="{f(y0 + dh - 0.5)}" r="1.05"/>')
        o.append("</g>")
    o.append("</g>")

    # LED lamps: glow + lit disc over the printed ring's interior
    o.append('<g id="leds">')
    for l in K.LEDS:
        o.append(f'<g class="led c-{led_color(l["id"])}" id="led-{l["id"]}" data-led="{l["id"]}"><circle class="glow" cx="{l["x"]}" cy="{l["y"]}" r="{f(l["r"] * 3.2)}"/>'
                 f'<circle class="lamp" cx="{l["x"]}" cy="{l["y"]}" r="{f(l["r"] + 0.05)}"/></g>')
    o.append("</g>")

    # knob pointers: the drawing's own pointer paths, rotated about the knob centre
    o.append('<g id="pointers">')
    for id, label, cx, cy, slot, pi, ang, kind in K.KNOBS:
        o.append(f'<g class="ptr" id="ptr-{id}" data-cx="{cx}" data-cy="{cy}" data-ang="{ang}">{pointer_line(cx, cy, ang)}</g>')
    sel = K.SELECTOR
    o.append(f'<g class="ptr" id="ptr-{sel["id"]}" data-cx="{sel["x"]}" data-cy="{sel["y"]}" data-ang="-167">{pointer_line(sel["x"], sel["y"], -167)}</g>')
    o.append("</g>")
    # encoder marks
    o.append('<g id="encmarks">')
    for e in K.ENCODERS:
        o.append(f'<g class="encmark" id="encm-{e["k"]}" data-cx="{e["x"]}" data-cy="{e["y"]}"><line x1="{e["x"]}" y1="{f(e["y"] - 12.2)}" x2="{e["x"]}" y2="{f(e["y"] - 15.4)}"/>'
                 f'<circle cx="{e["x"]}" cy="{f(e["y"] - 13.8)}" r=".55"/></g>')
    o.append("</g>")
    # SmartMedia card in the slot
    c = K.CARD
    card_h = (c["h"] + 7) * 2 / 3                       # a third shorter than before, taken off the top: the bottom edge stays where it was
    card_y = c["y"] - 1.5 + (c["h"] + 7) - card_h
    o.append(f'<g id="card" class="card"><rect x="{f(c["x"] + 6)}" y="{f(card_y)}" width="{f(c["w"] - 12)}" height="{f(card_h)}" rx="1"/>'
             f'<text x="{f(c["x"] + c["w"] / 2)}" y="{f(card_y + card_h / 2 + 0.9)}" text-anchor="middle">SmartMedia</text></g>')

    # in full screen the card slot is gone (the toolbar's Card button takes its place): its print and slot are covered
    sc = f'x="{f(c["x"] - 8)}" y="{f(c["y"] - 10)}" width="{f(c["w"] + 16)}" height="{f(vy + vh - c["y"] + 10)}"'
    o.append(f'<clipPath id="slot-clip"><rect {sc}/></clipPath><g class="slot-cover" clip-path="url(#slot-clip)"><rect {sc}/><use href="#surface"/></g>')
    # tap zones: under the hit areas (which draw hover, focus and latching), so a touch between keys still finds one
    # (one set for the hardware layout, one for full screen's)
    for gid, full in (("zones", False), ("zones-full", True)):
        zones = tap_zones(lcd_rect(), full)
        o.append(f'<g id="{gid}">')
        for b in K.BUTTONS:
            x, y, w, h = zones[b["id"]]
            o.append(f'<rect class="zone" data-kind="btn" data-id="{b["id"]}" data-code="{b["code"]}" x="{f(x)}" y="{f(y)}" width="{f(w)}" height="{f(h)}"/>')
        o.append("</g>")
    # hit areas
    o.append('<g id="hit">')
    for b in K.BUTTONS:
        w, h = b["w"] + 2 * PAD, b["h"] + 2 * PAD
        mv = " ts-move" if b["id"] == "track_select" else ""
        o.append(f'<rect class="hit btn{mv}" data-kind="btn" data-id="{b["id"]}" data-code="{b["code"]}" x="{f(b["x"] - w / 2)}" y="{f(b["y"] - h / 2)}" '
                 f'width="{f(w)}" height="{f(h)}" rx="1.4"><title>{b["label"]}  [code 0x{b["code"]:02X}]</title></rect>')
    for k in K.knob_json():
        o.append(f'<circle class="hit knob" data-kind="knob" data-id="{k["id"]}" tabindex="0" cx="{k["x"]}" cy="{k["y"]}" r="{k["r"]}"><title>{k["label"]}</title></circle>')
    o.append(f'<circle class="hit knob" data-kind="sel" data-id="{sel["id"]}" tabindex="0" cx="{sel["x"]}" cy="{sel["y"]}" r="14.2"><title>{sel["label"]}</title></circle>')
    for e in K.ENCODERS:
        o.append(f'<circle class="hit enc" data-kind="enc" data-id="{e["id"]}" data-k="{e["k"]}" tabindex="0" cx="{e["x"]}" cy="{e["y"]}" r="{e["r"] + .6}"><title>{e["label"]}</title></circle>')
    for p in K.PADS:
        o.append(f'<rect class="hit pad" data-kind="pad" data-id="{p["id"]}" data-n="{p["n"]}" x="{f(p["x"] - p["w"] / 2)}" y="{f(p["y"] - p["h"] / 2)}" '
                 f'width="{f(p["w"])}" height="{f(p["h"])}" rx="2"><title>{p["label"]}</title></rect>')
    o.append(f'<rect class="hit card-hit" data-kind="card" data-id="card" x="{f(c["x"] - 6)}" y="{f(c["y"] - 12)}" width="{f(c["w"] + 12)}" height="{f(c["h"] + 22)}" rx="2">'
             f'<title>SmartMedia slot (click to insert / eject)</title></rect>')
    o.append("</g></svg>")
    return "\n".join(o)


def lcd_rect():
    """the LCD window of the drawing, enlarged by LCD_SCALE about its centre"""
    L = K.LCD
    w, h = L["w"] * LCD_SCALE, L["h"] * LCD_SCALE
    return dict(x=round(L["x"] + L["w"] / 2 - w / 2, 2), y=round(L["y"] + L["h"] / 2 - h / 2, 2), w=round(w, 2), h=round(h, 2))


def panel_json():
    L = lcd_rect()
    vx, vy, vw, vh = C.VIEW
    fit_h = L["w"] * 64 / 240
    cv = dict(x=L["x"], y=L["y"] + (L["h"] - fit_h) / 2, w=L["w"], h=fit_h)
    return dict(
        view=[vx, vy, vw, vh],
        buttons=K.BUTTONS, knobs=K.knob_json(), selector=K.SELECTOR, encoders=K.ENCODERS, pads=K.PADS, leds=K.LEDS,
        lcd=L, lcd_canvas=cv, card=K.CARD, seg=K.SEG_WINDOW, bar=list(BAR), handle=list(HANDLE), zones=tap_zones(L), zones_full=tap_zones(L, True),
        track_select_full=list(TRACK_SELECT_AT),
        sw_names=K.SW_NAMES, led_names={str(k): v for k, v in K.LED_NAMES.items()},
        pot_min_deg=K.POT_MIN_DEG, pot_max_deg=K.POT_MAX_DEG,
        track_chars=K.TRACK_CHARS)


def full_css():
    """Full screen's two layout changes: TRACK SELECT beside MUTE/SOLO, the badge without its small print; and
    its tap zones."""
    t = lambda dx, dy: f"transform: translate({f(TS_DX + dx)}px, {f(TS_DY + dy)}px);"
    return (f"body.full #panel .ts-move {{ {t(0, 0)} }}\n"
            f"body.full #panel .kshadow.ts-move {{ {t(.5, 1.4)} }}  body.full #panel .kshadow.ts-move.down, body.full #panel .kshadow.ts-move.held {{ {t(.2, .5)} }}\n"
            f"body.full #panel .face.ts-move.down, body.full #panel .face.ts-move.held, body.full #panel .kgloss.ts-move.down, "
            f"body.full #panel .kgloss.ts-move.held {{ {t(0, .35)} }}\n"
            f"body.full #panel #badge {{ transform: translate({f(LOGO_SHIFT)}px, 0); }}\n"
            + "".join(f"body.full #panel #{i} {{ display: none; }}\n" for i in LOGO_SMALL_PRINT) +
            "#panel #zones-full, body.full #panel #zones { display: none; }  body.full #panel #zones-full { display: inline; }")


def css_colors():
    return (f"#panel #ptr-rec_vol line {{ stroke: {PTR_REC}; }}\n"
            f":root {{ --panel: {BODY}; --red: {RED}; --lime: {LIME}; --yellow: {YELLOW}; --seg: {SEG_RED}; --lcd: {LCD_GREEN}; }}\n"
            + full_css())


def main():
    web = HERE / "web"
    out = HERE / "dist"
    out.mkdir(exist_ok=True)
    data = panel_json()
    (out / "controls.json").write_text(json.dumps(data, indent=1))
    svg = build_svg()
    vx, vy, vw, vh = C.VIEW
    cv = data["lcd_canvas"]
    pct = lambda v, o, t: f"{(v - o) / t * 100:.4f}%"
    lcd_style = f'left:{pct(cv["x"], vx, vw)};top:{pct(cv["y"], vy, vh)};width:{cv["w"] / vw * 100:.4f}%;height:{cv["h"] / vh * 100:.4f}%'
    bx0, by0, bx1, by1 = BAR
    bar_style = f'left:{pct(bx0, vx, vw)};top:{pct(by0, vy, vh)};width:{(bx1 - bx0) / vw * 100:.4f}%;height:{(by1 - by0) / vh * 100:.4f}%'
    hx, hy, hr = HANDLE
    handle_style = f'left:{pct(hx - hr, vx, vw)};top:{pct(hy - hr, vy, vh)};width:{2 * hr / vw * 100:.4f}%;height:{2 * hr / vh * 100:.4f}%'
    html = (web / "template.html").read_text()
    html = (html.replace("/*CSS*/", (web / "panel.css").read_text())
                .replace("<!--SVG-->", svg)
                .replace("/*JS*/", (web / "panel.js").read_text())
                .replace("/*PROLL*/", (web / "pianoroll.js").read_text())
                .replace("/*PANEL*/", "window.PANEL = " + json.dumps(data, separators=(",", ":")) + ";")
                .replace("/*COLORS*/", css_colors())
                .replace("{{ASPECT}}", f"{vw} / {vh}")
                .replace("{{LCDSTYLE}}", lcd_style)
                .replace("{{BARSTYLE}}", bar_style)
                .replace("{{HANDLESTYLE}}", handle_style))
    (out / "rs7000_panel.html").write_text(html)
    print(f"wrote {out / 'rs7000_panel.html'} ({len(html) / 1024:.0f} KB), controls.json; {len(K.BUTTONS)} buttons, {len(K.KNOBS)} knobs, "
          f"{len(K.LEDS)} LEDs, {len(K.ENCODERS)} encoders, {len(K.PADS)} pads")


if __name__ == "__main__":
    main()
