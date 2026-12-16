"""Tests for lut_gen.py. Run: python3 -m unittest discover -s tests"""

import filecmp
import os
import re
import subprocess
import sys
import tempfile
import unittest

import matplotlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEN = os.path.join(ROOT, "lut_gen.py")
PALETTES = {
    "turbo": ("gray16_to_rgb_lut.h", "gray16_to_rgb"),
    "viridis": ("gray16_to_rgb_lut_viridis.h", "gray16_to_rgb_viridis"),
    "magma": ("gray16_to_rgb_lut_magma.h", "gray16_to_rgb_magma"),
    "jet": ("gray16_to_rgb_lut_jet.h", "gray16_to_rgb_jet"),
    "prism": ("gray16_to_rgb_lut_prism.h", "gray16_to_rgb_prism"),
}
ENTRY = re.compile(r"/\*\s*(\d+) \*/ \{\s*(\d+),\s*(\d+),\s*(\d+) \}")


def run(args, cwd):
    return subprocess.run([sys.executable, GEN] + args, cwd=cwd,
                          capture_output=True, text=True)


def entries(path):
    with open(path) as f:
        text = f.read()
    return text, [tuple(int(g) for g in m.groups()) for m in ENTRY.finditer(text)]


def expected_rgb(name, t):
    r, g, b, _ = matplotlib.colormaps[name](t)
    return tuple(int(c * 255.0 + 0.5) for c in (r, g, b))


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
                text, rows = entries(os.path.join(self.single, filename))
                self.assertIn(f"static const uint8_t {symbol}[65536][3]", text)
                self.assertEqual(len(rows), 65536)
                self.assertEqual([r[0] for r in rows[:3]], [0, 1, 2])
                self.assertEqual(rows[-1][0], 65535)
                self.assertEqual(rows[0][1:], expected_rgb(name, 0.0))
                self.assertEqual(rows[-1][1:], expected_rgb(name, 1.0))
                self.assertEqual(rows[32768][1:],
                                 expected_rgb(name, 32768 / 65535))

    def test_all_matches_single(self):
        for name, (filename, _) in PALETTES.items():
            with self.subTest(palette=name):
                self.assertTrue(filecmp.cmp(os.path.join(self.single, filename),
                                            os.path.join(self.all, filename),
                                            shallow=False))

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
