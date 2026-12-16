#!/usr/bin/env python3
"""Packs the web UI bundle (web/dist-plugin) into one zip that the plug-in embeds.

usage: pack_web_bundle.py <dist directory> <output zip>

Reproducible: entries in sorted order, a fixed timestamp, fixed permissions, so the same files give the same bytes
whatever the clock, the checkout or the machine (the released binaries embed this zip).
"""
import sys
import zipfile
from pathlib import Path

FIXED_TIME = (2026, 1, 1, 0, 0, 0)


def pack(dist: Path, out: Path) -> int:
    files = sorted(p for p in dist.rglob("*") if p.is_file())
    if not files:
        print(f"pack_web_bundle: no files under {dist}", file=sys.stderr)
        return 1
    out.parent.mkdir(parents=True, exist_ok=True)
    tmp = out.with_name(out.name + ".part")
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for f in files:
            info = zipfile.ZipInfo(f.relative_to(dist).as_posix(), FIXED_TIME)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            info.create_system = 3
            z.writestr(info, f.read_bytes())
    tmp.replace(out)
    return 0


if __name__ == "__main__":
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        sys.exit(2)
    sys.exit(pack(Path(sys.argv[1]), Path(sys.argv[2])))
