"""qrscan - fast, accurate QR Code / Micro QR Code reader.

Example::

    import qrscan
    from PIL import Image
    for r in qrscan.decode(Image.open("photo.jpg")):
        print(r.text, r.format, r.version, r.ec_level, r.corners)
"""
from __future__ import annotations

from dataclasses import dataclass, field
from typing import List, Tuple

from . import _qrscan

__all__ = ["decode", "Result", "QR", "MICRO_QR", "ALL", "FAST", "NORMAL", "THOROUGH"]
__version__ = _qrscan.native_version

QR = 1
MICRO_QR = 2
ALL = 3
FAST = 0
NORMAL = 1
THOROUGH = 2

_EFFORT = {"fast": FAST, "normal": NORMAL, "thorough": THOROUGH}


@dataclass
class Result:
    text: str
    bytes: bytes
    format: str
    version: int
    ec_level: str
    mask: int
    mirrored: bool
    inverted: bool
    corners: Tuple[Tuple[float, float], ...]
    eci: int = -1
    sa_index: int = -1
    sa_count: int = 0
    sa_parity: int = 0
    errors_corrected: int = 0
    module_size: float = 0.0
    extra: dict = field(default_factory=dict)


def _to_gray(image):
    """Return (buffer, width, height, stride) for numpy arrays, PIL images or raw tuples."""
    try:
        import numpy as np  # noqa: F401
    except ImportError:  # pragma: no cover
        np = None
    if hasattr(image, "mode") and hasattr(image, "convert"):  # PIL
        if image.mode != "L":
            image = image.convert("L")
        w, h = image.size
        return image.tobytes(), w, h, w
    if np is not None and isinstance(image, np.ndarray):
        a = image
        if a.ndim == 3:
            if a.shape[2] == 1:
                a = a[:, :, 0]
            else:
                # assume RGB(A); ITU-R BT.601 luma
                a = (a[:, :, 0].astype(np.uint16) * 77 + a[:, :, 1].astype(np.uint16) * 150 +
                     a[:, :, 2].astype(np.uint16) * 29 + 128) >> 8
        if a.dtype != np.uint8:
            a = np.clip(a, 0, 255).astype(np.uint8)
        if a.ndim != 2:
            raise ValueError("expected a 2-D grayscale or 3-D colour image")
        if not a.flags["C_CONTIGUOUS"]:
            a = np.ascontiguousarray(a)
        h, w = a.shape
        return memoryview(a).cast("B"), w, h, w
    if isinstance(image, tuple) and len(image) in (3, 4):
        data, w, h = image[:3]
        stride = image[3] if len(image) == 4 else w
        return data, w, h, stride
    raise TypeError("unsupported image type: %r" % type(image))


def decode(image, formats: int = ALL, effort="normal", try_invert: bool = True,
           max_symbols: int = 0) -> List[Result]:
    """Decode all QR / Micro QR symbols in *image*.

    image   : numpy array (H x W gray or H x W x 3 RGB), PIL image, or
              (buffer, width, height[, stride]) tuple of 8-bit gray pixels
    formats : QR, MICRO_QR or ALL
    effort  : "fast", "normal" (default) or "thorough"
    """
    data, w, h, stride = _to_gray(image)
    eff = _EFFORT[effort] if isinstance(effort, str) else int(effort)
    out = []
    for d in _qrscan.decode_gray(data, w, h, stride, formats, eff, 1 if try_invert else 0,
                                 max_symbols):
        out.append(Result(**d))
    return out
