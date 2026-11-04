#!/usr/bin/env python3
"""Make the vector artwork of the native (SDL2) panel from the browser panel's SVG.

    python3 ui/native_assets.py [--png DIR]      (after ui/build_ui.py; needs playwright + Chromium, fonttools)

Writes src/native_panel_assets.cpp, compiled into rs7000_boot, so the native panel needs neither a browser nor these
tools at run time.  The window draws the panel from it at the window's own pixel size (lunasvg), so it is sharp at
any size:

  panel_svg   the panel as plain SVG (zlib): the page's CSS is baked into presentation attributes by Chromium
              (getComputedStyle), because lunasvg has no CSS filters and only basic selectors.  Everything dark and
              up, no knob pointers, encoder marks or hit areas (the window draws those itself), no card.
  states      one per LED / 7-segment segment ("led"), per key or pad pressed ("down") and the inserted card
              ("card"): the attribute changes that show it, and its box in panel units.  The window renders a box
              in that state once per window size and keeps the pixels that differ from the dark panel.
  font_ttf    DejaVu Sans (Bitstream Vera licence) cut down to ASCII (zlib), for the toolbar and readouts
              (stb_truetype) and the card's label in the SVG (registered with lunasvg)
  geometry    hit areas, knob pointers, encoder marks, LCD rectangle etc. in panel units (the SVG viewBox)

--png DIR also saves Chromium's picture of the panel (reference.png) and the baked SVG (panel.svg), to compare.
"""
import io, json, pathlib, sys, zlib
from PIL import Image
from playwright.sync_api import sync_playwright

UI = pathlib.Path(__file__).resolve().parent
ROOT = UI.parent
PAGE = UI / "dist" / "rs7000_panel.html"
OUT = ROOT / "src" / "native_panel_assets.cpp"
SCALE = 3                                       # reference pixels per panel unit (the size the tests map clicks with)
FONTS = ["/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",                      # Debian / Ubuntu
         "/usr/share/fonts/TTF/DejaVuSans.ttf",                                  # Arch
         "/opt/homebrew/share/fonts/DejaVuSans.ttf"]                              # macOS (Homebrew font-dejavu)
FONT = next((f for f in FONTS if pathlib.Path(f).exists()), None) or next(
    (str(f) for f in pathlib.Path("/opt/homebrew/lib").glob("python3*/site-packages/matplotlib/mpl-data/fonts/ttf/DejaVuSans.ttf")), FONTS[0])
KNOB_STRIP = UI / "src" / "knob_frames.png"     # the knobs' pictures (ui/knob_render.py): the window draws them itself
FONT_FAMILY = "DejaVu Sans"

