#!/usr/bin/env python3
"""Turn bench/results/results.json into a Markdown report and PNG charts.

    python3 bench/report.py [--results bench/results/results.json]
"""
from __future__ import annotations

import argparse
import collections
import json
import math
import os

import matplotlib

matplotlib.use("Agg")
import matplotlib.patheffects as pe  # noqa: E402
import matplotlib.pyplot as plt  # noqa: E402
from matplotlib import font_manager  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))

# Reference categorical palette (validated: adjacent CVD dE >= 11.8, normal >= 20.5)
SERIES = ["#257de0", "#f47230", "#00b894", "#f2a600", "#ee7fac", "#008a17", "#6a4ce2", "#ec4647"]
SEQ = ["#cce3fd", "#b6d5f8", "#9dc8f7", "#84b9f3", "#6aabf1", "#519ced", "#338ced", "#257de0",
       "#2370cd", "#1b64be", "#1757ac", "#0f4a96", "#0e3d7e"]
INK, INK2, GRID, AXIS = "#191919", "#666666", "#e7e7e7", "#c2c2c2"

DECODER_ORDER = ["qrscan", "qrscan-fast", "zxing-cpp", "zbar", "opencv", "opencv-aruco", "wechat"]
CATEGORY_JA = {
    "module_size": "モジュールサイズ（極小）",
    "blur": "ぼけ",
    "noise": "ノイズ",
    "contrast": "低コントラスト",
    "perspective": "射影歪み",
    "lighting": "照明ムラ",
    "jpeg": "JPEG 圧縮",
    "damage": "汚れ・欠損",
    "curved": "曲面",
    "high_version": "高バージョン (v10-40)",
    "micro_qr": "Micro QR",
    "polarity": "反転・鏡像",
    "multi": "複数コード",
    "hd_frame": "HD フレーム",
    "negative": "コードなし画像",
}


def setup_fonts():
    for name in ["IPAPGothic", "IPAGothic", "Noto Sans CJK JP"]:
        if any(name == f.name for f in font_manager.fontManager.ttflist):
            plt.rcParams["font.family"] = name
            break
    plt.rcParams.update({
        "axes.edgecolor": AXIS, "axes.labelcolor": INK2, "xtick.color": INK2, "ytick.color": INK2,
        "text.color": INK, "axes.titlecolor": INK, "axes.grid": True, "grid.color": GRID,
        "grid.linewidth": 0.8, "axes.spines.top": False, "axes.spines.right": False,
        "figure.dpi": 100, "savefig.dpi": 160, "font.size": 10,
    })


def load(paths):
    res = None
    for p in paths:
        with open(p) as f:
            r = json.load(f)
        if res is None:
            res = r
        else:
            have = {(x["category"], x["level"], x["decoder"]) for x in r["rows"]}
            res["rows"] = [x for x in res["rows"] if (x["category"], x["level"], x["decoder"]) not in have]
            res["rows"] += r["rows"]
            res["meta"]["versions"].update(r["meta"].get("versions", {}))
    return res


def decoders_in(rows):
    present = {r["decoder"] for r in rows}
    return [d for d in DECODER_ORDER if d in present] + sorted(present - set(DECODER_ORDER))


def color_of(decs):
    return {d: SERIES[i % len(SERIES)] for i, d in enumerate(decs)}


def cat_rates(rows, decs, cats):
    """category -> decoder -> (correct, expected, times...)."""
    agg = {}
    for r in rows:
        if r["category"] not in cats:
            continue
        a = agg.setdefault(r["category"], {}).setdefault(r["decoder"], [0, 0, 0.0, 0, 0])
        a[0] += r["correct"]
        a[1] += r["expected"]
        a[2] += r["ms_mean"] * r["images"]
        a[3] += r["images"]
        a[4] += r["fp"]
    return agg


def level_sort_key(level):
    try:
        return float("".join(ch for ch in level.split("=")[-1] if ch.isdigit() or ch == "."))
    except ValueError:
        return 0.0


def chart_module_size(rows, decs, colors, out):
    data = collections.defaultdict(dict)
    for r in rows:
        if r["category"] == "module_size" and r["expected"]:
            data[r["decoder"]][float(r["level"].replace("px", ""))] = 100.0 * r["rate"]
    if not data:
        return None
    fig, ax = plt.subplots(figsize=(7.2, 4.2))
    for d in decs:
        if d not in data:
            continue
        xs = sorted(data[d])
        ys = [data[d][x] for x in xs]
        ax.plot(xs, ys, color=colors[d], linewidth=2, marker="o", markersize=5,
                markeredgecolor="white", markeredgewidth=1.2, label=d, zorder=3 if d == "qrscan" else 2,
                path_effects=[pe.Stroke(linewidth=4.5, foreground="white"), pe.Normal()])
    ax.set_xlabel("モジュールサイズ（ピクセル / モジュール）")
    ax.set_ylabel("認識率 (%)")
    ax.set_ylim(-3, 103)
    ax.set_title("極小 QR コードの認識率（回転・ぼけ σ=0.4px・ノイズ σ=2）", loc="left", fontsize=11,
                 pad=30)
    ax.legend(frameon=False, ncol=len(decs), loc="lower left", bbox_to_anchor=(0, 1.0), fontsize=9,
              handlelength=1.6, columnspacing=1.2)
    fig.tight_layout()
    path = os.path.join(out, "module_size.png")
    fig.savefig(path, facecolor="white")
    plt.close(fig)
    return path


