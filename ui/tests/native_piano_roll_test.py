#!/usr/bin/env python3
"""The native panel's Piano Roll window (rs7000_boot --panel-native) against the real emulator, driven with simulated
mouse and keyboard input.
    python3 ui/tests/native_piano_roll_test.py BUILD/rs7000_boot real.bin style.bin wave.bin CARD_FOLDER
    python3 ui/tests/native_piano_roll_test.py "wine BUILD-WIN/rs7000_boot.exe" real.bin ...     (the Windows build)
CARD_FOLDER holds AUTOLD_1.R2A / .R3A (the owner's files, as for piano_roll_test.py): track 16 of section A of the first
pattern plays a user phrase of 134 notes.  Needs Xvfb, xdotool, openbox and wmctrl.  The test turns the Piano Roll on in
the toolbar, selects track 16 and presses EDIT with the keyboard, checks the window, adds, deletes, undoes and drags a
note, shows two lanes and draws in one, checks that every change came back from the emulator written, that keys the
Piano Roll does not use still reach the panel, that the window's close box turns the button off and the button brings
the window back, and that its place and lanes are kept in rs7000_panel.ini.
"""
import os, pathlib, re, shlex, shutil, subprocess, sys, tempfile, time
fails = checks = 0
def check(c, what):
    global fails, checks
    checks += 1; print(("  ok   " if c else "  FAIL ") + what)
    if not c: fails += 1
