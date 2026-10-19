#!/usr/bin/env python3
"""Timing profile of the RS7000's output from a timing log (rs7000_boot --timing-log FILE; docs/TIMING.md).

    python3 tools/timing_jitter.py LOG.csv [--json OUT.json] [--ref-rms 0.25] [--ref-max 2.7] [--switch-bars 1]

What it measures (all in milliseconds):

* note jitter: every MIDI note-on (OUT A / B) and every SWP30 key-on (the internal sound) is placed on the sequencer's
  own time grid (a straight-line fit of its song-position tick counter against time) and given its position in the
  section's loop (bar counter + ticks since that bar started).  Events at the same position are the same musical
  event played again (the k-th of them each time, for chords); jitter is how far each repeat lands from the median of
  its repeats.  Constant latency, swing and a recorded (off-grid) feel are the same each time, so they do not count.
* MIDI clock: each F8 against the nearest 1/24 quarter on the grid (minus the median), and how many came per beat.
* section switches: the same numbers for events within --switch-bars of each switch, the press-to-switch time, how
  far the new section's first event is from its own (steady-state) time, and positions where a repeat has fewer or
  more events than usual (missing / doubled notes).
* delivery (live runs): when each MIDI message reached the host's MIDI port / the page against when it left the
  RS7000 (host time - emulated time, minus its median).

Reference (the owner's measurement of an RS7000): RMS ~0.25 ms, max deviation ~2.7 ms.  A stream "passes" with RMS
and max at or below the reference.  Standard library only.  Exit status 0 always (use --json for checks).
"""
import argparse, bisect, collections, json, math, statistics, sys

PPQ = 480
SECTION_KEYS = {0x05: 0, 0x06: 1, 0x07: 2, 0x18: 3, 0x19: 4, 0x1A: 5, 0x1B: 6, 0x1C: 7, 0x1D: 8, 0x1E: 9}


def load(path):
    ev = collections.defaultdict(list)
    with open(path) as fh:
        for line in fh:
            if line.startswith('#') or not line.strip():
                continue
            f = line.strip().split(',')
            ev[f[0]].append(f[1:])
    return ev


def fit_line(xs, ys):
    n = len(xs)
    mx, my = sum(xs) / n, sum(ys) / n
    sxx = sum((x - mx) ** 2 for x in xs)
    sxy = sum((x - mx) * (y - my) for x, y in zip(xs, ys))
    b = sxy / sxx if sxx else 0.0
    return my - b * mx, b


def stats(devs):
    if not devs:
        return None
    a = sorted(abs(d) for d in devs)
    return {"n": len(devs), "rms_ms": math.sqrt(sum(d * d for d in devs) / len(devs)), "max_ms": a[-1],
            "p99_ms": a[min(len(a) - 1, int(0.99 * len(a)))], "mean_ms": sum(devs) / len(devs)}


def passes(st, ref_rms, ref_max):
    return st is not None and st["rms_ms"] <= ref_rms and st["max_ms"] <= ref_max


def fmt(name, st, ref_rms, ref_max):
    if not st:
        return f"  {name:38s} (no repeated events)"
    v = "  ok" if passes(st, ref_rms, ref_max) else "  ABOVE the reference"
    return f"  {name:38s} n={st['n']:6d}  RMS {st['rms_ms']:6.3f}  max {st['max_ms']:6.3f}  p99 {st['p99_ms']:6.3f}{v}"


