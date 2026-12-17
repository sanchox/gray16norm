"""Test vectors: GRAY16_LE input frames and the expected output of each
element configuration, computed by a numpy reference model.

The reference model follows the documented arithmetic of the elements. It
does not use the C code. The expected values are the MD5 of each output
frame, over the visible bytes of each row (no row padding), and the
checksum that videocodectestsink gives for all output frames of a case.

The script also writes the validateflow tests (tests/validate/*.validatetest).
gst-validate-1.0 writes their expectation files (tests/validate.sh
--generate). The check mode compares the buffer checksums in these files
with the reference model.

Usage:
  python3 tests/vectors/make_vectors.py          write vectors, manifest
                                                 and validateflow tests
  python3 tests/vectors/make_vectors.py --check  compare with the files
"""

import hashlib
import os
import re
import sys

import matplotlib
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
MANIFEST = os.path.join(HERE, "vectors.txt")
VALIDATE = os.path.join(os.path.dirname(HERE), "validate")


class XorShift:
    """Deterministic integers, independent of the numpy version."""

    def __init__(self, seed):
        self.state = seed & 0xFFFFFFFF or 1

    def next(self):
        x = self.state
        x ^= (x << 13) & 0xFFFFFFFF
        x ^= x >> 17
        x ^= (x << 5) & 0xFFFFFFFF
        self.state = x
        return x

    def frame(self, w, h, lo, hi):
        return np.array([lo + self.next() % (hi - lo + 1)
                         for _ in range(w * h)], dtype=np.uint16).reshape(h, w)


def make_inputs():
    """name -> array of shape (frames, height, width), dtype uint16"""
    v = {}
    v["all-values"] = np.arange(65536, dtype=np.uint16).reshape(1, 256, 256)

    x = np.arange(97)
    ramp = (x * 65535 + 48) // 96
    v["ramp-odd"] = np.array([[(ramp + 37 * y) % 65536 for y in range(31)]],
                             dtype=np.uint16)

    v["sensor-12bit"] = XorShift(1).frame(128, 64, 0, 4095)[None]

    yy, xx = np.mgrid[0:120, 0:160]
    base = 6000 + 20 * xx + 10 * yy
    spot = 7000 * np.exp(-((xx - 110) ** 2 + (yy - 40) ** 2) / (2 * 12.0 ** 2))
    noise = XorShift(2).frame(160, 120, 0, 63).astype(np.int64)
    thermal = np.clip(base + spot.astype(np.int64) + noise, 0, 16383)
    v["thermal-14bit"] = thermal.astype(np.uint16)[None]

    v["narrow-band"] = XorShift(3).frame(64, 48, 0x0300, 0x0AFF)[None]
    v["flat"] = np.full((1, 7, 33), 12345, dtype=np.uint16)

    edge = [0, 1, 2, 32767, 32768, 65533, 65534, 65535]
    v["extremes"] = np.array([edge[i % len(edge)] for i in range(17 * 3)],
                             dtype=np.uint16).reshape(1, 3, 17)

    yy, xx = np.mgrid[0:10, 0:40]
    v["checker"] = (((xx + yy) % 2) * 65535).astype(np.uint16)[None]

    rng = XorShift(4)
    v["sequence"] = np.stack([rng.frame(32, 8, 10000, 20000),
                              rng.frame(32, 8, 30000, 40000),
                              rng.frame(32, 8, 5000, 25000),
                              rng.frame(32, 8, 30000, 40000)])
    return v


CASES = [
    ("gray16norm", "GRAY8"),
    ("gray16norm auto-range=false black-level=1000 white-level=20000", "GRAY8"),
    ("gray16norm auto-range=false", "GRAY8"),
    ("gray16norm auto-range=false black-level=30000 white-level=10000", "GRAY8"),
    ("gray16norm minmax-every-n=3", "GRAY8"),
    ("gray16norm palette=turbo", "RGB"),
    ("gray16norm palette=viridis", "BGR"),
    ("gray16norm palette=magma", "RGBx"),
    ("gray16norm palette=jet auto-range=false black-level=500 white-level=3000",
     "BGRx"),
    ("gray16norm palette=prism auto-range=false", "RGBA"),
    ("gray16norm palette=turbo", "BGRA"),
    ("gray16norm minmax-every-n=2 palette=viridis", "RGBx"),
    ("gray16color palette=turbo", "RGBx"),
    ("gray16color palette=viridis", "BGRx"),
    ("gray16color palette=magma alpha=128", "RGBA"),
    ("gray16color palette=jet", "BGRA"),
    ("gray16color palette=prism", "RGB16"),
    ("gray16color", "BGR16"),
    ("gray16color palette=viridis", "RGB15"),
    ("gray16window", "GRAY8"),
]

