"""Uniform adapters for the QR decoders under test.

Every adapter takes an 8-bit grayscale numpy image and returns a list of decoded
text strings.  Adapters are created lazily so that a missing library only removes
that decoder from the comparison.

To add another engine (for example a commercial SDK such as DENSO WAVE's), write a
class with ``name``, ``supports_micro`` and ``decode(gray) -> list[str]`` and
register it in ``ALL_DECODERS`` (or pass ``--plugin module:Class`` to run_bench.py).
"""
from __future__ import annotations

import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
# QRSCAN_PYPATH selects another build of the Python package (e.g. a test build)
sys.path.insert(0, os.environ.get("QRSCAN_PYPATH") or os.path.join(HERE, "..", "python"))


class QrScan:
    name = "qrscan"
    supports_micro = True

    def __init__(self, effort="normal"):
        import qrscan
        self._qrscan = qrscan
        self.effort = effort
        if effort != "normal":
            self.name = "qrscan-" + effort

    def decode(self, gray):
        return [r.text for r in self._qrscan.decode(gray, effort=self.effort)]

    def decode_pos(self, gray):
        return [(r.text, list(r.corners)) for r in self._qrscan.decode(gray, effort=self.effort)]


class ZXingCpp:
    name = "zxing-cpp"
    supports_micro = True

    def __init__(self):
        import zxingcpp
        self._z = zxingcpp
        self.formats = zxingcpp.BarcodeFormat.QRCode | zxingcpp.BarcodeFormat.MicroQRCode
        self.version = getattr(zxingcpp, "__version__", "")

    def decode(self, gray):
        # library defaults: try_rotate, try_downscale, try_invert = True
        return [r.text for r in self._z.read_barcodes(gray, formats=self.formats)]

    def decode_pos(self, gray):
        out = []
        for r in self._z.read_barcodes(gray, formats=self.formats):
            p = r.position
            out.append((r.text, [(p.top_left.x, p.top_left.y), (p.top_right.x, p.top_right.y),
                                 (p.bottom_right.x, p.bottom_right.y), (p.bottom_left.x, p.bottom_left.y)]))
        return out


class ZBar:
    name = "zbar"
    supports_micro = False

    def __init__(self):
        from pyzbar import pyzbar
        self._z = pyzbar
        self.symbols = [pyzbar.ZBarSymbol.QRCODE]

    def decode(self, gray):
        return [t for t, _ in self.decode_pos(gray)]

    def decode_pos(self, gray):
        out = []
        for r in self._z.decode(gray, symbols=self.symbols):
            try:
                t = r.data.decode("utf-8")
            except UnicodeDecodeError:
                t = r.data.decode("latin-1")
            out.append((t, [(p.x, p.y) for p in r.polygon]))
        return out


class OpenCV:
    name = "opencv"
    supports_micro = False

    def __init__(self):
        import cv2
        cv2.setNumThreads(1)
        self._det = cv2.QRCodeDetector()

    def decode(self, gray):
        return [t for t, _ in self.decode_pos(gray)]

    def decode_pos(self, gray):
        try:
            ok, texts, pts, _ = self._det.detectAndDecodeMulti(gray)
        except Exception:
            return []
        if not ok or pts is None:
            return []
        return [(t, [tuple(p) for p in q]) for t, q in zip(texts, pts) if t]


class OpenCVAruco(OpenCV):
    name = "opencv-aruco"
    supports_micro = False

    def __init__(self):
        import cv2
        cv2.setNumThreads(1)
        self._det = cv2.QRCodeDetectorAruco()


class WeChat:
    """OpenCV contrib WeChat QR detector, without the optional CNN model files."""
    name = "wechat"
    supports_micro = False

    def __init__(self):
        import cv2
        cv2.setNumThreads(1)
        self._det = cv2.wechat_qrcode_WeChatQRCode()

    def decode(self, gray):
        return [t for t, _ in self.decode_pos(gray)]

    def decode_pos(self, gray):
        try:
            texts, pts = self._det.detectAndDecode(gray)
        except Exception:
            return []
        return [(t, [tuple(p) for p in q]) for t, q in zip(texts, pts) if t]


ALL_DECODERS = {
    "qrscan": QrScan,
    "qrscan-fast": lambda: QrScan("fast"),
    "zxing-cpp": ZXingCpp,
    "zbar": ZBar,
    "opencv": OpenCV,
    "opencv-aruco": OpenCVAruco,
    "wechat": WeChat,
}


def create(names):
    out = []
    for n in names:
        try:
            out.append(ALL_DECODERS[n]())
        except Exception as e:  # library missing
            print("skipping decoder %s: %s" % (n, e), file=sys.stderr)
    return out


def library_versions():
    v = {}
    try:
        import qrscan
        v["qrscan"] = qrscan.__version__
    except Exception:
        pass
    try:
        import importlib.metadata as md
        for pkg in ("zxing-cpp", "pyzbar", "opencv-contrib-python-headless", "segno", "numpy"):
            try:
                v[pkg] = md.version(pkg)
            except Exception:
                pass
    except Exception:
        pass
    try:
        from pyzbar import pyzbar  # noqa: F401
        import ctypes.util
        v["libzbar"] = ctypes.util.find_library("zbar") or ""
    except Exception:
        pass
    return v
