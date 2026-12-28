#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Make the README images with the built plugin.

The input is a synthetic GRAY16_LE frame with values in a narrow range,
like the raw output of a thermal camera.

Usage: make && python3 docs/make_images.py [--out DIR]
"""

import argparse
import math
import os
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WIDTH = 320
HEIGHT = 256
# (x, y, radius, peak above background)
BLOBS = [
    (90, 150, 38, 700.0),
    (215, 95, 26, 380.0),
    (250, 195, 18, 240.0),
]

IMAGES = [
    ("videoconvert.png", "videoconvert"),
    ("gray16norm.png", "gray16norm"),
    ("gray16norm-turbo.png", "gray16norm palette=turbo ! video/x-raw,format=RGBx"),
]


def frame():
    seed = 1
    data = bytearray()
    for y in range(HEIGHT):
        for x in range(WIDTH):
            v = 7500.0 + 120.0 * x / WIDTH + 60.0 * y / HEIGHT
            for bx, by, r, peak in BLOBS:
                d2 = ((x - bx) ** 2 + (y - by) ** 2) / (r * r)
                v += peak * math.exp(-d2)
            seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
            v += (seed >> 16) % 7 - 3
            data += struct.pack("<H", int(v))
    return bytes(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", default=os.path.join(ROOT, "docs", "img"))
    args = parser.parse_args()
    os.makedirs(args.out, exist_ok=True)

    env = dict(os.environ)
    env["GST_PLUGIN_PATH"] = ROOT + os.pathsep + env.get("GST_PLUGIN_PATH", "")

    with tempfile.TemporaryDirectory() as tmp:
        raw = os.path.join(tmp, "frame.raw")
        data = frame()
        with open(raw, "wb") as f:
            f.write(data)
        values = struct.unpack("<%dH" % (WIDTH * HEIGHT), data)
        print("input: %dx%d GRAY16_LE, values %d..%d"
              % (WIDTH, HEIGHT, min(values), max(values)))

        for name, element in IMAGES:
            out = os.path.join(args.out, name)
            pipeline = (
                "filesrc location=%s ! rawvideoparse use-sink-caps=false "
                "format=gray16-le width=%d height=%d framerate=1/1 ! %s ! "
                "videoconvert ! pngenc ! filesink location=%s"
                % (raw, WIDTH, HEIGHT, element, out))
            subprocess.run(["gst-launch-1.0", "-q"] + pipeline.split(),
                           env=env, check=True)
            print("wrote", out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