_palettes = {}


def palette(name):
    if name not in _palettes:
        t = np.linspace(0.0, 1.0, 65536, dtype=np.float64)
        rgba = matplotlib.colormaps[name](t)
        _palettes[name] = (rgba[:, :3] * 255.0 + 0.5).astype(np.uint8)
    return _palettes[name]


def pack(rgb, fmt, alpha):
    """rgb: (h, w, 3) uint8 -> (h, w * bpp) uint8 in the GStreamer layout"""
    r = rgb[..., 0].astype(np.uint16)
    g = rgb[..., 1].astype(np.uint16)
    b = rgb[..., 2].astype(np.uint16)
    h, w = r.shape
    if fmt in ("RGB", "BGR"):
        out = rgb if fmt == "RGB" else rgb[..., ::-1]
        return np.ascontiguousarray(out).reshape(h, w * 3)
    if fmt in ("RGBx", "BGRx", "RGBA", "BGRA"):
        a = np.full((h, w, 1), alpha if fmt.endswith("A") else 0, np.uint8)
        c = rgb if fmt.startswith("RGB") else rgb[..., ::-1]
        return np.concatenate([c, a], axis=2).reshape(h, w * 4)
    if fmt == "RGB16":
        p = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    elif fmt == "BGR16":
        p = ((b >> 3) << 11) | ((g >> 2) << 5) | (r >> 3)
    else:
        p = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)
    return p.astype("<u2").view(np.uint8).reshape(h, w * 2)


def parse_launch(launch):
    parts = launch.split()
    return parts[0], dict(p.split("=", 1) for p in parts[1:])


class Norm:
    """gray16norm reference model, with the min/max state across frames"""

    def __init__(self, props, fmt):
        self.auto = props.get("auto-range", "true") != "false"
        self.black = int(props.get("black-level", 0))
        self.white = int(props.get("white-level", 65535))
        self.every_n = int(props.get("minmax-every-n", 1))
        self.palette = props.get("palette", "turbo")
        self.fmt = fmt
        self.have = False
        self.age = 0
        self.last = (0, 65535)

    def frame(self, v):
        if self.auto:
            if self.have:
                self.age += 1
            if not self.have or self.age >= self.every_n:
                self.last = (int(v.min()), int(v.max()))
                self.have = True
                self.age = 0
            lo, hi = self.last
        else:
            lo, hi = self.black, self.white
        full = not self.auto and lo == 0 and hi == 65535
        vv = v.astype(np.int64)
        if self.fmt == "GRAY8":
            if hi <= lo:
                return np.zeros(v.shape, np.uint8)
            if full:
                return (vv >> 8).astype(np.uint8)
            r = hi - lo
            scale = ((255 << 16) + (r >> 1)) // r
            val = np.minimum(((vv - lo) * scale + (1 << 15)) >> 16, 255)
            out = np.where(vv <= lo, 0, np.where(vv >= hi, 255, val))
            return out.astype(np.uint8)
        if full:
            idx = vv
        elif hi <= lo:
            idx = np.zeros(v.shape, np.int64)
        else:
            r = hi - lo
            recip = (65535 << 24) // r
            val = np.minimum(((vv - lo) * recip + (1 << 23)) >> 24, 65535)
            idx = np.where(vv <= lo, 0, np.where(vv >= hi, 65535, val))
        return pack(palette(self.palette)[idx], self.fmt, 255)


