"""Physically motivated synthetic renderer for QR / Micro QR benchmark images.

A symbol (module matrix) is placed in a scene through a homography, rendered
with super-sampling (area integration over each pixel), then degraded by an
optical blur (Gaussian PSF), uneven illumination, sensor noise, quantisation
and optional JPEG compression.
"""
from __future__ import annotations

import math
from dataclasses import dataclass, field

import cv2
import numpy as np


@dataclass
class RenderParams:
    canvas: tuple = (640, 480)        # width, height
    module_px: float = 3.0            # average module size in pixels
    rotation_deg: float = 0.0
    perspective: float = 0.0          # max corner displacement as fraction of symbol size
    blur_sigma_px: float = 0.0        # Gaussian PSF sigma in pixels
    noise_sigma: float = 0.0          # additive Gaussian noise (gray levels)
    dark: float = 20.0                # dark module level
    light: float = 230.0              # light module level
    gradient: float = 0.0             # illumination gradient amplitude (fraction)
    jpeg_quality: int = 0             # 0 = no JPEG
    occlusion: float = 0.0            # fraction of symbol area covered by blobs
    quiet_zone: int = 4
    clutter: bool = True
    supersample: int = 4
    cylinder: float = 0.0             # curvature: max bulge as fraction of symbol width
    invert: bool = False
    mirror: bool = False
    extra: dict = field(default_factory=dict)


def _background(rng, w, h, clutter):
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    base = rng.uniform(90, 200)
    gx, gy = rng.uniform(-0.15, 0.15, size=2)
    bg = base * (1 + gx * (xx / w - 0.5) + gy * (yy / h - 0.5))
    bg = bg.astype(np.float32)
    if clutter:
        img = np.clip(bg, 0, 255).astype(np.uint8)
        n = rng.integers(15, 40)
        for _ in range(n):
            col = int(rng.integers(0, 256))
            kind = rng.integers(0, 4)
            x, y = int(rng.integers(0, w)), int(rng.integers(0, h))
            if kind == 0:
                cv2.rectangle(img, (x, y), (x + int(rng.integers(5, 80)), y + int(rng.integers(5, 80))),
                              col, -1)
            elif kind == 1:
                cv2.circle(img, (x, y), int(rng.integers(3, 40)), col, int(rng.choice([-1, 1, 2, 3])))
            elif kind == 2:
                cv2.line(img, (x, y), (int(rng.integers(0, w)), int(rng.integers(0, h))), col,
                         int(rng.integers(1, 4)))
            else:
                txt = "".join(rng.choice(list("ABCDEFGHJKLMNPQRSTUVWXYZ0123456789"), size=8))
                cv2.putText(img, txt, (x, y), cv2.FONT_HERSHEY_SIMPLEX, float(rng.uniform(0.4, 1.5)),
                            col, int(rng.integers(1, 3)))
        bg = cv2.GaussianBlur(img.astype(np.float32), (0, 0), 0.8)
    return bg


def postprocess(img: np.ndarray, p: RenderParams, rng: np.random.Generator) -> np.ndarray:
    """Optical blur, illumination gradient, sensor noise, quantisation and JPEG."""
    H, W = img.shape
    if p.gradient > 0:
        yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
        ang = rng.uniform(0, 2 * math.pi)
        g = (np.cos(ang) * (xx - W / 2) + np.sin(ang) * (yy - H / 2)) / (0.5 * max(W, H))
        img = img * (1 + p.gradient * g)
    if p.blur_sigma_px > 0:
        img = cv2.GaussianBlur(img, (0, 0), p.blur_sigma_px)
    if p.noise_sigma > 0:
        img = img + rng.normal(0, p.noise_sigma, size=img.shape).astype(np.float32)
    if p.invert:
        img = 255 - img
    img = np.clip(np.rint(img), 0, 255).astype(np.uint8)
    if p.jpeg_quality > 0:
        ok, buf = cv2.imencode(".jpg", img, [cv2.IMWRITE_JPEG_QUALITY, int(p.jpeg_quality)])
        img = cv2.imdecode(buf, cv2.IMREAD_GRAYSCALE)
    return img


def background(rng, w, h, clutter=True):
    return _background(rng, w, h, clutter)