# JavaScript run in the page: computed style -> SVG presentation attributes
FLATTEN_JS = r"""
() => {
  const svg = document.getElementById('panel');
  const SHAPES = new Set(['path', 'circle', 'rect', 'line', 'polygon', 'polyline', 'ellipse', 'text', 'tspan']);
  const hex2 = (v) => Math.max(0, Math.min(255, Math.round(v))).toString(16).padStart(2, '0');
  const parseColor = (s) => {
    const m = /^rgba?\(([^)]+)\)$/.exec(s.trim());
    if (!m) return null;
    const p = m[1].split(/[ ,\/]+/).filter(Boolean).map(Number);
    return { r: p[0], g: p[1], b: p[2], a: p.length > 3 ? p[3] : 1 };
  };
  // CSS filter functions the panel uses on colours: brightness() and saturate() (drop-shadow is left out)
  const filterColor = (c, filter) => {
    if (!filter || filter === 'none') return c;
    let { r, g, b } = c;
    for (const f of filter.matchAll(/(brightness|saturate)\(([-\d.]+)\)/g)) {
      const k = +f[2];
      if (f[1] === 'brightness') { r *= k; g *= k; b *= k; }
      else {
        const R = (0.213 + 0.787 * k) * r + (0.715 - 0.715 * k) * g + (0.072 - 0.072 * k) * b;
        const G = (0.213 - 0.213 * k) * r + (0.715 + 0.285 * k) * g + (0.072 - 0.072 * k) * b;
        const B = (0.213 - 0.213 * k) * r + (0.715 - 0.715 * k) * g + (0.072 + 0.928 * k) * b;
        r = R; g = G; b = B;
      }
    }
    return { r, g, b, a: c.a };
  };
  const paint = (val, filter, out, key, okey) => {
    if (!val || val === 'none') { out[key] = 'none'; return; }
    const u = /url\("?#([^")]+)"?\)/.exec(val);
    if (u) { out[key] = `url(#${u[1]})`; return; }
    let c = parseColor(val);
    if (!c) { out[key] = val; return; }
    c = filterColor(c, filter);
    out[key] = '#' + hex2(c.r) + hex2(c.g) + hex2(c.b);
    if (c.a < 1) out[okey] = String(+(c.a * +(out[okey] || 1)).toFixed(4));
  };
  const num = (s) => String(+parseFloat(s).toFixed(4));
  // the presentation attributes of one element, as computed (inherited values included)
  window.__styleOf = (e) => {
    const cs = getComputedStyle(e);
    const o = {};
    o.display = cs.display === 'none' ? 'none' : 'inline';
    if (cs.visibility === 'hidden') o.visibility = 'hidden';
    if (+cs.opacity !== 1) o.opacity = num(cs.opacity);
    const tag = e.tagName.toLowerCase();
    if (SHAPES.has(tag)) {
      o['fill-opacity'] = num(cs.fillOpacity);
      o['stroke-opacity'] = num(cs.strokeOpacity);
      paint(cs.fill, cs.filter, o, 'fill', 'fill-opacity');
      paint(cs.stroke, cs.filter, o, 'stroke', 'stroke-opacity');
      o['fill-rule'] = cs.fillRule;
      if (o.stroke !== 'none') {
        let w = parseFloat(cs.strokeWidth);
        if (cs.vectorEffect === 'non-scaling-stroke') w = 1 / 3;            // 1 px at the page's 3 px per unit
        o['stroke-width'] = num(w);
        o['stroke-linecap'] = cs.strokeLinecap;
        o['stroke-linejoin'] = cs.strokeLinejoin;
        o['stroke-miterlimit'] = num(cs.strokeMiterlimit);
        if (cs.strokeDasharray && cs.strokeDasharray !== 'none') o['stroke-dasharray'] = cs.strokeDasharray.replace(/px/g, '');
        if (parseFloat(cs.strokeDashoffset)) o['stroke-dashoffset'] = num(cs.strokeDashoffset);
      }
      if (tag === 'text' || tag === 'tspan') {
        o['font-family'] = '__FONT__';
        o['font-size'] = num(cs.fontSize);
        o['font-weight'] = cs.fontWeight;
        if (cs.textAnchor !== 'start') o['text-anchor'] = cs.textAnchor;
      }
    }
    if (tag === 'stop') {
      const c = parseColor(cs.stopColor);
      if (c) { o['stop-color'] = '#' + hex2(c.r) + hex2(c.g) + hex2(c.b); o['stop-opacity'] = num(c.a * +cs.stopOpacity); }
    }
    if (cs.transform && cs.transform !== 'none' && (SHAPES.has(tag) || tag === 'g')) o.transform = cs.transform;
    if (cs.clipPath && cs.clipPath !== 'none') {
      const u = /url\("?#([^")]+)"?\)/.exec(cs.clipPath); if (u) o['clip-path'] = `url(#${u[1]})`;
    }
    return o;
  };
  const skip = (e) => e.closest('#hit, .ptr, .encmark, #knobs, #knob-strip, #zones, #zones-full') || e.tagName.toLowerCase() === 'title';
  const all = [...svg.querySelectorAll('*')].filter((e) => !skip(e));
  all.forEach((e, i) => e.setAttribute('data-vi', i));
  window.__all = all;
  return all.length;
}
"""