def sh(*a): return subprocess.run(a, capture_output=True, text=True).stdout
def sleep(s): time.sleep(s)
exe, flash, style, wave, card = sys.argv[1:6]
exe = shlex.split(exe)
xvfb = subprocess.Popen(["Xvfb", ":94", "-screen", "0", "1600x1000x24"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
os.environ["DISPLAY"] = ":94"
sleep(1)
wm = subprocess.Popen(["openbox"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
sleep(0.5)
tmp = pathlib.Path(tempfile.mkdtemp(prefix="native_proll_"))
shutil.copytree(card, tmp / "card")
(tmp / "rs7000_panel.ini").write_text("win_w=1300\nwin_h=900\nproll_x=40\nproll_y=60\nproll_w=1100\nproll_h=650\nproll_snap=120\n")
logf = tmp / "run.log"
emu = subprocess.Popen(exe + [flash, "--cold", "--style-rom", style, "--swp-wave-image", wave, "--card", str(tmp / "card"), "--max", "0",
                        "--panel-native", "--panel-log"], cwd=tmp, stdout=open(logf, "w"), stderr=subprocess.STDOUT)
log = lambda: logf.read_text(errors="replace")
mark = [0]
def new(): return log()[mark[0]:]
def setmark(): mark[0] = len(log())
def wait(pat, t=20):
    end = time.time() + t
    while time.time() < end:
        m = re.search(pat, new())
        if m: return m
        sleep(0.1)
    return None
def win(name):
    for _ in range(100):
        ids = sh("xdotool", "search", "--onlyvisible", "--name", name).split()
        if ids: return ids[-1]
        sleep(0.2)
try:
    pw = win("^RS7007$")
    sleep(3)
    bars = re.findall(r"toolbar: (.*)", log())
    bar = {m.group(1).strip(): (int(m.group(2)), int(m.group(3))) for m in re.finditer(r"([A-Za-z ]+?) @(\d+),(\d+)", bars[-1])} if bars else {}
    check(list(bar)[:3] == ["Piano Roll", "MIDI CC Pickup", "LCD Contrast"], f"toolbar: Piano Roll first ({list(bar)})")
    setmark()
    sh("xdotool", "mousemove", "--window", pw, str(bar["Piano Roll"][0]), str(bar["Piano Roll"][1])); sh("xdotool", "click", "1"); sleep(0.5)
    check("piano roll on" in new(), "the button turns the Piano Roll on")
    sleep(40)                                                    # boot + autoload
    setmark()
    sh("xdotool", "key", "--window", pw, "--delay", "300", "ctrl+m"); sleep(0.5); sh("xdotool", "key", "--window", pw, "Return")
    m = wait(r"proll phrase (\d+) notes (\d+) ctl (\d+)", 15)
    check(m and m.group(2) == "134" and int(m.group(3)) > 900, f"EDIT opens it on track 16's phrase: 134 notes, the controllers ({m and m.groups()})")
    check(wait("proll shown", 5) is not None, "the window is shown")
    prw = win("Piano Roll")
    name = sh("xdotool", "getwindowname", prw).strip()
    check("Track 16" in name and "Section A" in name and "8 bars" in name, f"window title: {name}")
    W, H = map(int, re.search(r"Geometry: (\d+)x(\d+)", sh("xdotool", "getwindowgeometry", prw)).groups())
    TB, RU, KW, SB, SPL, LB = 36, 18, 52, 11, 6, 28
    body = H - TB - RU - SPL - LB; notes_h = max(60, round(body * 0.66)); gh = notes_h - SB
    gy = TB + RU; chips_y = gy + gh + SB + SPL + LB // 2
    def at(x, y, button="1", dbl=False):
        sh("xdotool", "mousemove", "--window", prw, str(x), str(y)); sleep(0.15)
        if dbl: sh("xdotool", "click", "--repeat", "2", "--delay", "80", button)
        else: sh("xdotool", "click", button)
        sleep(0.6)
    # a new note high up (empty rows), then the emulator's answer
    setmark(); at(KW + 400, gy + 8, dbl=True)
    check(wait(r"proll note added", 3) is not None, "double-click on empty space adds a note")
    check(wait(r"piano roll edit \(\d+ bytes\)", 5) is not None, "the edit goes to the emulator")
    m = wait(r"proll phrase \d+ notes (\d+)", 10)
    check(m and m.group(1) == "135", f"the emulator writes it and sends the phrase back: 135 notes ({m and m.group(1)})")
    # right-click deletes it; Ctrl+Z brings it back
    setmark(); at(KW + 403, gy + 8, button="3")
    m = wait(r"proll phrase \d+ notes (\d+)", 10)
    check(m and m.group(1) == "134", f"right-click deletes it (134: {m and m.group(1)})")
    setmark(); sh("xdotool", "key", "--window", prw, "ctrl+z"); m = wait(r"proll phrase \d+ notes (\d+)", 10)
    check(m and m.group(1) == "135", f"Ctrl+Z undoes the delete (135: {m and m.group(1)})")
    # drag the new note two snap steps to the right (the window fits 8 bars + 1 into the grid's width)
    ppx = (W - KW - SB - 30) / (15360)
    setmark()
    sh("xdotool", "mousemove", "--window", prw, str(KW + 403), str(gy + 8)); sleep(0.2); sh("xdotool", "mousedown", "1")
    for i in range(1, 9): sh("xdotool", "mousemove", "--window", prw, str(KW + 403 + int(i * 240 * ppx / 8)), str(gy + 8)); sleep(0.05)
    sh("xdotool", "mouseup", "1"); sleep(0.5)
    check(wait(r"edit sent: 135 notes", 3) is not None, "dragging a note sends the edit")
    m = wait(r"proll phrase \d+ notes (\d+)", 10)
    check(m and m.group(1) == "135", f"and it comes back written (135: {m and m.group(1)})")
    # the velocity lane and a CC lane: show, draw
    setmark(); at(60, chips_y)
    check(wait(r"proll lane vel shown", 3) is not None, "the Velocity chip shows its lane")
    setmark(); at(200, chips_y)                                  # the second chip: CC 10 Pan
    check(wait(r"proll lane c10 shown", 3) is not None, "the CC 10 chip shows its lane")
    lane_top = chips_y + LB // 2; lane_h = (H - lane_top) // 2; ly = lane_top + lane_h + lane_h // 2   # the second lane (CC 10)
    setmark()
    sh("xdotool", "mousemove", "--window", prw, str(KW + 200), str(ly)); sleep(0.2); sh("xdotool", "mousedown", "1")
    for i in range(1, 11): sh("xdotool", "mousemove", "--window", prw, str(KW + 200 + 10 * i), str(ly - 2 * i)); sleep(0.04)
    sh("xdotool", "mouseup", "1"); sleep(0.5)
    m = wait(r"edit sent: 135 notes, (\d+) controllers", 3)
    check(m is not None, f"drawing in the CC 10 lane sends an edit ({m and m.group(1)} controllers)")
    check(wait(r"proll phrase \d+ notes 135 ctl \d+", 10) is not None, "and the emulator writes it")
    # keys the Piano Roll does not use reach the panel (Space = PAD 1)
    setmark(); sh("xdotool", "key", "--window", prw, "space"); sleep(0.5)
    check("pad 0 down" in new(), "Space in the Piano Roll window still plays PAD 1")
    # play: the play head moves
    setmark(); sh("xdotool", "key", "--window", pw, "backslash"); sleep(3)
    sh("import", "-window", "root", str(tmp / "playing.png"))
    sh("xdotool", "key", "--window", pw, "bracketright"); sleep(0.5)
    # close box: the button goes off
    setmark(); sh("wmctrl", "-c", "Piano Roll"); sleep(1)
    check("piano roll off" in new() and "proll hidden" in new(), "closing the window turns the Piano Roll off")
    sh("xdotool", "key", "--window", pw, "Escape"); sleep(1)
    setmark(); sh("xdotool", "mousemove", "--window", pw, str(bar["Piano Roll"][0]), str(bar["Piano Roll"][1])); sh("xdotool", "click", "1"); sleep(1.5)
    check("piano roll on" in new() and "proll shown" in new(), "the button brings it straight back")
    sh("import", "-window", "root", str(tmp / "end.png"))
    # closing the panel window ends the run (and saves the settings), the Piano Roll open or not
    sh("wmctrl", "-c", "RS7007")
    try: emu.wait(30); ended = True
    except Exception: ended = False
    check(ended, "closing the panel window ends the run, with the Piano Roll open")
finally:
    if emu.poll() is None:
        emu.terminate()
        try: emu.wait(10)
        except Exception: emu.kill()
    wm.terminate(); xvfb.terminate()
ini = (tmp / "rs7000_panel.ini").read_text()
check("proll=1" in ini and "proll_lanes=vel,c10" in ini and "proll_x=40" in ini and "proll_y=60" in ini and "proll_w=1100" in ini,
      "the Piano Roll's state, lanes and place are saved (and the place does not creep)")
print(f"{checks} checks, {fails} failed")
sys.exit(1 if fails else 0)
