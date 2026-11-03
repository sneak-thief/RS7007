#!/usr/bin/env python3
"""Render the panel's knobs:  python3 ui/knob_render.py   ->  ui/src/knob_frames.png   (needs numpy and Pillow)

The RS7000's rubber knob seen from straight above: a height map (a flared skirt, sides tapering up to a flat top, 16
round-bottomed notches cut into the top's edge and running on as grooves down the side) shaded with a fixed light from
the upper left, a fine matte grain, and the knob's shadow on the panel.  The 16 notches repeat every 22.5 degrees, so
FRAMES frames of the knob turned by 0 .. 22.5 degrees cover every position: build_ui.py puts the strip into the page
and panel.js shows the frame for a knob's angle, so the notches turn while the light and the shadow stay where they
are.  The pointer is not in the picture (the page draws it).  Nothing here comes from a photograph.

Run it after changing the knob; the PNG is committed, so the page build itself needs neither numpy nor this script."""
import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter

OUT = Path(__file__).parent / "src" / "knob_frames.png"
FRAMES = 16             # frames over one notch period
NOTCHES = 16
SIZE = 192              # pixels per frame (the frame is MARGIN x the knob's diameter)
MARGIN = 2.0            # room round the knob for its shadow
SS = 3                  # supersampling
TOP, SIDE = 0.74, 0.89  # the top's radius and where the sides meet the skirt (knob radius = 1)
H = 0.85                # relief: height / radius
LIGHT = (-0.62, -0.68, 0.42)


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def height(r, th, phi):
    """r: radius (knob radius = 1), th: angle (radians, x right, y down), phi: how far the knob is turned."""
    top = 1.0 - 0.06 * smoothstep(TOP - 0.04, TOP, r)                     # flat, its edge rounded over
    side = 0.94 - 0.60 * smoothstep(TOP, SIDE, r) ** 0.85                  # the sides taper down to the skirt
    skirt = 0.30 - 0.24 * smoothstep(SIDE + 0.04, 1.0, r) ** 1.5           # the flared skirt's rounded lip
    h = np.where(r < TOP, top, np.where(r < SIDE, side, skirt))
    k = 2 * math.pi / NOTCHES
    d = np.abs(((th - phi + k / 2) % k) - k / 2) * r                       # arc distance to the nearest notch
    w = 0.062
    u = np.sqrt(np.clip(1 - (d / w) ** 2, 0, 1))                           # round-bottomed (U) across the notch
    starts = smoothstep(TOP - 0.15, TOP - 0.09, r)                         # the notch's rounded inner end
    ends = 1 - smoothstep(SIDE - 0.01, SIDE + 0.03, r)                     # the groove dies out at the skirt
    depth = np.where(r < TOP, 0.20, 0.13)
    return h - depth * u * starts * ends


def grain(r, th, phi, rng_tex):
    """A fine matte grain fixed to the knob, repeating every notch period so the frames join up."""
    k = 2 * math.pi / NOTCHES
    u = (((th - phi) % k) / k * rng_tex.shape[1]).astype(int) % rng_tex.shape[1]
    v = np.clip((r * (rng_tex.shape[0] - 1)).astype(int), 0, rng_tex.shape[0] - 1)
    return rng_tex[v, u]


def blur(a, radius):
    img = Image.fromarray(np.clip(a * 255, 0, 255).astype(np.uint8))
    return np.asarray(img.filter(ImageFilter.GaussianBlur(radius)), dtype=np.float64) / 255


def render(phi_deg, tex):
    n = SIZE * SS
    y, x = np.mgrid[0:n, 0:n].astype(np.float64)
    X = ((x + 0.5) / n * 2 - 1) * MARGIN
    Y = ((y + 0.5) / n * 2 - 1) * MARGIN
    phi = math.radians(phi_deg)
    r = np.hypot(X, Y)
    th = np.arctan2(Y, X)
    inside = r <= 1.0
    rc = np.minimum(r, 1.0)
    h = height(rc, th, phi)
    e = 1.0 / n
    hx = height(np.minimum(np.hypot(X + e, Y), 1.0), np.arctan2(Y, X + e), phi)
    hy = height(np.minimum(np.hypot(X, Y + e), 1.0), np.arctan2(Y + e, X), phi)
    nx, ny, nz = -(hx - h) * H / e, -(hy - h) * H / e, np.ones_like(h)
    ln = np.sqrt(nx * nx + ny * ny + nz * nz)
    nx, ny, nz = nx / ln, ny / ln, nz / ln
    L = np.array(LIGHT) / np.linalg.norm(LIGHT)
    ndl = np.clip(nx * L[0] + ny * L[1] + nz * L[2], 0, 1)
    Hv = L + np.array([0, 0, 1.0])
    Hv /= np.linalg.norm(Hv)
    ndh = np.clip(nx * Hv[0] + ny * Hv[1] + nz * Hv[2], 0, 1)
    cav = np.clip((blur(h / 1.3, SS * 2.5) * 1.3 - h) * 5, 0, 0.7)        # inside cuts and grooves: darker
    albedo = np.where(h > 0.9, 0.026, np.where(h > 0.35, 0.019, 0.022)) * (1 + 0.16 * grain(rc, th, phi, tex))
    ambient = np.where(h > 0.35, 0.18, 0.42)                                # the skirt's shaded side is not a black ring
    col = albedo * (ambient + 2.1 * ndl) * (1 - cav) + 0.035 * ndh ** 12 + 0.010 * ndh ** 2
    col = np.clip(col, 0, 1) ** (1 / 2.2)
    a = inside.astype(np.float64)
    def disc(dx, dy, rad): return (np.hypot(X - dx, Y - dy) <= rad).astype(np.float64)
    px = SIZE / (2 * MARGIN) * SS                                           # pixels per knob radius (supersampled)
    sh = 0.44 * blur(disc(0.28, 0.50, 0.95), px * 0.24) + 0.18 * blur(disc(0.08, 0.14, 0.98), px * 0.10) \
        + 0.14 * blur(disc(0.01, 0.02, 1.0), px * 0.05)
    sh = np.clip(sh, 0, 0.9)
    out = np.zeros(X.shape + (4,))
    out[..., 0] = col * 0.97 * a
    out[..., 1] = col * a
    out[..., 2] = col * 1.03 * a
    out[..., 3] = a + (1 - a) * sh
    img = Image.fromarray((np.clip(out, 0, 1) * 255).astype(np.uint8))
    return img.resize((SIZE, SIZE), Image.Resampling.LANCZOS)


def main():
    rng = np.random.default_rng(7000)
    tex = rng.normal(0, 1, (160, 48))
    tex = np.asarray(Image.fromarray(np.clip(tex * 40 + 128, 0, 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(0.6)), dtype=np.float64)
    tex = (tex - 128) / 40
    strip = Image.new("RGBA", (SIZE * FRAMES, SIZE))
    for i in range(FRAMES):
        strip.paste(render(360 / NOTCHES * i / FRAMES, tex), (i * SIZE, 0))
    OUT.parent.mkdir(exist_ok=True)
    strip.save(OUT, optimize=True)
    print(f"wrote {OUT} ({OUT.stat().st_size // 1024} KB): {FRAMES} frames of {SIZE} px")


if __name__ == "__main__":
    main()