class Color:
    def __init__(self, props, fmt):
        self.palette = props.get("palette", "turbo")
        self.alpha = int(props.get("alpha", 255))
        self.fmt = fmt

    def frame(self, v):
        return pack(palette(self.palette)[v.astype(np.int64)], self.fmt,
                    self.alpha)


class Window:
    def __init__(self, props, fmt):
        pass

    def frame(self, v):
        a = int(np.bitwise_and.reduce(v.ravel()))
        o = int(np.bitwise_or.reduce(v.ravel()))
        change = a ^ o
        shift = 0 if change == 0 else max(change.bit_length() - 1 - 7, 0)
        return ((v.astype(np.int64) >> shift) & 0xFF).astype(np.uint8)


MODELS = {"gray16norm": Norm, "gray16color": Color, "gray16window": Window}


def outputs(inputs):
    """(vector, case index) -> list of output frames, (h, row bytes) uint8"""
    out = {}
    for name, frames in inputs.items():
        for i, (launch, fmt) in enumerate(CASES):
            element, props = parse_launch(launch)
            model = MODELS[element](props, fmt)
            out[name, i] = [np.ascontiguousarray(model.frame(f))
                            for f in frames]
    return out


def md5(data):
    return hashlib.md5(data).hexdigest()


def unpack_rgb(frame, fmt):
    """Packed output frame -> (h, w, 3) uint8 R, G, B, as videoconvert
    unpacks it (5 and 6 bit values are extended by bit replication)"""
    h = frame.shape[0]
    if fmt in ("RGB", "BGR"):
        px = frame.reshape(h, -1, 3)
        return px if fmt == "RGB" else px[..., ::-1]
    if fmt in ("RGBx", "RGBA"):
        return frame.reshape(h, -1, 4)[..., :3]
    if fmt in ("BGRx", "BGRA"):
        return frame.reshape(h, -1, 4)[..., 2::-1]
    p = frame.view("<u2").astype(np.uint32)
    if fmt == "RGB16":
        r, g, b = (p >> 11) & 31, (p >> 5) & 63, p & 31
    elif fmt == "BGR16":
        b, g, r = (p >> 11) & 31, (p >> 5) & 63, p & 31
    else:
        r, g, b = (p >> 10) & 31, (p >> 5) & 31, p & 31
    r = (r << 3) | (r >> 2)
    b = (b << 3) | (b >> 2)
    g = (g << 2) | (g >> 4) if fmt != "RGB15" else (g << 3) | (g >> 2)
    return np.stack([r, g, b], -1).astype(np.uint8)


def sink_checksum(frames, fmt):
    """(method, MD5) for videocodectestsink, which takes YUV formats only.

    y42b: rows of a multiple of 16 bytes. The output bytes are read as
      Y42B with no row padding: the checksum covers all bytes in order.
    gray-y444: GRAY8 through videoconvert to Y444 (Y = gray, U = V = 128).
    gbr-y444: RGB formats through videoconvert to planar GBR, read as Y444
      (same layout). The checksum covers the G, B and R planes; no alpha.
    """
    h = hashlib.md5()
    if frames[0].shape[1] % 16 == 0:
        for f in frames:
            h.update(f.tobytes())
        return "y42b", h.hexdigest()
    if fmt == "GRAY8":
        for f in frames:
            h.update(f.tobytes())
            h.update(bytes([128]) * (2 * f.size))
        return "gray-y444", h.hexdigest()
    for f in frames:
        rgb = unpack_rgb(f, fmt)
        for c in (1, 2, 0):
            h.update(np.ascontiguousarray(rgb[..., c]).tobytes())
    return "gbr-y444", h.hexdigest()


