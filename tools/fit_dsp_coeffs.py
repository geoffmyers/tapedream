#!/usr/bin/env python3
"""Offline fit of the coefficients committed in core/dsp/math.h and core/dsp/oversampler.h.

Run:  python3 tools/fit_dsp_coeffs.py
Prints C++ literals. Nothing here runs at build or run time; the printed values are
pasted into the headers. Near-minimax fits use Lawson's iteratively re-weighted least
squares (converges to the minimax polynomial); the half-band is a Kaiser-windowed sinc.
"""
import numpy as np


def lawson(basis, target, iters=200):
    """Minimax fit of target by sum(c_i * basis_i) on a dense grid (Lawson's algorithm)."""
    w = np.ones(len(target))
    for _ in range(iters):
        sw = np.sqrt(w)
        c, *_ = np.linalg.lstsq(basis * sw[:, None], target * sw, rcond=None)
        e = np.abs(basis @ c - target)
        w = w * (e + 1e-300)
        w /= w.sum()
    return c, float(np.max(np.abs(basis @ c - target)))


def lit(v):
    return "%.9gf" % np.float32(v)


# sin(2*pi*p) = p * (c0 + c1 p^2 + c2 p^4 + c3 p^6 + c4 p^8),  p in [-0.25, 0.25]
p = np.linspace(-0.25, 0.25, 4001)
p = p[p != 0]
basis = np.stack([p ** (2 * i + 1) for i in range(5)], axis=1)
c, err = lawson(basis / np.sin(2 * np.pi * p)[:, None], np.ones_like(p))  # relative-error fit
print("// sin: max rel err %.3g" % err)
print("kSin = {" + ", ".join(lit(x) for x in c) + "};")

# 2^f = 1 + f * (q0 + q1 f + ... + q5 f^5),  f in [0, 1]
f = np.linspace(1e-6, 1.0, 4001)
basis = np.stack([f ** (i + 1) for i in range(6)], axis=1)
c, err = lawson(basis / (2 ** f)[:, None], (2 ** f - 1) / (2 ** f))
print("// exp2: max rel err %.3g" % err)
print("kExp2 = {" + ", ".join(lit(x) for x in c) + "};")

# 31-tap half-band (Kaiser beta 5.5): even-distance taps are zero, centre 0.5, sum 1.
n = np.arange(-15, 16)
h = 0.5 * np.sinc(n / 2.0) * np.kaiser(31, 5.5)
odd = (n % 2 != 0)
h[~odd] = 0.0
h[15] = 0.5
h[odd] *= 0.5 / h[odd].sum()
print("kHalfband (taps 0..15, symmetric):")
print("{" + ", ".join(lit(x) for x in h[:16]) + "}")
