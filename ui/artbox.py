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