def manifest(inputs, out):
    lines = [
        "# Test vectors for gray16norm, gray16color and gray16window.",
        "# Rebuild with: python3 tests/vectors/make_vectors.py",
        "# Expected values, from a numpy reference model: MD5 of the visible",
        "# bytes of each output frame, and the checksum of videocodectestsink",
        "# for all output frames (see sink_checksum in make_vectors.py).",
        "# vector NAME WIDTH HEIGHT FRAMES MD5-OF-INPUT-FILE",
    ]
    for name, frames in inputs.items():
        n, h, w = frames.shape
        lines.append(f"vector {name} {w} {h} {n} "
                     f"{md5(frames.astype('<u2').tobytes())}")
    lines.append("# case VECTOR | LAUNCH | OUTPUT-FORMAT | "
                 "MD5 OF EACH FRAME | SINK-METHOD SINK-MD5")
    for name in inputs:
        for i, (launch, fmt) in enumerate(CASES):
            frames = out[name, i]
            each = ",".join(md5(f.tobytes()) for f in frames)
            method, sink = sink_checksum(frames, fmt)
            lines.append(f"case {name} | {launch} | {fmt} | {each} | "
                         f"{method} {sink}")
    return "\n".join(lines) + "\n"


def flow_cases(name, out):
    """Case indexes for the validateflow test of a vector.

    validateflow takes the checksum of the whole buffer, row padding
    included. GStreamer pads each row to 4 bytes, so only formats and
    widths with no padding are used.
    """
    return [i for i in range(len(CASES))
            if out[name, i][0].shape[1] % 4 == 0]


def validatetest(name, frames, out):
    n, h, w = frames.shape
    lines = [
        f"# validateflow test of the vector {name}.",
        "# Rebuild with: python3 tests/vectors/make_vectors.py",
        "meta,",
        "    args = {",
        f'        "filesrc location=$(test_dir)/../vectors/{name}.gray16 \\',
        f"         ! rawvideoparse format=gray16-le width={w} height={h}"
        f" plane-strides=<{2 * w}> framerate=30/1 \\",
        "         ! tee name=t \\",
    ]
    idx = flow_cases(name, out)
    for k, i in enumerate(idx):
        launch, fmt = CASES[i]
        end = '",' if k == len(idx) - 1 else " \\"
        lines.append(f"         t. ! queue ! {launch} name=c{i:02d}"
                     f" ! video/x-raw,format={fmt} ! fakesink{end}")
    lines += ["    },", "    configs = {"]
    for i in idx:
        lines.append(f'        "$(validateflow), pad=c{i:02d}:src,'
                     ' record-buffers=true, buffers-checksum=md5",')
    lines.append("    }")
    return "\n".join(lines) + "\n"


def check_expectations(inputs, out):
    """Compare the buffer checksums of the validateflow expectation files
    with the reference model. Return a list of errors."""
    errors = []
    for name in inputs:
        d = os.path.join(VALIDATE, name, "flow-expectations")
        want_files = set()
        for i in flow_cases(name, out):
            fname = f"log-c{i:02d}-src-expected"
            want_files.add(fname)
            path = os.path.join(d, fname)
            if not os.path.exists(path):
                errors.append(f"missing: {path}")
                continue
            got = re.findall(r"^buffer: checksum=([0-9a-f]{32}),",
                             open(path).read(), re.M)
            want = [md5(f.tobytes()) for f in out[name, i]]
            if got != want:
                errors.append(f"differs from the reference model: {path}")
        if os.path.isdir(d):
            for extra in sorted(set(os.listdir(d)) - want_files):
                errors.append(f"unexpected: {os.path.join(d, extra)}")
    return errors


def main():
    check = "--check" in sys.argv[1:]
    inputs = make_inputs()
    out = outputs(inputs)
    files = {MANIFEST: manifest(inputs, out).encode()}
    for name, frames in inputs.items():
        files[os.path.join(HERE, name + ".gray16")] = \
            frames.astype("<u2").tobytes()
        files[os.path.join(VALIDATE, name + ".validatetest")] = \
            validatetest(name, frames, out).encode()
    if not check:
        os.makedirs(VALIDATE, exist_ok=True)
        for path, data in files.items():
            with open(path, "wb") as f:
                f.write(data)
        return 0
    errors = []
    for path, data in files.items():
        if not os.path.exists(path) or open(path, "rb").read() != data:
            errors.append(f"differs: {path}")
    for t in os.listdir(VALIDATE) if os.path.isdir(VALIDATE) else []:
        path = os.path.join(VALIDATE, t)
        if t.endswith(".validatetest") and path not in files:
            errors.append(f"unexpected: {path}")
    errors += check_expectations(inputs, out)
    for e in errors:
        print(e)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
