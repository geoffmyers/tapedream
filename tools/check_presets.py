#!/usr/bin/env python3
"""Validates every preset under presets/ (init.json and factory/**/*.json).

Every file must parse, carry a name and tags, use only ids from params/params.yaml with values inside
their range (enums by label or index, bools as true/false/0/1, ints whole), and contain no trademarked
product name. Factory presets live at factory/<group>/<category>/<name>.json, where the group is derived from the
preset's own poly_mode (monophonic for mono and unison, polyphonic for poly or the parameter absent) and a preset in
the wrong group folder fails. Factory presets additionally need a "notes" field and a tag, and follow the owner's
constraints: tape_sag and tape_dropouts are 0, the tape-stop parameters and momentary parameters are unused,
and the tracking group is allowed only in a preset tagged "tracking" (the VHS showcase presets).

  check_presets.py [PRESETS_DIR]     exit 1 and list every problem when any preset fails
"""
import json
import re
import sys
from pathlib import Path

import yaml

ROOT = Path(__file__).resolve().parent.parent
PRESETS_DIR = ROOT / "presets"
PARAMS_YAML = ROOT / "params" / "params.yaml"
GOLDEN_DIR = ROOT / "native" / "tests" / "golden"

DENY = ["juno", "jupiter", "roland", "space echo", "lexicon", "yamaha", "dx7", "korg", "prophet", "oberheim",
        "moog", "sequential", "ensoniq", "emu", "mellotron", "solina"]
# A brand word may sit next to digits or have no separator ("juno106", "spaceecho"), but not inside a longer
# word ("junction"); a plural "s" is allowed.
DENY_RE = re.compile(r"(?<![a-z])(" + "|".join(w.replace(" ", "[^a-z0-9]*") for w in DENY) + r")s?(?![a-z])", re.I)

FACTORY_ZERO = ["tape_sag", "tape_dropouts"]
FACTORY_UNUSED_GROUPS = ("tapestop",)  # and every momentary parameter, from the flags in params.yaml
TRACKING_TAG = "tracking"  # opens the tracking group (tracking, tracking_drift) for that preset only


GROUPS = ("polyphonic", "monophonic")
MONOPHONIC_MODES = ("mono", "unison", 2, 1)   # poly_mode labels and their enum indices (poly is 0, the default)


def group_for(params):
    """The factory group a preset belongs to, from its poly_mode alone: mono and unison start one note at a time
    (unison starts every voice on the newest key), so they are monophonic; poly, or no poly_mode, is polyphonic."""
    mode = params.get("poly_mode") if isinstance(params, dict) else None
    return "monophonic" if mode in MONOPHONIC_MODES and not isinstance(mode, bool) else "polyphonic"


def load_params():
    doc = yaml.safe_load(PARAMS_YAML.read_text())
    return {p["id"]: p for p in doc["params"]}


def _check_value(pid, p, v):
    t = p["type"]
    if t == "enum":
        vals = p["values"]
        if isinstance(v, str):
            return None if v in vals else f"{pid}: '{v}' is not one of {vals}"
        if isinstance(v, (int, float)) and not isinstance(v, bool) and v == int(v) and 0 <= v < len(vals):
            return None
        return f"{pid}: {v!r} is not a valid enum label or index (0..{len(vals) - 1})"
    if t == "bool":
        return None if isinstance(v, bool) or v in (0, 1) else f"{pid}: {v!r} is not a boolean"
    if isinstance(v, bool) or not isinstance(v, (int, float)):
        return f"{pid}: {v!r} is not a number"
    if v < p["min"] or v > p["max"]:
        return f"{pid}: {v} outside [{p['min']}, {p['max']}]"
    if t == "int" and v != int(v):
        return f"{pid}: {v} is not a whole number"
    return None


