"""Command-line behaviour of tapedream-render: momentary --set overrides take effect, and bad numbers are refused.

Usage: python3 tools/test_render_cli.py [path/to/tapedream-render]   (CTest passes the built binary)
"""
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
# CTest passes the built binary as the first argument; a plain `python3 -m unittest` looks in build/.
RENDER = os.path.join(HERE, "..", "build", "tapedream-render")
if len(sys.argv) > 1 and os.path.isfile(sys.argv[1]) and os.access(sys.argv[1], os.X_OK):
    RENDER = sys.argv.pop(1)
HAVE_BINARY = os.path.isfile(RENDER)
PRESET = os.path.join(HERE, "..", "presets", "init.json")
MIDI = os.path.join(HERE, "..", "test-midi", "bass.mid")


def render(*extra):
    with tempfile.TemporaryDirectory() as d:
        out = os.path.join(d, "o.wav")
        r = subprocess.run([RENDER, "--preset", PRESET, "--midi", MIDI, "--out", out, "--tail", "0.5", *extra], capture_output=True, text=True)
        data = open(out, "rb").read() if os.path.exists(out) else b""
        return r, data


@unittest.skipUnless(HAVE_BINARY, "tapedream-render is not built (the CTest run passes it)")
class RenderCli(unittest.TestCase):
    def test_momentary_set_is_applied_after_the_reset(self):
        plain_r, plain = render()
        held_r, held = render("--set", "tape_stop=1")
        self.assertEqual(plain_r.returncode, 0, plain_r.stderr)
        self.assertEqual(held_r.returncode, 0, held_r.stderr)
        self.assertNotEqual(plain, held, "--set tape_stop=1 had no effect (released by the reset)")
        _, freeze = render("--set", "reverb_freeze=1")
        self.assertNotEqual(plain, freeze, "--set reverb_freeze=1 had no effect")

    def test_seed_out_of_range_or_not_a_number_is_refused(self):
        for bad in ("1000", "-3", "abc", "12x"):
            r, _ = render("--seed", bad)
            self.assertEqual(r.returncode, 2, bad)

    def test_tail_must_be_a_number(self):
        for bad in ("abc", "1x", "nan"):
            r, _ = render("--tail", bad)
            self.assertEqual(r.returncode, 2, bad)

    def test_output_does_not_depend_on_the_block_size(self):
        _, small = render("--block", "64")
        _, big = render("--block", "4096")
        self.assertGreater(len(small), 1000)
        self.assertEqual(small, big, "the render differs between --block 64 and --block 4096")

    def test_a_good_seed_renders(self):
        r, data = render("--seed", "7")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertGreater(len(data), 1000)


if __name__ == "__main__":
    unittest.main()
