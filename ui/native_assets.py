#!/usr/bin/env python3
"""Render the front-panel artwork for the native (SDL2) panel from the browser panel's SVG.

    python3 ui/native_assets.py            (after ui/build_ui.py; needs playwright + Chromium, Pillow)

Writes src/native_panel_assets.cpp: PNG images and a JSON index, compiled into rs7000_boot, so the native panel
needs neither a browser nor these tools at run time.

  base      the whole panel, every LED dark, every key up, no knob pointers, no card
  patches   one per LED / 7-segment segment ("led"), per key or pad pressed ("down") and the inserted card ("card"):
            only the pixels that change, cut to their box, packed into one atlas image
  geometry  hit areas, knob pointers, encoder marks, LCD rectangle etc. in panel units (the SVG viewBox), and the
            scale the images were drawn at
"""
import io, json, pathlib, sys
from PIL import Image, ImageChops, ImageDraw, ImageFont
from playwright.sync_api import sync_playwright

UI = pathlib.Path(__file__).resolve().parent
ROOT = UI.parent
PAGE = UI / "dist" / "rs7000_panel.html"
OUT = ROOT / "src" / "native_panel_assets.cpp"
SCALE = 3                                       # pixels per panel unit (652 x 543 units -> 1956 x 1629 px)
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"   # text for readouts and the toolbar (Bitstream Vera licence)
FONT_PX = 32


def font_atlas():
    """White anti-aliased glyphs of ASCII 32..126 in one image, with their metrics (pixels at FONT_PX)."""
    f = ImageFont.truetype(FONT, FONT_PX)
    asc, desc = f.getmetrics()
    glyphs, x, row_h = [], 1, asc + desc + 2
    img = Image.new("L", (16 * (FONT_PX + 4), 6 * row_h + 2), 0)
    d = ImageDraw.Draw(img)
    gx, gy = 1, 1
    for c in range(32, 127):
        ch = chr(c)
        adv = f.getlength(ch)
        l, t, r, b = f.getbbox(ch)
        w = max(1, r - l); 
        if gx + w + 2 > img.width: gx = 1; gy += row_h
        d.text((gx - l, gy), ch, font=f, fill=255)
        glyphs.append({"c": c, "x": gx, "y": gy + t, "w": w, "h": max(1, b - t), "ox": l, "oy": t, "adv": round(adv, 2)})
        gx += w + 2
    img = img.crop((0, 0, img.width, gy + row_h))
    rgba = Image.new("RGBA", img.size, (255, 255, 255, 0)); rgba.putalpha(img)
    return rgba, {"px": FONT_PX, "ascent": asc, "descent": desc, "glyphs": glyphs}