# the baked SVG: a clone with the computed attributes, without classes, styles and the parts the window draws itself
SERIALIZE_JS = r"""
(args) => {
  const [W, H, view, ids] = args;
  const svg = document.getElementById('panel');
  const base = window.__all.map((e) => window.__styleOf(e));
  const c = svg.cloneNode(true);
  c.querySelectorAll('#hit, .ptr, .encmark, #knobs, #knob-strip, #zones, #zones-full, title').forEach((e) => e.remove());
  const want = new Set(ids);
  for (const e of c.querySelectorAll('[data-vi]')) {
    const i = +e.getAttribute('data-vi');
    const o = base[i];
    for (const a of [...e.attributes]) {
      const n = a.name;
      if (n === 'class' || n === 'style' || n.startsWith('data-') || n === 'tabindex' || n === 'role' || n.startsWith('aria-')
          || n === 'pointer-events' || n === 'cursor' || n === 'vector-effect') e.removeAttribute(n);
    }
    for (const [k, v] of Object.entries(o)) {
      if (k === 'display' && v === 'inline') continue;
      e.setAttribute(k, v);
    }
    if (want.has(i) && !e.id) e.setAttribute('id', 'v' + i);
  }
  c.removeAttribute('class'); c.removeAttribute('style');
  c.setAttribute('xmlns', 'http://www.w3.org/2000/svg');
  c.setAttribute('width', String(view[2])); c.setAttribute('height', String(view[3]));
  c.setAttribute('viewBox', view.join(' '));
  return new XMLSerializer().serializeToString(c);
}
"""


def subset_font():
    from fontTools import subset
    from fontTools.ttLib import TTFont
    f = TTFont(FONT)
    opts = subset.Options()
    opts.name_IDs = ["*"]                  # keep the names (licence) and the family name lunasvg is given
    opts.notdef_outline = True
    opts.hinting = False
    s = subset.Subsetter(opts)
    s.populate(unicodes=list(range(32, 127)) + [0xB0, 0xB1, 0xD7, 0x2013, 0x2212])
    s.subset(f)
    bio = io.BytesIO()
    f.save(bio)
    return bio.getvalue()


