#!/usr/bin/env python3
"""Fail if anything under core/ calls a libm transcendental (determinism rule).

Banned: sin cos tan exp exp2 log log2 log10 pow tanh sinh cosh atan atan2 asin acos asinh acosh atanh expm1 log1p
cbrt hypot erf erfc tgamma lgamma (std:: or C, f or l suffix).
Allowed (IEEE-exact): sqrt floor fabs fmin fmax round frexp ldexp. Comments and string
literals are ignored, so documentation may name the banned functions.
Usage: check_no_libm.py [core_dir]   (exit 1 on any finding)
"""
import re
import sys
from pathlib import Path

BANNED = re.compile(r"\b(?:std::|::)?(?:sin|cos|tan|exp|exp2|log|log2|log10|pow|tanh|sinh|cosh|atan|atan2"
                    r"|asin|acos|asinh|acosh|atanh|expm1|log1p|cbrt|hypot|erf|erfc|tgamma|lgamma)[fl]?\s*\(")
SOURCE_SUFFIXES = (".h", ".hpp", ".hh", ".cpp", ".cc", ".cxx")
STRIP = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"', re.S)


def blank(match):
    return re.sub(r"[^\n]", " ", match.group(0))  # keep line numbers


def scan_text(text):
    """Return [(line_number, matched_text)] for banned calls in code (comments/strings removed)."""
    code = STRIP.sub(blank, text)
    return [(code.count("\n", 0, m.start()) + 1, m.group(0)) for m in BANNED.finditer(code)]


def scan_tree(core_dir):
    findings = []
    for f in sorted(Path(core_dir).rglob("*")):
        if f.suffix in SOURCE_SUFFIXES and f.is_file():
            for line, text in scan_text(f.read_text()):
                findings.append((str(f), line, text))
    return findings


def main(argv):
    core = Path(argv[1]) if len(argv) > 1 else Path(__file__).resolve().parent.parent / "core"
    findings = scan_tree(core)
    for f, line, text in findings:
        print(f"{f}:{line}: banned libm call {text!r}; use core/dsp/math.h")
    if findings:
        return 1
    print("check_no_libm: core/ is clean")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
