#!/usr/bin/env python3
"""Live scanning from a camera with OpenCV (fast mode for video).

    python3 examples/webcam.py [camera-index]

Press q to quit.  Frames are decoded in "fast" mode; every 10th frame without a
result is retried in "normal" mode, which adds the slower fall-backs (tiny symbols,
damaged finder patterns, other pyramid levels).
"""
import os
import sys
import time

import cv2
import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "python"))
import qrscan  # noqa: E402


def main():
    cam = cv2.VideoCapture(int(sys.argv[1]) if len(sys.argv) > 1 else 0)
    misses = 0
    while True:
        ok, frame = cam.read()
        if not ok:
            break
        gray = cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY)
        t = time.perf_counter()
        effort = "normal" if misses and misses % 10 == 0 else "fast"
        results = qrscan.decode(gray, effort=effort)
        dt = (time.perf_counter() - t) * 1000
        misses = 0 if results else misses + 1
        for r in results:
            pts = np.array(r.corners, dtype=np.int32)
            cv2.polylines(frame, [pts], True, (0, 200, 0), 2)
            cv2.putText(frame, r.text[:40], tuple(pts[0]), cv2.FONT_HERSHEY_SIMPLEX, 0.6,
                        (0, 200, 0), 2)
        cv2.putText(frame, "%s %.2f ms" % (effort, dt), (10, 24), cv2.FONT_HERSHEY_SIMPLEX, 0.7,
                    (255, 255, 255), 2)
        cv2.imshow("qrscan", frame)
        if cv2.waitKey(1) & 0xFF == ord("q"):
            break
    cam.release()
    cv2.destroyAllWindows()


if __name__ == "__main__":
    main()
