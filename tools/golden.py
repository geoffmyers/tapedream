#!/usr/bin/env python3
"""Golden fingerprints: render every preset against test-midi/chord_pad.mid at seed 0 and store/compare
the spectral fingerprint in native/tests/golden/<preset>.json.

  golden.py update [--render BIN]   write the golden files
  golden.py check  [--render BIN]   exit 1 if a preset's fingerprint differs by more than 0.5 dB in any
                                    cell (a NaN counts), if its golden file is missing, or if a golden file
                                    has no preset any more

Presets: presets/init.json and presets/factory/**/*.json. The golden name is the path under presets/
without the extension, with '/' replaced by '-' (init.json -> init.json, factory/polyphonic/pads/warm.json ->
factory-polyphonic-pads-warm.json). Cells below -90 dB are clamped by the renderer and ignored when both sides are.
"""
import argparse
import json
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOLERANCE_DB = 0.5
FLOOR_DB = -90.0
SEED = "0"
MIDI = ROOT / "test-midi" / "chord_pad.mid"
GOLDEN_DIR = ROOT / "native" / "tests" / "golden"


def presets():
    files = []
    init = ROOT / "presets" / "init.json"
    if init.exists():
        files.append(init)
    files += sorted((ROOT / "presets" / "factory").glob("**/*.json"))
    return files


def golden_name(preset):
    return "-".join(preset.relative_to(ROOT / "presets").with_suffix("").parts)


def render_fingerprint(render, preset, workdir):
    out_json = workdir / "fp.json"
    cmd = [str(render), "--preset", str(preset), "--midi", str(MIDI), "--out", str(workdir / "out.wav"),
           "--seed", SEED, "--fingerprint", str(out_json)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"render failed for {preset.name}: {r.stderr.strip()}")
    return json.loads(out_json.read_text())


def cells(fp):
    for ci, ch in enumerate(fp["channels"]):
        for wi, rms in enumerate(ch["rms_db"]):
            yield (ci, wi, "rms"), rms
            for bi, v in enumerate(ch["bands_db"][wi]):
                yield (ci, wi, f"band{bi}"), v


def diff(golden, now):
    """Returns (max diff dB, description of the worst cell) or (inf, reason) on a shape mismatch."""
    a, b = dict(cells(golden)), dict(cells(now))
    if a.keys() != b.keys():
        return float("inf"), "fingerprint shape differs (channels or length)"
    worst, where = 0.0, ""
    for k, x in a.items():
        y = b[k]
        if x != x or y != y:   # NaN compares false with everything: it must never pass as "no difference"
            return float("inf"), f"channel {k[0]} window {k[1]} {k[2]}: not a number"
        if x <= FLOOR_DB and y <= FLOOR_DB:
            continue
        if abs(x - y) > worst:
            worst, where = abs(x - y), f"channel {k[0]} window {k[1]} {k[2]}: golden {x:.2f} dB, now {y:.2f} dB"
    return worst, where


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["update", "check"])
    ap.add_argument("--render", default=str(ROOT / "build" / "tapedream-render"), help="path to tapedream-render")
    args = ap.parse_args()
    render = Path(args.render)
    if not render.exists():
        print(f"golden.py: renderer not found: {render}", file=sys.stderr)
        return 2
    files = presets()
    if not files:
        print("golden.py: no presets found", file=sys.stderr)
        return 2

    failures = []
    GOLDEN_DIR.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=render.parent) as td:
        work = Path(td)
        for preset in files:
            name = golden_name(preset)
            gpath = GOLDEN_DIR / f"{name}.json"
            now = render_fingerprint(render, preset, work)
            if args.mode == "update":
                gpath.write_text(json.dumps(now, indent=1) + "\n")
                print(f"updated {gpath.relative_to(ROOT)}")
                continue
            if not gpath.exists():
                failures.append(f"{name}: golden file missing ({gpath.relative_to(ROOT)}); run golden.py update")
                continue
            worst, where = diff(json.loads(gpath.read_text()), now)
            if worst > TOLERANCE_DB:
                failures.append(f"{name}: differs by {worst:.2f} dB (limit {TOLERANCE_DB}) at {where}")
            else:
                print(f"ok {name} (max diff {worst:.2f} dB)")
    if args.mode == "check":
        names = {golden_name(p) for p in files}
        for g in sorted(GOLDEN_DIR.glob("*.json")):
            if g.stem not in names:
                failures.append(f"{g.stem}: stale golden file with no preset ({g.relative_to(ROOT)}); delete it or run golden.py update")
    if failures:
        print("GOLDEN CHECK FAILED:", file=sys.stderr)
        for f in failures:
            print("  " + f, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
