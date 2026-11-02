"""Bounding boxes of the drawings' <path> elements, computed without a browser (build time).
Handles the commands present in the two source drawings (m l h v c z, absolute and relative) and the matrix() transform."""
import re

_NUM = r"[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?"
_TOK = re.compile(rf"([MmLlHhVvCcZz])|({_NUM})")


def _cubic(p0, p1, p2, p3, n=16):
    for i in range(n + 1):
        t = i / n; u = 1 - t
        yield (u**3 * p0[0] + 3 * u * u * t * p1[0] + 3 * u * t * t * p2[0] + t**3 * p3[0],
               u**3 * p0[1] + 3 * u * u * t * p1[1] + 3 * u * t * t * p2[1] + t**3 * p3[1])


def path_points(d):
    """points on the path (curve samples included), in the path's own coordinates"""
    toks = [(m.group(1), m.group(2)) for m in _TOK.finditer(d)]
    pts = []; i = 0; cmd = None; cur = (0.0, 0.0); start = (0.0, 0.0)
    def num():
        nonlocal i
        v = float(toks[i][1]); i += 1; return v
    while i < len(toks):
        if toks[i][0]:
            cmd = toks[i][0]; i += 1
            if cmd in "Zz":
                cur = start; continue
        rel = cmd.islower(); c = cmd.upper()
        ox, oy = cur if rel else (0.0, 0.0)
        if c == "M":
            cur = (ox + num(), oy + num()); start = cur; pts.append(cur)
            cmd = "l" if rel else "L"                         # further pairs are implicit lineto
        elif c == "L":
            cur = (ox + num(), oy + num()); pts.append(cur)
        elif c == "H":
            cur = ((cur[0] if rel else 0.0) + num(), cur[1]); pts.append(cur)
        elif c == "V":
            cur = (cur[0], (cur[1] if rel else 0.0) + num()); pts.append(cur)
        elif c == "C":
            p1 = (ox + num(), oy + num()); p2 = (ox + num(), oy + num()); p3 = (ox + num(), oy + num())
            pts.extend(_cubic(cur, p1, p2, p3)); cur = p3
        else:
            raise ValueError("unsupported path command " + cmd)
    return pts


def matrix(attr):
    """'matrix(a,b,c,d,e,f)' -> tuple, None -> identity"""
    if not attr:
        return (1, 0, 0, 1, 0, 0)
    return tuple(float(x) for x in re.findall(_NUM, attr))


def apply(m, x, y):
    a, b, c, d, e, f = m
    return a * x + c * y + e, b * x + d * y + f


def bbox(attrs, outer=(1, 0, 0, 1, 0, 0)):
    """attrs = the attribute string of a <path> from compose._paths; outer = transform of its parent group"""
    d = re.search(r'\bd="([^"]+)"', attrs).group(1)
    t = re.search(r'\btransform="([^"]*)"', attrs)
    m = matrix(t.group(1) if t else None)
    xs, ys = [], []
    for x, y in path_points(d):
        x, y = apply(m, x, y); x, y = apply(outer, x, y)
        xs.append(x); ys.append(y)
    return min(xs), min(ys), max(xs), max(ys)


def split_subpaths(d):
    """The subpaths of a path (each starting at a moveto), each rewritten to start with an absolute M so it can be drawn
    on its own.  Handles m l h v c z, absolute and relative."""
    toks = [(m.group(1), m.group(2)) for m in _TOK.finditer(d)]
    subs = []; cur_tokens = None
    i = 0; cmd = None; cur = (0.0, 0.0); start = (0.0, 0.0)
    def num():
        nonlocal i
        v = float(toks[i][1]); i += 1; return v
    while i < len(toks):
        if toks[i][0]:
            cmd = toks[i][0]; i += 1
            if cmd in "Zz":
                cur = start
                cur_tokens.append("z")
                continue
            if cmd in "Mm":
                x, y = num(), num()
                cur = (cur[0] + x, cur[1] + y) if cmd == "m" else (x, y)
                start = cur
                cur_tokens = [f"M{cur[0]:.4f},{cur[1]:.4f}"]
                subs.append(cur_tokens)
                cmd = "l" if cmd == "m" else "L"           # further pairs are implicit linetos
                if i < len(toks) and not toks[i][0]:
                    cur_tokens.append(cmd)
                continue
            cur_tokens.append(cmd)
        c, rel = cmd.upper(), cmd.islower()
        if c == "L":
            x, y = num(), num(); cur_tokens.append(f"{x:g},{y:g}")
            cur = (cur[0] + x, cur[1] + y) if rel else (x, y)
        elif c == "H":
            x = num(); cur_tokens.append(f"{x:g}"); cur = (cur[0] + x if rel else x, cur[1])
        elif c == "V":
            y = num(); cur_tokens.append(f"{y:g}"); cur = (cur[0], cur[1] + y if rel else y)
        elif c == "C":
            v = [num() for _ in range(6)]; cur_tokens.append(" ".join(f"{a:g}" for a in v))
            cur = (cur[0] + v[4], cur[1] + v[5]) if rel else (v[4], v[5])
        else:
            raise ValueError(f"path command {cmd} not handled")
    return [" ".join(t) for t in subs]