def render(matrix: np.ndarray, p: RenderParams, rng: np.random.Generator, bg=None, post=True,
           origin=(0, 0)):
    """Render a module matrix (1 = dark).  Returns (uint8 image, 4x2 corner array).

    With ``bg`` (float32 image) the symbol is composited into the region of ``bg`` of
    size p.canvas at ``origin``; ``post=False`` skips blur / noise / JPEG so that several
    symbols can be composited before post-processing the whole frame.
    """
    m = np.asarray(matrix, dtype=np.uint8)
    if p.mirror:
        m = m.T.copy()
    d = m.shape[0]
    qz = p.quiet_zone
    W, H = p.canvas
    side = (d + 2 * qz) * p.module_px
    if side > 0.98 * min(W, H):
        raise ValueError("symbol does not fit into canvas")
    # corners of the symbol including quiet zone, before perspective
    th = math.radians(p.rotation_deg)
    c, s = math.cos(th), math.sin(th)
    half = side / 2
    sq = np.array([[-half, -half], [half, -half], [half, half], [-half, half]])
    rotm = np.array([[c, -s], [s, c]])
    pts = sq @ rotm.T
    if p.perspective > 0:
        pts = pts + rng.uniform(-p.perspective, p.perspective, size=(4, 2)) * side
    # translate into canvas (keep inside with margin)
    mn, mx = pts.min(axis=0), pts.max(axis=0)
    span = mx - mn
    if span[0] > W - 4 or span[1] > H - 4:
        scale = 0.95 * min((W - 4) / span[0], (H - 4) / span[1])
        pts = pts * scale
        mn, mx = pts.min(axis=0), pts.max(axis=0)
        span = mx - mn
    ox = rng.uniform(2 - mn[0], W - 2 - mx[0])
    oy = rng.uniform(2 - mn[1], H - 2 - mx[1])
    pts = pts + np.array([ox, oy])
    src = np.array([[-qz, -qz], [d + qz, -qz], [d + qz, d + qz], [-qz, d + qz]], dtype=np.float64)
    Hm = cv2.getPerspectiveTransform(src.astype(np.float32), pts.astype(np.float32))
    Hinv = np.linalg.inv(Hm)

    ss = p.supersample
    full = bg
    if full is None:
        bg = _background(rng, W, H, p.clutter)
    else:
        ox0, oy0 = origin
        bg = full[oy0:oy0 + H, ox0:ox0 + W]
    # super-sampled coordinates restricted to the symbol bounding box
    x0 = int(max(0, math.floor(pts[:, 0].min()) - 2))
    x1 = int(min(W, math.ceil(pts[:, 0].max()) + 2))
    y0 = int(max(0, math.floor(pts[:, 1].min()) - 2))
    y1 = int(min(H, math.ceil(pts[:, 1].max()) + 2))
    bw, bh = x1 - x0, y1 - y0
    sub = (np.arange(ss) + 0.5) / ss
    xs = (x0 + np.arange(bw)[:, None] + sub[None, :]).reshape(-1)
    ys = (y0 + np.arange(bh)[:, None] + sub[None, :]).reshape(-1)
    X, Y = np.meshgrid(xs, ys)
    den = Hinv[2, 0] * X + Hinv[2, 1] * Y + Hinv[2, 2]
    U = (Hinv[0, 0] * X + Hinv[0, 1] * Y + Hinv[0, 2]) / den
    V = (Hinv[1, 0] * X + Hinv[1, 1] * Y + Hinv[1, 2]) / den
    if p.cylinder > 0:
        # bulge: displace v by a parabola across u (surface curvature)
        t = (U / d) * 2 - 1
        V = V + p.cylinder * d * (1 - t * t)
    inside_sym = (U >= -qz) & (U < d + qz) & (V >= -qz) & (V < d + qz)
    iu = np.floor(U).astype(np.int64)
    iv = np.floor(V).astype(np.int64)
    in_mat = (iu >= 0) & (iu < d) & (iv >= 0) & (iv < d)
    dark = np.zeros(U.shape, dtype=bool)
    dark[in_mat] = m[iv[in_mat], iu[in_mat]] > 0
    val = np.where(dark, p.dark, p.light).astype(np.float32)
    # occlusion blobs (dirt / stains) in symbol space
    if p.occlusion > 0:
        area = d * d * p.occlusion
        while area > 0:
            r = rng.uniform(1.0, max(1.5, d * 0.08))
            cu, cv_ = rng.uniform(0, d, size=2)
            col = p.dark if rng.random() < 0.5 else p.light
            mask = (U - cu) ** 2 + (V - cv_) ** 2 < r * r
            val[mask & inside_sym] = col
            area -= math.pi * r * r
    sym = val.reshape(bh, ss, bw, ss).mean(axis=(1, 3))
    inside = inside_sym.reshape(bh, ss, bw, ss).mean(axis=(1, 3))
    region = bg[y0:y1, x0:x1]
    bg[y0:y1, x0:x1] = region * (1 - inside) + sym * inside
    corners = cv2.perspectiveTransform(
        np.array([[[0, 0], [d, 0], [d, d], [0, d]]], dtype=np.float32), Hm)[0]
    if full is not None:
        corners = corners + np.array(origin, dtype=np.float32)
    if not post:
        return (full if full is not None else bg), corners
    img = postprocess(full if full is not None else bg, p, rng)
    return img, corners
