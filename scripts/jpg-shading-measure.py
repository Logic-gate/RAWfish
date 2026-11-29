#!/usr/bin/env python3
# jpg-shading-measure.py -- measure the colour shading and the vignetting
# left in our JPG: how far the colour of a uniformly lit, uniform surface
# drifts from the middle of the picture to its edges (a magenta halo in the
# centre, say), and how its light falls, after the camera's own
# lens-shading correction (docs/LENS-SHADING.md). For maintainers, on a PC.
#
#   scripts/jpg-shading-measure.py [--grid 16x12] [--json OUT.json] [--png OUT.png] PHOTO.jpg...
#
# Samples: photos taken WITH RAWfish-ir (its JPG, every filter off, the lens
# correction off, the colour fix off: jpgColourFix=0), of a surface that is the same colour everywhere and lit
# evenly: a well-lit white sheet filling the frame, or tracing paper over
# the lens facing the light. Out of focus is fine (better: no texture). One
# illuminant per photo (daylight, a tungsten bulb...): the residue may
# depend on it. The pixels are read as the sensor gave them (the Exif
# orientation ignored), so every photo of a camera lines up.
#
# What is measured, per photo: the picture split into a grid of cells; in
# each, the mean colour, made linear (the sRGB curve undone), as R/G and B/G
# -- the colour alone, whatever the brightness (the brightness falls
# towards the edges by design: only the colour counts here) -- each divided
# by its median over the picture. Then:
#  - the ratios' map (each cell, in %);
#  - a radial profile: the ratios by distance from the centre (0 the centre,
#    1 the corners), in ten rings, with the light (the luminance, % of the
#    centre ring's: the vignetting);
#  - the colour drift as CIELAB a* (green-magenta) and b* (blue-yellow) of
#    each cell against the median colour at the same lightness: a* > 0 is
#    magenta; about 1 is visible side by side, 2-3 at a glance;
#  - checks on the sample: cells near clipping (above 250 of 255) or too dark
#    (below 30), which spoil the ratios, are reported and left out.
# --json writes all of it (the cells row by row, top first) with the
# photo's make, model and size; --png a picture of the drift, a* and b*
# exaggerated ten times over a mid grey, the cells as drawn. With several
# photos, the last lines average their rings into the words a device
# profile's "jpg_colour_fix" takes (red=, vig=; docs/DEVICE-PROFILES.md).
# For vig=, use only photos where the light reaches the lens evenly (a
# diffuser or an opal plate held on it): a wall's own lighting adds to the
# fall.
#
# Requires: python3, numpy, pillow.

import argparse
import json
import math
import sys

import numpy as np
from PIL import Image


def srgb_to_linear(v):
    v = v / 255.0
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4)


def linear_to_lab(rgb):
    """Linear sRGB (D65), shape (..., 3) -> CIELAB."""
    m = np.array([[0.4124564, 0.3575761, 0.1804375],
                  [0.2126729, 0.7151522, 0.0721750],
                  [0.0193339, 0.1191920, 0.9503041]])
    xyz = rgb @ m.T
    xyz = xyz / np.array([0.95047, 1.0, 1.08883])
    f = np.where(xyz > (6 / 29) ** 3, np.cbrt(xyz), xyz / (3 * (6 / 29) ** 2) + 4 / 29)
    L = 116 * f[..., 1] - 16
    a = 500 * (f[..., 0] - f[..., 1])
    b = 200 * (f[..., 1] - f[..., 2])
    return np.stack([L, a, b], axis=-1)


def exif_info(img):
    info = {}
    try:
        ex = img.getexif()
        for tag, key in ((0x010F, "make"), (0x0110, "model"), (0x0132, "date")):
            if tag in ex:
                info[key] = str(ex[tag]).strip("\x00 ")
    except Exception:
        pass
    return info


def measure(path, gw, gh):
    img = Image.open(path)
    info = exif_info(img)
    rgb8 = np.asarray(img.convert("RGB"), dtype=np.float64)   # as stored: the orientation ignored
    h, w, _ = rgb8.shape
    cells = np.zeros((gh, gw, 3))
    bad = np.zeros((gh, gw), dtype=bool)
    clipped = dark = 0
    for j in range(gh):
        for i in range(gw):
            y0, y1 = j * h // gh, (j + 1) * h // gh
            x0, x1 = i * w // gw, (i + 1) * w // gw
            c8 = rgb8[y0:y1, x0:x1].reshape(-1, 3).mean(axis=0)
            if c8.max() > 250:
                clipped += 1
                bad[j, i] = True
            elif c8.min() < 30:
                dark += 1
                bad[j, i] = True
            cells[j, i] = srgb_to_linear(rgb8[y0:y1, x0:x1].reshape(-1, 3)).mean(axis=0)
    good = ~bad
    if good.sum() < gw * gh // 2:
        raise SystemExit(f"{path}: too many cells clipped ({clipped}) or too dark ({dark}): another exposure")
    rg = cells[..., 0] / cells[..., 1]
    bg = cells[..., 2] / cells[..., 1]
    lum = cells @ np.array([0.2126, 0.7152, 0.0722])      # the light, linear
    rg_n = rg / np.median(rg[good])
    bg_n = bg / np.median(bg[good])
    # the drift in a*, b*: each cell against the median colour at its own
    # brightness (the median chroma ratios applied to the cell's green)
    ref = np.stack([np.median(rg[good]) * cells[..., 1], cells[..., 1], np.median(bg[good]) * cells[..., 1]], axis=-1)
    lab = linear_to_lab(cells)
    lab_ref = linear_to_lab(ref)
    da = lab[..., 1] - lab_ref[..., 1]
    db = lab[..., 2] - lab_ref[..., 2]
    # the radial profile: 0 at the centre, 1 in the corners (the picture's
    # own proportions, as the lens's shading is round on the sensor)
    yy, xx = np.mgrid[0:gh, 0:gw]
    cx, cy = (xx + 0.5) / gw - 0.5, (yy + 0.5) / gh - 0.5
    rr = np.sqrt((cx * w) ** 2 + (cy * h) ** 2) / math.hypot(w / 2, h / 2)
    rings = []
    centre = None
    for k in range(10):
        sel = good & (rr >= k / 10) & (rr < (k + 1) / 10 + (1e-9 if k == 9 else 0))
        if sel.any():
            if centre is None:
                centre = lum[sel].mean()
            rings.append({"r": round((k + 0.5) / 10, 2),
                          "light_pct": round(float(lum[sel].mean() / centre * 100), 1),
                          "r_over_g_pct": round(float((rg_n[sel].mean() - 1) * 100), 2),
                          "b_over_g_pct": round(float((bg_n[sel].mean() - 1) * 100), 2),
                          "a_star": round(float(da[sel].mean()), 2),
                          "b_star": round(float(db[sel].mean()), 2)})
    def grid_list(a):
        return [[round(float(v), 4) if g else None for v, g in zip(row, grow)] for row, grow in zip(a, good)]
    return {
        "file": path, **info, "width": w, "height": h, "grid": [gw, gh],
        "cells_clipped": clipped, "cells_dark": dark,
        "r_over_g": grid_list(rg_n), "b_over_g": grid_list(bg_n),
        "a_star": grid_list(da), "b_star": grid_list(db),
        "radial": rings,
        "max_abs_a_star": round(float(np.abs(da[good]).max()), 2),
        "max_abs_b_star": round(float(np.abs(db[good]).max()), 2),
        "_da": da, "_db": db, "_good": good,
    }


