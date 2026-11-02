#!/usr/bin/env python3
"""The native panel window (rs7000_boot --panel-native) driven with simulated mouse and keyboard input.

    python3 ui/tests/native_panel_test.py BUILD/rs7000_boot real.bin [style.bin wave.bin]
    python3 ui/tests/native_panel_test.py "wine BUILD-WIN/rs7000_boot.exe" real.bin ...     (the Windows build)

Needs Xvfb, xdotool and openbox + wmctrl (sudo apt install xvfb xdotool openbox wmctrl).  Starts a virtual display,
boots the OS with the window open, clicks / drags / types into it and checks the inputs the emulator logs
(--panel-log), then closes the window and checks that the run ends.
"""
import json, math, os, pathlib, re, shlex, signal, subprocess, sys, tempfile, time

ROOT = pathlib.Path(__file__).resolve().parents[2]
fails = checks = 0


def check(c, what):
    global fails, checks
    checks += 1
    print(("  ok   " if c else "  FAIL ") + what)
    if not c: fails += 1


def sh(*a): return subprocess.run(a, capture_output=True, text=True).stdout


class Win:
    def __init__(self):
        for _ in range(150):
            ids = sh("xdotool", "search", "--name", "^RS7007$").split()
            if ids: break
            time.sleep(0.2)
        self.wid = ids[-1]
        g = sh("xdotool", "getwindowgeometry", self.wid)
        self.ww, self.wh = map(int, re.search(r"Geometry: (\d+)x(\d+)", g).groups())
        src = (ROOT / "src" / "native_panel_assets.cpp").read_text()
        self.idx = json.loads(json.loads(src[src.find("index_json[] = ") + 15:src.rfind(";")]))
        self.hits = {h["id"]: h for h in self.idx["hits"]}

    def scr(self, u, v):
        i = self.idx; vx, vy = i["view"][:2]; S = i["scale"]; W, H = i["size"]
        z = self.zoom(); ox = round((self.ww - W * z) / 2); oy = round((self.wh - H * z) / 2)   # the toolbar is in the panel
        return int(ox + (u - vx) * S * z), int(oy + (v - vy) * S * z)

    def zoom(self):
        W, H = self.idx["size"]
        return min(self.ww / W, self.wh / H)

    def su(self, u): return u * self.idx["scale"] * self.zoom()      # panel units -> pixels
    def fy(self, v):                                                  # panel y -> window y, unrounded (as the window computes it)
        i = self.idx; W, H = i["size"]; z = self.zoom()
        return round((self.wh - H * z) / 2) + (v - i["view"][1]) * i["scale"] * z

    def centre(self, id):
        h = self.hits[id]
        return self.scr(h["cx"], h["cy"]) if h["shape"] == "circle" else self.scr(h["x"] + h["w"] / 2, h["y"] + h["h"] / 2)

    def move(self, x, y): sh("xdotool", "mousemove", "--window", self.wid, str(x), str(y)); time.sleep(0.05)


