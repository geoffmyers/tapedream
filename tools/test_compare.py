"""Exit-code tests for tapedream-compare (the native/WASM parity judge): identical, shape mismatch, NaN,
a 1e-3 difference, --exact, and fingerprints over and under 0.5 dB.

Usage: python3 tools/test_compare.py [path/to/tapedream-compare]   (CTest passes the built binary)
"""
import json
import math
import os
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
# CTest passes the built binary as the first argument; a plain `python3 -m unittest` looks in build/.
COMPARE = os.path.join(HERE, "..", "build", "tapedream-compare")
if len(sys.argv) > 1 and os.path.isfile(sys.argv[1]) and os.access(sys.argv[1], os.X_OK):
    COMPARE = sys.argv.pop(1)
HAVE_BINARY = os.path.isfile(COMPARE)


def write_wav(path, samples, channels=2, rate=48000):
    data = struct.pack("<%df" % len(samples), *samples)
    header = b"RIFF" + struct.pack("<I", 4 + 24 + 8 + len(data)) + b"WAVEfmt " + struct.pack(
        "<IHHIIHH", 16, 3, channels, rate, rate * channels * 4, channels * 4, 32) + b"data" + struct.pack("<I", len(data))
    with open(path, "wb") as f:
        f.write(header + data)


def tone(n=4800, amp=0.25):
    return [amp * math.sin(0.05 * i) for i in range(n * 2)]


def fingerprint(offset=0.0, windows=3):
    ch = {"rms_db": [-20.0 + offset] * windows, "bands_db": [[-30.0 + offset] * 8 for _ in range(windows)]}
    return {"format": "tapedream-fingerprint", "version": 1, "sample_rate": 48000, "window_ms": 100,
            "bands_hz": [62.5, 125, 250, 500, 1000, 2000, 4000, 8000], "channels": [ch, ch]}


@unittest.skipUnless(HAVE_BINARY, "tapedream-compare is not built (the CTest run passes it)")
class CompareExitCodes(unittest.TestCase):
    def run_wavs(self, a, b, *flags):
        with tempfile.TemporaryDirectory() as d:
            pa, pb = os.path.join(d, "a.wav"), os.path.join(d, "b.wav")
            write_wav(pa, a)
            write_wav(pb, b)
            return subprocess.run([COMPARE, pa, pb, *flags], capture_output=True, text=True)

    def run_fps(self, a, b):
        with tempfile.TemporaryDirectory() as d:
            pa, pb = os.path.join(d, "a.json"), os.path.join(d, "b.json")
            for p, j in ((pa, a), (pb, b)):
                with open(p, "w") as f:
                    json.dump(j, f)
            return subprocess.run([COMPARE, pa, pb, "--fingerprint"], capture_output=True, text=True)

    def test_identical_passes_also_exact(self):
        x = tone()
        self.assertEqual(self.run_wavs(x, x).returncode, 0)
        self.assertEqual(self.run_wavs(x, x, "--exact").returncode, 0)

    def test_shape_mismatch_fails(self):
        self.assertEqual(self.run_wavs(tone(4800), tone(4000)).returncode, 1)

    def test_nan_fails_in_either_file_and_in_exact_mode(self):
        x = tone()
        y = list(x)
        y[100] = float("nan")
        for a, b in ((x, y), (y, x), (y, y)):
            for flags in ((), ("--exact",)):
                r = self.run_wavs(a, b, *flags)
                self.assertEqual(r.returncode, 1, r.stdout)
                self.assertIn("nonfinite_samples", r.stdout)

    def test_infinity_fails(self):
        x = tone()
        y = list(x)
        y[7] = float("inf")
        self.assertEqual(self.run_wavs(x, y).returncode, 1)

    def test_small_difference_passes_but_is_not_exact(self):
        x = tone()
        y = [v + 1e-9 for v in x]   # about -180 dBFS
        self.assertEqual(self.run_wavs(x, y).returncode, 0)
        self.assertEqual(self.run_wavs(x, y, "--exact").returncode, 1)

    def test_difference_of_1e_minus_3_fails(self):
        x = tone()
        y = list(x)
        y[200] += 1e-3   # peak -60 dBFS, above the -80 dBFS limit
        self.assertEqual(self.run_wavs(x, y).returncode, 1)

    def test_fingerprint_under_and_over_half_a_db(self):
        self.assertEqual(self.run_fps(fingerprint(), fingerprint(0.4)).returncode, 0)
        self.assertEqual(self.run_fps(fingerprint(), fingerprint(0.6)).returncode, 1)

    def test_fingerprint_shape_mismatch_fails(self):
        self.assertEqual(self.run_fps(fingerprint(windows=3), fingerprint(windows=4)).returncode, 1)

    def test_fingerprint_non_finite_never_passes(self):
        bad = fingerprint()
        bad["channels"][0]["rms_db"][1] = None   # how a NaN is written
        self.assertNotEqual(self.run_fps(fingerprint(), bad).returncode, 0)

    def test_usage_errors_exit_2(self):
        self.assertEqual(subprocess.run([COMPARE, "only-one"], capture_output=True).returncode, 2)
        self.assertEqual(subprocess.run([COMPARE, "/nonexistent/a.wav", "/nonexistent/b.wav"], capture_output=True).returncode, 2)


if __name__ == "__main__":
    unittest.main()
