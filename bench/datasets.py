"""Benchmark dataset definitions (deterministic, seeded synthetic scenes).

Each category is a list of levels; every level renders ``n`` images.  A sample
records the expected payloads so that any decoder can be scored on the same data.
"""
from __future__ import annotations

import math
import zlib
from dataclasses import dataclass, field

import numpy as np
import segno

from synth import RenderParams, background, postprocess, render

URL_ALPHABET = list("abcdefghijklmnopqrstuvwxyz0123456789-._~/?=&")


@dataclass
class Sample:
    image: np.ndarray
    texts: list
    category: str
    level: str
    micro: bool = False
    meta: dict = field(default_factory=dict)


def url_payload(rng, lo=10, hi=50):
    n = int(rng.integers(lo, hi + 1))
    return "https://" + "".join(rng.choice(URL_ALPHABET, size=n))


def make_qr(rng, lo=10, hi=50, error=None, version=None):
    txt = url_payload(rng, lo, hi)
    err = error or str(rng.choice(list("LMQH")))
    q = segno.make_qr(txt, error=err, version=version, boost_error=False)
    return np.array(q.matrix, dtype=np.uint8), txt, q.designator


def make_micro(rng, version=None):
    kind = rng.integers(0, 3)
    n = int(rng.integers(1, 8))
    if kind == 0:
        txt = "".join(rng.choice(list("0123456789"), size=n + 2))
    elif kind == 1:
        txt = "".join(rng.choice(list("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"), size=n))
    else:
        txt = "".join(rng.choice(list("abcdefghij"), size=max(1, n // 2)))
    try:
        q = segno.make_micro(txt, version=version, boost_error=False)
    except Exception:
        q = segno.make_micro(txt, boost_error=False)
    return np.array(q.matrix, dtype=np.uint8), txt, q.designator


def contrast_levels(c):
    mid, half = 125.0, 105.0 * c
    return mid - half, mid + half


def single(rng, category, level, params: RenderParams, sym=None, micro=False):
    m, txt, des = sym if sym is not None else make_qr(rng)
    for _ in range(5):
        try:
            img, corners = render(m, params, rng)
            return Sample(img, [txt], category, level, micro, {"symbol": des})
        except ValueError:
            params.module_px *= 0.9
    raise RuntimeError("cannot place symbol")


def base_params(rng, **kw):
    p = RenderParams(rotation_deg=float(rng.uniform(0, 360)), blur_sigma_px=0.4, noise_sigma=2.0)
    for k, v in kw.items():
        setattr(p, k, v)
    return p


# ----------------------------------------------------------------------------- categories
def cat_module_size(rng, n):
    for mp in [1.0, 1.1, 1.25, 1.5, 1.75, 2.0, 2.5, 3.0]:
        for _ in range(n):
            yield single(rng, "module_size", "%.2fpx" % mp, base_params(rng, module_px=mp))


def cat_blur(rng, n):
    for b in [0.6, 0.9, 1.2, 1.5, 1.8]:
        for _ in range(n):
            yield single(rng, "blur", "sigma=%.1fpx" % b,
                         base_params(rng, module_px=3.0, blur_sigma_px=b))


def cat_noise(rng, n):
    for s in [5, 10, 20, 30]:
        for _ in range(n):
            yield single(rng, "noise", "sigma=%d" % s, base_params(rng, module_px=3.0, noise_sigma=s))


def cat_contrast(rng, n):
    for c in [0.4, 0.25, 0.15, 0.1]:
        for _ in range(n):
            d, l = contrast_levels(c)
            yield single(rng, "contrast", "%d levels" % int(l - d),
                         base_params(rng, module_px=3.0, dark=d, light=l))


def cat_perspective(rng, n):
    for pp in [0.05, 0.10, 0.15, 0.20]:
        for _ in range(n):
            yield single(rng, "perspective", "%.2f" % pp,
                         base_params(rng, module_px=3.0, perspective=pp))


def cat_lighting(rng, n):
    for g in [0.4, 0.8]:
        for _ in range(n):
            yield single(rng, "lighting", "gradient=%.1f" % g,
                         base_params(rng, module_px=3.0, gradient=g))


def cat_jpeg(rng, n):
    for q in [40, 20, 10]:
        for _ in range(n):
            yield single(rng, "jpeg", "q=%d" % q, base_params(rng, module_px=2.5, jpeg_quality=q))


def cat_damage(rng, n):
    for o in [0.03, 0.06, 0.10]:
        for _ in range(n):
            sym = make_qr(rng, error="H")
            yield single(rng, "damage", "%d%% occluded" % int(o * 100),
                         base_params(rng, module_px=4.0, occlusion=o), sym=sym)


def cat_curved(rng, n):
    for c in [0.01, 0.02, 0.03]:
        for _ in range(n):
            yield single(rng, "curved", "bulge=%.0f%%" % (c * 100),
                         base_params(rng, module_px=4.0, cylinder=c))


def cat_high_version(rng, n):
    for lo, hi, label in [(10, 19, "v10-19"), (20, 29, "v20-29"), (30, 40, "v30-40")]:
        for _ in range(n):
            v = int(rng.integers(lo, hi + 1))
            err = str(rng.choice(list("LM")))
            # grow the payload until it no longer fits, keep the largest that does
            best = None
            length = 40
            while True:
                txt = url_payload(rng, length, length)
                try:
                    best = (segno.make_qr(txt, error=err, version=v, boost_error=False), txt)
                    length = int(length * 1.25) + 10
                except Exception:
                    break
            q, txt = best
            m = np.array(q.matrix, dtype=np.uint8)
            mp = float(rng.uniform(2.5, 3.0))
            yield single(rng, "high_version", label,
                         base_params(rng, canvas=(1280, 960), module_px=mp),
                         sym=(m, txt, q.designator))


def cat_micro(rng, n):
    for mp in [1.5, 2.0, 3.0, 4.0]:
        for _ in range(n):
            sym = make_micro(rng)
            yield single(rng, "micro_qr", "%.1fpx" % mp,
                         base_params(rng, module_px=mp, quiet_zone=2), sym=sym, micro=True)


def cat_inverted_mirrored(rng, n):
    for kind in ["inverted", "mirrored"]:
        for _ in range(n):
            p = base_params(rng, module_px=3.0)
            if kind == "inverted":
                p.invert = True
            else:
                p.mirror = True
            yield single(rng, "polarity", kind, p)


def cat_multi(rng, n):
    W, H = 1280, 960
    for _ in range(n):
        cols, rows = int(rng.integers(2, 5)), int(rng.integers(2, 4))
        cw, ch = W // cols, H // rows
        bg = background(rng, W, H, True)
        texts = []
        for r in range(rows):
            for c in range(cols):
                m, txt, des = make_qr(rng, 8, 30)
                p = base_params(rng, canvas=(cw, ch), module_px=float(rng.uniform(2.0, 4.0)))
                for _ in range(5):
                    try:
                        bg, _ = render(m, p, rng, bg=bg, post=False, origin=(c * cw, r * ch))
                        texts.append(txt)
                        break
                    except ValueError:
                        p.module_px *= 0.85
        img = postprocess(bg, base_params(rng), rng)
        yield Sample(img, texts, "multi", "%d codes" % len(texts))


def cat_hd(rng, n):
    for _ in range(n):
        yield single(rng, "hd_frame", "1920x1080",
                     base_params(rng, canvas=(1920, 1080), module_px=float(rng.uniform(2.0, 3.0))))


def cat_negative(rng, n):
    for size in [(640, 480), (1920, 1080)]:
        for _ in range(n if size[0] == 640 else max(1, n // 3)):
            bg = background(rng, size[0], size[1], True)
            img = postprocess(bg, base_params(rng), rng)
            yield Sample(img, [], "negative", "%dx%d" % size)


CATEGORIES = {
    "module_size": (cat_module_size, 60),
    "blur": (cat_blur, 40),
    "noise": (cat_noise, 40),
    "contrast": (cat_contrast, 40),
    "perspective": (cat_perspective, 40),
    "lighting": (cat_lighting, 40),
    "jpeg": (cat_jpeg, 40),
    "damage": (cat_damage, 40),
    "curved": (cat_curved, 40),
    "high_version": (cat_high_version, 20),
    "micro_qr": (cat_micro, 40),
    "polarity": (cat_inverted_mirrored, 30),
    "multi": (cat_multi, 15),
    "hd_frame": (cat_hd, 30),
    "negative": (cat_negative, 60),
}


def generate(category, seed=2026, scale=1.0):
    fn, n = CATEGORIES[category]
    rng = np.random.default_rng([seed, zlib.crc32(category.encode())])
    return list(fn(rng, max(1, int(round(n * scale)))))
