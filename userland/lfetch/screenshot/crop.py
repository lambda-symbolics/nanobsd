#!/usr/bin/env python3
"""Crop a screenshot taken by run.sh to the lfetch text and an even margin.

Usage: crop.py SHOT.png OUT.png [MARGIN]
The window interior is found from the window background colour, and the
margin is at most the padding of alacritty (88 pixels by default).
The Nano has no Python, so run this on another machine.
"""
import sys
from PIL import Image

BG = (0x0b, 0x0e, 0x0d)


def longest_run(values):
    """Return the start and end of the longest run of BG in VALUES."""
    best, start = (0, 0), None
    for i, v in enumerate(list(values) + [None]):
        if v == BG and start is None:
            start = i
        if v != BG and start is not None:
            if i - start > best[1] - best[0]:
                best = (start, i)
            start = None
    return best


def main():
    shot, out = sys.argv[1], sys.argv[2]
    margin = int(sys.argv[3]) if len(sys.argv) > 3 else 88
    im = Image.open(shot).convert("RGB")
    w, h = im.size
    left, right = longest_run(im.getpixel((x, h - 60)) for x in range(w))
    top, bottom = longest_run(im.getpixel((w - 200, y)) for y in range(h))
    inner = im.crop((left, top, right, bottom))
    px = inner.load()
    iw, ih = inner.size
    xs = [x for x in range(iw) for y in range(ih) if px[x, y] != BG]
    ys = [y for y in range(ih) for x in range(iw) if px[x, y] != BG]
    x0, x1, y0, y1 = min(xs), max(xs), min(ys), max(ys)
    m = min(margin, x0, y0)
    inner.crop((x0 - m, y0 - m, x1 + 1 + m, y1 + 1 + m)).save(out)


main()