def main():
    exe = shlex.split(sys.argv[1]); flash = sys.argv[2]; extra = []
    if len(sys.argv) > 4: extra = ["--style-rom", sys.argv[3], "--swp-wave-image", sys.argv[4]]
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="native_panel_"))
    (tmp / "card").mkdir(); (tmp / "card" / "HELLO.TXT").write_text("hi\n")
    # the last session left MULTI COMP and the four MASTER EFFECT knobs at 200 / 40 / 128 / 0
    (tmp / "rs7000_panel.ini").write_text("fx=3\nmfx1=200\nmfx2=40\nmfx3=128\nmfx4=0\nlimiter=1\n")
    xvfb = subprocess.Popen(["Xvfb", ":93", "-screen", "0", "1600x1300x24"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    os.environ["DISPLAY"] = ":93"
    time.sleep(1)
    wm = subprocess.Popen(["openbox"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.5)
    logf = tmp / "run.log"
    emu = subprocess.Popen(exe + [flash, "--cold"] + extra + ["--key", "27@250M+3M", "--max", "0", "--peek", "P:8C507F68:10@300M", "--realtime", "--panel-native", "--panel-log",
                                                           "--card", str(tmp / "card")], cwd=tmp, stdout=open(logf, "w"), stderr=subprocess.STDOUT)
    try:
        w = Win()
        time.sleep(8)                                         # boot
        log = lambda: logf.read_text(errors="replace")
        n0 = [0]
        def mark(): n0[0] = len(log())
        def new(): return log()[n0[0]:]
        def click_at(x, y, button=1): w.move(x, y); sh("xdotool", "click", str(button)); time.sleep(0.4)
        print("keys")
        mark(); x, y = w.centre("play"); w.move(x, y); sh("xdotool", "mousedown", "1"); time.sleep(0.15); sh("xdotool", "mouseup", "1"); time.sleep(0.4)
        check("sw 0x44 down" in new() and "sw 0x44 up" in new(), "click PLAY: down and up")
        mark(); click_at(*w.centre("track_select"), 3); check("sw 0x04 down" in new() and "sw 0x04 up" not in new(), "right-click latches TRACK SELECT")
        mark(); click_at(*w.centre("track_select"), 3); check("sw 0x04 up" in new(), "right-click again releases it")
        print("knobs, encoders, selector, pads")
        mark(); x, y = w.centre("cutoff"); w.move(x, y); sh("xdotool", "mousedown", "1")
        for i in range(10): w.move(x, y - 8 * (i + 1))
        sh("xdotool", "mouseup", "1"); time.sleep(0.4)
        v = [int(a) for a in re.findall(r"pot 5 = (\d+)", new())]
        check(len(v) >= 3 and v[-1] > v[0], f"dragging CUTOFF up raises pot 5 ({v[:1]} .. {v[-1:]})")
        mark(); x, y = w.centre("enc2"); w.move(x, y); sh("xdotool", "click", "4"); time.sleep(0.3); sh("xdotool", "click", "5"); time.sleep(0.4)
        check("encoder 1 +1" in new() and "encoder 1 -1" in new(), "scroll on ENCODER 2: +1, -1")
        mark(); x, y = w.centre("enc1"); w.move(x, y); sh("xdotool", "mousedown", "1")
        for i in range(12): sh("xdotool", "mousemove_relative", "--", "12", "0"); time.sleep(0.03)
        sh("xdotool", "mouseup", "1"); time.sleep(0.4)
        st = sum(int(a) for a in re.findall(r"encoder 0 \+(\d+)", new()))
        check(st >= 5, f"dragging ENCODER 1 right turns it up ({st} detents)")
        mark(); x, y = w.centre("enc3"); w.move(x + 8, y); sh("xdotool", "mousedown", "1"); time.sleep(1.2); sh("xdotool", "mouseup", "1"); time.sleep(0.4)
        st = sum(int(a) for a in re.findall(r"encoder 2 \+(\d+)", new()))
        check(st >= 4, f"press-and-hold on the right half of ENCODER 3 spins it up ({st})")
        mark(); s = w.idx["selector"]; a = math.radians(s["ang0"] - 2 * s["step"])
        click_at(*w.scr(s["x"] + 10 * math.cos(a), s["y"] - 10 * math.sin(a)))
        check("sw 0x4A down" in new() and "sw 0x4B up" in new(), "effect type selector from MULTI COMP to position 2 (0x4A)")
        mark(); h = w.hits["pad1"]; click_at(*w.scr(h["x"] + h["w"] / 2, h["y"] + h["h"] * 0.12))
        m = re.search(r"pad 0 down vel (\d+)", new()); check(bool(m) and int(m.group(1)) > 100, f"a click near the top of PAD 1 is a hard hit ({m.group(1) if m else None})")
        print("keyboard, card, toolbar")
        mark()
        for k in ("space", "a", "q", "m", "BackSpace", "F6", "F12", "Tab", "bracketleft", "semicolon", "Right", "ctrl+Up"): sh("xdotool", "key", "--window", w.wid, k)
        time.sleep(0.5)
        t = new()
        check("pad 0 down vel 100" in t and "pad 0 up" in t, "Space = PAD 1 at velocity 100")
        check("sw 0x08 down" in t and "sw 0x08 up" in t, "A = TRACK 1")
        check(all(f"sw 0x{c:02X} down" in t for c in (0x05, 0x17, 0x02, 0x28, 0x22, 0x3D, 0x42, 0x45)),
              "Q = SECTION A, M = TRACK 16, Backspace = TRANSPOSE, F6 = STORE, F12 = MEMORY 5, Tab = PATT CHAIN, [ = RTZ, ; = REWIND")
        check("encoder 0 +1" in t and "encoder 1 +1" in t and "encoder 1 +10" not in t, "Right = encoder 1 +1, Ctrl+Up = encoder 2 +1 (no x10)")
        check("sw 0x04 down" in t and "sw 0x04 up" in t, "Ctrl = TRACK SELECT")
        mark(); click_at(*w.centre("enc4")); time.sleep(0.3); t = new()
        check("sw 0x3B down" in t and "sw 0x3B up" in t and "encoder 3" not in t, "clicking ENCODER 4 presses F4")
        mark(); click_at(*w.centre("card")); check("card ejected" in new(), "clicking the slot ejects the card")
        mark(); click_at(*w.centre("card")); check("card inserted" in new(), "and inserts it again")
        bars = re.findall(r"toolbar: (.*)", log())
        bar = {m.group(1).strip(): (int(m.group(2)), int(m.group(3))) for m in re.finditer(r"([A-Za-z ]+?) @(\d+),(\d+)", bars[-1].strip())} if bars else {}
        bx0, by0, bx1, by1 = w.idx["bar"]
        inside = all(w.scr(bx0, by0)[0] <= x <= w.scr(bx1, by1)[0] and w.scr(bx0, by0)[1] <= y <= w.scr(bx1, by1)[1] for x, y in bar.values())
        check(bool(bar) and inside, f"the toolbar is inside the panel, in the strip above MASTER EFFECT ({bar})")
        check(bar and list(bar)[0] == "Piano Roll", "the buttons are in the page's order, starting at the left")
        check(list(bar)[:3] == ["Piano Roll", "MIDI CC Pickup", "LCD Contrast"] and list(bar)[-1] == "Keys" and "LED test" not in bar and "Reset knobs" not in bar,
              f"the toolbar has the page's buttons: Piano Roll, MIDI CC Pickup, LCD Contrast, Limiter, Keys ({list(bar)})")
        mark(); click_at(*bar.get("MIDI CC Pickup", (0, 0))); check("midi cc pickup on" in new(), "toolbar: MIDI CC Pickup on")
        mark(); click_at(*bar.get("MIDI CC Pickup", (0, 0))); check("midi cc pickup off" in new(), "and off")
        check("panel input: limiter on" in log(), "the Limiter comes on from the settings file")
        lim = [k for k in bar if k.startswith("Limiter")]
        mark(); click_at(*bar.get(lim[0] if lim else "", (0, 0))); check("limiter off" in new(), "toolbar: Limiter turns it off")
        # LCD Contrast popup: 6 px under the button, 10 px padding, numbers 16 + 8, slider 160 px; INV 8 px below the labels
        cx, cy = bar.get("LCD Contrast", (0, 0)); bh = round(w.su(13.5)); btop = round(w.fy((by0 + by1) / 2) - bh / 2)
        top = btop + bh + 6; pw = 2 * 46 + 14 + 20; px = cx - pw // 2
        col0 = px + 10 + 23; sl = top + 10 + 16 + 8
        mark(); click_at(cx, cy); w.move(col0, sl + 40); sh("xdotool", "click", "1"); time.sleep(0.4)
        t = new(); check("lcd contrast 75 hue 0 inv 0" in t, f"LCD Contrast: a click on the slider sets the contrast (75) {re.findall(r'lcd contrast[^\\n]*', t)}")
        inv_y = sl + 160 + 8 + 14 + 8 + 9
        mark(); click_at(cx - 10, inv_y); check("lcd contrast 75 hue 0 inv 1" in new(), "and INV inverts the display")
        mark(); sh("xdotool", "key", "--window", w.wid, "Escape"); time.sleep(0.4)
        check("sw 0x" not in "".join(new()), "Esc closes the popup without pressing EXIT")
        print("closing")
        sh("wmctrl", "-c", "RS7007")
        try: emu.wait(30); ended = True
        except subprocess.TimeoutExpired: ended = False
        check(ended, "closing the window ends the run")
        check("interrupted: saving" in log() or "stopped:" in log(), "and the emulator shuts down normally")
        t = log()                                             # (the emulator's own lines are written when it ends)
        check("sw 0x4B down" in t, "the effect type comes back from the settings file (MULTI COMP, 0x4B)")
        check(all(f"slot {s} -> {v} at" in t for s, v in ((6, 200), (14, 40), (22, 128), (7, 0))), "the four MASTER EFFECT knobs are turned back to 200 / 40 / 128 / 0")
        m = re.search(r"peek P: (.*) \|", t)
        check(bool(m) and m.group(1).split()[1::2][:4] == ["53", "14", "40", "01"],
              f"and the OS's MULTI COMP values follow them, as when the knobs are turned (53 14 40 01: {m.group(1) if m else None})")
        ini = (tmp / "rs7000_panel.ini").read_text() if (tmp / "rs7000_panel.ini").exists() else ""
        check("limiter=0" in ini and "\nlimiter on" in t and "\nlimiter off" in t, "the emulator switched its limiter on and off, and the setting is saved")
        check("lcd_contrast=75" in ini and "lcd_inv=1" in ini, "the LCD contrast and INV are saved")
        check("fx=2" in ini and "mfx1=200" in ini and "mfx4=0" in ini, "the window settings are saved, with the MASTER EFFECT knobs")
    finally:
        if emu.poll() is None: emu.send_signal(signal.SIGINT); time.sleep(3); emu.kill()
        wm.kill(); xvfb.kill()
    print(f"{checks} checks, {fails} failed")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
