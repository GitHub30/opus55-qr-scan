"""End-to-end tests of the Python binding (run: python3 -m pytest tests/)."""
import os
import sys

import numpy as np
import pytest

ROOT = os.path.join(os.path.dirname(__file__), "..")
sys.path.insert(0, os.path.join(ROOT, "python"))
sys.path.insert(0, os.path.join(ROOT, "bench"))

import qrscan  # noqa: E402

segno = pytest.importorskip("segno")


def raster(sym, scale=4, border=None):
    m = np.array(sym.matrix, dtype=np.uint8)
    if border is None:
        border = 2 if sym.is_micro else 4
    img = np.where(np.kron(m, np.ones((scale, scale), dtype=np.uint8)) > 0, 0, 255).astype(np.uint8)
    return np.pad(img, border * scale, constant_values=255)


def texts(results):
    return sorted(r.text for r in results)


@pytest.mark.parametrize("version", [1, 2, 7, 15, 25, 40])
@pytest.mark.parametrize("error", ["L", "H"])
def test_qr_versions(version, error):
    n = version * 6
    while True:  # longest alphanumeric payload (up to n) that fits the version
        payload = ("QRSCAN %d %s " % (version, error) + "X" * n)[: max(4, n)]
        try:
            sym = segno.make_qr(payload, version=version, error=error, boost_error=False)
            break
        except segno.DataOverflowError:
            n -= 2
    res = qrscan.decode(raster(sym, 3))
    assert texts(res) == [payload]
    r = res[0]
    assert r.format == "QRCode" and r.version == version and r.ec_level == error


@pytest.mark.parametrize("version", ["M1", "M2", "M3", "M4"])
def test_micro_qr(version):
    payload = {"M1": "12345", "M2": "ABC12", "M3": "abcde", "M4": "MICRO QR 4"}[version]
    sym = segno.make_micro(payload, version=version)
    res = qrscan.decode(raster(sym, 4))
    assert texts(res) == [payload]
    assert res[0].format == "MicroQRCode" and res[0].version == int(version[1])


def test_kanji_mode():
    payload = "日本語の漢字モード読み取り試験"
    sym = segno.make_qr(payload, mode="kanji")
    assert texts(qrscan.decode(raster(sym))) == [payload]


def test_utf8_with_eci():
    payload = "Grüße — 你好 — こんにちは 😀"
    sym = segno.make_qr(payload, encoding="utf-8", eci=True)
    res = qrscan.decode(raster(sym))
    assert texts(res) == [payload]
    assert res[0].eci == 26


def test_shift_jis_bytes_without_eci():
    payload = "ｶﾀｶﾅと漢字"
    data = payload.encode("shift_jis")
    sym = segno.make_qr(data, mode="byte")
    assert texts(qrscan.decode(raster(sym))) == [payload]


def test_inverted_and_mirrored():
    sym = segno.make_qr("polarity test", error="M")
    img = raster(sym, 4)
    inv = qrscan.decode(255 - img)
    assert texts(inv) == ["polarity test"] and inv[0].inverted
    mir = qrscan.decode(np.ascontiguousarray(img.T))
    assert texts(mir) == ["polarity test"] and mir[0].mirrored


def test_multiple_symbols():
    tiles = []
    payloads = ["first", "second symbol", "third: 12345", "fourth ~ tile"]
    for p in payloads:
        tiles.append(raster(segno.make_qr(p, version=3), 4))
    h = max(t.shape[0] for t in tiles)
    row = lambda a, b: np.hstack([np.pad(a, ((0, h - a.shape[0]), (0, 0)), constant_values=255),  # noqa: E731
                                  np.pad(b, ((0, h - b.shape[0]), (0, 0)), constant_values=255)])
    img = np.vstack([row(tiles[0], tiles[1]), row(tiles[2], tiles[3])])
    assert texts(qrscan.decode(img)) == sorted(payloads)


def test_structured_append():
    seq = segno.make_sequence("structured append " * 20, version=5, error="L")
    assert len(seq) > 1
    for i, sym in enumerate(seq):
        res = qrscan.decode(raster(sym, 3))
        assert len(res) == 1
        assert res[0].sa_index == i and res[0].sa_count == len(seq)


def test_input_types():
    sym = segno.make_qr("input types")
    gray = raster(sym)
    rgb = np.dstack([gray, gray, gray])
    assert texts(qrscan.decode(rgb)) == ["input types"]
    assert texts(qrscan.decode(gray.astype(np.float32))) == ["input types"]
    assert texts(qrscan.decode((gray.tobytes(), gray.shape[1], gray.shape[0]))) == ["input types"]
    PIL = pytest.importorskip("PIL.Image")
    assert texts(qrscan.decode(PIL.fromarray(gray))) == ["input types"]
    strided = np.zeros((gray.shape[0], gray.shape[1] + 7), dtype=np.uint8)
    strided[:, :gray.shape[1]] = gray
    assert texts(qrscan.decode(strided[:, :gray.shape[1]])) == ["input types"]


def test_tiny_rotated_symbol():
    cv2 = pytest.importorskip("cv2")  # noqa: F841
    from synth import RenderParams, render
    rng = np.random.default_rng(3)
    ok = 0
    for i in range(10):
        payload = "https://tiny.example/%d" % i
        m = np.array(segno.make_qr(payload, error="M").matrix, dtype=np.uint8)
        img, _ = render(m, RenderParams(module_px=1.3, rotation_deg=float(rng.uniform(0, 360)),
                                        blur_sigma_px=0.3, noise_sigma=2), rng)
        ok += payload in texts(qrscan.decode(img))
    assert ok >= 9


def test_no_false_positives_on_noise():
    rng = np.random.default_rng(0)
    for _ in range(20):
        img = rng.integers(0, 256, size=(240, 320), dtype=np.uint8)
        assert qrscan.decode(img) == []
    blank = np.full((100, 100), 200, np.uint8)
    assert qrscan.decode(blank) == []


def test_effort_levels_and_formats():
    sym = segno.make_micro("42")
    img = raster(sym, 5)
    assert texts(qrscan.decode(img, effort="fast")) == ["42"]
    assert texts(qrscan.decode(img, effort="thorough")) == ["42"]
    assert qrscan.decode(img, formats=qrscan.QR) == []
    assert texts(qrscan.decode(img, formats=qrscan.MICRO_QR)) == ["42"]


def test_corners_are_reported():
    sym = segno.make_qr("corners", version=2)
    img = raster(sym, 4)  # 25 modules, 4 px, quiet zone 16 px
    r = qrscan.decode(img)[0]
    tl, tr, br, bl = r.corners
    assert abs(tl[0] - 16) < 1.5 and abs(tl[1] - 16) < 1.5
    assert abs(br[0] - 116) < 1.5 and abs(br[1] - 116) < 1.5
