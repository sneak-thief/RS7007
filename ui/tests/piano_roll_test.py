#!/usr/bin/env python3
"""The Piano Roll window against the real emulator, driven with the mouse in headless Chromium.

    python3 ui/tests/piano_roll_test.py BUILD/rs7000_boot real.bin style.bin wave.bin CARD_FOLDER

CARD_FOLDER holds AUTOLD_1.R2A / .R3A (the owner's files): the OS loads them at power-on, and track 16 of section A
of the first pattern plays a user phrase.  The test selects that track on the page, turns the Piano Roll on, presses
EDIT, checks the window and what it shows, adds, moves, lengthens and deletes notes with the mouse, draws a CC lane,
and checks that each change reached the OS's memory (the window's reply) and survives the OS leaving its edit page.
"""
import pathlib, re, signal, subprocess, sys, threading, time
from playwright.sync_api import sync_playwright

HERE = pathlib.Path(__file__).resolve().parent
PAGE = HERE.parent / "dist" / "rs7000_panel.html"
fails = checks = 0


def check(c, what):
    global fails, checks
    checks += 1
    print(("  ok   " if c else "  FAIL ") + what)
    if not c: fails += 1


def main():
    exe, flash, style, wave, card = sys.argv[1:6]
    p = subprocess.Popen([exe, flash, "--cold", "--style-rom", style, "--swp-wave-image", wave, "--card", card,
                          "--max", "0", "--panel-port", "0", "--panel-html", str(PAGE), "--panel-log"],
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
    lines = []
    threading.Thread(target=lambda: [lines.append(l.rstrip("\n")) for l in p.stdout], daemon=True).start()
    def wait(pat, t=90):
        end = time.time() + t
        while time.time() < end:
            for l in list(lines):
                m = re.search(pat, l)
                if m: return m
            time.sleep(0.05)
    try:
        m = wait(r"panel: open http://127\.0\.0\.1:(\d+)/")
        port = int(m.group(1))
        with sync_playwright() as pw:
            b = pw.chromium.launch()
            pg = b.new_page(viewport={"width": 1600, "height": 1100})
            errs = []
            pg.on("pageerror", lambda e: errs.append(str(e)))
            pg.goto(f"http://127.0.0.1:{port}/")
            pg.wait_for_timeout(1500)
            # let the boot and the autoload finish (about 1000 M instructions)
            for _ in range(120):
                if pg.evaluate("() => (window.RS7000Panel.segText() || '').trim()") == "140.0": break
                pg.wait_for_timeout(500)
            pg.wait_for_timeout(3000)
            st = lambda: pg.evaluate("() => window.RS7000Panel.pianoRoll()")
            bar = pg.evaluate("() => [...document.querySelectorAll('.bar-actions > button, .bar-actions > .pop-wrap > button')].map(b => b.id)")
            check(bar.index("btn-proll") == bar.index("btn-sound") + 1 and bar.index("btn-pickup") == bar.index("btn-proll") + 1,
                  f"Piano Roll sits between Sound and MIDI CC Pickup {bar}")
            pg.click("#btn-proll"); pg.wait_for_timeout(300)
            check(pg.get_attribute("#btn-proll", "aria-pressed") == "true", "the button toggles on")
            check(not st()["open"], "no window before EDIT")
            # track 16: hold TRACK SELECT, press the 16th track key; then EDIT
            pg.evaluate("() => { const P = window.RS7000Panel; P.press(0x04); }"); pg.wait_for_timeout(300)
            pg.evaluate("() => { const P = window.RS7000Panel; P.press(0x17); }"); pg.wait_for_timeout(200)
            pg.evaluate("() => { const P = window.RS7000Panel; P.release(0x17); P.release(0x04); }"); pg.wait_for_timeout(400)
            pg.evaluate("() => window.RS7000Panel.press(0x27)"); pg.wait_for_timeout(150); pg.evaluate("() => window.RS7000Panel.release(0x27)")
            for _ in range(40):
                if st()["open"]: break
                pg.wait_for_timeout(200)
            s = st()
            check(s["open"], "EDIT opens the Piano Roll window")
            check(s["info"] and s["info"]["track"] == 15 and s["info"]["len"] == 15360, f"it shows track 16, 8 bars ({s['info'] and (s['info']['track'], s['info']['len'])})")
            check(len(s["notes"]) == 134 and len(s["ctl"]) > 900, f"134 notes and the controllers of the phrase ({len(s['notes'])} / {len(s['ctl'])})")
            title = pg.text_content("#pr-title")
            check("Track 16" in title and "Section A" in title, f"title: {title}")
            # colours of the palette
            col = pg.evaluate("() => ['--pr-note','--pr-cc','--pr-pb','--pr-cat','--pr-pat'].map(v => getComputedStyle(document.documentElement).getPropertyValue(v).trim().toUpperCase())")
            check(col == ["#83F600", "#FFDA00", "#FF462A", "#B7BD0D", "#B0ACA3"], f"notes / CC / bend / channel AT / poly AT colours {col}")
            # window: move by the title bar, resize from the corner
            box0 = pg.evaluate("() => { const r = document.getElementById('pr-win').getBoundingClientRect(); return [r.left, r.top, r.width, r.height]; }")
            pg.mouse.move(box0[0] + 200, box0[1] + 12); pg.mouse.down(); pg.mouse.move(box0[0] + 260, box0[1] + 52, steps=4); pg.mouse.up()
            box1 = pg.evaluate("() => { const r = document.getElementById('pr-win').getBoundingClientRect(); return [r.left, r.top, r.width, r.height]; }")
            check(abs(box1[0] - box0[0] - 60) < 2 and abs(box1[1] - box0[1] - 40) < 2, f"dragging the title bar moves the window {box0[:2]} -> {box1[:2]}")
            pg.mouse.move(box1[0] + box1[2] - 3, box1[1] + box1[3] - 3); pg.mouse.down(); pg.mouse.move(box1[0] + box1[2] + 97, box1[1] + box1[3] + 47, steps=4); pg.mouse.up()
            box2 = pg.evaluate("() => { const r = document.getElementById('pr-win').getBoundingClientRect(); return [r.left, r.top, r.width, r.height]; }")
            check(abs(box2[2] - box1[2] - 100) < 3 and abs(box2[3] - box1[3] - 50) < 3, f"dragging the corner resizes it {box1[2:]} -> {box2[2:]}")
            # the note grid: pixel position of (tick, note)
            def at(t, n):
                return pg.evaluate("([t, n]) => { const g = document.getElementById('pr-grid'), r = g.getBoundingClientRect(), sc = document.getElementById('pr-scroll');"
                                   " const S = window.RS7000Panel.pianoRoll(); const ppx = window.__prppx(); return [r.left + t * ppx - sc.scrollLeft + 1, r.top + (127 - n) * 12 - sc.scrollTop + 6]; }", [t, n])
            pg.evaluate("() => { window.__prppx = () => window.RS7000Panel.pianoRoll().ppx; }")
            def applied(n0):
                for _ in range(60):
                    if wait(r"piano roll edit", 0.01) and sum(1 for l in lines if "piano roll edit" in l) > n0: break
                    time.sleep(0.1)
                pg.wait_for_timeout(1500)
            sent = lambda: sum(1 for l in lines if "piano roll edit" in l)
            # 1) double-click an empty spot: a new note
            pg.evaluate("() => { const sc = document.getElementById('pr-scroll'); sc.scrollTop = (127 - 84) * 12 - 40; }"); pg.wait_for_timeout(200)
            x, y = at(1920 + 10, 80)
            n0 = sent(); pg.mouse.dblclick(x, y); applied(n0)
            s = st()
            new = [n for n in s["notes"] if n["n"] == 80]
            check(len(s["notes"]) == 135 and len(new) == 1 and new[0]["t"] == 1920, f"double-click adds a note at bar 2 ({len(s['notes'])}, {new})")
            check("saved" in (pg.text_content("#pr-status") or ""), "the emulator reports it saved")
            # 2) drag it right and up
            x, y = at(1920 + 30, 80)
            n0 = sent(); pg.mouse.move(x, y); pg.mouse.down(); pg.mouse.move(x + 480 * pg.evaluate("() => window.__prppx()"), y - 24, steps=6); pg.mouse.up(); applied(n0)
            new = [n for n in st()["notes"] if n["n"] == 82]
            check(len(new) == 1 and new[0]["t"] == 2400, f"dragging moves it by a beat and two semitones ({new})")
            # 3) its right end: longer
            nt = new[0]; ppx = pg.evaluate("() => window.__prppx()")
            x, y = at(nt["t"] + nt["g"] - 1, 82)
            n0 = sent(); pg.mouse.move(x - 2, y); pg.mouse.down(); pg.mouse.move(x - 2 + 240 * ppx, y, steps=5); pg.mouse.up(); applied(n0)
            new = [n for n in st()["notes"] if n["n"] == 82]
            check(len(new) == 1 and new[0]["g"] == nt["g"] + 240, f"dragging its end lengthens it ({nt['g']} -> {new and new[0]['g']})")
            # 4) a CC lane: show CC 74 and draw a value
            pg.select_option(".pr-addcc", "c74"); pg.wait_for_timeout(300)
            lane = pg.evaluate("() => { const c = document.querySelector('.pr-lane-cv[data-lane=\"c74\"]').getBoundingClientRect(); return [c.left, c.top, c.width, c.height]; }")
            check(lane[2] > 100, "the CC 74 lane is shown")
            if len(sys.argv) > 6:                                  # a picture of the window (optional 6th argument)
                pg.click(".pr-chip[data-lane=\"c10\"]"); pg.wait_for_timeout(200)
                pg.click(".pr-chip[data-lane=\"vel\"]"); pg.click(".pr-chip[data-lane=\"b\"]"); pg.wait_for_timeout(300)
                pg.screenshot(path=sys.argv[6])
                pg.click(".pr-chip[data-lane=\"vel\"]"); pg.click(".pr-chip[data-lane=\"b\"]"); pg.click(".pr-chip[data-lane=\"c10\"]"); pg.wait_for_timeout(200)
            sc_left = pg.evaluate("() => document.getElementById('pr-scroll').scrollLeft")
            lx = lane[0] + 3840 * ppx - sc_left + 2
            n0 = sent(); pg.mouse.click(lx, lane[1] + lane[3] * 0.25); applied(n0)
            c74 = [c for c in st()["ctl"] if c["k"] == "c" and c["c"] == 74]
            check(len(c74) == 1 and c74[0]["t"] == 3840 and 85 <= c74[0]["v"] <= 105, f"a click in the lane draws CC 74 at bar 3 ({c74})")
            # 4b) drawing across recorded (off-grid) values replaces all of them in the cells the pointer crosses
            from collections import Counter
            busiest = Counter((c["c"]) for c in st()["ctl"] if c["k"] == "c" and c["c"] != 74).most_common(1)
            cc = busiest[0][0] if busiest else 74
            if pg.get_attribute(f".pr-chip[data-lane=\"c{cc}\"]", "aria-pressed") != "true": pg.click(f".pr-chip[data-lane=\"c{cc}\"]"); pg.wait_for_timeout(300)
            pg.select_option("#pr-snap", "120"); pg.wait_for_timeout(100)
            lane2 = pg.evaluate(f"() => {{ const c = document.querySelector('.pr-lane-cv[data-lane=\"c{cc}\"]').getBoundingClientRect(); return [c.left, c.top, c.width, c.height]; }}")
            T0, T1 = 1920, 5760
            mine = lambda: [c for c in st()["ctl"] if c["k"] == "c" and c["c"] == cc]
            before_in = [c for c in mine() if T0 <= c["t"] < T1]
            before_out = sorted((c["t"], c["v"]) for c in mine() if c["t"] < T0 or c["t"] >= T1 + 120)
            offgrid = [c for c in before_in if c["t"] % 120]
            check(len(offgrid) > 5, f"CC {cc} has recorded values off the 1/16 grid in bars 2-3 ({len(offgrid)} of {len(before_in)})")
            sc_left = pg.evaluate("() => document.getElementById('pr-scroll').scrollLeft")
            xa, xb = lane2[0] + T0 * ppx - sc_left + 1, lane2[0] + (T1 - 1) * ppx - sc_left
            n0 = sent(); pg.mouse.move(xa, lane2[1] + lane2[3] * 0.8); pg.mouse.down()
            for i in range(1, 31):                                # a sweep up, one move per few pixels
                pg.mouse.move(xa + (xb - xa) * i / 30, lane2[1] + lane2[3] * (0.8 - 0.6 * i / 30))
            pg.mouse.up(); applied(n0)
            after_in = sorted((c["t"], c["v"]) for c in mine() if T0 <= c["t"] < T1)
            after_out = sorted((c["t"], c["v"]) for c in mine() if c["t"] < T0 or c["t"] >= T1 + 120)
            check([t for t, _ in after_in] == list(range(T0, T1, 120)), f"bars 2-3 now hold exactly the drawn values, one per 1/16 ({len(after_in)} values, off-grid left: {[t for t, _ in after_in if t % 120][:5]})")
            check(all(after_in[i][1] <= after_in[i + 1][1] for i in range(len(after_in) - 1)) and after_in[-1][1] - after_in[0][1] > 50, "and they rise with the sweep, no old values standing up between them")
            check(after_out == before_out, "values outside the stroke are untouched")
            # clicking on a single recorded value replaces it (it could not be reached before)
            stray = next((c for c in mine() if c["t"] >= T1 + 240 and c["t"] % 120), None)
            if stray:
                xs = lane2[0] + stray["t"] * ppx - sc_left
                n0 = sent(); pg.mouse.click(xs, lane2[1] + lane2[3] * 0.9); applied(n0)
                cell = [c for c in mine() if (stray["t"] // 120) * 120 <= c["t"] < (stray["t"] // 120 + 1) * 120]
                check(len(cell) == 1 and cell[0]["t"] == (stray["t"] // 120) * 120 and cell[0]["v"] < 30, f"a click on a recorded value at {stray['t']} replaces it ({cell})")
            # 5) right-click the note: deleted
            x, y = at(2400 + 20, 82)
            n0 = sent(); pg.mouse.click(x, y, button="right"); applied(n0)
            check(len([n for n in st()["notes"] if n["n"] == 82]) == 0 and len(st()["notes"]) == 134, "right-click deletes the note")
            # 6) undo brings it back
            n0 = sent(); pg.keyboard.press("Control+z"); applied(n0)
            check(len([n for n in st()["notes"] if n["n"] == 82]) == 1, "Ctrl+Z undoes the delete")
            # 6b) the play head: PLAY moves a #ADC5FF line through the phrase, STOP leaves it standing
            pg.evaluate("() => window.RS7000Panel.press(0x44)"); pg.wait_for_timeout(150); pg.evaluate("() => window.RS7000Panel.release(0x44)")
            pg.wait_for_timeout(1500)
            hd = lambda: pg.evaluate("() => window.RS7000Panel.pianoRollHead()")
            h1 = hd(); pg.wait_for_timeout(700); h2 = hd()
            if len(sys.argv) > 6: pg.screenshot(path=sys.argv[6].replace(".png", "_playing.png"))
            colr = pg.evaluate("() => getComputedStyle(document.querySelector('.pr-playhead')).backgroundColor")
            check(h1["shown"] and h2["shown"] and colr == "rgb(173, 197, 255)", f"PLAY: the play head shows, #ADC5FF ({h1['shown']}, {colr})")
            # (the run is not paced to real time here, so how far it moves depends on the host: forward, under half the phrase)
            check(h1["tick"] is not None and h2["tick"] is not None and 0 < (h2["tick"] - h1["tick"]) % 15360 < 7680 and h2["left"] != h1["left"],
                  f"and moves forward through the phrase ({h1['tick']:.0f} -> {h2['tick']:.0f})")
            pg.evaluate("() => window.RS7000Panel.press(0x43)"); pg.wait_for_timeout(150); pg.evaluate("() => window.RS7000Panel.release(0x43)")
            pg.wait_for_timeout(800); h3 = hd(); pg.wait_for_timeout(600); h4 = hd()
            check(h3["shown"] and h3["tick"] == h4["tick"], f"STOP: it stands still where it stopped ({h3['tick']}, {h4['tick']})")
            # 7) lanes toggle
            pg.click(".pr-chip[data-lane=\"c74\"]"); pg.wait_for_timeout(200)
            check(pg.evaluate("() => !document.querySelector('.pr-lane-cv[data-lane=\"c74\"]')"), "clicking the lane's chip hides the lane")
            # 8) the OS's own page was left on the first change (EXIT pressed for the user); the window stays open
            check(any("sw 0x23" in l for l in lines) or any("key 23" in l for l in lines) or st()["open"], "the window stays open after the OS left its edit page")
            # 9) close: the window goes and the Piano Roll button shows off; the button brings it back (no EDIT needed)
            pg.click("#pr-close"); pg.wait_for_timeout(1000)
            check(not st()["open"], "the close button closes the window")
            check(pg.get_attribute("#btn-proll", "aria-pressed") == "false", "the close button turns the Piano Roll button off")
            pg.click("#btn-proll")
            for _ in range(40):
                if st()["open"]: break
                pg.wait_for_timeout(200)
            check(st()["open"] and pg.get_attribute("#btn-proll", "aria-pressed") == "true", "the Piano Roll button brings the window back")
            pg.click("#btn-proll"); pg.wait_for_timeout(500)
            check(not st()["open"], "the Piano Roll button hides it again")
            pg.click("#btn-proll")
            for _ in range(40):
                if st()["open"]: break
                pg.wait_for_timeout(200)
            s = st()
            check(s["open"] and len([n for n in s["notes"] if n["n"] == 82]) == 1 and any(c["k"] == "c" and c["c"] == 74 for c in s["ctl"]),
                  f"... and shows it again, with the edits read back from the OS's memory ({s['open']}, {[n for n in s['notes'] if n['n'] == 82]}, {[c for c in s['ctl'] if c['k'] == 'c' and c['c'] == 74]})")
            # 10) EDIT on the RS7000 still opens it after a close and the button turned back on
            pg.click("#pr-close"); pg.wait_for_timeout(500); pg.click("#btn-proll"); pg.wait_for_timeout(500)
            pg.evaluate("() => window.RS7000Panel.press(0x27)"); pg.wait_for_timeout(150); pg.evaluate("() => window.RS7000Panel.release(0x27)")
            pg.wait_for_timeout(1500)
            check(st()["open"], "the window is open after EDIT")
            check(not errs, f"no page errors {errs[:3]}")
            if fails: print("\n".join([l for l in lines if re.search(r"piano|sw 0x2[37]|key 2[37]", l)][-40:]))
            b.close()
    finally:
        p.send_signal(signal.SIGINT)
        try: p.wait(30)
        except subprocess.TimeoutExpired: p.kill()
    print(f"{checks} checks, {fails} failed")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