def main():
    html = PAGE.read_text()
    css = html[html.find("<style>") + 7:html.find("</style>")]          # everything the built page styles the panel with
    svg = html[html.find('<svg id="panel"'):html.find("</svg>") + 6]
    ctrl = json.loads((UI / "dist" / "controls.json").read_text())
    vx, vy, vw, vh = ctrl["view"]
    W, H = int(round(vw * SCALE)), int(round(vh * SCALE))
    page = f"""<!doctype html><html><head><meta charset="utf-8"><style>
{css}
html, body {{ margin: 0; padding: 0; background: #000; }}
#panel {{ display: block; width: {W}px; height: {H}px; }}
#panel .ptr, #panel .encmark, #panel .hit {{ display: none !important; }}
#panel .led .lamp, #panel .led .glow {{ transition: none !important; }}
</style></head><body>{svg}</body></html>"""
    with sync_playwright() as p:
        b = p.chromium.launch()
        pg = b.new_page(viewport={"width": W, "height": H}, device_scale_factor=1)
        pg.set_content(page)
        pg.wait_for_timeout(300)
        shot = lambda clip=None: Image.open(io.BytesIO(pg.screenshot(clip=clip, animations="disabled"))).convert("RGBA")
        base = shot({"x": 0, "y": 0, "width": W, "height": H})

        def bbox(selector):
            r = pg.evaluate("""(s) => { const els = [...document.querySelectorAll(s)]; if (!els.length) return null;
                let x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
                for (const e of els) { const r = e.getBoundingClientRect(); x0 = Math.min(x0, r.left); y0 = Math.min(y0, r.top); x1 = Math.max(x1, r.right); y1 = Math.max(y1, r.bottom); }
                return [x0, y0, x1, y1]; }""", selector)
            return r

        patches = []

        def patch(kind, key, selector, on_js, off_js, margin_units):
            pg.evaluate(on_js)                          # measure while shown (the card is display:none until inserted)
            bb = bbox(selector)
            pg.evaluate(off_js)
            if not bb or bb[2] <= bb[0] or bb[3] <= bb[1]: return
            m = margin_units * SCALE
            x0, y0 = max(0, int(bb[0] - m)), max(0, int(bb[1] - m))
            x1, y1 = min(W, int(bb[2] + m + 1)), min(H, int(bb[3] + m + 1))
            if x1 <= x0 or y1 <= y0: return
            pg.evaluate(on_js)
            img = shot({"x": x0, "y": y0, "width": x1 - x0, "height": y1 - y0})
            pg.evaluate(off_js)
            ref = base.crop((x0, y0, x1, y1))
            diff = ImageChops.difference(img.convert("RGB"), ref.convert("RGB")).convert("L").point(lambda v: 255 if v > 2 else 0)
            if not diff.getbbox(): return
            img.putalpha(diff)
            db = diff.getbbox()
            img = img.crop(db)
            patches.append({"kind": kind, "key": key, "x": x0 + db[0], "y": y0 + db[1], "img": img})

        led_ids = sorted({int(v) for v in pg.evaluate("() => [...document.querySelectorAll('[data-led]')].map(e => e.dataset.led)")})
        for lid in led_ids:
            sel = f'[data-led="{lid}"]'
            patch("led", lid, sel, f"() => document.querySelectorAll('{sel}').forEach(e => e.classList.add('on'))",
                  f"() => document.querySelectorAll('{sel}').forEach(e => e.classList.remove('on'))", 4)
        faces = sorted(set(pg.evaluate("() => [...document.querySelectorAll('[data-face]')].map(e => e.dataset.face)")))
        for fid in faces:
            sel = f'[data-face="{fid}"], [data-faceart="{fid}"]'
            patch("down", fid, sel, f"() => document.querySelectorAll('{sel}').forEach(e => e.classList.add('down'))",
                  f"() => document.querySelectorAll('{sel}').forEach(e => e.classList.remove('down'))", 1)
        patch("card", "card", "#card", "() => document.getElementById('card').classList.add('in')",
              "() => document.getElementById('card').classList.remove('in')", 1)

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
            return { hits, ptrs, marks }; }""")
        b.close()

    # pack the patches into an atlas (shelf packing, sorted by height)
    patches.sort(key=lambda p: -p["img"].height)
    AW = 2048
    x = y = shelf = 0
    for p in patches:
        w, h = p["img"].size
        if x + w > AW: x = 0; y += shelf; shelf = 0
        p["ax"], p["ay"] = x, y
        x += w; shelf = max(shelf, h)
    atlas = Image.new("RGBA", (AW, y + shelf), (0, 0, 0, 0))
    for p in patches: atlas.paste(p["img"], (p["ax"], p["ay"]))

    index = {
        "scale": SCALE, "view": ctrl["view"], "size": [W, H],
        "patches": [{"kind": p["kind"], "key": p["key"], "x": p["x"], "y": p["y"], "w": p["img"].width, "h": p["img"].height,
                     "ax": p["ax"], "ay": p["ay"]} for p in patches],
        **geo,
        "knobs": ctrl["knobs"], "selector": ctrl["selector"], "encoders": ctrl["encoders"], "pads": ctrl["pads"],
        "lcd_canvas": ctrl["lcd_canvas"], "pot_min_deg": ctrl["pot_min_deg"], "pot_max_deg": ctrl["pot_max_deg"],
        "buttons": [{"id": b_["id"], "label": b_["label"], "code": b_["code"]} for b_ in ctrl["buttons"]],
    }

    def png(img):
        bio = io.BytesIO(); img.save(bio, "PNG", optimize=True); return bio.getvalue()

    def carray(name, data):
        rows = [", ".join(str(v) for v in data[i:i + 40]) for i in range(0, len(data), 40)]
        return f"extern const unsigned char {name}[] = {{\n" + ",\n".join(rows) + f"\n}};\nextern const size_t {name}_size = sizeof {name};\n"

    font_img, font_meta = font_atlas()
    index["font"] = font_meta
    base_png, atlas_png, font_png = png(base.convert("RGB")), png(atlas), png(font_img)
    js = json.dumps(index, separators=(",", ":"))
    with open(OUT, "w") as f:
        f.write("// Generated by ui/native_assets.py from the browser panel's SVG: do not edit.\n#include <cstddef>\n\n"
                "namespace rs7000lcd { namespace native_assets {\n")
        f.write(carray("base_png", base_png))
        f.write(carray("atlas_png", atlas_png))
        f.write(carray("font_png", font_png))
        f.write("extern const char index_json[] = " + json.dumps(js) + ";\n")
        f.write("}}  // namespace rs7000lcd::native_assets\n")
    print(f"{OUT}: base {W}x{H} ({len(base_png)} bytes), {len(patches)} patches, atlas {atlas.size} ({len(atlas_png)} bytes), index {len(js)} bytes")
    if "--png" in sys.argv:
        d = pathlib.Path(sys.argv[sys.argv.index("--png") + 1]); d.mkdir(parents=True, exist_ok=True)
        base.save(d / "base.png"); atlas.save(d / "atlas.png"); font_img.save(d / "font.png")


if __name__ == "__main__":
    main()
