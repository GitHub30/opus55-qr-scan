#!/usr/bin/env python3
"""Generate ideal module matrices with segno for grid-decoder unit tests.

Output format (one record per symbol):
  <type: Q|M> <version> <dim>
  <dim lines, each row hex encoded (MSB first, padded to 4 bits)>
  <hex-encoded expected UTF-8 text>
"""
import random
import sys

import segno

rng = random.Random(1234)
ALNUM = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:"


def rand_payload(kind, n):
    if kind == "num":
        return "".join(rng.choice("0123456789") for _ in range(n))
    if kind == "aln":
        return "".join(rng.choice(ALNUM) for _ in range(n))
    if kind == "kanji":
        return "".join(rng.choice("日本語漢字読取試験高速精度") for _ in range(n))
    if kind == "utf8":
        return "".join(rng.choice("abcäöüé€日本") for _ in range(n))
    return "".join(rng.choice("abcdefghijklmnopqrstuvwxyz0123456789:/?=&") for _ in range(n))


def rowhex(row):
    bits = "".join(map(str, row))
    bits += "0" * (-len(bits) % 4)
    return "%0*x" % (len(bits) // 4, int(bits, 2))


out = []
count = 0
KINDS = ["byte", "num", "aln", "kanji", "utf8"]
for version in range(1, 41):
    for ei, err in enumerate("LMQH"):
        kinds = KINDS if version <= 10 else [KINDS[(version + ei) % len(KINDS)]]
        for kind in kinds:
            for n in [1, 3, 10, 40]:
                payload = rand_payload(kind, n)
                try:
                    q = segno.make_qr(payload, version=version, error=err, boost_error=False,
                                      mask=rng.randrange(8))
                except Exception:
                    continue
                m = [[1 if v else 0 for v in row] for row in q.matrix]
                out.append("Q %d %d" % (version, len(m)))
                out.extend(rowhex(r) for r in m)
                out.append(payload.encode("utf-8").hex())
                count += 1
                break  # one size per (version, err, kind) keeps the file small
for mv in ["M1", "M2", "M3", "M4"]:
    for err in [None, "L", "M", "Q"]:
        for kind in ["num", "aln", "byte", "kanji"]:
            for n in [1, 2, 3, 5, 8]:
                payload = rand_payload(kind, n)
                try:
                    q = segno.make_micro(payload, version=mv, error=err, boost_error=False)
                except Exception:
                    continue
                if q.version != mv:
                    continue
                m = [[1 if v else 0 for v in row] for row in q.matrix]
                out.append("M %d %d" % (int(mv[1]), len(m)))
                out.extend(rowhex(r) for r in m)
                out.append(payload.encode("utf-8").hex())
                count += 1
sys.stdout.write("\n".join(out) + "\n")
sys.stderr.write("%d symbols\n" % count)