def drift_png(res, path, scale=24):
    gh, gw = res["_da"].shape
    L = np.full((gh, gw), 60.0)
    lab = np.stack([L, np.clip(res["_da"] * 10, -60, 60), np.clip(res["_db"] * 10, -60, 60)], axis=-1)
    # Lab -> linear sRGB -> 8 bits
    fy = (lab[..., 0] + 16) / 116
    fx, fz = fy + lab[..., 1] / 500, fy - lab[..., 2] / 200
    def finv(t):
        return np.where(t > 6 / 29, t ** 3, 3 * (6 / 29) ** 2 * (t - 4 / 29))
    xyz = np.stack([finv(fx) * 0.95047, finv(fy), finv(fz) * 1.08883], axis=-1)
    m = np.array([[3.2404542, -1.5371385, -0.4985314],
                  [-0.9692660, 1.8760108, 0.0415560],
                  [0.0556434, -0.2040259, 1.0572252]])
    lin = np.clip(xyz @ m.T, 0, 1)
    s = np.where(lin <= 0.0031308, lin * 12.92, 1.055 * lin ** (1 / 2.4) - 0.055)
    out = (s * 255 + 0.5).astype(np.uint8)
    out[~res["_good"]] = 0
    Image.fromarray(out).resize((gw * scale, gh * scale), Image.NEAREST).save(path)


def main():
    ap = argparse.ArgumentParser(description="Measure the colour shading left in our JPG (flat-field photos).")
    ap.add_argument("photos", nargs="+")
    ap.add_argument("--grid", default="16x12", help="cells across x down (default 16x12)")
    ap.add_argument("--json", help="write the measurements to this file")
    ap.add_argument("--png", help="write a picture of the drift (with several photos: NAME-1.png, NAME-2.png...)")
    a = ap.parse_args()
    try:
        gw, gh = (int(v) for v in a.grid.lower().split("x"))
        assert 4 <= gw <= 64 and 4 <= gh <= 64
    except Exception:
        sys.exit("--grid: WxH, each 4 to 64")
    results = []
    for n, p in enumerate(a.photos, 1):
        r = measure(p, gw, gh)
        print(f"{p}: {r.get('make', '?')} {r.get('model', '?')}, {r['width']}x{r['height']}; "
              f"{r['cells_clipped']} cells clipped, {r['cells_dark']} too dark")
        print("   ring   R/G %   B/G %    a*     b*  light %")
        for ring in r["radial"]:
            print(f"   {ring['r']:4.2f} {ring['r_over_g_pct']:+7.2f} {ring['b_over_g_pct']:+7.2f} "
                  f"{ring['a_star']:+6.2f} {ring['b_star']:+6.2f}  {ring['light_pct']:6.1f}")
        print(f"   largest drift: |a*| {r['max_abs_a_star']}, |b*| {r['max_abs_b_star']} (a* > 0: magenta, b* > 0: yellow)")
        if a.png:
            out = a.png if len(a.photos) == 1 else a.png.rsplit(".", 1)[0] + f"-{n}.png"
            drift_png(r, out)
        results.append({k: v for k, v in r.items() if not k.startswith("_")})
    full = [r["radial"] for r in results if len(r["radial"]) == 10]
    if len(full) > 1:          # the photos' average, as a device profile takes it
        red = [sum(p[k]["r_over_g_pct"] for p in full) / len(full) for k in range(10)]
        vig = [sum(p[k]["light_pct"] for p in full) / len(full) for k in range(10)]
        print(f"average of {len(full)} photos (jpg_colour_fix words):")
        print("   red=" + ",".join(f"{v:+.1f}" for v in red))
        print("   vig=" + ",".join(f"{v:.1f}" for v in vig))
    if a.json:
        with open(a.json, "w") as f:
            json.dump({"tool": "jpg-shading-measure.py", "photos": results}, f, indent=1)


if __name__ == "__main__":
    main()
