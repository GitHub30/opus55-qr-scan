#!/usr/bin/env python3
"""Quick development evaluation: qrscan vs zxing-cpp on one synthetic condition.

    python3 bench/quick_eval.py --module 1.5 --blur 0.5 --n 100
"""
import argparse
import os
import sys
import time

import numpy as np
import segno

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "python"))
sys.path.insert(0, os.path.dirname(__file__))
import qrscan  # noqa: E402
from synth import RenderParams, render  # noqa: E402


def payload(rng, lo, hi):
    n = int(rng.integers(lo, hi + 1))
    alphabet = list("abcdefghijklmnopqrstuvwxyz0123456789-._~:/?#=&")
    return "https://" + "".join(rng.choice(alphabet, size=n))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--n", type=int, default=100)
    ap.add_argument("--module", type=float, default=3.0)
    ap.add_argument("--blur", type=float, default=0.0)
    ap.add_argument("--noise", type=float, default=0.0)
    ap.add_argument("--rot", type=float, default=360.0, help="max rotation degrees")
    ap.add_argument("--persp", type=float, default=0.0)
    ap.add_argument("--jpeg", type=int, default=0)
    ap.add_argument("--contrast", type=float, default=1.0)
    ap.add_argument("--gradient", type=float, default=0.0)
    ap.add_argument("--occl", type=float, default=0.0)
    ap.add_argument("--cyl", type=float, default=0.0)
    ap.add_argument("--len", type=str, default="5,40")
    ap.add_argument("--micro", action="store_true")
    ap.add_argument("--invert", action="store_true")
    ap.add_argument("--mirror", action="store_true")
    ap.add_argument("--canvas", type=str, default="640,480")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--effort", type=str, default="normal")
    ap.add_argument("--save", type=str, default="")
    ap.add_argument("--nozx", action="store_true")
    a = ap.parse_args()
    rng = np.random.default_rng(a.seed)
    lo, hi = map(int, a.len.split(","))
    W, H = map(int, a.canvas.split(","))
    try:
        import zxingcpp
    except ImportError:
        zxingcpp = None
    stats = {"qrscan": [0, 0.0], "zxing": [0, 0.0]}
    fails = []
    rendered = 0
    for i in range(a.n):
        if a.micro:
            txt = "".join(rng.choice(list("0123456789ABCDEF"), size=int(rng.integers(1, 12))))
            q = segno.make_micro(txt)
            qz = 2
        else:
            txt = payload(rng, lo, hi)
            q = segno.make_qr(txt, error=str(rng.choice(list("LMQH"))))
            qz = 4
        m = np.array(q.matrix, dtype=np.uint8)
        mid, half = 125.0, 105.0 * a.contrast
        p = RenderParams(canvas=(W, H), module_px=a.module, rotation_deg=float(rng.uniform(0, a.rot)),
                         perspective=a.persp, blur_sigma_px=a.blur, noise_sigma=a.noise,
                         dark=mid - half, light=mid + half, gradient=a.gradient, jpeg_quality=a.jpeg,
                         occlusion=a.occl, quiet_zone=qz, cylinder=a.cyl, invert=a.invert,
                         mirror=a.mirror)
        try:
            img, corners = render(m, p, rng)
        except ValueError:
            continue
        rendered += 1
        t0 = time.perf_counter()
        res = qrscan.decode(img, effort=a.effort)
        t1 = time.perf_counter()
        ok = any(r.text == txt for r in res)
        stats["qrscan"][0] += ok
        stats["qrscan"][1] += t1 - t0
        if not ok:
            fails.append((i, q.designator, txt))
            if a.save:
                os.makedirs(a.save, exist_ok=True)
                import cv2
                cv2.imwrite(os.path.join(a.save, "fail_%03d_%s.png" % (i, q.designator)), img)
        if zxingcpp and not a.nozx:
            fmt = zxingcpp.BarcodeFormat.MicroQRCode if a.micro else zxingcpp.BarcodeFormat.QRCode
            t0 = time.perf_counter()
            zr = zxingcpp.read_barcodes(img, formats=fmt)
            t1 = time.perf_counter()
            stats["zxing"][0] += any(r.text == txt for r in zr)
            stats["zxing"][1] += t1 - t0
    n = max(1, rendered)
    for k, (ok, t) in stats.items():
        if k == "zxing" and (a.nozx or not zxingcpp):
            continue
        print("%-7s %5.1f%%  %.2f ms/img" % (k, 100.0 * ok / n, 1000 * t / n))
    if fails:
        print("qrscan failures (first 10):", fails[:10])


if __name__ == "__main__":
    main()
