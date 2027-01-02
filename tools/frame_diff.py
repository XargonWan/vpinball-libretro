#!/usr/bin/env python3
# license:GPLv3+
"""Compares two PPM frames from the host test: share of pixels that changed by more than a threshold, and where (bounding box of the
changes after discarding isolated dithering noise). Used to tell whether input had a visible effect.
usage: frame_diff.py a.ppm b.ppm [threshold=40]"""
import sys


def load(path):
    data = open(path, "rb").read()
    parts = data.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]


def main():
    a, b = load(sys.argv[1]), load(sys.argv[2])
    thr = int(sys.argv[3]) if len(sys.argv) > 3 else 40
    w, h, da = a
    db = b[2]
    changed = [[False] * w for _ in range(h)]
    n = 0
    for y in range(h):
        row = y * w * 3
        for x in range(w):
            i = row + x * 3
            if abs(da[i] - db[i]) + abs(da[i + 1] - db[i + 1]) + abs(da[i + 2] - db[i + 2]) > thr:
                changed[y][x] = True
                n += 1
    # keep a changed pixel only when at least 3 of its 8 neighbours changed too: dithering noise is isolated
    xs, ys, kept = [], [], 0
    for y in range(1, h - 1):
        for x in range(1, w - 1):
            if changed[y][x] and sum(changed[y + dy][x + dx] for dy in (-1, 0, 1) for dx in (-1, 0, 1)) >= 4:
                kept += 1
                xs.append(x)
                ys.append(y)
    box = (min(xs), min(ys), max(xs), max(ys)) if xs else None
    print("changed %.2f%% of pixels, %.2f%% in clusters, bbox %s" % (100.0 * n / (w * h), 100.0 * kept / (w * h), box))


main()