def check_preset(preset, params, factory=True):
    errs = []
    if not isinstance(preset, dict):
        return ["top level is not an object"]
    if preset.get("format") != "tapedream-preset":
        errs.append("format is not 'tapedream-preset'")
    if preset.get("version") != 1:
        errs.append("version is not 1")
    name = preset.get("name")
    if not isinstance(name, str) or not name.strip():
        errs.append("missing name")
    tags = preset.get("tags")
    if not isinstance(tags, list) or not all(isinstance(t, str) for t in tags):
        errs.append("tags must be a list of strings")
        tags = []
    elif factory and not tags:
        errs.append("factory preset needs at least one tag")
    notes = preset.get("notes")
    if factory and (not isinstance(notes, str) or not notes.strip()):
        errs.append("factory preset needs a notes field (its intent)")
    for field, text in [("name", name), ("author", preset.get("author")), ("notes", notes), ("tags", " ".join(tags))]:
        if isinstance(text, str):
            m = DENY_RE.search(text)
            if m:
                errs.append(f"trademark word '{m.group(0)}' in {field}")
    vals = preset.get("params")
    if not isinstance(vals, dict):
        return errs + ["params must be an object"]
    for pid, v in vals.items():
        p = params.get(pid)
        if p is None:
            errs.append(f"unknown parameter id '{pid}'")
            continue
        e = _check_value(pid, p, v)
        if e:
            errs.append(e)
        elif factory and p.get("momentary"):
            errs.append(f"{pid}: momentary parameter must not be stored in a factory preset")
        elif factory and p.get("group") in FACTORY_UNUSED_GROUPS:
            errs.append(f"{pid}: the {p['group']} group is not used in factory presets")
        elif factory and p.get("group") == "tracking" and TRACKING_TAG not in tags:
            errs.append(f"{pid}: the tracking group is used only in presets tagged '{TRACKING_TAG}'")
        elif factory and pid in FACTORY_ZERO and v not in (0, False):
            errs.append(f"{pid}: must be 0 in factory presets (owner request)")
    return errs


def _no_duplicate_keys(pairs):
    seen = {}
    for k, v in pairs:
        if k in seen:
            raise ValueError(f"duplicate key '{k}'")   # json.loads would silently keep the last one
        seen[k] = v
    return seen


def golden_name(path, presets_dir):
    return "-".join(path.relative_to(presets_dir).with_suffix("").parts)


def check_goldens(presets_dir, golden_dir):
    """A golden file for every preset and a preset for every golden file (names as tools/golden.py makes them)."""
    files = ([presets_dir / "init.json"] if (presets_dir / "init.json").exists() else []) + sorted((presets_dir / "factory").glob("**/*.json"))
    names = {golden_name(f, presets_dir) for f in files}
    have = {g.stem for g in golden_dir.glob("*.json")} if golden_dir.is_dir() else set()
    return ([f"golden file missing for preset '{n}' (run tools/golden.py update)" for n in sorted(names - have)] +
            [f"stale golden file '{n}.json' has no preset" for n in sorted(have - names)])


def check_tree(presets_dir, params, golden_dir=None):
    problems = []
    files = []
    init = presets_dir / "init.json"
    if init.exists():
        files.append((init, False))
    files += [(f, True) for f in sorted((presets_dir / "factory").glob("**/*.json"))]
    if not any(factory for _, factory in files):
        problems.append("no factory presets found under factory/ (a wrong directory would otherwise pass as clean)")
    for f, factory in files:
        rel = f.relative_to(presets_dir)
        layout = list(f.relative_to(presets_dir / "factory").parts) if factory else []
        if factory and (len(layout) != 3 or layout[0] not in GROUPS):
            problems.append(f"{rel}: factory presets live at factory/<polyphonic|monophonic>/<category>/<name>.json")
        try:
            data = json.loads(f.read_text(), object_pairs_hook=_no_duplicate_keys)
        except (OSError, ValueError) as e:
            problems.append(f"{rel}: cannot parse ({e})")
            continue
        if DENY_RE.search(f.stem):
            problems.append(f"{rel}: trademark word in the file name")
        problems += [f"{rel}: {e}" for e in check_preset(data, params, factory=factory)]
        if factory and len(layout) == 3 and layout[0] in GROUPS and isinstance(data, dict):
            want = group_for(data.get("params"))
            if want != layout[0]:
                problems.append(f"{rel}: poly_mode {(data.get('params') or {}).get('poly_mode', 'poly')!r} makes it {want}: move it to "
                                f"factory/{want}/{layout[1]}/{f.name}")
    if golden_dir is not None:
        problems += check_goldens(presets_dir, golden_dir)
    return problems


def main(argv):
    d = Path(argv[1]) if len(argv) > 1 else PRESETS_DIR
    problems = check_tree(d, load_params(), GOLDEN_DIR if d == PRESETS_DIR else None)
    for p in problems:
        print(p, file=sys.stderr)
    if problems:
        return 1
    print("presets ok")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
