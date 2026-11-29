#!/usr/bin/env python3
"""Real-photo benchmark on the public BoofCV QR detection dataset (qrcodes_v3).

The dataset (536 photos with 1232 symbols in 16 categories, ~200 MB) is not redistributed here.
Download and unpack it, then point this script at the ``detection`` folder:

    curl -O https://boofcv.org/notwiki/regression/fiducial/qrcodes_v3.zip
    unzip qrcodes_v3.zip
    python3 bench/boofcv_bench.py qrcodes/detection

Ground truth gives the four corners of every symbol (no payload), so a symbol counts
as read when a decoder returns a result whose centre lies inside its polygon.
Results that match no ground-truth polygon are counted as false positives.
"""
from __future__ import annotations

import argparse
import json
import os
import platform
import sys
import time

import cv2
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import decoders  # noqa: E402


def load_truth(path):
    """Two formats: 'SETS' followed by one symbol (4 corners) per line, or one corner
    (x y) per line with four consecutive corners per symbol."""
    polys, pending = [], []
    with open(path) as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#") or line == "SETS":
                continue
            v = [float(x) for x in line.split()]
            if len(v) >= 8:
                polys.append(np.array(v[:8]).reshape(4, 2))
            elif len(v) == 2:
                pending.append(v)
                if len(pending) == 4:
                    polys.append(np.array(pending))
                    pending = []
    return polys


def inside(poly, pt, margin=0.0):
    c = poly.mean(axis=0)
    p = np.array(pt, dtype=float)
    if margin:
        poly = c + (poly - c) * (1 + margin)
    return cv2.pointPolygonTest(poly.astype(np.float32), (float(p[0]), float(p[1])), False) >= 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("detection_dir")
    ap.add_argument("--decoders", default="qrscan,qrscan-fast,zxing-cpp,zbar,opencv,opencv-aruco,wechat")
    ap.add_argument("--repeat", type=int, default=1)
    ap.add_argument("--out", default=os.path.join(HERE, "results", "results_boofcv.json"))
    a = ap.parse_args()
    decs = decoders.create(a.decoders.split(","))
    rows = []
    cats = sorted(d for d in os.listdir(a.detection_dir) if os.path.isdir(os.path.join(a.detection_dir, d)))
    for cat in cats:
        folder = os.path.join(a.detection_dir, cat)
        images = sorted(f for f in os.listdir(folder) if f.lower().endswith((".jpg", ".png")))
        samples = []
        for fn in images:
            txt = os.path.join(folder, os.path.splitext(fn)[0] + ".txt")
            if not os.path.exists(txt):
                continue
            # The ground truth refers to the stored pixels: do not apply the EXIF
            # orientation (several photos carry orientation 6, i.e. a 90 degree turn).
            gray = cv2.imread(os.path.join(folder, fn), cv2.IMREAD_GRAYSCALE | cv2.IMREAD_IGNORE_ORIENTATION)
            if gray is None:
                continue
            samples.append((gray, load_truth(txt)))
        stats = {d.name: {"expected": 0, "correct": 0, "fp": 0, "times": []} for d in decs}
        for si, (gray, polys) in enumerate(samples):
            order = decs[si % len(decs):] + decs[:si % len(decs)]
            for d in order:
                best = None
                out = None
                for _ in range(a.repeat):
                    t = time.perf_counter()
                    res = d.decode_pos(gray)
                    dt = time.perf_counter() - t
                    best = dt if best is None else min(best, dt)
                    if out is None:
                        out = res
                hit = [False] * len(polys)
                fp = 0
                for text, corners in out:
                    c = np.mean(np.array(corners, dtype=float), axis=0)
                    matched = False
                    for k, poly in enumerate(polys):
                        if inside(poly, c, 0.1):
                            hit[k] = True
                            matched = True
                            break
                    fp += 0 if matched else 1
                st = stats[d.name]
                st["expected"] += len(polys)
                st["correct"] += sum(hit)
                st["fp"] += fp
                st["times"].append(best)
        line = "%-14s" % cat
        for d in decs:
            st = stats[d.name]
            ts = sorted(st["times"])
            rows.append({
                "category": "boofcv", "level": cat, "decoder": d.name, "images": len(ts),
                "expected": st["expected"], "correct": st["correct"], "fp": st["fp"], "fp_images": 0,
                "rate": st["correct"] / st["expected"] if st["expected"] else None,
                "ms_mean": 1000 * sum(ts) / max(1, len(ts)), "ms_median": 1000 * ts[len(ts) // 2] if ts else 0,
                "ms_p95": 1000 * ts[min(len(ts) - 1, int(0.95 * len(ts)))] if ts else 0,
            })
            line += " %s %5.1f%%" % (d.name, 100.0 * st["correct"] / max(1, st["expected"]))
        print(line, flush=True)
    os.makedirs(os.path.dirname(a.out), exist_ok=True)
    meta = {"date": time.strftime("%Y-%m-%d %H:%M:%S"), "python": platform.python_version(),
            "machine": platform.machine(), "repeat": a.repeat, "versions": decoders.library_versions(),
            "dataset": "BoofCV qrcodes_v3 detection", "orientation": "stored pixels (EXIF orientation ignored)"}
    with open(a.out, "w") as f:
        json.dump({"meta": meta, "rows": rows}, f, indent=1)
    print("wrote", a.out)


if __name__ == "__main__":
    main()