class Grid:
    """The sequencer's time grid and where each moment is in the loop of the section playing."""

    def __init__(self, pos, bar_ticks_hint=None):
        runs, cur = [], []
        for p in pos:
            if p[1] >= 0 and (not cur or p[1] >= cur[-1][1]):
                cur.append(p)
            else:
                if len(cur) > 20: runs.append(cur)
                cur = [p] if p[1] >= 0 else []
        if len(cur) > 20: runs.append(cur)
        if not runs:
            sys.exit("no playback in the log (pos rows with a running tick counter)")
        self.run = run = max(runs, key=len)
        xs, ys, last = [], [], None
        for p in run:                                  # the first sample of each new counter value
            if p[1] != last: xs.append(p[1]); ys.append(p[0]); last = p[1]
        self.t0, self.ms_per_tick = fit_line(xs, ys)
        self.bpm = 60000.0 / (self.ms_per_tick * PPQ)
        self.t_lo, self.t_hi = run[0][0], run[-1][0]
        # bar changes (and section switches): anchor = the tick the bar started on (rounded down to a 1/16)
        self.marks = []                                # (ms, anchor_tick, bar, section, loop_id)
        loop_id, prev = 0, None
        for p in run:
            if prev is None or p[2] != prev[2] or p[3] != prev[3]:
                if prev is not None and (p[3] != prev[3] or p[2] < prev[2]): loop_id += 1
                self.marks.append((p[0], (p[1] // 120) * 120, p[2], p[3], loop_id))
            prev = p
        steps = [self.marks[i][1] - self.marks[i - 1][1] for i in range(1, len(self.marks))
                 if self.marks[i][3] == self.marks[i - 1][3] and self.marks[i][2] == self.marks[i - 1][2] + 1]
        self.bar_ticks = bar_ticks_hint or (statistics.median(steps) if steps else 1920)
        self.mark_ms = [m[0] for m in self.marks]
        self.switches = [(run[i][0], run[i - 1][3], run[i][3], run[i][1]) for i in range(1, len(run)) if run[i][3] != run[i - 1][3]]

    def tick(self, ms):
        return (ms - self.t0) / self.ms_per_tick

    def ms(self, tick):
        return self.t0 + tick * self.ms_per_tick

    def place(self, ms):
        """(section, loop_id, position in the loop in ticks) of a moment, or None before PLAY."""
        T = self.tick(ms)
        i = bisect.bisect_right(self.mark_ms, ms) - 1
        # an event can land on a bar line a little before the 6 ms sampling saw the new bar: use the next mark if
        # the event is at or past its anchor
        if i + 1 < len(self.marks) and T >= self.marks[i + 1][1] - 0.5: i += 1
        if i < 0: return None
        _, anchor, bar, sec, loop = self.marks[i]
        off = T - anchor
        if off < -0.5: return None
        whole = int(max(off, 0) // self.bar_ticks)
        return sec, loop, (bar + whole) * self.bar_ticks + (off - whole * self.bar_ticks)


def note_jitter(grid, events, windows, cluster_ticks):
    """events: [(ms, identity)].  Returns ([(ms, deviation)], odd counts)."""
    groups = collections.defaultdict(list)             # (section, identity) -> [(pos, loop, ms)]
    for ms, ident in events:
        p = grid.place(ms)
        if p: groups[(p[0], ident)].append((p[2], p[1], ms))
    devs, odd = [], []
    in_win = lambda ms: any(a <= ms < b for a, b in windows)
    for (sec, ident), items in groups.items():
        items.sort()
        clusters = []
        for it in items:                               # by position in the loop
            if clusters and it[0] - clusters[-1][-1][0] <= cluster_ticks: clusters[-1].append(it)
            else: clusters.append([it])
        for c in clusters:
            per_loop = collections.defaultdict(list)
            for pos, loop, ms in c: per_loop[loop].append((ms, pos))
            if len(per_loop) < 2: continue
            counts = collections.Counter(len(v) for v in per_loop.values())
            usual = counts.most_common(1)[0][0]
            for loop, v in per_loop.items():
                if len(v) != usual: odd.append({"section": sec, "id": ident, "pos_ticks": round(c[0][0]), "loop": loop,
                                                "count": len(v), "usual": usual, "ms": v[0][0], "in_window": in_win(v[0][0])})
            for k in range(usual):                     # the k-th event at this position, each time it played
                reps = [sorted(v)[k] for v in per_loop.values() if len(v) == usual]
                if len(reps) < 2: continue
                med = statistics.median(r[1] for r in reps)
                for ms, pos in reps:
                    devs.append((ms, (pos - med) * grid.ms_per_tick))
    return devs, odd


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log")
    ap.add_argument("--json")
    ap.add_argument("--ref-rms", type=float, default=0.25)
    ap.add_argument("--ref-max", type=float, default=2.7)
    ap.add_argument("--switch-bars", type=float, default=1.0, help="how long after a section switch counts as 'after the switch' (bars)")
    ap.add_argument("--cluster-ticks", type=float, default=7.0, help="repeats closer than this many ticks are the same event (default 7: about 6 ms)")
    ap.add_argument("--bar-ticks", type=int, help="bar length in ticks (default: from the bar counter)")
    ap.add_argument("--list-odd", type=int, default=10, help="list this many missing / doubled events")
    a = ap.parse_args()
    ev = load(a.log)
    R = (a.ref_rms, a.ref_max)

    pos = [(float(f[0]) / 1e6, int(f[1]), int(f[2]), int(f[3]), int(f[4])) for f in ev["pos"]]
    g = Grid(pos, a.bar_ticks)
    keys = [(float(f[0]) / 1e6, int(f[1]), int(f[2])) for f in ev["key"]]
    after = a.switch_bars * g.bar_ticks * g.ms_per_tick
    # the moments the music jumps: PLAY and each section switch (on its 1/16)
    jumps = [("PLAY", g.t_lo - 15)] + [("switch", g.ms((s[3] // 120) * 120)) for s in g.switches]
    windows = [(t - 2, t + after) for _, t in jumps]
    in_win = lambda ms: any(lo <= ms < hi for lo, hi in windows)

    streams = collections.defaultdict(list)
    clock = {0: [], 1: []}
    for f in ev["midi"]:
        ms, port, st = float(f[0]) / 1e6, int(f[1]), int(f[2])
        if not (g.t_lo - 20 <= ms <= g.t_hi): continue
        if st == 0xF8:
            if ms >= g.t_lo: clock[port].append(ms)
            continue
        if (st & 0xF0) == 0x90 and len(f) >= 5 and int(f[4]) > 0:
            streams["MIDI OUT note-on"].append((ms, (port, st & 15, int(f[3]))))
    for f in ev["keyon"]:
        ms = float(f[0]) / 1e6
        if g.t_lo - 20 <= ms <= g.t_hi:
            streams["SWP30 key-on (internal sound)"].append((ms, 0))

    report = {"bpm": g.bpm, "ms_per_tick": g.ms_per_tick, "bar_ticks": g.bar_ticks, "play_ms": [g.t_lo, g.t_hi],
              "switches": len(g.switches), "reference": {"rms_ms": a.ref_rms, "max_ms": a.ref_max}, "streams": {}}
    print(f"tempo {g.bpm:.3f} BPM ({g.ms_per_tick:.4f} ms per tick), bar {g.bar_ticks:.0f} ticks, play "
          f"{(g.t_hi - g.t_lo) / 1000:.1f} s, {len(g.switches)} section switches; reference RMS {a.ref_rms} ms, max {a.ref_max} ms")
    print("deviation of each repeat of an event from the median of its repeats, in emulated time (what the RS7000 sends / plays):")
    all_odd, per_event = [], {}
    wlabel = f"  ... {a.switch_bars:g} bar after PLAY / a switch"
    for name, events in streams.items():
        devs, odd = note_jitter(g, events, windows, a.cluster_ticks)
        per_event[name] = devs
        s_all = stats([d for _, d in devs])
        s_steady = stats([d for ms, d in devs if not in_win(ms)])
        s_win = stats([d for ms, d in devs if in_win(ms)])
        print(fmt(name, s_all, *R))
        print(fmt("  ... steady (not near PLAY / a switch)", s_steady, *R))
        print(fmt(wlabel, s_win, *R))
        report["streams"][name] = {"all": s_all, "steady": s_steady, "after_jump": s_win, "events": len(events), "odd": len(odd),
                                   "odd_after_jump": sum(o["in_window"] for o in odd),
                                   "pass": passes(s_all, *R)}
        for o in odd: o["stream"] = name
        all_odd += odd
    for port in (0, 1):
        c = clock[port]
        if len(c) < 10: continue
        period = (PPQ / 24) * g.ms_per_tick
        raw = [(g.tick(ms) / (PPQ / 24) - round(g.tick(ms) / (PPQ / 24))) * period for ms in c]
        med = statistics.median(raw)
        devs = [(ms, r - med) for ms, r in zip(c, raw)]
        expected = round((c[-1] - c[0]) / period) + 1        # (a clock held up by a busy port is late, not missing)
        extra, missing = max(0, len(c) - expected), max(0, expected - len(c))
        late = sum(1 for _, d in devs if d > 2.0)
        st, s_steady, s_win = stats([d for _, d in devs]), stats([d for ms, d in devs if not in_win(ms)]), stats([d for ms, d in devs if in_win(ms)])
        nm = f"MIDI clock (F8) OUT {'AB'[port]}"
        print(fmt(nm, st, *R) + f"   ({len(c)} clocks, {extra} extra, {missing} missing, {late} more than 2 ms late)")
        print(fmt("  ... steady (not near PLAY / a switch)", s_steady, *R))
        print(fmt(wlabel, s_win, *R))
        per_event[nm] = devs
        report["streams"][nm] = {"all": st, "steady": s_steady, "after_jump": s_win, "extra": extra, "missing": missing, "late_2ms": late,
                                 "pass": passes(st, *R) and not extra and not missing}

    if g.switches:
        print("\nsection switches: press -> switch (the OS switches on the next 1/16), the first event after it, and how late"
              "\nthe events of the bar after it are against their usual time (mean / max, ms):")
        allev = sorted(e for evs in streams.values() for e in evs)
        allev_ms = [e[0] for e in allev]
        names = list(per_event)
        short = {n: ("notes" if "note" in n else "key-ons" if "key-on" in n else "clock") for n in names}
        rows = []
        L = lambda s: "ABCDEFGHIJ"[s] if s < 10 else str(s)
        for (ms, old, new, tick) in g.switches:
            kp = [k for k in keys if k[2] == 1 and k[0] <= ms and ms - k[0] < 4000 and SECTION_KEYS.get(k[1]) == new]
            press = kp[-1][0] if kp else None
            sw_ms = g.ms((tick // 120) * 120)
            i = bisect.bisect_left(allev_ms, sw_ms - 2)
            first = allev[i][0] - sw_ms if i < len(allev) else None
            row = {"ms": sw_ms, "from": old, "to": new, "press_to_switch_ms": None if press is None else sw_ms - press,
                   "first_event_ms": first, "late": {}}
            parts = []
            for n in names:
                d = [x for t, x in per_event[n] if sw_ms - 2 <= t < sw_ms + after]
                if d:
                    row["late"][n] = {"n": len(d), "mean_ms": sum(d) / len(d), "max_ms": max(d)}
                    parts.append(f"{short[n]} {sum(d) / len(d):+5.2f} / {max(d):+5.2f}")
            rows.append(row)
            print(f"  {sw_ms / 1000:8.3f} s  {L(old)} -> {L(new)}  press -> switch "
                  f"{'   ?  ' if press is None else f'{sw_ms - press:6.1f}'} ms  first event "
                  f"{'-' if first is None else f'{first:+6.2f}'} ms   " + "   ".join(parts))
        report["switch_rows"] = rows
    if all_odd:
        inw = [o for o in all_odd if o["in_window"]]
        print(f"\npositions where a repeat had fewer / more events than usual: {len(all_odd)} ({len(inw)} near a switch)")
        for o in sorted(all_odd, key=lambda o: o["ms"])[:a.list_odd]:
            print(f"  {o['ms'] / 1000:8.3f} s  {o['stream']}: {o['count']} instead of {o['usual']} at section "
                  f"{o['section']} tick {o['pos_ticks']} {'(near a switch)' if o['in_window'] else ''} {o['id'] or ''}")
        report["odd"] = all_odd[:200]

    dl = collections.defaultdict(list)
    for f in ev["deliver"]:                            # (while it plays: booting and loading are not paced the same way)
        ms = float(f[0]) / 1e6
        if g.t_lo <= ms <= g.t_hi:
            dl[(f[2], f[3])].append((ms, float(f[1]) / 1e6 - ms, float(f[1]) / 1e6 - float(f[5]) / 1e6 if len(f) > 6 else None))
    if dl:
        print("\nlive delivery: host time - emulated time, minus its median over the surrounding 2 s (a slowly moving latency"
              "\nis not jitter); 'drift' = how far that median moves; 'sched' = sent - due (scheduled MIDI, midi_scheduler.hpp):")
        for (where, port), rows_ in sorted(dl.items()):
            rows_.sort()
            ts = [r[0] for r in rows_]; offs = [r[1] for r in rows_]
            devs, meds = [], []
            for k, (t, o, _) in enumerate(rows_):
                lo, hi = bisect.bisect_left(ts, t - 1000), bisect.bisect_right(ts, t + 1000)
                m = statistics.median(offs[lo:hi:max(1, (hi - lo) // 200)])
                devs.append(o - m); meds.append(m)
            st = stats(devs)
            drift = max(meds) - min(meds)
            sched = [r[2] for r in rows_ if r[2] is not None]
            extra = f"   (drift {drift:.2f} ms" + (f", sched late p99 {sorted(sched)[int(0.99 * (len(sched) - 1))]:.2f} ms)" if sched else ")")
            print(fmt(f"MIDI OUT {'AB'[int(port)]} -> {where}", st, *R) + extra)
            report["streams"][f"delivery {where} {'AB'[int(port)]}"] = {"all": st, "drift_ms": drift, "scheduled": bool(sched),
                                                                         "pass": passes(st, *R)}
    if a.json:
        with open(a.json, "w") as fh:
            json.dump(report, fh, indent=1)


if __name__ == "__main__":
    main()
