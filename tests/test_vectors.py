"""The committed test vectors and manifest must match the reference model.
Run: python3 -m unittest discover -s tests"""

import os
import subprocess
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


class VectorsTest(unittest.TestCase):
    def test_vectors_match_reference_model(self):
        r = subprocess.run(
            [sys.executable, os.path.join(ROOT, "tests", "vectors",
                                          "make_vectors.py"), "--check"],
            capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)


if __name__ == "__main__":
    unittest.main()
