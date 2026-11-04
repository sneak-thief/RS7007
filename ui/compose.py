"""Stack the two panel drawings (top.svg + bottom.svg from the owner's Inkscape files) into one panel in the top
drawing's coordinate system.  The bottom drawing is a separate export of the same unit at a slightly different scale,
so it is mapped with a measured affine transform (see BOTTOM_*)."""
import re
from pathlib import Path

SRC = Path(__file__).parent / "src"

# Frame of the whole unit (unified panel units): x 60.49..705.99, y 200.65..700.62.  The bottom edge moved up from
# 739.67 when the owner's drawings were redrawn (2026-11-02): the SmartMedia slot now sits right under the CARD label
# and the strip below the track row is gone.
VIEW = (58.0, 211.15, 652.0, 481.95)        # x, y, w, h of the composite viewBox (a little margin round the frame)
# (2026-11-04: the frame is y 213.31..691.22; the strip above MASTER EFFECT that held the toolbar and the card slot's
# strip at the bottom are gone, the toolbar is the menu behind the icon left of MASTER EFFECT.)

# Bottom drawing -> top drawing coordinates.  x scale from the frame width, y scale and offset from the F-button row
# (top 468.1, bottom 238.7) and the bottom frame edge as it was before 2026-11-02 (top 739.67, bottom 483.0; the
# artwork above it did not move).
BOTTOM_SX = (705.99 - 60.49) / (723.13 - 138.70)
BOTTOM_SY = (739.67 - 468.1) / (483.0 - 238.7)
BOTTOM_TX = 60.49 - BOTTOM_SX * 138.70
BOTTOM_TY = 468.1 - BOTTOM_SY * 238.7


def to_unified(x, y):
    """bottom drawing page coordinates -> unified panel coordinates"""
    return BOTTOM_SX * x + BOTTOM_TX, BOTTOM_SY * y + BOTTOM_TY


def _paths(svg_text, prefix):
    """Every <path> of the drawing as a string, ids prefixed, Inkscape attributes dropped, clip refs prefixed."""
    out = []
    svg_text = re.sub(r"<defs\b.*?</defs>", "", svg_text, flags=re.S)     # the clip-path outlines are not artwork
    for m in re.finditer(r"<path\b(.*?)/>", svg_text, re.S):
        a = m.group(1)
        pid = re.search(r'\bid="([^"]+)"', a).group(1)
        d = re.search(r'\bd="([^"]+)"', a, re.S).group(1)
        style = re.search(r'\bstyle="([^"]*)"', a)
        tr = re.search(r'\btransform="([^"]*)"', a)
        clip = re.search(r'\bclip-path="url\(#([^)]+)\)"', a)
        attrs = f'id="{prefix}{pid}" d="{" ".join(d.split())}"'
        if style: attrs += f' style="{style.group(1)}"'
        if tr: attrs += f' transform="{tr.group(1)}"'
        if clip: attrs += f' clip-path="url(#{prefix}{clip.group(1)})"'
        out.append((pid, attrs))
    return out


def _clip_defs(svg_text, prefix):
    out = []
    for m in re.finditer(r'<clipPath\b[^>]*\bid="([^"]+)"[^>]*>(.*?)</clipPath>', svg_text, re.S):
        d = re.search(r'\bd="([^"]+)"', m.group(2)).group(1)
        out.append(f'<clipPath id="{prefix}{m.group(1)}" clipPathUnits="userSpaceOnUse"><path d="{d}"/></clipPath>')
    return out


def load():
    top = (SRC / "panel_top.svg").read_text()
    bot = (SRC / "panel_bottom.svg").read_text()
    return top, bot


def compose(skip_top=(), skip_bottom=(), extra_top="", extra_bottom="", bottom_clip=None):
    """Return (defs, top_group, bottom_group) markup.  skip_* : source path ids to leave out."""
    top, bot = load()
    tp = _paths(top, "t_")
    bp = _paths(bot, "b_")
    defs = _clip_defs(top, "t_") + _clip_defs(bot, "b_")
    top_g = "\n".join(f"<path {a}/>" for pid, a in tp if pid not in skip_top)
    bot_g = "\n".join(f"<path {a}/>" for pid, a in bp if pid not in skip_bottom)
    return defs, top_g, bot_g


def raw_paths():
    """(top, bottom) lists of (source id, attribute string) in drawing order"""
    top, bot = load()
    return _paths(top, "t_"), _paths(bot, "b_")


def clip_defs():
    top, bot = load()
    return _clip_defs(top, "t_") + _clip_defs(bot, "b_")
