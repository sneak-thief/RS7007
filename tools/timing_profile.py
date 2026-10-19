#!/usr/bin/env python3
"""Run a section-switching session in the emulator and profile its timing (docs/TIMING.md).

    python3 tools/timing_profile.py RS7000_BOOT FLASH.bin [--style-rom IC93.bin] [--wave-image DUMP.bin]
            [--card DIR] [--load-keys TEST3|none] [--play-at 1500] [--switches 16] [--every-ms 4370]
            [--sections BCDA] [--out DIR] [-- extra rs7000_boot options]

It boots the OS (cold), loads a song or style (a card with AUTOLD, or the TEST3 preset keys), presses PLAY, then
presses section keys --switches times, --every-ms apart (a spacing that is not a whole number of 1/16 notes, so the
presses land at every phase of the bar), and writes OUT/timing.csv and OUT/report.json, then prints the report of
tools/timing_jitter.py.  Times on the command line are in millions of instructions (25 ns each).
"""
import argparse, os, subprocess, sys

KEY = {"A": 0x05, "B": 0x06, "C": 0x07, "D": 0x18, "E": 0x19, "F": 0x1A, "G": 0x1B, "H": 0x1C, "I": 0x1D, "J": 0x1E}
TEST3 = ["25@1000M+8M", "38@1060M+8M", "3B@1180M+8M", "3B@1300M+8M", "3A@1360M+8M", "23@1500M+8M", "23@1540M+8M"]


def main():
    argv = sys.argv[1:]
    extra = []
    if "--" in argv:
        i = argv.index("--"); extra = argv[i + 1:]; argv = argv[:i]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("boot"); ap.add_argument("flash")
    ap.add_argument("--style-rom"); ap.add_argument("--wave-image"); ap.add_argument("--card")
    ap.add_argument("--load-keys", default="none", help="TEST3: load the TEST3 style with panel keys first")
    ap.add_argument("--play-at", type=float, default=1500, help="PLAY at this many M instructions")
    ap.add_argument("--switches", type=int, default=16)
    ap.add_argument("--every-ms", type=float, default=4370)
    ap.add_argument("--sections", default="BCDA")
    ap.add_argument("--tail-ms", type=float, default=4000, help="keep playing this long after the last switch")
    ap.add_argument("--out", default="timing_profile")
    ap.add_argument("--analysis-args", default="", help="extra options for timing_jitter.py")
    a = ap.parse_args(argv)
    os.makedirs(a.out, exist_ok=True)
    log = os.path.join(a.out, "timing.csv")
    cmd = [a.boot, a.flash, "--cold", "--timing-log", log]
    if a.style_rom: cmd += ["--style-rom", a.style_rom]
    if a.wave_image: cmd += ["--swp-wave-image", a.wave_image]
    if a.card: cmd += ["--card", a.card]
    play = a.play_at
    if a.load_keys.upper() == "TEST3":
        for k in TEST3: cmd += ["--key", k]
        play = max(play, 1700)
    cmd += ["--key", f"44@{play:.0f}M+4M"]
    per = a.every_ms * 1e6 / 25 / 1e6                      # M instructions
    t = play + 400
    for i in range(a.switches):
        sec = a.sections[i % len(a.sections)].upper()
        cmd += ["--key", f"{KEY[sec]:02X}@{t:.0f}M+4M"]
        t += per
    cmd += ["--max", str(int((t + a.tail_ms * 1e6 / 25 / 1e6) * 1e6))] + extra
    print("running:", " ".join(cmd), flush=True)
    r = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    if r.returncode not in (0,):
        sys.stderr.write(r.stderr[-2000:])
        print(f"(rs7000_boot exited with {r.returncode})")
    here = os.path.dirname(os.path.abspath(__file__))
    subprocess.run([sys.executable, os.path.join(here, "timing_jitter.py"), log, "--json", os.path.join(a.out, "report.json")]
                   + a.analysis_args.split())


if __name__ == "__main__":
    main()