def chart_heatmap(rows, decs, cats, out):
    agg = cat_rates(rows, decs, cats)
    cats = [c for c in cats if c in agg and c != "negative"]
    if not cats:
        return None
    fig, ax = plt.subplots(figsize=(1.25 * len(decs) + 2.8, 0.42 * len(cats) + 1.3))
    ax.grid(False)
    for i, c in enumerate(cats):
        for j, d in enumerate(decs):
            v = agg[c].get(d)
            if not v or not v[1]:
                ax.add_patch(plt.Rectangle((j, i), 0.96, 0.92, color="#f4f4f4"))
                ax.text(j + 0.48, i + 0.46, "対象外", ha="center", va="center", fontsize=8, color=INK2)
                continue
            rate = v[0] / v[1]
            k = min(len(SEQ) - 1, int(rate * (len(SEQ) - 1) + 0.5))
            ax.add_patch(plt.Rectangle((j, i), 0.96, 0.92, color=SEQ[k]))
            ax.text(j + 0.48, i + 0.46, "%.0f" % (100 * rate), ha="center", va="center", fontsize=9,
                    color="white" if k >= 7 else INK)
    ax.set_xlim(0, len(decs))
    ax.set_ylim(len(cats), 0)
    ax.set_xticks([j + 0.48 for j in range(len(decs))])
    ax.set_xticklabels(decs, fontsize=9)
    ax.xaxis.tick_top()
    ax.set_yticks([i + 0.46 for i in range(len(cats))])
    ax.set_yticklabels([CATEGORY_JA.get(c, c) for c in cats], fontsize=9)
    for s in ax.spines.values():
        s.set_visible(False)
    ax.tick_params(length=0)
    ax.set_title("カテゴリ別の認識率 (%)", loc="left", fontsize=11, pad=24)
    fig.tight_layout()
    path = os.path.join(out, "categories.png")
    fig.savefig(path, facecolor="white")
    plt.close(fig)
    return path


def chart_speed(rows, decs, cats, out):
    pos = {d: [0.0, 0] for d in decs}
    neg = {d: [0.0, 0] for d in decs}
    for r in rows:
        tgt = neg if r["category"] == "negative" else pos
        if r["category"] in cats and r["decoder"] in tgt and r["category"] not in ("micro_qr",):
            tgt[r["decoder"]][0] += r["ms_mean"] * r["images"]
            tgt[r["decoder"]][1] += r["images"]
    fig, ax = plt.subplots(figsize=(7.2, 0.42 * len(decs) + 1.4))
    ys = list(range(len(decs)))
    for series, data, col, mk, lab in [(0, pos, SERIES[0], "o", "コードあり画像"),
                                       (1, neg, SERIES[1], "D", "コードなし画像")]:
        xs, yy = [], []
        for y, d in zip(ys, decs):
            if data[d][1]:
                xs.append(data[d][0] / data[d][1])
                yy.append(y)
        ax.scatter(xs, yy, s=46, color=col, marker=mk, label=lab, zorder=3, edgecolors="white",
                   linewidths=1.2)
        for x, y in zip(xs, yy):
            ax.annotate("%.2f" % x if x < 10 else "%.0f" % x, (x, y), textcoords="offset points",
                        xytext=(0, 8 if series == 0 else -14), ha="center", fontsize=8, color=INK2)
    ax.set_xscale("log")
    ax.set_yticks(ys)
    ax.set_yticklabels(decs)
    ax.set_ylim(len(decs) - 0.5, -0.7)
    ax.set_xlabel("1 画像あたりの平均処理時間 (ms, 対数軸, 単一スレッド)")
    ax.set_title("処理時間", loc="left", fontsize=11)
    ax.legend(frameon=False, loc="lower right", fontsize=9)
    fig.tight_layout()
    path = os.path.join(out, "speed.png")
    fig.savefig(path, facecolor="white")
    plt.close(fig)
    return path


