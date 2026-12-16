#!/usr/bin/env python3
"""Renders every factory preset (presets/factory/<polyphonic|monophonic>/<category>/<name>.json) with the native renderer on its category's test phrase, measures it and
encodes an MP3 for listening.

  render_presets.py [--render BIN] [--out DIR] [--no-mp3] [--fit] [--only STEM ...]

Phrases (by category folder): pads, ambient, pulses -> chord_pad.mid; keys, leads, textures -> melody.mid; bass -> bass.mid; dub -> stabs.mid.
Checks per preset: peak between -6 and -0.5 dBFS, no NaN/Inf, spectral centroid (of the whole render,
magnitude-weighted) inside the category's band. Prints a table; exit 1 if any check fails.
"""
import argparse
import json
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parent.parent
PHRASE = {"pads": "chord_pad", "ambient": "chord_pad", "pulses": "chord_pad",
          "keys": "melody", "leads": "melody", "bass": "bass", "dub": "stabs", "textures": "melody"}
# keys and leads reach 5500 Hz: bright presets (brass, hard sync, FM bells) measure high because the centroid is a whole-render average.
CENTROID_HZ = {"pads": (300, 3000), "ambient": (300, 3500), "pulses": (400, 4000),
               "keys": (400, 5500), "leads": (500, 5500), "bass": (60, 900),
               "dub": (300, 3500), "textures": (300, 4500)}
PEAK_DB = (-6.0, -0.5)


def read_wav(path):
    b = path.read_bytes()
    if len(b) < 12 or b[:4] != b"RIFF" or b[8:12] != b"WAVE":
        raise ValueError(f"{path.name}: not a RIFF/WAVE file")
    pos, fmt, data = 12, None, None
    while pos + 8 <= len(b):
        cid, size = b[pos:pos + 4], struct.unpack("<I", b[pos + 4:pos + 8])[0]
        body = b[pos + 8:pos + 8 + size]
        if cid == b"fmt ":
            fmt = struct.unpack("<HHIIHH", body[:16])
        elif cid == b"data":
            data = body
        pos += 8 + size + (size & 1)
    if fmt is None or data is None:
        raise ValueError(f"{path.name}: malformed WAV (missing fmt or data chunk)")
    tag, ch, rate, _, _, bits = fmt
    if ch < 1 or len(data) == 0 or len(data) % (ch * (bits // 8)) != 0:
        raise ValueError(f"{path.name}: malformed WAV (empty or truncated data)")
    if tag == 3 and bits == 32:
        x = np.frombuffer(data, "<f4").astype(np.float64)
    elif bits == 16:
        x = np.frombuffer(data, "<i2").astype(np.float64) / 32768
    elif bits == 24:
        a = np.frombuffer(data, np.uint8).reshape(-1, 3).astype(np.int32)
        v = a[:, 0] | (a[:, 1] << 8) | (a[:, 2] << 16)
        x = np.where(v & 0x800000, v - 0x1000000, v) / 8388608.0
    else:
        raise ValueError(f"unsupported wav format {tag}/{bits}")
    return x.reshape(-1, ch), rate


def measure(x, rate):
    ok = bool(np.all(np.isfinite(x)))
    peak = 20 * np.log10(max(float(np.max(np.abs(x))), 1e-12)) if ok else float("nan")
    mono = np.nan_to_num(x).mean(axis=1)
    mag = np.abs(np.fft.rfft(mono * np.hanning(len(mono))))
    freqs = np.fft.rfftfreq(len(mono), 1 / rate)
    centroid = float((freqs * mag).sum() / max(mag.sum(), 1e-12))
    return ok, peak, centroid


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--render", default=str(ROOT / "build" / "tapedream-render"))
    ap.add_argument("--out", default=str(ROOT / "build" / "renders" / "presets"))
    ap.add_argument("--no-mp3", action="store_true")
    ap.add_argument("--fit", action="store_true",
                    help="rewrite each preset's master_gain so its render peaks at -3 dBFS (clamped to -24..+6), then re-render")
    ap.add_argument("--only", nargs="+", metavar="STEM", help="only these presets (file names without .json), e.g. frozen-lake")
    args = ap.parse_args()
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    rows, failed = [], False
    for f in sorted((ROOT / "presets" / "factory").glob("*/*/*.json")):
        group = f.parent.name   # the category folder; its parent is the polyphonic/monophonic folder
        if args.only and f.stem not in args.only:
            continue
        if group not in PHRASE:
            print(f"{f}: unknown category folder '{group}' (known: {', '.join(sorted(PHRASE))})", file=sys.stderr)
            return 2
        midi = ROOT / "test-midi" / f"{PHRASE[group]}.mid"
        meta = json.loads(f.read_text())
        wav = out / f"{group}-{f.stem}.wav"

        def render():
            r = subprocess.run([args.render, "--preset", str(f), "--midi", str(midi), "--out", str(wav), "--seed", "0"],
                               capture_output=True, text=True)
            if r.returncode != 0:
                raise RuntimeError(f"render failed: {r.stderr.strip()}")
            x, rate = read_wav(wav)
            return measure(x, rate)

        try:
            ok, peak, cen = render()
            if args.fit and ok:
                gain = min(6.0, max(-24.0, meta["params"].get("master_gain", -6.0) + (-3.0 - peak)))
                f.write_text(re.sub(r'("master_gain":\s*)-?[0-9.]+', lambda m: f"{m.group(1)}{gain:.1f}", f.read_text()))
                meta = json.loads(f.read_text())
                ok, peak, cen = render()
            lo, hi = CENTROID_HZ[group]
            good = ok and PEAK_DB[0] <= peak <= PEAK_DB[1] and lo <= cen <= hi
            if not args.no_mp3:
                subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", str(wav), "-codec:a", "libmp3lame", "-q:a", "2",
                                str(wav.with_suffix(".mp3"))], check=True)
        except (RuntimeError, ValueError, subprocess.CalledProcessError) as e:
            print(f"{f.name}: {e}", file=sys.stderr)
            failed = True
            continue
        finally:
            wav.unlink(missing_ok=True)
        failed |= not good
        rows.append((meta["name"], f"{f.parent.parent.name[:4]}/{group}", meta["params"].get("age"), peak, cen, "ok" if good else "FAIL"))
    print(f"{'name':16} {'group':14} {'age':>5} {'peak dBFS':>10} {'centroid Hz':>12}")
    for n, g, a, p, c, s in rows:
        print(f"{n:16} {g:14} {a:>5} {p:>10.2f} {c:>12.0f}  {s}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
