"""Chord check: does a held chord sound as many pitches as keys, or has the voice mode collapsed it to one?

A unison or mono preset gives one pitch whatever is held (unison starts every voice on the newest key), so
"3 keys give 3 pitches" is a spectral fact worth measuring on a render instead of reading poly_mode.

count_pitches(x, rate, notes_hz)   how many of the given notes show up as a spectral peak (a note counts when its
                                   fundamental, within +-100 cents, stands out from the
                                   neighbourhood and lies within 24 dB of the strongest note)
verdict(chord, single, rate, notes_hz)   (ok, text): the chord shows every note and each added note gains at
                                   least 12 dB over the single-note render (the single-note count is reported only: a
                                   wide, wobbling note can lift a neighbouring band)
"""
import math
import statistics

BAND_CENTS = 100.0     # a note's band: tape wear, drift and chorus move the pitch by tens of cents
PROMINENCE_DB = 15.0   # a peak must stand this far above the median of its octave-wide neighbourhood
REL_DB = 24.0          # and lie within this of the strongest note
GAIN_DB = 12.0         # each added note must be this much louder in the chord render than in the single-note render
WORK_RATE = 2000.0     # the signal is block-averaged down to about this rate: the notes sit below 500 Hz
STEP_HZ = 0.5          # Goertzel grid: finer than the main lobe of the Hann window over a 2 s or longer signal

# Pure Python on purpose (no numpy): the tools run in the CI container and in the public repo with the standard library only.


def _mono(x):
    x = list(x)
    if x and hasattr(x[0], "__len__"):
        return [sum(float(v) for v in fr) / len(fr) for fr in x]
    return [float(v) for v in x]


def _decimate(m, rate):
    k = max(1, int(rate // WORK_RATE))
    n = len(m) // k
    return [sum(m[i * k:(i + 1) * k]) / k for i in range(n)], rate / k


def _goertzel_db(w, rate, f):
    """Magnitude in dB of the (already windowed) signal w at frequency f."""
    c = 2 * math.cos(2 * math.pi * f / rate)
    s1 = s2 = 0.0
    for v in w:
        s1, s2 = v + c * s1 - s2, s1
    p = s1 * s1 + s2 * s2 - c * s1 * s2
    return 10 * math.log10(max(p, 0.0) + 1e-24)


def band_levels(x, rate, notes_hz):
    """Per note: (peak level in dB, prominence over the median of the octave around it in dB) of the fundamental."""
    m, r = _decimate(_mono(x), rate)
    n = len(m)
    win = [0.5 - 0.5 * math.cos(2 * math.pi * i / (n - 1)) for i in range(n)]
    w = [a * b for a, b in zip(m, win)]
    ratio = 2 ** (BAND_CENTS / 1200)
    out = []
    for note in notes_hz:
        lo, hi = note / 2, note * 2
        freqs = [lo + i * STEP_HZ for i in range(int((hi - lo) / STEP_HZ) + 1)]
        db = [_goertzel_db(w, r, f) for f in freqs]
        band = [d for f, d in zip(freqs, db) if note / ratio <= f <= note * ratio]
        peak = max(band)
        out.append((peak, peak - statistics.median(db)))
    return out


def count_pitches(x, rate, notes_hz, levels=None):
    levels = levels if levels is not None else band_levels(x, rate, notes_hz)
    top = max(p for p, _ in levels)
    return sum(1 for p, prom in levels if prom >= PROMINENCE_DB and p >= top - REL_DB)


def verdict(chord, single, rate, notes_hz):
    lc, ls = band_levels(chord, rate, notes_hz), band_levels(single, rate, notes_hz)
    n_chord = count_pitches(chord, rate, notes_hz, lc)
    n_single = count_pitches(single, rate, notes_hz, ls)
    gains = [lc[i][0] - ls[i][0] for i in range(1, len(notes_hz))]
    ok = n_chord == len(notes_hz) and all(g >= GAIN_DB for g in gains)
    text = (f"{n_chord} pitches in the {len(notes_hz)}-note chord render, {n_single} in the single-note render; "
            f"the added notes gain {', '.join(f'{g:+.1f}' for g in gains)} dB over the single-note render (need {GAIN_DB:.0f}+)")
    return ok, text
