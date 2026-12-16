"""plugin/pack_web_bundle.py: the embedded UI bundle is reproducible."""
import importlib.util
import os
import tempfile
import time
import unittest
import zipfile
from pathlib import Path

SPEC = importlib.util.spec_from_file_location("pack_web_bundle", Path(__file__).resolve().parent.parent / "plugin" / "pack_web_bundle.py")
pack_web_bundle = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(pack_web_bundle)


class PackWebBundle(unittest.TestCase):
    def make_dist(self, root: Path):
        (root / "assets").mkdir(parents=True)
        (root / "index.html").write_text("<html>hi</html>")
        (root / "assets" / "app.js").write_text("console.log(1)")
        (root / "tapedream.wasm").write_bytes(b"\0asm\1\0\0\0")

    def test_same_files_same_bytes_whatever_the_clock(self):
        with tempfile.TemporaryDirectory(dir=os.environ.get("TMPDIR")) as t:
            dist = Path(t) / "dist"
            self.make_dist(dist)
            a, b = Path(t) / "a.zip", Path(t) / "b.zip"
            self.assertEqual(pack_web_bundle.pack(dist, a), 0)
            time.sleep(2.1)
            for f in dist.rglob("*"):
                os.utime(f, None)   # every file's mtime moves
            self.assertEqual(pack_web_bundle.pack(dist, b), 0)
            self.assertEqual(a.read_bytes(), b.read_bytes())

    def test_contents_and_order(self):
        with tempfile.TemporaryDirectory(dir=os.environ.get("TMPDIR")) as t:
            dist = Path(t) / "dist"
            self.make_dist(dist)
            out = Path(t) / "o.zip"
            pack_web_bundle.pack(dist, out)
            with zipfile.ZipFile(out) as z:
                self.assertEqual(z.namelist(), ["assets/app.js", "index.html", "tapedream.wasm"])
                self.assertEqual(z.read("index.html"), b"<html>hi</html>")
                self.assertEqual(z.testzip(), None)

    def test_an_empty_dist_fails(self):
        with tempfile.TemporaryDirectory(dir=os.environ.get("TMPDIR")) as t:
            self.assertEqual(pack_web_bundle.pack(Path(t), Path(t) / "x.zip"), 1)


if __name__ == "__main__":
    unittest.main()