def overall(rows, decs, cats):
    """Macro average over categories (QR categories only for fairness) and mean time."""
    agg = cat_rates(rows, decs, cats)
    res = {}
    for d in decs:
        rates, t, n, fp = [], 0.0, 0, 0
        for c, per in agg.items():
            v = per.get(d)
            if not v:
                continue
            t += v[2]
            n += v[3]
            fp += v[4]
            if c in ("negative", "micro_qr") or not v[1]:
                continue
            rates.append(v[0] / v[1])
        res[d] = {
            "macro": 100.0 * sum(rates) / len(rates) if rates else float("nan"),
            "ms": t / n if n else float("nan"),
            "fp": fp,
        }
    return res


def chart_pareto(ov, decs, out):
    fig, ax = plt.subplots(figsize=(6.4, 4.0))
    xs = [ov[d]["ms"] for d in decs]
    ys = [ov[d]["macro"] for d in decs]
    ax.scatter(xs, ys, s=60, color=SERIES[0], edgecolors="white", linewidths=1.2, zorder=3)
    for d, x, y in zip(decs, xs, ys):
        ax.annotate(d, (x, y), textcoords="offset points", xytext=(7, -3), fontsize=9, color=INK)
    ax.set_xscale("log")
    ax.set_xlabel("平均処理時間 (ms / 画像, 対数軸)  ← 速い")
    ax.set_ylabel("QR カテゴリ平均の認識率 (%)  ↑ 高精度")
    ax.set_title("精度と速度", loc="left", fontsize=11)
    ax.set_ylim(0, 100)
    fig.tight_layout()
    path = os.path.join(out, "pareto.png")
    fig.savefig(path, facecolor="white")
    plt.close(fig)
    return path


def fmt_rate(r):
    return "—" if r is None else "%.1f" % (100.0 * r)


def markdown(res, decs, cats, ov, charts):
    rows = res["rows"]
    m = res["meta"]
    L = []
    L.append("# QR コード読み取りベンチマーク結果\n")
    L.append("- 実行日時: %s / CPU: %s (%s コア, 計測は単一スレッド)" % (
        m["date"], m.get("processor", ""), m.get("cpu_count", "")))
    L.append("- Python %s / 計測: 1 画像あたり %d 回実行の中央値" % (m["python"], m["repeat"]))
    L.append("- ライブラリ: " + ", ".join("%s %s" % (k, v) for k, v in m["versions"].items() if v))
    L.append("")
    L.append("## 総合\n")
    L.append("| デコーダ | QR カテゴリ平均認識率 | 平均処理時間 (ms) | 誤認識 (件) |")
    L.append("|---|---:|---:|---:|")
    for d in decs:
        o = ov[d]
        L.append("| %s | %.1f%% | %.2f | %d |" % (d, o["macro"], o["ms"], o["fp"]))
    L.append("")
    for name, path in charts:
        if path:
            L.append("![%s](%s)\n" % (name, os.path.basename(path)))
    L.append("## カテゴリ別詳細（認識率 % / 平均 ms）\n")
    by = collections.defaultdict(lambda: collections.defaultdict(dict))
    for r in rows:
        by[r["category"]][r["level"]][r["decoder"]] = r
    for c in cats:
        if c not in by:
            continue
        L.append("### %s\n" % CATEGORY_JA.get(c, c))
        L.append("| 条件 | " + " | ".join(decs) + " |")
        L.append("|---|" + "---:|" * len(decs))
        levels = sorted(by[c], key=level_sort_key)
        for lv in levels:
            cells = []
            for d in decs:
                r = by[c][lv].get(d)
                if not r:
                    cells.append("対象外")
                elif c == "negative":
                    cells.append("誤 %d / %.1f ms" % (r["fp"], r["ms_mean"]))
                else:
                    cells.append("%s / %.1f" % (fmt_rate(r["rate"]), r["ms_mean"]))
            n = next(iter(by[c][lv].values()))["images"]
            L.append("| %s (n=%d) | " % (lv, n) + " | ".join(cells) + " |")
        L.append("")
    return "\n".join(L)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--results", action="append", default=[],
                    help="results.json file(s); later files override earlier rows")
    ap.add_argument("--out", default=os.path.join(HERE, "results"))
    a = ap.parse_args()
    if not a.results:
        a.results = [os.path.join(HERE, "results", "results.json")]
    setup_fonts()
    res = load(a.results)
    out = a.out
    os.makedirs(out, exist_ok=True)
    rows = res["rows"]
    decs = decoders_in(rows)
    colors = color_of(decs)
    cats = []
    for r in rows:
        if r["category"] not in cats:
            cats.append(r["category"])
    ov = overall(rows, decs, cats)
    charts = [
        ("精度と速度", chart_pareto(ov, decs, out)),
        ("極小コード", chart_module_size(rows, decs, colors, out)),
        ("カテゴリ別", chart_heatmap(rows, decs, cats, out)),
        ("処理時間", chart_speed(rows, decs, cats, out)),
    ]
    md = markdown(res, decs, cats, ov, charts)
    with open(os.path.join(out, "report.md"), "w") as f:
        f.write(md)
    print(md[:3000])


if __name__ == "__main__":
    main()
