#!/usr/bin/env python3
"""End to end: the real rs7000_boot (C++ emulator) serving the real UI page, driven by headless Chromium.

    python3 ui/tests/e2e_emulator.py BUILD/rs7000_boot flash.bin

Needs the 4 MB flash image (not shipped) and `pip install playwright` with a Chromium (PLAYWRIGHT_BROWSERS_PATH).
Checks that the page connects on its own, receives the LCD, the card state and LED/panel state from the emulator, and
that what the user does on the page arrives in the emulator (read back from its --panel-log lines and end-of-run
statistics)."""
import os, pathlib, re, shutil, signal, subprocess, sys, tempfile, threading, time
from playwright.sync_api import sync_playwright

HERE = pathlib.Path(__file__).resolve().parent
PAGE = HERE.parent / "dist" / "rs7000_panel.html"
fails = 0; checks = 0


def check(cond, what):
    global fails, checks
    checks += 1
    if not cond:
        fails += 1; print("  FAIL", what)


class Emu:
    def __init__(self, exe, flash, extra):
        self.lines = []; self.err = []
        self.p = subprocess.Popen([exe, flash, "--max", "12000000", "--panel-port", "0", "--panel-html", str(PAGE), "--panel-log"] + extra,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)
        threading.Thread(target=lambda: [self.lines.append(l.rstrip("\n")) for l in self.p.stdout], daemon=True).start()
        threading.Thread(target=lambda: [self.err.append(l.rstrip("\n")) for l in self.p.stderr], daemon=True).start()

    def wait_for(self, pat, timeout=60):
        end = time.time() + timeout
        while time.time() < end:
            for l in self.lines:
                m = re.search(pat, l)
                if m: return m
            time.sleep(0.05)
        return None

    def has(self, text): return any(text in l for l in self.lines)

    def stop(self):
        self.p.send_signal(signal.SIGINT)
        try: self.p.wait(30)
        except subprocess.TimeoutExpired: self.p.kill()
        time.sleep(0.2)


def click_card(pg):
    x, y = pg.evaluate("() => { const r = document.querySelector('#panel .hit.card-hit').getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; }")
    pg.mouse.move(x, y); pg.mouse.down(); pg.wait_for_timeout(40); pg.mouse.up()


def page_log(pg): return pg.evaluate("() => window.RS7000Panel.logText()")     # the page keeps the log without showing it


def session(b, exe, flash, extra, body):
    emu = Emu(exe, flash, extra)
    try:
        m = emu.wait_for(r"panel: open http://127\.0\.0\.1:(\d+)/")
        check(m is not None, "the emulator reports the panel URL")
        if not m: return emu
        port = int(m.group(1))
        check(emu.wait_for(r"panel: CPU stopped") is not None, "the CPU run finished and the panel stayed up")
        pg = b.new_page(viewport={"width": 1700, "height": 1300})
        errs = []
        pg.on("pageerror", lambda e: errs.append(str(e)))
        pg.on("console", lambda m: errs.append(m.text) if m.type == "error" else None)
        pg.goto(f"http://127.0.0.1:{port}/")                     # redirected to /?ws=ws://127.0.0.1:PORT/
        pg.wait_for_timeout(800)
        check("ws=ws" in pg.url, "a bare GET / is redirected so the page knows where to connect")
        check(pg.evaluate("() => document.querySelector('.status').dataset.state") == "live", "the page shows a live connection")
        body(pg, emu, errs)
        pg.close()
    finally:
        emu.stop()
    return emu


def main():
    exe, flash = sys.argv[1], sys.argv[2]
    card = tempfile.mkdtemp(prefix="e2e_card_")
    pathlib.Path(card, "HELLO.TXT").write_text("hello\n")

    def with_card(pg, emu, errs):
        print("emulator -> page")
        log = page_log(pg)
        check("lcd 240x64 1bpp" in log, "an LCD frame arrived")
        check("leds " in log, "the full LED set arrived")
        check(pg.evaluate("() => document.querySelector('#card').classList.contains('in')"), "the card slot shows the card the emulator has")
        # An LCD frame must have been drawn to the canvas.
        check(pg.evaluate("() => { const c = document.querySelector('#lcd'); return !!c && c.width > 0; }"), "LCD canvas present")
        print("page -> emulator")
        pg.evaluate("() => window.RS7000Panel.press(0x44, 'e2e')"); pg.wait_for_timeout(100)
        pg.evaluate("() => window.RS7000Panel.release(0x44, 'e2e')"); pg.wait_for_timeout(100)
        pg.evaluate("() => window.RS7000Panel.setPot(5, 200)"); pg.wait_for_timeout(100)
        pg.keyboard.press("ArrowUp"); pg.wait_for_timeout(100)
        pg.keyboard.down("Space"); pg.wait_for_timeout(100); pg.keyboard.up("Space"); pg.wait_for_timeout(100)
        time.sleep(0.3)
        check(emu.has("panel input: sw 0x44 down") and emu.has("panel input: sw 0x44 up"), "PLAY down / up reached the emulator")
        check(emu.has("panel input: pot 5 = 200"), "the CUTOFF pot reached the emulator")
        check(any("panel input: encoder" in l for l in emu.lines), "an encoder step reached the emulator")
        check(any("panel input: pad" in l for l in emu.lines), "a pad hit reached the emulator")
        pg.click("#btn-pickup"); pg.wait_for_timeout(100)
        pg.evaluate("() => window.RS7000Panel.midi([0xB0, 74, 10])"); pg.wait_for_timeout(100)
        time.sleep(0.3)
        check(emu.has("panel input: midi cc pickup on"), "the MIDI CC Pickup button reaches the emulator")
        check(emu.has("panel input: midi in B0 4A 0A"), "MIDI from the page reaches the emulator's MIDI IN")
        pg.click("#btn-pickup")
        # eject through the page
        click_card(pg)
        time.sleep(0.3)
        check(emu.has("panel input: card ejected"), "ejecting the card in the page reaches the emulator")
        check(not errs, f"no page errors {errs}")

    def no_card(pg, emu, errs):
        check(not pg.evaluate("() => document.querySelector('#card').classList.contains('in')"), "no card in the slot when the emulator has none")
        click_card(pg)
        pg.wait_for_timeout(600)
        check(not pg.evaluate("() => document.querySelector('#card').classList.contains('in')"), "inserting a card that does not exist is taken back")
        check(any("no card image" in l for l in emu.err), "and the emulator says why")

    with sync_playwright() as p:
        b = p.chromium.launch()
        print("with a card")
        e1 = session(b, exe, flash, ["--card", card, "--card-mb", "16"], with_card)
        out = "\n".join(e1.lines)
        m = re.search(r"panel UI: (\d+) messages \((\d+) bad, (\d+) unknown\), (\d+) LED / (\d+) LCD messages sent, (\d+) connections", out)
        check(m is not None and int(m.group(1)) > 4 and int(m.group(2)) == 0 and int(m.group(6)) == 1, f"end-of-run statistics: {m.group(0) if m else 'missing'}")
        m = re.search(r"panel: key scans (\d+), LED commits (\d+)", out)
        print("  ", m.group(0) if m else "no panel stats line")
        print("without a card")
        session(b, exe, flash, [], no_card)
        b.close()
    shutil.rmtree(card, ignore_errors=True)
    print(f"{checks} checks, {fails} failed")
    return 1 if fails else 0


sys.exit(main())