def main():
    html = PAGE.read_text()
    css = html[html.find("<style>") + 7:html.find("</style>")]
    start = html.find('<svg id="panel"')                    # (it holds nested <svg>s, the knobs: its end is after #hit)
    svg = html[start:html.find("</svg>", html.find('<g id="hit">', start)) + 6]
    ctrl = json.loads((UI / "dist" / "controls.json").read_text())
    vx, vy, vw, vh = ctrl["view"]
    W, H = int(round(vw * SCALE)), int(round(vh * SCALE))
    page = f"""<!doctype html><html><head><meta charset="utf-8"><style>
{css}
html, body {{ margin: 0; padding: 0; background: #000; }}
#panel {{ display: block; width: {W}px; height: {H}px; }}
#panel .ptr, #panel .encmark, #panel .hit, #panel #knobs {{ display: none !important; }}
#panel .led .lamp, #panel .led .glow {{ transition: none !important; }}
</style></head><body>{svg}</body></html>"""
    with sync_playwright() as p:
        b = p.chromium.launch()
        pg = b.new_page(viewport={"width": W, "height": H}, device_scale_factor=1)
        pg.set_content(page)
        pg.wait_for_timeout(300)
        n = pg.evaluate(FLATTEN_JS)

        def box_units(selector, margin):
            r = pg.evaluate("""(s) => { const els = [...document.querySelectorAll(s)]; if (!els.length) return null;
                let x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
                for (const e of els) { const r = e.getBoundingClientRect(); if (!r.width && !r.height) continue;
                    x0 = Math.min(x0, r.left); y0 = Math.min(y0, r.top); x1 = Math.max(x1, r.right); y1 = Math.max(y1, r.bottom); }
                return x1 > x0 ? [x0, y0, x1, y1] : null; }""", selector)
            if not r:
                return None
            x0, y0 = max(vx, r[0] / SCALE + vx - margin), max(vy, r[1] / SCALE + vy - margin)
            x1, y1 = min(vx + vw, r[2] / SCALE + vx + margin), min(vy + vh, r[3] / SCALE + vy + margin)
            return [round(x0, 3), round(y0, 3), round(x1 - x0, 3), round(y1 - y0, 3)]

        STATE_JS = """(args) => { const [sel, on, cls] = args;
            const els = [...document.querySelectorAll(sel)];
            const sub = new Set(); for (const e of els) { if (e.dataset.vi !== undefined) sub.add(e); e.querySelectorAll('[data-vi]').forEach((d) => sub.add(d)); }
            const list = [...sub];
            const off = list.map((e) => window.__styleOf(e));
            els.forEach((e) => e.classList.toggle(cls, on));
            const onS = list.map((e) => window.__styleOf(e));
            els.forEach((e) => e.classList.toggle(cls, !on));
            const out = [];
            list.forEach((e, k) => { const a = off[k], b = onS[k];
                for (const key of new Set([...Object.keys(a), ...Object.keys(b)])) {
                    const va = a[key] ?? '', vb = b[key] ?? '';
                    if (va !== vb) out.push([+e.dataset.vi, key, vb, va]); } });
            return out; }"""

        states = []

        def state(kind, key, selector, cls, margin):
            sets = pg.evaluate(STATE_JS, [selector, True, cls])
            if not sets:
                return
            pg.evaluate("(a) => document.querySelectorAll(a[0]).forEach((e) => e.classList.add(a[1]))", [selector, cls])
            box = box_units(selector, margin)
            pg.evaluate("(a) => document.querySelectorAll(a[0]).forEach((e) => e.classList.remove(a[1]))", [selector, cls])
            if box:
                states.append({"kind": kind, "key": key, "box": box, "set": sets})

        led_ids = sorted({int(v) for v in pg.evaluate("() => [...document.querySelectorAll('[data-led]')].map(e => e.dataset.led)")})
        for lid in led_ids:
            state("led", lid, f'[data-led="{lid}"]', "on", 4)
        faces = sorted(set(pg.evaluate("() => [...document.querySelectorAll('[data-face]')].map(e => e.dataset.face)")))
        for fid in faces:
            state("down", fid, f'[data-face="{fid}"], [data-faceart="{fid}"], [data-press="{fid}"]', "down", 1)
        # (no card slot on the panel since 2026-11-04: the menu inserts and ejects the card)

        ids = sorted({s_[0] for st in states for s_ in st["set"]})
        flat = pg.evaluate(SERIALIZE_JS, [W, H, ctrl["view"], ids])
        flat = flat.replace("__FONT__", FONT_FAMILY)
        # element ids in the states: the clone's id (its own, or v<index>)
        idmap = pg.evaluate("(ids) => ids.map((i) => { const e = window.__all[i]; return e.id || ('v' + i); })", ids)
        idof = dict(zip(ids, idmap))
        for st in states:
            st["set"] = [[idof[i], k, on, off] for i, k, on, off in st["set"]]

        ref = Image.open(io.BytesIO(pg.screenshot(clip={"x": 0, "y": 0, "width": W, "height": H}))).convert("RGB") \
            if "--png" in sys.argv else None

        geo = pg.evaluate("""() => {
            const num = (e, a) => +e.getAttribute(a);
            const hits = [...document.querySelectorAll('#hit [data-kind]')].map(e => {
                const h = { kind: e.dataset.kind, id: e.dataset.id };
                if (e.dataset.code !== undefined) h.code = +e.dataset.code;
                if (e.dataset.k !== undefined) h.k = +e.dataset.k;
                if (e.dataset.n !== undefined) h.n = +e.dataset.n;
                if (e.tagName === 'circle') { h.shape = 'circle'; h.cx = num(e, 'cx'); h.cy = num(e, 'cy'); h.r = num(e, 'r'); }
                else { h.shape = 'rect'; h.x = num(e, 'x'); h.y = num(e, 'y'); h.w = num(e, 'width'); h.h = num(e, 'height'); }
                const t = e.querySelector('title'); if (t) h.title = t.textContent;
                return h; });
            const ptrs = [...document.querySelectorAll('.ptr')].map(g => { const l = g.querySelector('line');
                return { id: g.id.slice(4), cx: +g.dataset.cx, cy: +g.dataset.cy, ang: +g.dataset.ang,
                         x1: num(l, 'x1'), y1: num(l, 'y1'), x2: num(l, 'x2'), y2: num(l, 'y2') }; });
            const marks = [...document.querySelectorAll('.encmark')].map(g => { const l = g.querySelector('line'), c = g.querySelector('circle');
                return { k: +g.id.slice(5), cx: +g.dataset.cx, cy: +g.dataset.cy, x1: num(l, 'x1'), y1: num(l, 'y1'), x2: num(l, 'x2'), y2: num(l, 'y2'),
                         dx: num(c, 'cx'), dy: num(c, 'cy'), dr: num(c, 'r') }; });
            const kb = [...document.querySelectorAll('#knobs .kbody')].map(e => ({ id: e.id.slice(3),
                x: num(e, 'x'), y: num(e, 'y'), w: num(e, 'width'), h: num(e, 'height') }));
            return { hits, ptrs, marks, knob_pics: kb }; }""")
        b.close()

    index = {
        "scale": SCALE, "view": ctrl["view"], "size": [W, H], "elements": n,
        "states": states,
        **geo,
        "knobs": ctrl["knobs"], "selector": ctrl["selector"], "encoders": ctrl["encoders"], "pads": ctrl["pads"],
        "lcd": ctrl["lcd"], "lcd_canvas": ctrl["lcd_canvas"], "menu": ctrl["menu"], "pot_min_deg": ctrl["pot_min_deg"], "pot_max_deg": ctrl["pot_max_deg"],
        "buttons": [{"id": b_["id"], "label": b_["label"], "code": b_["code"]} for b_ in ctrl["buttons"]],
        "font": {"family": FONT_FAMILY},
        "knob_frames": 16,
    }

    def carray(name, data):
        rows = [", ".join(str(v) for v in data[i:i + 40]) for i in range(0, len(data), 40)]
        return f"extern const unsigned char {name}[] = {{\n" + ",\n".join(rows) + f"\n}};\nextern const size_t {name}_size = sizeof {name};\n"

    svg_z = zlib.compress(flat.encode(), 9)
    ttf = subset_font()
    ttf_z = zlib.compress(ttf, 9)
    js = json.dumps(index, separators=(",", ":"))
    with open(OUT, "w") as f:
        f.write("// Generated by ui/native_assets.py from the browser panel's SVG: do not edit.\n#include <cstddef>\n\n"
                "namespace rs7000lcd { namespace native_assets {\n")
        f.write(carray("panel_svg_z", svg_z))
        f.write(carray("font_ttf_z", ttf_z))
        f.write(carray("knob_strip_png", KNOB_STRIP.read_bytes()))
        f.write("extern const char index_json[] = " + json.dumps(js) + ";\n")
        f.write("}}  // namespace rs7000lcd::native_assets\n")
    print(f"{OUT}: panel SVG {len(flat)} bytes ({len(svg_z)} zlib), {len(states)} states, font {len(ttf)} bytes "
          f"({len(ttf_z)} zlib), index {len(js)} bytes")
    if "--png" in sys.argv:
        d = pathlib.Path(sys.argv[sys.argv.index("--png") + 1]); d.mkdir(parents=True, exist_ok=True)
        (d / "panel.svg").write_text(flat)
        ref.save(d / "reference.png")
        (d / "index.json").write_text(json.dumps(index, indent=1))


if __name__ == "__main__":
    main()
