"""Tests for lut_gen.py. Run: python3 -m unittest discover -s tests
The tests that compare with matplotlib need matplotlib 3.3 or later."""

import filecmp
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEN = os.path.join(ROOT, "lut_gen.py")
PALETTE_DIR = os.path.join(ROOT, "palettes")
PALETTES = {
    "turbo": ("gray16_to_rgb_lut.h", "gray16_to_rgb"),
    "viridis": ("gray16_to_rgb_lut_viridis.h", "gray16_to_rgb_viridis"),
    "magma": ("gray16_to_rgb_lut_magma.h", "gray16_to_rgb_magma"),
    "jet": ("gray16_to_rgb_lut_jet.h", "gray16_to_rgb_jet"),
    "prism": ("gray16_to_rgb_lut_prism.h", "gray16_to_rgb_prism"),
}
ENTRY = re.compile(r"/\*\s*(\d+) \*/ \{\s*(\d+),\s*(\d+),\s*(\d+) \}")

sys.path.insert(0, ROOT)
import lut_gen  # noqa: E402


def run(args, cwd, env=None):
    return subprocess.run([sys.executable, GEN] + args, cwd=cwd, env=env,
                          capture_output=True, text=True)


def entries(path):
    with open(path) as f:
        text = f.read()
    return text, [tuple(int(g) for g in m.groups()) for m in ENTRY.finditer(text)]


def matplotlib_colormaps():
    """The colormap registry of matplotlib 3.3 or later, or None"""
    try:
        import matplotlib
        import matplotlib.cm
    except ImportError:
        return None
    registry = getattr(matplotlib, "colormaps", None)
    get = registry.__getitem__ if registry is not None else \
        matplotlib.cm.get_cmap
    try:
        get("turbo")
    except ValueError:
        return None
    return get


class LutGenTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.single = os.path.join(cls.tmp.name, "single")
        cls.all = os.path.join(cls.tmp.name, "all")
        os.mkdir(cls.single)
        os.mkdir(cls.all)
        for name in PALETTES:
            r = run(["--palette", name], cls.single)
            if r.returncode != 0:
                raise AssertionError(f"--palette {name}: {r.stderr}")
        r = run(["--all"], cls.all)
        if r.returncode != 0:
            raise AssertionError(f"--all: {r.stderr}")

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def test_single_palette_headers(self):
        for name, (filename, symbol) in PALETTES.items():
            with self.subTest(palette=name):
                colors = lut_gen.read_palette(name)
                text, rows = entries(os.path.join(self.single, filename))
                self.assertIn(f"static const uint8_t {symbol}[65536][3]", text)
                self.assertEqual(len(rows), 65536)
                self.assertEqual([r[0] for r in rows], list(range(65536)))
                self.assertEqual(rows[0][1:], colors[0])
                self.assertEqual(rows[-1][1:], colors[255])
                # 128 * 65535 / 256 = 32767.5: first value of color 128
                self.assertEqual(rows[32767][1:], colors[127])
                self.assertEqual(rows[32768][1:], colors[128])

    def test_all_matches_single(self):
        for name, (filename, _) in PALETTES.items():
            with self.subTest(palette=name):
                self.assertTrue(filecmp.cmp(os.path.join(self.single, filename),
                                            os.path.join(self.all, filename),
                                            shallow=False))

    def test_without_matplotlib_and_numpy(self):
        """The build needs Python only: imports of matplotlib and NumPy
        fail, and the headers are the same"""
        with tempfile.TemporaryDirectory() as d:
            block = os.path.join(d, "block")
            out = os.path.join(d, "out")
            for module in ("matplotlib", "numpy"):
                os.makedirs(os.path.join(block, module))
                with open(os.path.join(block, module, "__init__.py"), "w") as f:
                    f.write("raise ImportError('blocked')\n")
            os.mkdir(out)
            env = dict(os.environ, PYTHONPATH=block)
            r = run(["--all"], out, env)
            self.assertEqual(r.returncode, 0, r.stderr)
            for filename, _ in PALETTES.values():
                self.assertTrue(filecmp.cmp(os.path.join(out, filename),
                                            os.path.join(self.all, filename),
                                            shallow=False))

    def test_matches_matplotlib(self):
        """Every LUT entry is the color that matplotlib gives for v / 65535"""
        get = matplotlib_colormaps()
        if get is None:
            self.skipTest("no matplotlib 3.3 or later")
        import numpy as np
        t = np.linspace(0.0, 1.0, 65536, dtype=np.float64)
        for name, (filename, _) in PALETTES.items():
            with self.subTest(palette=name):
                want = (get(name)(t)[:, :3] * 255.0 + 0.5).astype(np.uint8)
                _, rows = entries(os.path.join(self.all, filename))
                got = np.array([r[1:] for r in rows], dtype=np.uint8)
                self.assertTrue((got == want).all())

    def test_update_palettes_keeps_files(self):
        """The stored colors are the colors of matplotlib, and the update
        keeps the comment lines"""
        if matplotlib_colormaps() is None:
            self.skipTest("no matplotlib 3.3 or later")
        with tempfile.TemporaryDirectory() as d:
            copy = os.path.join(d, "palettes")
            shutil.copytree(PALETTE_DIR, copy)
            lut_gen.update_palettes(copy)
            for name in PALETTES:
                with self.subTest(palette=name):
                    self.assertTrue(filecmp.cmp(
                        lut_gen.palette_path(name, copy),
                        lut_gen.palette_path(name), shallow=False))

    def test_palette_licenses(self):
        """Each palette file names its copyright holders and its license,
        and LICENSES/ holds the license text"""
        for name in PALETTES:
            with self.subTest(palette=name):
                with open(lut_gen.palette_path(name)) as f:
                    text = f.read()
                self.assertRegex(text, r"(?m)^# SPDX-FileCopyrightText: \S")
                m = re.search(r"(?m)^# SPDX-License-Identifier: (\S+)$", text)
                self.assertIsNotNone(m)
                self.assertTrue(os.path.isfile(os.path.join(
                    ROOT, "LICENSES", m.group(1) + ".txt")), m.group(1))

    def test_alias_virdis(self):
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(run(["--palette", "virdis"], d).returncode, 0)
            self.assertEqual(os.listdir(d), ["gray16_to_rgb_lut_viridis.h"])

    def test_unknown_palette(self):
        with tempfile.TemporaryDirectory() as d:
            r = run(["--palette", "no-such-palette"], d)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("Unknown palette", r.stderr)
            self.assertEqual(os.listdir(d), [])


if __name__ == "__main__":
    unittest.main()
