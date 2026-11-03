#!/usr/bin/env python3
"""Headless-Chromium test of ui/dist/rs7000_panel.html:  python3 ui/tests/panel_test.py [--shots DIR]
Needs `pip install playwright` and a Chromium (PLAYWRIGHT_BROWSERS_PATH)."""
import base64, json, re, sys, pathlib
from playwright.sync_api import sync_playwright

PAGE = pathlib.Path(__file__).resolve().parent.parent / "dist" / "rs7000_panel.html"
shots = None
if "--shots" in sys.argv:
    shots = pathlib.Path(sys.argv[sys.argv.index("--shots") + 1]); shots.mkdir(parents=True, exist_ok=True)
fails = 0; checks = 0


def check(cond, what):
    global fails, checks
    checks += 1
    if not cond:
        fails += 1; print("  FAIL", what)


def center(pg, sel):
    return pg.evaluate("(s) => { const r = document.querySelector(s).getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; }", sel)


def hit(pg, id): return f'#panel .hit[data-id="{id}"]'
def led_on(pg, id): return pg.evaluate("(i) => document.getElementById('led-' + i).classList.contains('on')", id)
def log_text(pg): return pg.evaluate("() => window.RS7000Panel.logText()")     # the page keeps the log without showing it


with sync_playwright() as p:
    b = p.chromium.launch()
    pg = b.new_page(viewport={"width": 1700, "height": 1300})
    errs = []
    pg.on("pageerror", lambda e: errs.append(str(e)))
    pg.on("console", lambda m: errs.append(m.text) if m.type == "error" else None)
    got = []; sockets = []
    # a fake Web MIDI: one controller input, one synth output
    pg.add_init_script("""(() => {
      const inp = { name: 'Ctl', onmidimessage: null }, out = { name: 'Synth', sent: [], ts: [], send(b, t) { this.sent.push(Array.from(b)); this.ts.push(t === undefined ? null : t); } };
      window.__midi = { inp, out };
      navigator.requestMIDIAccess = async () => ({ inputs: new Map([['i1', inp]]), outputs: new Map([['o1', out]]), onstatechange: null });
    })();""")
    def on_ws(ws):
        sockets.append(ws)
        ws.on_message(lambda m: got.append(json.loads(m)))
        bits = bytearray(240 * 8)                                   # 1bpp 240 x 64: first row all dark, second row alternate
        for x in range(240): bits[x >> 3] |= 0x80 >> (x & 7)
        frame = {"t": "lcd", "w": 240, "h": 64, "fmt": "1bpp", "data": base64.b64encode(bytes(bits) + bytes(30 * 63)).decode()}
        ws.send(json.dumps({"t": "leds", "on": [0x24, 0x7C]}))
        ws.send(json.dumps({"t": "ledw", "g": 9, "w": 0x0021}))
        ws.send(json.dumps({"t": "seg", "text": "98.7"}))
        ws.send(json.dumps(frame))
    pg.route_web_socket("ws://127.0.0.1:8765", on_ws)
    pg.goto("file://" + str(PAGE)); pg.wait_for_timeout(300)

    print("start-up")
    check(not errs, f"no page errors {errs}")
    gone = pg.evaluate("() => ['demo-on', 'link-note', 'hw-log', 'log-clear'].filter(id => document.getElementById(id))")
    check(not gone and pg.evaluate("() => document.getElementById('midi-note').textContent === ''"), f"no demo checkbox, protocol note, MIDI note or Event log ({gone})")
    check(led_on(pg, 0x22) and led_on(pg, 0x95) is False, "demo: PATTERN lit, PLAY dark")
    check(pg.evaluate("() => document.querySelectorAll('#panel .hit.btn').length") == 78, "78 buttons")
    raw = {int(k): v for k, v in pg.evaluate("() => Object.fromEntries([...document.querySelectorAll('#hw-pots .pot')].map(r => [+r.dataset.slot, +r.querySelector('input').value]))").items()}
    check(len(raw) == 22 and 15 not in raw and 23 not in raw and raw[5] == 6 and raw[0] == 64, f"22 sliders, pots start where the drawing shows them (cutoff 6, beat stretch 64): {raw}")
    order = pg.evaluate("() => [...document.querySelectorAll('#hw-pots .pot')].slice(0, 5).map(r => [+r.dataset.slot, r.querySelector('.nm').textContent])")
    check(order[:4] == [[6, 'Master Effect 1'], [14, 'Master Effect 2'], [22, 'Master Effect 3'], [7, 'Master Effect 4']], f"master effect knobs first, in order: {order}")
    names = {int(k): v for k, v in pg.evaluate("() => Object.fromEntries([...document.querySelectorAll('#hw-pots .pot')].map(r => [+r.dataset.slot, r.querySelector('.nm').textContent]))").items()}
    check(all(names[s] for s in (1, 10, 13, 17)) and all(names.values()), f"every slider named at load: {[names[s] for s in (1, 10, 13, 17)]}")

    print("buttons")
    x, y = center(pg, hit(pg, "play"))
    pg.mouse.move(x, y); pg.mouse.down(); pg.wait_for_timeout(80)
    check("sw 0x44 PLAY down" in log_text(pg), "PLAY down logged")
    check(pg.evaluate("() => !document.getElementById('hw-matrix') && !document.querySelector('.matrix')"), "no Switch matrix box")
    check(led_on(pg, 0x95), "demo lights the PLAY LED")
    pg.mouse.up(); pg.wait_for_timeout(80)
    check("sw 0x44 PLAY up" in log_text(pg), "PLAY up logged")
    pg.keyboard.down("Alt"); pg.mouse.click(x, y); pg.keyboard.up("Alt"); pg.wait_for_timeout(50)
    check(pg.evaluate("() => document.querySelector('#panel .hit[data-id=\"play\"]').classList.contains('held')"), "Alt+click latches the key")
    pg.mouse.click(x, y, button="right"); pg.wait_for_timeout(50)
    check(not pg.evaluate("() => document.querySelector('#panel .hit[data-id=\"play\"]').classList.contains('held')"), "right-click releases the latch")

    print("knobs / selector / encoders / pads")
    kx, ky = center(pg, hit(pg, "cutoff"))
    pg.mouse.move(kx, ky); pg.mouse.down(); pg.mouse.move(kx, ky - 85, steps=6); pg.mouse.up(); pg.wait_for_timeout(80)
    v = pg.evaluate("() => +document.querySelector('#hw-pots .pot[data-slot=\"5\"] input').value")
    check(60 <= v <= 72, f"dragging cutoff up 85 px gives about +50% (slot 5 = {v}/127)")
    check("pot slot 5 = " in log_text(pg), "pot event sent")
    pg.mouse.dblclick(kx, ky); pg.wait_for_timeout(50)
    check(pg.evaluate("() => +document.querySelector('#hw-pots .pot[data-slot=\"5\"] input').value") == 6, "double-click resets the knob")
    # a drag that turns a corner: up 50 px, then right 50 px, then down 30 px; the value follows every move, no jump
    pg.wait_for_timeout(450)
    cut = lambda: pg.evaluate("() => +document.querySelector('#hw-pots .pot[data-slot=\"5\"] input').value")
    pg.mouse.move(kx, ky); pg.mouse.down(); pg.mouse.move(kx, ky - 50, steps=5); a1 = cut()
    pg.mouse.move(kx + 25, ky - 50, steps=3); a2 = cut()
    pg.mouse.move(kx + 50, ky - 50, steps=3); a3 = cut()
    pg.mouse.move(kx + 50, ky - 20, steps=3); a4 = cut(); pg.mouse.up(); pg.wait_for_timeout(50)
    check(a1 < a2 < a3 and a4 < a3 and abs(a3 - (6 + 100 / 170 * 127)) <= 3 and abs(a4 - (6 + 70 / 170 * 127)) <= 3,
          f"up then right then down: the knob follows each move without jumping ({a1}, {a2}, {a3}, {a4})")
    pg.mouse.dblclick(kx, ky); pg.wait_for_timeout(50)
    sx, sy = center(pg, hit(pg, "fx_type"))
    pg.mouse.move(sx, sy); pg.mouse.wheel(0, -100); pg.wait_for_timeout(80)
    t = log_text(pg)
    check(re.search(r"sw 0x49 .*down", t) is not None, "wheel moves the effect selector to D-FILTER (0x49)")
    check(re.search(r"sw 0x48 .*up", t) is not None, "previous contact opened")
    ex, ey = center(pg, hit(pg, "enc2"))
    pg.mouse.move(ex, ey); pg.mouse.wheel(0, -100); pg.mouse.wheel(0, -100); pg.mouse.wheel(0, 100); pg.wait_for_timeout(80)
    check("enc 2 +1" in log_text(pg) and "enc 2 -1" in log_text(pg), "encoder 2 steps +1 +1 -1")
    pg.keyboard.down("Control"); pg.mouse.wheel(0, -100); pg.wait_for_timeout(60); pg.keyboard.up("Control"); pg.wait_for_timeout(40)
    t = log_text(pg)
    check("enc 2 +10" not in t and t.count("enc 2 +1") >= 3, "Ctrl + wheel is one detent (no x10: SHIFT on the RS7000 does that)")
    # a click on an encoder = the F key above it; a drag still turns it without pressing F
    for k in (1, 4):
        cx_, cy_ = center(pg, hit(pg, f"enc{k}"))
        pg.mouse.move(cx_, cy_); pg.mouse.down(); pg.wait_for_timeout(60); pg.mouse.up(); pg.wait_for_timeout(200)
        t = log_text(pg)
        check(f"sw 0x{0x37 + k:02X} F{k} down" in t and f"sw 0x{0x37 + k:02X} F{k} up" in t, f"clicking encoder {k} presses F{k}")
    n_f2 = log_text(pg).count("sw 0x39 F2 down")
    pg.mouse.move(ex, ey); pg.mouse.down(); pg.mouse.move(ex + 60, ey - 60, steps=8); pg.mouse.up(); pg.wait_for_timeout(200)
    t = log_text(pg)
    check(t.count("sw 0x39 F2 down") == n_f2 and re.search(r"enc 2 \+\d", t), "dragging encoder 2 turns it and does not press F2")
    check(pg.evaluate("() => !document.getElementById('hw-enc') && !document.getElementById('hw-leds')"), "no Encoders / LED words boxes")
    px, py = center(pg, hit(pg, "pad2"))
    pg.mouse.move(px, py); pg.mouse.down(); pg.wait_for_timeout(40); pg.mouse.up(); pg.wait_for_timeout(60)
    t = log_text(pg)
    check("pot slot 15 = 136" in t and "pad 2 down vel 68" in t and "pad 2 up" in t, "pad 2 clicked at mid height: velocity 68, slot 15 = 136, down, up")
    # velocity from the click height, measured from the bottom edge: 5 % of the pad = 1, 90 % = 127, linear, clamped
    box = pg.evaluate("(s) => { const r = document.querySelector(s).getBoundingClientRect(); return [r.left + r.width / 2, r.top, r.height]; }", hit(pg, "pad1"))
    for frac, want in ((0.0, 1), (0.05, 1), (0.275, 35), (0.475, 64), (0.90, 127), (0.97, 127)):
        pg.mouse.move(box[0], box[1] + box[2] * (1 - frac)); pg.mouse.down(); pg.wait_for_timeout(30); pg.mouse.up(); pg.wait_for_timeout(40)
        t = log_text(pg)
        vels = re.findall(r"pad 1 down vel (\d+)", t)
        gv = int(vels[-1]) if vels else None
        check(gv is not None and abs(gv - want) <= 1, f"pad 1 clicked {frac * 100:.1f}% up from its bottom edge -> velocity {want} (got {gv})")
    pg.evaluate("() => { const e = document.getElementById('pad-vel'); e.value = 90; e.dispatchEvent(new Event('input')); }")

    print("keyboard")
    pg.mouse.move(5, 5)
    pg.keyboard.press("KeyA"); pg.wait_for_timeout(50)
    check("sw 0x08 TRACK 1" in log_text(pg) and led_on(pg, 0), "A = TRACK 1 (code 0x08), LED toggled")
    def keys_give(keys, want, what):
        n0 = len(log_text(pg).splitlines())
        for k in keys: pg.keyboard.press(k)
        pg.wait_for_timeout(60)
        t = "\n".join(log_text(pg).splitlines()[n0 - 5:])
        downs = re.findall(r"sw (0x[0-9A-F]{2}) .*down", t)
        check(downs[-len(want):] == [f"0x{c:02X}" for c in want], f"{what}: {downs[-len(want):]}")
    keys_give(["KeyQ", "KeyW", "KeyP"], [0x05, 0x06, 0x1E], "Q W P = SECTION A, B, J")
    keys_give(["KeyS", "KeyL", "KeyZ", "KeyM"], [0x09, 0x10, 0x11, 0x17], "S L Z M = TRACK 2, 9, 10, 16")
    keys_give(["Backspace", "F5", "F6", "F7"], [0x02, 0x03, 0x28, 0x29], "Backspace F5 F6 F7 = TRANSPOSE, MUTE/SOLO, STORE, SCENE")
    keys_give(["F8", "F9", "F10", "F11", "F12"], [0x2A, 0x2B, 0x20, 0x21, 0x22], "F8 - F12 = MEMORY 1 - 5")
    keys_give(["BracketLeft", "BracketRight", "Backslash", "Tab"], [0x42, 0x43, 0x44, 0x3D], "[ ] \\ Tab = RTZ, STOP, PLAY, PATT CHAIN")
    keys_give(["Equal", "Semicolon", "Quote"], [0x41, 0x45, 0x46], "= ; ' = REC, REWIND, FF")
    n0 = len(log_text(pg).splitlines())
    pg.keyboard.down("Control"); pg.keyboard.press("KeyD"); pg.wait_for_timeout(40)
    t = "\n".join(log_text(pg).splitlines()[n0:])
    check("sw 0x04 TRACK SELECT down" in t and re.search(r"sw 0x0A TRACK 3.*down", t) and "sw 0x04 TRACK SELECT up" not in t, "Ctrl held = TRACK SELECT held, Ctrl+D = TRACK 3 with it")
    pg.keyboard.up("Control"); pg.wait_for_timeout(40)
    check("sw 0x04 TRACK SELECT up" in log_text(pg), "Ctrl up = TRACK SELECT up")
    # naming pages: the emulator says so, the letters turn alphabetical; a key held across the change is released as it was pressed
    check(pg.evaluate("() => document.getElementById('keys-mode').hidden"), "ABC keys badge hidden normally")
    pg.keyboard.down("KeyA"); pg.wait_for_timeout(30)
    pg.evaluate("() => window.RS7000Panel.receive({ t: 'naming', on: true })"); pg.wait_for_timeout(30)
    pg.keyboard.up("KeyA"); pg.wait_for_timeout(40)
    check(re.search(r"sw 0x08 TRACK 1.*up$", log_text(pg).splitlines()[-1]) is not None, "A held across the switch is released as TRACK 1")
    check(not pg.evaluate("() => document.getElementById('keys-mode').hidden"), "ABC keys badge shown on a naming page")
    keys_give(["KeyA", "KeyJ", "KeyK", "KeyQ", "KeyZ"], [0x05, 0x1E, 0x08, 0x0E, 0x17], "naming: A J K Q Z = SECTION A, J, TRACK 1, 7, 16")
    keys_give(["Backspace", "Digit1"], [0x02, 0x24], "naming: Backspace = TRANSPOSE (CAPS), 1 = SAVE")
    pg.evaluate("() => window.RS7000Panel.receive({ t: 'naming', on: false })"); pg.wait_for_timeout(30)
    keys_give(["KeyA", "KeyQ"], [0x08, 0x05], "naming off: A = TRACK 1, Q = SECTION A again")
    check(pg.evaluate("() => document.getElementById('keys-mode').hidden"), "badge hidden again")
    pg.keyboard.down("Shift"); pg.wait_for_timeout(30); pg.keyboard.up("Shift")
    check("sw 0x40 SHIFT down" in log_text(pg), "Shift key = SHIFT")
    pg.keyboard.press("Digit4"); pg.keyboard.press("F2"); pg.keyboard.press("Space"); pg.wait_for_timeout(50)
    t = log_text(pg)
    check("sw 0x2C VOICE EDIT" in t and "sw 0x39 F2" in t and "pad 1 down vel 90" in t, "4 = VOICE EDIT, F2 = F2, Space = PAD 1 at the slider velocity (90)")
    # Alt stands in for the F keys, PgUp/PgDn/Home/End and Delete (keyboards without them: the iPad's Magic Keyboard)
    pg.keyboard.down("Alt")
    keys_give(["Digit1", "Digit2", "Digit3", "Digit4", "Digit5", "Digit6"], [0x38, 0x39, 0x3A, 0x3B, 0x03, 0x28], "Alt+1 - Alt+6 = F1 - F4, MUTE/SOLO, STORE")
    keys_give(["Digit7", "Digit8", "Digit9", "Digit0", "Minus", "Equal"], [0x29, 0x2A, 0x2B, 0x20, 0x21, 0x22], "Alt+7 - Alt+= = SCENE, MEMORY 1 - 5")
    n0 = len(log_text(pg).splitlines())
    for k in ["ArrowUp", "ArrowDown", "ArrowRight", "ArrowLeft"]: pg.keyboard.press(k)
    pg.keyboard.down("Space"); pg.wait_for_timeout(30)
    pg.keyboard.up("Alt"); pg.keyboard.up("Space"); pg.wait_for_timeout(50)
    t = [l.lstrip("> ").strip() for l in log_text(pg).splitlines()[n0:]]
    check([l for l in t if l.startswith(("enc", "pad"))][:6] ==["enc 3 +1", "enc 3 -1", "enc 4 +1", "enc 4 -1", "pad 2 down vel 90", "pad 2 up"],
          f"Alt+Up/Down = encoder 3, Alt+Right/Left = encoder 4, Alt+Space = PAD 2 (released after Alt) {t[-8:]}")

    print("card")
    cx, cy = center(pg, hit(pg, "card"))
    pg.mouse.click(cx, cy); pg.wait_for_timeout(50)
    check(pg.evaluate("() => document.getElementById('card').classList.contains('in')") and "card inserted" in log_text(pg), "click inserts the card")

    print("LED test + shots")
    check(pg.evaluate("() => !document.getElementById('btn-ledtest')"), "no LED test button")
    pg.evaluate("() => window.RS7000Panel.ledTest(true)"); pg.wait_for_timeout(120)
    check(all(led_on(pg, i) for i in (0xA0, 0x79, 0x9F, 0x8D, 0x6F, 0x7B, 0x10, 0x17, 0x22, 0x25, 0x20, 0x21, 0x94, 0x95, 0x83, 0x84, 0x80, 0x85, 0x86)), "LED test lights the lamps")
    check(pg.evaluate("() => document.querySelectorAll('#panel .seg.on').length") == 32, "all 32 segment elements lit")
    if shots:
        pg.screenshot(path=str(shots / "ledtest_full.png"), full_page=True)
        for name, (x0, y0, w, h) in {"ledtest_top": (60, 200, 650, 100), "ledtest_mid": (360, 300, 330, 160), "ledtest_low": (90, 470, 330, 90), "ledtest_seg": (350, 480, 300, 140)}.items():
            vb = pg.evaluate("() => PANEL.view"); box = pg.evaluate("() => { const r = document.getElementById('panel').getBoundingClientRect(); return [r.left, r.top, r.width, r.height]; }")
            sc = box[2] / vb[2]
            pg.screenshot(path=str(shots / f"{name}.png"), clip={"x": box[0] + (x0 - vb[0]) * sc, "y": box[1] + (y0 - vb[1]) * sc, "width": w * sc, "height": h * sc})
    pg.evaluate("() => window.RS7000Panel.ledTest(false)")

    print("emulator link (mock WebSocket)")
    pg.fill("#ws-url", "ws://127.0.0.1:8765"); pg.click("#ws-go"); pg.wait_for_timeout(400)
    check(pg.evaluate("() => document.getElementById('status').dataset.state") == "live", "status = connected")
    check(got and got[0].get("t") == "hello" and any(m.get("t") == "state" and len(m["pots"]) == 24 for m in got), "hello + full state sent on connect")
    check(led_on(pg, 0x24) and led_on(pg, 0x7C) and not led_on(pg, 0x22), "'leds' replaces the demo lamps (SONG, SEL 2 on; PATTERN off)")
    check(led_on(pg, 0x90) and led_on(pg, 0x95) and not led_on(pg, 0x91), "'ledw' group 9 = 0x0021 -> F1 and PLAY")
    seg = pg.evaluate("() => window.RS7000Panel.segText()")
    check(seg.strip() == "98.7", f"seven segments decode to 98.7 ({seg!r})")
    shown = pg.evaluate("() => { const c = document.getElementById('lcd'), r = c.getBoundingClientRect(); return [c.width, c.height, Math.round(r.width * devicePixelRatio), Math.round(r.height * devicePixelRatio)]; }")
    check(shown[0] == shown[2] and shown[1] == shown[3], f"the LCD canvas is drawn at its shown size in device pixels {shown}")
    rows = pg.evaluate("() => { const c = document.getElementById('lcd'), d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data; const m = []; "
                       "for (let y = Math.floor(c.height / 2); y < c.height - 2; y++) { let s = 0; for (let x = 0; x < c.width; x++) s += d[(y * c.width + x) * 4 + 1]; m.push(s / c.width); } return [Math.min(...m), Math.max(...m)]; }")
    check(rows[1] - rows[0] < 12, f"at the shown size the blank area has no strong line pattern (row means of green {rows})")
    pg.evaluate("() => window.RS7000Panel.lcdCanvasSize(1920, 512)")
    px_dark = pg.evaluate("() => { const d = document.getElementById('lcd').getContext('2d').getImageData(0, 0, 1920, 512).data; return [d[(1 * 1920 + 1) * 4], d[(10 * 1920 + 1) * 4]]; }")
    check(px_dark[0] == 0x18 and px_dark[1] == 0xB7, f"LCD frame drawn: dots #182210, background #B7BD0D (dark row, light row) {px_dark}")
    grid = pg.evaluate("() => { const d = document.getElementById('lcd').getContext('2d').getImageData(0, 0, 16, 16).data; const r = (x, y) => d[(y * 16 + x) * 4]; return [r(6, 1), r(7, 1), r(8, 1), r(1, 6), r(1, 7), r(1, 9)]; }")
    check(grid == [0x18, 0xA5, 0x18, 0x18, 0xA5, 0xB7], f"grid lines 1/8 of the dot pitch: at 8 pixels per dot, one line pixel per 8 {grid}")
    print("LCD contrast")
    bar = pg.evaluate("() => [...document.querySelectorAll('.bar-actions button')].filter(b => !b.closest('.pop')).map(b => b.id)")
    check(bar.index("btn-contrast") == bar.index("btn-pickup") + 1 and bar.index("btn-limiter") == bar.index("btn-contrast") + 1
          and bar.index("btn-keys") == bar.index("btn-limiter") + 1, f"MIDI CC Pickup, LCD Contrast, Limiter, Keys in that order {bar}")
    check(pg.evaluate("() => document.getElementById('contrast-pop').hidden"), "the slider is hidden at first")
    pg.click("#btn-contrast"); pg.wait_for_timeout(80)
    vis = pg.evaluate("() => { const p = document.getElementById('contrast-pop'), r = document.getElementById('contrast').getBoundingClientRect(); return [!p.hidden, r.height > r.width * 3]; }")
    check(vis == [True, True], f"clicking it shows a vertical slider {vis}")
    px = lambda: pg.evaluate("() => { const d = document.getElementById('lcd').getContext('2d').getImageData(0, 0, 1920, 512).data; return [d[(1 * 1920 + 1) * 4], d[(1 * 1920 + 1) * 4 + 1], d[(10 * 1920 + 1) * 4 + 1]]; }")
    pg.fill("#contrast", "100"); pg.wait_for_timeout(60); hi = px()
    pg.fill("#contrast", "0"); pg.wait_for_timeout(60); lo = px()
    check(hi[1] < 0x22 and lo[1] > 0x22 + (0xBD - 0x22) * 0.8 and pg.evaluate("() => document.getElementById('contrast-o').textContent") == "0", f"high contrast = darker dots, low = faint dots (dot green {hi[1]} / {lo[1]})")
    pg.click("#contrast-reset"); pg.wait_for_timeout(60)
    check(px()[:2] == [0x18, 0x22] and pg.evaluate("() => window.RS7000Panel.lcdContrast()") == 50, "reset = 50, the normal colours")
    pg.fill("#contrast", "80"); pg.mouse.click(5, 600); pg.wait_for_timeout(60)
    check(pg.evaluate("() => document.getElementById('contrast-pop').hidden"), "clicking elsewhere closes it")
    check(pg.evaluate("() => localStorage.getItem('rs7000.lcdContrast')") == "80", "the contrast is remembered")
    pg.evaluate("() => window.RS7000Panel.lcdContrast(50)")
    # Hue (round the colour circle at the same lightness, white at the top) and INV
    pg.click("#btn-contrast"); pg.wait_for_timeout(80)
    rgb3 = lambda y: pg.evaluate("(y) => { const d = document.getElementById('lcd').getContext('2d').getImageData(1, y, 1, 1).data; return [d[0], d[1], d[2]]; }", y)
    lum = lambda c: 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]
    base = rgb3(10)
    pg.fill("#lcd-hue", "30"); pg.wait_for_timeout(60); blue = rgb3(10)
    pg.fill("#lcd-hue", "60"); pg.wait_for_timeout(60); pink = rgb3(10)
    check(blue[2] > blue[0] and pink[0] > pink[1] and all(abs(lum(c) - lum(base)) < 40 for c in (blue, pink)),
          f"Hue turns the background round the colour circle at a similar lightness (green {base}, 30 {blue}, 60 {pink})")
    pg.fill("#lcd-hue", "100"); pg.wait_for_timeout(60); white = rgb3(10)
    check(min(white) >= 0xE8, f"Hue at the top = a white display {white}")
    pg.check("#lcd-inv"); pg.wait_for_timeout(60)
    inv_bg, inv_dot = rgb3(10), rgb3(1)
    check(lum(inv_bg) < 60 and lum(inv_dot) > 200, f"INV: light dots on a dark background (background {inv_bg}, dot {inv_dot})")
    check(pg.evaluate("() => [localStorage.getItem('rs7000.lcdHue'), localStorage.getItem('rs7000.lcdInv')]") == ["100", "1"], "hue and INV are remembered")
    pg.click("#contrast-reset"); pg.wait_for_timeout(60)
    check(rgb3(10) == [0xB7, 0xBD, 0x0D] and not pg.is_checked("#lcd-inv"), "reset = green, not inverted")
    pg.mouse.click(5, 600); pg.wait_for_timeout(60)
    n = len(got)
    x, y = center(pg, hit(pg, "stop")); pg.mouse.click(x, y); pg.wait_for_timeout(80)
    check(any(m.get("t") == "sw" and m.get("code") == 0x43 and m.get("down") for m in got[n:]), "key presses go to the emulator")

    print("MIDI CC Pickup / Web MIDI")
    bar = pg.evaluate("() => [...document.querySelectorAll('.bar-actions button')].map(b => b.id)")
    check("btn-pickup" in bar and "btn-ledtest" not in bar and "btn-reset" not in bar, f"MIDI CC Pickup button; no LED test or Reset knobs button {bar}")
    check(pg.evaluate("() => document.getElementById('btn-pickup').textContent") == "MIDI CC Pickup", "button label")
    check(any(m.get("t") == "pickup" and m.get("on") is False for m in got), "pickup state sent on connect")
    n = len(got); pg.click("#btn-pickup"); pg.wait_for_timeout(50)
    check([m for m in got[n:] if m.get("t") == "pickup"] == [{"t": "pickup", "on": True}] and pg.get_attribute("#btn-pickup", "aria-pressed") == "true", "clicking it turns pickup on in the emulator")
    # Limiter: right of LCD Contrast, "Limiter Off" / "Limiter On", sent on connect and on each click, remembered
    lim_label = lambda: pg.evaluate("() => document.getElementById('btn-limiter').textContent")
    check(lim_label() == "Limiter Off" and any(m.get("t") == "limiter" and m.get("on") is False for m in got), "Limiter Off at first, its state sent on connect")
    n = len(got); pg.click("#btn-limiter"); pg.wait_for_timeout(50)
    check(lim_label() == "Limiter On" and pg.get_attribute("#btn-limiter", "aria-pressed") == "true"
          and [m for m in got[n:] if m.get("t") == "limiter"] == [{"t": "limiter", "on": True}], "clicking it: Limiter On, sent to the emulator")
    check(pg.evaluate("() => localStorage.getItem('rs7000.limiter')") == "1" and "limiter on" in log_text(pg), "remembered, and logged")
    n = len(got); pg.click("#btn-limiter"); pg.wait_for_timeout(50)
    check(lim_label() == "Limiter Off" and [m for m in got[n:] if m.get("t") == "limiter"] == [{"t": "limiter", "on": False}], "and off again")
    pg.click("#midi-enable"); pg.wait_for_timeout(100)
    check(pg.evaluate("() => [...document.querySelectorAll('#midi-in option')].map(o => o.value)") == ["", "Ctl"], "MIDI IN lists the browser's inputs")
    pg.select_option("#midi-in", "Ctl"); pg.select_option("#midi-out-a", "Synth"); pg.wait_for_timeout(50)
    n = len(got)
    pg.evaluate("() => { __midi.inp.onmidimessage({ data: new Uint8Array([0xB0, 74, 10]) }); __midi.inp.onmidimessage({ data: new Uint8Array([0xF8]) }); }"); pg.wait_for_timeout(80)
    check({"t": "midi", "b": [0xB0, 74, 10]} in got[n:], "controller CC goes to the emulator's MIDI IN")
    check("midi in B0 4A 0A" in log_text(pg) and "midi in F8" not in log_text(pg), "MIDI logged, clock bytes not")
    sockets[0].send(json.dumps({"t": "midi", "port": "A", "b": [0xB0, 7, 100]})); sockets[0].send(json.dumps({"t": "midi", "port": "B", "b": [0x90, 60, 1]})); pg.wait_for_timeout(80)
    check(pg.evaluate("() => __midi.out.sent") == [[0xB0, 7, 100]], "OUT A goes to the chosen output, OUT B (none chosen) nowhere")
    # timed messages (docs/TIMING.md): whole messages, each with a Web MIDI time stamp at its emulated time + a steady offset
    pg.evaluate("() => { __midi.out.sent = []; __midi.out.ts = []; }")
    sockets[0].send(json.dumps({"t": "midi", "port": "A", "b": [0x90, 60, 100, 0x90, 64, 100, 0xF8], "m": [[3, 1000.0], [3, 1000.64], [1, 1010.0]]}))
    pg.wait_for_timeout(80)
    off1 = pg.evaluate("() => window.RS7000Panel.midiTiming().off")
    sockets[0].send(json.dumps({"t": "midi", "port": "A", "b": [0xF8], "m": [[1, 1012.0]]}))     # (arrives late: sent at once, the offset stays)
    pg.wait_for_timeout(80)
    sent = pg.evaluate("() => __midi.out.sent"); ts = pg.evaluate("() => __midi.out.ts"); mt = pg.evaluate("() => window.RS7000Panel.midiTiming()")
    check(sent == [[0x90, 60, 100], [0x90, 64, 100], [0xF8], [0xF8]], f"timed MIDI: split into whole messages ({sent})")
    ok = len(ts) == 4 and all(t is not None for t in ts)
    if ok:
        d = [ts[i] - ts[0] for i in range(4)]
        ok = abs(d[1] - 0.64) < 0.01 and abs(d[2] - 10.0) < 0.01 and d[3] > d[2] and mt["latency"] == 30 and mt["off"] == off1
    check(ok, f"timed MIDI: time stamps keep the emulated spacing ({ts}, {mt})")
    pg.click("#btn-pickup"); pg.wait_for_timeout(30)
    pg.reload(); pg.wait_for_timeout(300)
    check(pg.evaluate("() => document.getElementById('midi-in').value") == "Ctl" and pg.get_attribute("#btn-pickup", "aria-pressed") == "false", "port choice and pickup state remembered")
    if shots: pg.screenshot(path=str(shots / "connected.png"), full_page=True)
    # ---- colours (UI colour spec)
    pg2 = b.new_page(viewport={"width": 1500, "height": 1300}); pg2.goto(PAGE.as_uri()); pg2.wait_for_timeout(300)
    cs = lambda js: pg2.evaluate(js)
    rgb = lambda h: "rgb(%d, %d, %d)" % (int(h[1:3], 16), int(h[3:5], 16), int(h[5:7], 16))
    check(cs("() => getComputedStyle(document.querySelector('#panel .body')).fill") == rgb("#B0ACA3"), "body #B0ACA3")
    check(cs("() => getComputedStyle(document.querySelector('#panel .lcd-back')).fill") == rgb("#B7BD0D"), "LCD background #B7BD0D")
    fillof = lambda sel: cs("() => getComputedStyle(document.querySelector('%s')).fill" % sel)
    strokeof = lambda sel: cs("() => getComputedStyle(document.querySelector('%s')).stroke" % sel)
    check(cs("() => !document.getElementById('t_path121') && !document.getElementById('t_path127') && !document.getElementById('t_path132')"), "no Yamaha emblem or word")
    check(fillof("#t_path45") == rgb("#242935") and fillof("#b_path56") == rgb("#242935"), "printing (MASTER EFFECT bar, card-slot line) #242935")
    check(strokeof("#t_path37") == rgb("#000000") and strokeof("#t_path39") == rgb("#000000") and fillof("#b_path55") == rgb("#000000"), "case outline and card slot stay black")
    check(fillof("#panel .lcd-box") == rgb("#242935"), "box round the LCD #242935")
    check(fillof("#t_path133") == rgb("#62686F") and fillof("#t_path220") == rgb("#62686F") and fillof("#t_path177") == rgb("#62686F"), "the bars inside the LCD box #62686F")
    card_h = cs("() => +document.querySelector('#card rect').getAttribute('height')")
    card_y = cs("() => +document.querySelector('#card rect').getAttribute('y')")
    c = cs("() => window.PANEL.card")
    check(abs(c["y"] - 689.52) < 0.05 and abs(card_h - (c["h"] + 7) * 2 / 3) < 0.02 and abs(card_y + card_h - (c["y"] - 1.5 + c["h"] + 7)) < 0.02,
          f"SmartMedia card in the slot under the CARD label ({card_y}, {card_h})")
    vb = cs("() => { const v = document.getElementById('panel').viewBox.baseVal; return [v.y, v.height]; }")
    check(abs(vb[0] + vb[1] - 702.5) < 0.1, f"the panel ends just below the case edge (y {vb[0] + vb[1]})")
    # the toolbar sits inside the panel, in the strip above MASTER EFFECT, left of the RS7007 badge
    tb = pg2.evaluate("""() => { const s = document.getElementById('panel'), m = s.getScreenCTM().inverse(), pt = s.createSVGPoint();
        const u = (x, y) => { pt.x = x; pt.y = y; const q = pt.matrixTransform(m); return [q.x, q.y]; };
        const r = [...document.querySelectorAll('#bar button, #bar .status')].filter(e => e.offsetParent).map(e => e.getBoundingClientRect());
        const a = u(Math.min(...r.map(q => q.left)), Math.min(...r.map(q => q.top))), b = u(Math.max(...r.map(q => q.right)), Math.max(...r.map(q => q.bottom)));
        return [a[0], a[1], b[0], b[1], !!document.querySelector('header'), document.getElementById('bar').closest('#wrap') !== null]; }""")
    check(tb[0] >= 66 and tb[1] >= 203 and tb[2] <= 616 and tb[3] <= 227 and not tb[4] and tb[5],
          f"toolbar inside the panel above MASTER EFFECT, no page header ({[round(v, 1) for v in tb[:4]]})")
    lr = pg2.evaluate("""() => { const s = document.getElementById('panel'), m = s.getScreenCTM().inverse(), pt = s.createSVGPoint();
        const u = (x) => { pt.x = x; pt.y = 0; return pt.matrixTransform(m).x; };
        const b = document.querySelector('#bar .bar-actions button').getBoundingClientRect(), st = document.getElementById('status').getBoundingClientRect();
        return [u(b.left), u(st.left), u(st.right), document.getElementById('status-text').textContent]; }""")
    check(abs(lr[0] - 78.46) < 0.6 and lr[1] > 500 and lr[2] <= 614.5 and lr[3] == "Disconnected",
          f"buttons start at the MASTER EFFECT bar's left edge, the status (Disconnected) is at the right end ({[round(v, 1) if isinstance(v, float) else v for v in lr]})")
    lb = pg2.evaluate("() => { const f = document.querySelector('#panel .lcd-back').getBoundingClientRect(), c = document.getElementById('lcd').getBoundingClientRect(); return [f.left, f.top, f.right, f.bottom, c.left, c.top, c.right, c.bottom]; }")
    check(lb[4] - lb[0] >= 1.5 and lb[2] - lb[6] >= 1.5 and lb[5] - lb[1] >= 1.5 and lb[3] - lb[7] >= 1.5, f"pixel grid sits at least 1.5 px inside the LCD outline {[round(v, 1) for v in lb]}")
    check(cs("() => getComputedStyle(document.querySelector('#panel .lcd-back')).stroke") == rgb("#000000"), "LCD outline black")
    check(abs(pg2.evaluate("() => window.PANEL.lcd.w") / 190.1 - 1.33) < 0.01, "LCD is 33 % larger than the original window (190.1 -> 252.8 units)")
    # lit: the LED's colour; unlit: a near-black fill of its own (a fill, not a CSS filter: WebKit ignores filters on SVG
    # shapes, so a filter-dimmed LED looked lit in Safari and on the iPad)
    lamp_fill = "(a) => { const g = document.getElementById('led-' + a[0]), was = g.classList.contains('on'); g.classList.toggle('on', a[1]); const f = getComputedStyle(g.querySelector('.lamp')).fill; g.classList.toggle('on', was); return f; }"
    def luma(css):
        r, g, b = (int(v) for v in re.findall(r"\d+", css)[:3]); return (0.2126 * r + 0.7152 * g + 0.0722 * b) / 255
    for ids, col in (((0xA0, 0x68, 0x69, 0x88, 0x89, 0x83, 0x84, 0x95, 0x22, 0x23, 0x24, 0x25), "#83F600"),
                     ((0x7B, 0x7C, 0x6A, 0x6F, 0x8D, 0x8F, 0x7D, 0x7F, 0x9A, 0x9F), "#FFDA00"),
                     ((0x90, 0x94, 0x00, 0x17, 0x70, 0x78, 0x79, 0x85, 0x86, 0x80), "#FF462A")):
        lit = {pg2.evaluate(lamp_fill, [i, True]) for i in ids}
        dark = {pg2.evaluate(lamp_fill, [i, False]) for i in ids}
        check(lit == {rgb(col)}, f"lit LEDs {[hex(i) for i in ids][:3]}... are {col} ({lit})")
        check(len(dark) == 1 and luma(next(iter(dark))) < 0.15, f"unlit LEDs {[hex(i) for i in ids][:3]}... are near black ({dark})")
    check(cs("() => getComputedStyle(document.querySelector('#panel .seg')).fill") != "", "segments styled")
    pg2.evaluate("() => document.getElementById('led-144').classList.add('on')"); pg2.wait_for_timeout(200)     # after the short fade-in
    check(cs("() => getComputedStyle(document.querySelector('#led-144 .glow')).opacity") == "0.5", "a lit LED's glow at half strength")
    pg2.evaluate("() => { const s = document.querySelectorAll('#panel .seg')[0]; s.classList.add('on'); }")
    check(cs("() => getComputedStyle(document.querySelector('#panel .seg.on')).fill") == rgb("#EC0823"), "lit 7-segment red #EC0823 (not the LED red)")
    face = lambda id: cs("() => getComputedStyle(document.querySelector('#panel .face[data-face=\"%s\"]')).fill" % id)
    # pressed: black 25 % lighter, white 25 % darker, gray (and the pads) 50 % darker
    for id, up, dn in (("sec_a", "#000000", "#1C1C1C"), ("shift", "#FFFFFF", "#BFBFBF"), ("track1", "#63645F", "#4E4F4B"),
                       ("pad1", "#63645F", "#4E4F4B"), ("play", "#FFFFFF", "#BFBFBF"), ("save", "#000000", "#1C1C1C"), ("track5", "#FFFFFF", "#BFBFBF")):
        check(face(id) == rgb(up), f"button {id} up colour {up} ({face(id)})")
        pg2.evaluate("(id) => document.querySelector('#panel .face[data-face=\"' + id + '\"]').classList.add('down')", id)
        check(face(id) == rgb(dn), f"button {id} down colour {dn} ({face(id)})")
    check(cs("() => getComputedStyle(document.querySelector('#panel .cap')).fill") == rgb("#000000"), "pot caps black")
    check(cs("() => getComputedStyle(document.querySelector('#panel .ptr line')).stroke") == rgb("#FFFFFF"), "pot indicator white")
    check(cs("() => getComputedStyle(document.querySelector('#ptr-rec_vol line')).stroke") == rgb("#FF462A")
          and cs("() => getComputedStyle(document.querySelector('#ptr-master_vol line')).stroke") == rgb("#FFFFFF"), "REC VOLUME's pointer red, MASTER VOLUME's white")
    check(cs("() => document.querySelectorAll('#panel .cap.enc-body').length") == 4, "four black encoder bodies")
    check(cs("() => [...document.querySelectorAll('#panel .cap.enc-body')].every(e => +e.getAttribute('r') <= 11)"), "encoder body within the knob cap size, so the outer ring is left unfilled")
    for id in ("keyboard", "arpeggio", "scene", "memory1", "memory2", "memory3", "memory4", "memory5", "mixer"):
        fills = pg2.evaluate("""(id) => [document.querySelector('#panel .face[data-face="' + id + '"]'),
            ...document.querySelectorAll('#panel [data-faceart="' + id + '"]')].map(e => getComputedStyle(e).fill)""", id)
        check(set(fills) == {rgb("#000000")}, f"{id}: face and face-art all black ({fills})")
    # pressing PAD 1 must only move PAD 1
    pg3 = b.new_page(viewport={"width": 1500, "height": 1300}); pg3.goto(PAGE.as_uri()); pg3.wait_for_timeout(300)
    px, py = center(pg3, hit(pg3, "pad1")); pg3.mouse.move(px, py); pg3.mouse.down(); pg3.wait_for_timeout(80)
    downs = pg3.evaluate("() => [...document.querySelectorAll('#panel .down')].map(e => e.dataset.face || e.dataset.faceart || e.dataset.press || e.dataset.id || e.tagName)")
    check(downs and set(downs) <= {"pad1"} and "memory4" not in downs, f"PAD 1 press leaves every other key up ({downs})")
    check("pad1" in downs, "PAD 1 face goes down")
    pg3.mouse.up()

    print("MASTER EFFECT knobs and type remembered")
    mx, my = center(pg, hit(pg, "me1")); pg.mouse.move(mx, my)
    for _ in range(5): pg.mouse.wheel(0, -100)
    pg.wait_for_timeout(80)
    me1 = pg.evaluate("() => +document.querySelector('#hw-pots .pot[data-slot=\"6\"] input').value") * 2
    fx_saved = pg.evaluate("() => localStorage.getItem('rs7000.fx')")
    check(me1 > 20 and fx_saved == "1", f"MASTER EFFECT 1 turned up ({me1}), the effect type (D-FILTER = 1) is remembered ({fx_saved})")
    sent4 = []
    def on_ws4(ws):
        ws.on_message(lambda m: sent4.append(json.loads(m)))
        ws.send(json.dumps({"t": "pots", "v": [0] * 24}))         # an emulator just started: every pot at 0
    pg4 = pg; pg4.route_web_socket("ws://127.0.0.1:8766", on_ws4)    # the same browser profile, reloaded = a restart
    pg4.goto("about:blank"); pg4.goto("file://" + str(PAGE)); pg4.wait_for_timeout(300)
    raw4 = lambda s: pg4.evaluate(f"() => +document.querySelector('#hw-pots .pot[data-slot=\"{s}\"] input').value") * 2
    check(abs(raw4(6) - me1) <= 2, f"a new page starts with MASTER EFFECT 1 where it was left ({raw4(6)} / {me1})")
    pg4.fill("#ws-url", "ws://127.0.0.1:8766"); pg4.click("#ws-go"); pg4.wait_for_timeout(400)
    st = [m for m in sent4 if m.get("t") == "state"]
    check(st and abs(st[0]["pots"][6] - me1) <= 2 and st[0]["fx"] == 1 and st[0]["sw"][9] & 0x02, f"its state on connect carries the knob and the effect type ({st[0]['pots'][6] if st else None}, fx {st[0]['fx'] if st else None})")
    check(abs(raw4(6) - me1) <= 2, f"the emulator's 'pots' at connect does not move the MASTER EFFECT knobs ({raw4(6)})")
    check(raw4(5) == 0, "... but does move the others (CUTOFF to 0)")

    print("touch: tap zones, full screen on an iPad mini")
    pg5 = b.new_page(viewport={"width": 1133, "height": 744}); pg5.goto(PAGE.as_uri()); pg5.wait_for_timeout(300)
    pg5.click("#btn-full"); pg5.wait_for_timeout(200)
    z = pg5.evaluate("""() => { const r = (id) => document.querySelector(`#panel .hit[data-id="${id}"]`).getBoundingClientRect();
        const a = r('memory1'), c = r('memory2'), x = (a.right + c.left) / 2 - 1, y = a.top + a.height / 2;
        const e = document.elementFromPoint(x, y), s = document.getElementById('panel'), w = s.getBoundingClientRect().width / s.viewBox.baseVal.width;
        const zs = [...document.querySelectorAll('#panel #zones-full .zone')].map((q) => { const b = q.getBoundingClientRect(); return Math.min(b.width, b.height); });
        return [e.getAttribute('class'), e.dataset.id, zs.length, Math.min(...zs), w]; }""")
    check(z[0] == "zone" and z[1] == "memory1", f"a tap between MEMORY 1 and 2 lands in MEMORY 1's tap zone ({z[:2]})")
    check(z[2] == 78 and z[3] >= 41, f"78 tap zones, the smallest {z[3]:.1f} pt on an iPad mini (scale {z[4]:.3f})")
    n0 = len(log_text(pg5).splitlines())
    pg5.mouse.click(*pg5.evaluate("""() => { const a = document.querySelector('#panel .hit[data-id="memory1"]').getBoundingClientRect(),
        c = document.querySelector('#panel .hit[data-id="memory2"]').getBoundingClientRect(); return [(a.right + c.left) / 2 - 1, a.top + a.height / 2]; }"""))
    pg5.wait_for_timeout(60)
    check("sw 0x2A MEMORY 1 down" in "\n".join(log_text(pg5).splitlines()[n0:]), "... and presses MEMORY 1")
    vis = pg5.evaluate("() => ['#bar', '#bar-handle', '#card', '#btn-card', '#btn-drawer'].map((q) => getComputedStyle(document.querySelector(q)).display)")
    check(vis[0] == "none" and vis[1] == "block" and vis[2] == "none" and vis[4] == "none",
          f"full screen: the toolbar folds into its button, the card slot and the Hardware view button are gone ({vis})")
    pg5.click("#bar-handle"); pg5.wait_for_timeout(60)
    check(pg5.evaluate("() => getComputedStyle(document.getElementById('bar')).display") == "flex", "the button opens the toolbar")
    pg5.click("#btn-card"); pg5.wait_for_timeout(60)
    check(pg5.evaluate("() => document.getElementById('btn-card').textContent") == "Card in" and "card inserted" in log_text(pg5), "the toolbar's Card button inserts the card")
    pg5.mouse.click(400, 300); pg5.wait_for_timeout(60)
    check(pg5.evaluate("() => getComputedStyle(document.getElementById('bar')).display") == "none", "a tap elsewhere folds the toolbar again")
    where = """() => { const s = document.getElementById('panel'), m = s.getScreenCTM().inverse(), pt = s.createSVGPoint();
        const u = (el) => { const r = el.getBoundingClientRect(); pt.x = r.left + r.width / 2; pt.y = r.top + r.height / 2; const q = pt.matrixTransform(m); return [Math.round(q.x * 10) / 10, Math.round(q.y * 10) / 10]; };
        return [u(document.querySelector('#panel .hit[data-id="track_select"]')), u(document.querySelector('#panel .face[data-face="track_select"]')),
                u(document.querySelector('#panel .ts-move path')), u(document.getElementById('badge'))]; }"""
    full_at = pg5.evaluate(where)
    check(pg5.evaluate("() => getComputedStyle(document.getElementById('t_rs7007_path261')).display") == "none", "full screen: the badge without its small print")
    check(abs(full_at[0][0] - 83) < 0.3 and abs(full_at[0][1] - 649.5) < 0.3 and abs(full_at[1][0] - 83) < 0.3, f"full screen: TRACK SELECT sits left of MUTE/SOLO ({full_at[:2]})")
    pg5.click("#bar-handle"); pg5.click("#btn-full"); pg5.wait_for_timeout(200)
    hw_at = pg5.evaluate(where)
    check(abs(hw_at[0][0] - 108.4) < 0.3 and abs(hw_at[0][1] - 675.2) < 0.3, f"... and under it, as on the hardware, outside full screen ({hw_at[0]})")
    small = pg5.evaluate("() => getComputedStyle(document.getElementById('t_rs7007_path261')).display")
    check(abs(full_at[3][0] - hw_at[3][0] - 1.5) < .6 and small != "none", f"the badge keeps its place and size; its small print shows outside full screen ({hw_at[3]}, {full_at[3]}, {small})")

    b.close()


print(f"{checks} checks, {fails} failures")
sys.exit(1 if fails else 0)
