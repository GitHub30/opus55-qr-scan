#!/usr/bin/env python3
"""Run the QR benchmark: every decoder on every dataset sample.

    python3 bench/run_bench.py                      # all categories, all decoders
    python3 bench/run_bench.py --categories module_size,micro_qr --scale 0.5
    python3 bench/run_bench.py --save-images bench/data   # also export the dataset

Accuracy = correctly decoded symbols / expected symbols (exact text match).
False positives = decoded strings that are not among the expected payloads.
Time = minimum of --repeat runs per image (single thread, decode call only); the
decoders are interleaved per image so that machine load affects all of them alike.
"""
from __future__ import annotations

import argparse
import collections
import importlib
import json
import os
import platform
import statistics
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import datasets  # noqa: E402
import decoders  # noqa: E402


def score(expected, got):
    """Multiset match: (#correct, #false positives)."""
    exp = collections.Counter(expected)
    correct = 0
    fp = 0
    for g in got:
        if exp[g] > 0:
            exp[g] -= 1
            correct += 1
        elif g not in expected:
            fp += 1
    return correct, fp


def run(args):
    names = args.decoders.split(",")
    decs = decoders.create(names)
    for spec in args.plugin:
        mod, cls = spec.split(":")
        decs.append(getattr(importlib.import_module(mod), cls)())
    cats = list(datasets.CATEGORIES) if args.categories == "all" else args.categories.split(",")
    results = {
        "meta": {
            "date": time.strftime("%Y-%m-%d %H:%M:%S"),
            "python": platform.python_version(),
            "machine": platform.machine(),
            "processor": platform.processor() or platform.machine(),
            "cpu_count": os.cpu_count(),
            "versions": decoders.library_versions(),
            "repeat": args.repeat,
            "seed": args.seed,
            "scale": args.scale,
        },
        "rows": [],
    }
    try:
        with open("/proc/cpuinfo") as f:
            for line in f:
                if line.startswith("model name"):
                    results["meta"]["processor"] = line.split(":", 1)[1].strip()
                    break
    except OSError:
        pass

    for cat in cats:
        t0 = time.time()
        samples = datasets.generate(cat, seed=args.seed, scale=args.scale)
        print("[%s] %d images generated in %.1fs" % (cat, len(samples), time.time() - t0), flush=True)
        if args.save_images:
            save_samples(samples, os.path.join(args.save_images, cat))
        # warm-up (lazy initialisation inside libraries)
        for d in decs:
            d.decode(samples[0].image)
        aggs = {d.name: collections.defaultdict(lambda: {"images": 0, "expected": 0, "correct": 0, "fp": 0,
                                                         "fp_images": 0, "times": [], "full": 0})
                for d in decs}
        # Images in the outer loop, decoders interleaved (rotating order) so that load
        # fluctuations of the machine affect every decoder alike.
        for si, s in enumerate(samples):
            order = decs[si % len(decs):] + decs[:si % len(decs)]
            outs = {}
            times = {d.name: [] for d in order}
            for r in range(args.repeat):
                for d in order:
                    if s.micro and not d.supports_micro:
                        continue
                    t = time.perf_counter()
                    out = d.decode(s.image)
                    times[d.name].append(time.perf_counter() - t)
                    outs.setdefault(d.name, out)
            for d in order:
                if d.name not in outs:
                    continue
                c, fp = score(s.texts, outs[d.name])
                a = aggs[d.name][s.level]
                a["images"] += 1
                a["expected"] += len(s.texts)
                a["correct"] += c
                a["fp"] += fp
                a["fp_images"] += 1 if fp else 0
                a["full"] += 1 if c == len(s.texts) else 0
                a["times"].append(min(times[d.name]))
        for d in decs:
            agg = aggs[d.name]
            for level, a in agg.items():
                ts = sorted(a["times"])
                row = {
                    "category": cat, "level": level, "decoder": d.name, "images": a["images"],
                    "expected": a["expected"], "correct": a["correct"], "fp": a["fp"],
                    "fp_images": a["fp_images"],
                    "rate": a["correct"] / a["expected"] if a["expected"] else None,
                    "ms_mean": 1000 * sum(ts) / len(ts),
                    "ms_median": 1000 * ts[len(ts) // 2],
                    "ms_p95": 1000 * ts[min(len(ts) - 1, int(0.95 * len(ts)))],
                }
                results["rows"].append(row)
            tot_e = sum(a["expected"] for a in agg.values())
            tot_c = sum(a["correct"] for a in agg.values())
            tot_t = sum(sum(a["times"]) for a in agg.values())
            tot_n = sum(a["images"] for a in agg.values())
            tot_fp = sum(a["fp"] for a in agg.values())
            if tot_n:
                print("  %-14s rate %6s  fp %3d  mean %7.2f ms" % (
                    d.name, ("%.1f%%" % (100.0 * tot_c / tot_e)) if tot_e else "-", tot_fp,
                    1000 * tot_t / tot_n), flush=True)
    os.makedirs(args.out, exist_ok=True)
    path = os.path.join(args.out, "results.json")
    with open(path, "w") as f:
        json.dump(results, f, indent=1)
    print("wrote", path)


def save_samples(samples, outdir):
    import cv2
    os.makedirs(outdir, exist_ok=True)
    labels = []
    for i, s in enumerate(samples):
        fn = "%04d.png" % i
        cv2.imwrite(os.path.join(outdir, fn), s.image)
        labels.append({"file": fn, "texts": s.texts, "level": s.level, "micro": s.micro, **s.meta})
    with open(os.path.join(outdir, "labels.json"), "w") as f:
        json.dump(labels, f, ensure_ascii=False, indent=1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--categories", default="all")
    ap.add_argument("--decoders", default="qrscan,qrscan-fast,zxing-cpp,zbar,opencv,opencv-aruco,wechat")
    ap.add_argument("--plugin", action="append", default=[], help="module:Class adapter to add")
    ap.add_argument("--scale", type=float, default=1.0, help="multiply images per level")
    ap.add_argument("--repeat", type=int, default=3, help="timing repetitions per image")
    ap.add_argument("--seed", type=int, default=2026)
    ap.add_argument("--out", default=os.path.join(HERE, "results"))
    ap.add_argument("--save-images", default="")
    run(ap.parse_args())


if __name__ == "__main__":
    main()
