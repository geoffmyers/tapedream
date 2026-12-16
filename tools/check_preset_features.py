#!/usr/bin/env python3
"""Objective feature checks for the second batch of factory presets: for each, render the preset and a
control (the same preset with the highlighted feature switched off through --set) and measure that the
feature shows up. Prints every measurement; exit 1 if a check fails.

  check_preset_features.py [--render BIN] [NAME ...]

Needs a built build/tapedream-render. Scratch MIDI and WAV files go to build/renders/features/.
"""
import argparse
import subprocess
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import chord_check  # noqa: E402
import make_test_midi as mm  # noqa: E402
from render_presets import read_wav  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
WORK = ROOT / "build" / "renders" / "features"
FACTORY = ROOT / "presets" / "factory"
MIDI = ROOT / "test-midi"
DRY = ["echo_mix=0", "reverb_mix=0", "chorus_mode=off"]


def find(stem):
    return next(FACTORY.glob(f"*/*/{stem}.json"))


def write_midi(name, build):
    t = mm.Track(120)
    end = build(t)
    WORK.mkdir(parents=True, exist_ok=True)
    p = WORK / f"{name}.mid"
    p.write_bytes(t.bytes(end))
    return p


def render(args, stem, midi, sets=(), tail=2.0, seed=0):
    WORK.mkdir(parents=True, exist_ok=True)
    out = WORK / "out.wav"
    cmd = [str(args.render), "--preset", str(find(stem)), "--midi", str(midi), "--out", str(out), "--seed", str(seed),
           "--tail", str(tail)]
    for s in sets:
        cmd += ["--set", s]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(r.stderr)
    x, rate = read_wav(out)
    return x, rate


def mono(x):
    return np.nan_to_num(x).mean(axis=1)


def centroids(x, rate, win=0.05, start=0.0, end=None):
    m = mono(x)
    a, b = int(start * rate), int((end or len(m) / rate) * rate)
    n = int(win * rate)
    f = np.fft.rfftfreq(n, 1 / rate)
    w = np.hanning(n)
    out = []
    for i in range(a, b - n, n):
        mag = np.abs(np.fft.rfft(m[i:i + n] * w))
        out.append((f * mag).sum() / max(mag.sum(), 1e-12) if mag.sum() > 1e-6 else np.nan)
    return np.array(out)


def rms_db(m):
    return 20 * np.log10(max(float(np.sqrt(np.mean(m ** 2))), 1e-12))


def band_db(m, rate, lo, hi):
    mag = np.abs(np.fft.rfft(m * np.hanning(len(m)))) ** 2
    f = np.fft.rfftfreq(len(m), 1 / rate)
    return 10 * np.log10(max(float(mag[(f >= lo) & (f < hi)].sum()), 1e-20))


def held_note(note=60, vel=100, secs=6):
    return write_midi(f"held_{note}_{vel}_{secs}", lambda t: (t.on(0, note, vel), t.off(mm.secs(secs), note), mm.secs(secs))[2])


def logspec_diff(a, b, rate):
    n = min(len(a), len(b))
    n -= n % 4096
    fa = np.abs(np.fft.rfft(a[:n].reshape(-1, 4096) * np.hanning(4096), axis=1)).mean(axis=0)
    fb = np.abs(np.fft.rfft(b[:n].reshape(-1, 4096) * np.hanning(4096), axis=1)).mean(axis=0)
    f = np.fft.rfftfreq(4096, 1 / rate)
    sel = (f > 100) & (f < 8000)
    return float(np.mean(np.abs(20 * np.log10((fa[sel] + 1e-9) / (fb[sel] + 1e-9)))))


RESULTS = []

# C3 Eb3 Gb3, a diminished triad: no key is a low harmonic of another (a major triad's fifth is the sub-oscillator's 3rd harmonic)
CHORD = (48, 51, 54)
CHORD_HZ = [440.0 * 2 ** ((n - 69) / 12) for n in CHORD]


def chord_pitches(a, stem):
    """A held 3-note chord must sound as 3 pitches (polyphonic), not one (a unison or mono voice): spectral peaks of the
    chord render against a single-note render of the same preset, reverb, echo and tape noise off so only the voices speak."""
    secs = 9

    def held(notes, name):
        def build(t):
            for n in notes:
                t.on(0, n, 100)
                t.off(mm.secs(secs), n)
            return mm.secs(secs)
        return write_midi(name, build)

    sets = ["echo_mix=0", "reverb_mix=0", "hiss=0", "hum=0", "crackle=0", "rumble=0"]
    chord, r = render(a, stem, held(CHORD, "chord_c_dim"), sets, tail=0.5)
    single, _ = render(a, stem, held(CHORD[:1], "single_c3"), sets, tail=0.5)
    win = slice(int(4.5 * r), int(secs * r))
    ok, text = chord_pitch_verdict(chord[win], single[win], r)
    check("chord", ok, text)


def chord_pitch_verdict(chord, single, rate):
    return chord_check.verdict(mono(chord).tolist(), mono(single).tolist(), rate, CHORD_HZ)


def check(name, ok, detail):
    RESULTS.append(ok)
    print(f"  [{'ok' if ok else 'FAIL'}] {detail}")
    return ok


def sync_sweep(a):
    mid = held_note(57, 100, 8)
    x, r = render(a, "sync-sweep", mid, DRY)
    flat, _ = render(a, "sync-sweep", mid, DRY + ["mod1_amount=0", "mod2_amount=0"])
    off, _ = render(a, "sync-sweep", mid, DRY + ["osc2_sync=0"])
    c = centroids(x, r, 0.25, 0.5, 7.5)
    cf = centroids(flat, r, 0.25, 2.0, 7.5)
    check("sweep", np.nanmax(c) - np.nanmin(c) > 1.5 * (np.nanmax(cf) - np.nanmin(cf)) and np.nanmax(c) - np.nanmin(c) > 300,
          f"centroid moves {np.nanmin(c):.0f}..{np.nanmax(c):.0f} Hz over 8 s (LFO + envelope), vs {np.nanmin(cf):.0f}..{np.nanmax(cf):.0f} Hz with the sweep routes at 0")
    d = logspec_diff(mono(x)[int(r):int(7 * r)], mono(off)[int(r):int(7 * r)], r)
    check("sync", d > 3.0, f"mean log-spectrum difference 100 Hz-8 kHz between sync on and sync off: {d:.1f} dB (sync rewrites the harmonic structure, not the total energy)")


def acid(a):
    mid = held_note(36, 100, 2)
    x, r = render(a, "acid-squelch", mid, DRY + ["echo_mix=0"])
    flat, _ = render(a, "acid-squelch", mid, DRY + ["filter_env=0"])
    c = centroids(x, r, 0.02, 0.0, 1.0)
    cf = centroids(flat, r, 0.02, 0.0, 1.0)
    check("snap", np.nanmax(c[:10]) > 1.5 * np.nanmedian(c[25:45]),
          f"centroid {np.nanmax(c[:10]):.0f} Hz in the first 200 ms falls to {np.nanmedian(c[25:45]):.0f} Hz at 0.5-0.9 s (filter envelope snaps shut); without the envelope it stays {np.nanmedian(cf[:10]):.0f} -> {np.nanmedian(cf[25:45]):.0f} Hz")


def strings(a):
    mid = MIDI / "chord_pad.mid"
    x, r = render(a, "string-machine", mid, DRY)
    flat, _ = render(a, "string-machine", mid, DRY + ["mod1_amount=0", "mod2_amount=0"])
    c = centroids(x, r, 0.1, 1.0, 3.5)
    cf = centroids(flat, r, 0.1, 1.0, 3.5)
    check("pwm", np.nanstd(c) > 1.3 * np.nanstd(cf) and np.nanstd(c) > 15,
          f"centroid std over a held chord {np.nanstd(c):.1f} Hz with the pulse-width LFOs vs {np.nanstd(cf):.1f} Hz without")


def bell(a):
    mid = held_note(60, 100, 2)
    x, r = render(a, "iron-bell", mid, DRY)
    plain, _ = render(a, "iron-bell", mid, DRY + ["osc2_fm=0", "osc2_ring=0", "mod1_amount=0", "mod2_amount=0"])
    m, p = mono(x)[: 2 * r], mono(plain)[: 2 * r]
    hi, hip = band_db(m[: int(0.15 * r)], r, 3000, 12000), band_db(p[: int(0.15 * r)], r, 3000, 12000)
    check("clang", hi - hip > 3, f"3-12 kHz energy in the first 150 ms {hi:.1f} dB vs {hip:.1f} dB with FM and ring (base and routes) off ({hi - hip:+.1f} dB)")
    # inharmonicity: the strongest spectral peaks are not at integer multiples of the 261.6 Hz fundamental.
    mag = np.abs(np.fft.rfft(m[int(0.05 * r):int(1.0 * r)] * np.hanning(len(m[int(0.05 * r):int(1.0 * r)]))))
    f = np.fft.rfftfreq(len(m[int(0.05 * r):int(1.0 * r)]), 1 / r)
    idx = [i for i in np.argsort(mag)[::-1] if f[i] > 100]
    peaks = []
    for i in idx:
        if all(abs(f[i] - q) > 40 for q in peaks):
            peaks.append(f[i])
        if len(peaks) == 8:
            break
    f0 = 261.63
    off = [abs(q / f0 - round(q / f0)) for q in peaks]
    check("inharmonic", sum(o > 0.15 for o in off) >= 3,
          f"strongest peaks {[round(q) for q in peaks]} Hz; {sum(o > 0.15 for o in off)} of 8 sit more than 0.15 harmonics off the fundamental's series")
    # The envelope routes (amp env -> FM and ring) carry the strike: compare the share of 3-12 kHz energy in the
    # whole signal at the strike and at 1 s, against the same patch with the two routes off (the base amounts stay).
    noroute, _ = render(a, "iron-bell", mid, DRY + ["mod1_amount=0", "mod2_amount=0"])
    nm = mono(noroute)[: 2 * r]

    def share(sig, t0, t1):
        seg = sig[int(t0 * r):int(t1 * r)]
        return band_db(seg, r, 3000, 12000) - band_db(seg, r, 20, 20000)

    drop = share(m, 0.0, 0.15) - share(m, 1.0, 1.3)
    drop0 = share(nm, 0.0, 0.15) - share(nm, 1.0, 1.3)
    check("settles", drop - drop0 > 3,
          f"share of 3-12 kHz energy falls {drop:.1f} dB from the strike (0-150 ms) to 1.0-1.3 s, against {drop0:.1f} dB with both envelope routes off ({drop - drop0:+.1f} dB extra from the routes)")


def bleeps(a):
    mid = held_note(60, 100, 4)
    sets = DRY + ["pulse_on=0", "fenv_sustain=1", "aenv_sustain=1", "filter_env=0", "mod2_amount=0", "mod3_amount=0", "mod4_amount=0", "glide=0.001"]
    x, r = render(a, "data-bleeps", mid, sets)
    flat, _ = render(a, "data-bleeps", mid, sets + ["mod1_amount=0"])
    c = centroids(x, r, 0.0125, 0.5, 3.5)       # eighth of a 16th (125 ms) per frame
    cf = centroids(flat, r, 0.0125, 0.5, 3.5)
    c = np.nan_to_num(c)
    d = np.abs(np.diff(c))
    step = 10  # frames per sixteenth
    # the sample-and-hold LFO runs on the beat grid; find the phase with the most change and compare with the rest
    best = max(range(step), key=lambda k: d[k::step].mean())
    edge = d[best::step].mean()
    rest = np.delete(d, np.s_[best::step]).mean()
    plateaus = len(set(np.round(c[1:-1] / 40)))
    check("stepped", edge > 6 * rest and plateaus > 4,
          f"cutoff changes land on the sixteenth grid: mean centroid change {edge:.0f} Hz on step edges vs {rest:.0f} Hz between ({edge / max(rest, 1e-9):.0f}x), {plateaus} distinct plateaus; flat control std {np.nanstd(cf):.0f} Hz vs {np.nanstd(c):.0f} Hz")


def bleeps_gate(a):
    # Pulse gate: 1/16 steps (125 ms at 120 bpm), pattern 46774 = 1011 0110 1011 0110 read from bit 0, swing 0.35.
    pattern, step, swing = 46774, 0.125, 0.35
    mid = held_note(60, 100, 8)
    x, r = render(a, "data-bleeps", mid, DRY + ["mod1_amount=0", "mod2_amount=0", "mod3_amount=0", "mod4_amount=0", "filter_env=0",
                                                  "fenv_sustain=1", "aenv_sustain=1", "pulse_cutoff=0", "pulse_depth=1"])
    m = mono(x)
    n = int(0.012 * r)
    env = np.sqrt(np.convolve(m ** 2, np.ones(n) / n, "same"))
    lv = []
    for k in range(16, 56):   # steps after the attack; swing delays the odd steps, so read the middle of each step
        t = (k + 0.5) * step + (swing * step / 2 if k % 2 else 0)
        lv.append(env[int((t + 0.0) * r)])
    lv = np.array(lv)
    bits = np.array([(pattern >> (k % 16)) & 1 for k in range(16, 56)])
    thr = (lv.max() + lv.min()) / 2
    match = float(np.mean((lv > thr) == bits.astype(bool)))
    check("pattern", match > 0.9 and lv[bits == 1].min() > 3 * lv[bits == 0].max(),
          f"step levels follow the pattern bits in {100 * match:.0f}% of 40 steps; open steps {20 * np.log10(lv[bits == 1].mean()):.1f} dBFS vs closed {20 * np.log10(max(lv[bits == 0].mean(), 1e-9)):.1f} dBFS (gate depth set to 1 for the measurement)")
    # swing: rising edges on odd steps arrive later than on even steps by about swing * step / 2 = 21.9 ms
    thr2 = 0.5 * (lv.max() + lv.min())
    env = np.convolve(env, np.ones(n) / n, "same")
    up = np.flatnonzero((env[1:] > thr2) & (env[:-1] <= thr2)) / r
    up = up[up > 16 * step]
    ks = np.round((up - 0.01) / step).astype(int)
    odd = [t - k * step for t, k in zip(up, ks) if k % 2]
    even = [t - k * step for t, k in zip(up, ks) if not k % 2]
    d = (np.median(odd) - np.median(even)) * 1000 if odd and even else float("nan")
    check("swing", 10 < d < 35, f"rising gate edges on odd steps land {d:.1f} ms later than on even steps (swing 0.35 of a 125 ms step is {swing * step / 2 * 1000:.1f} ms)")


def dub(a):
    mid = MIDI / "stabs.mid"
    x, r = render(a, "dub-stabs", mid, ["reverb_mix=0"], tail=6.0)
    dry, _ = render(a, "dub-stabs", mid, ["reverb_mix=0", "echo_mix=0"], tail=6.0)
    m, d = mono(x), mono(dry)
    # gaps between stabs: the stabs are 75 ms long, 3 per bar at beats 0, 1.5, 2.5 (120 bpm): look 400..700 ms after each onset
    gaps = []
    for bar in range(4):
        for b in (0, 1.5, 2.5):
            t0 = (bar * 4 + b) * 0.5 + 0.4
            gaps.append((int(t0 * r), int((t0 + 0.2) * r)))
    ge = np.mean([rms_db(m[a_:b_]) for a_, b_ in gaps])
    gd = np.mean([rms_db(d[a_:b_]) for a_, b_ in gaps])
    check("repeats", ge - gd > 10, f"level in the gaps 0.4-0.6 s after each stab {ge:.1f} dB with the echo vs {gd:.1f} dB dry ({ge - gd:+.1f} dB)")
    tail = m[int(8.2 * r):int(10.0 * r)]
    td = d[int(8.2 * r):int(10.0 * r)]
    check("long tail", rms_db(tail) - rms_db(td) > 10, f"2 s after the last stab the echo still rings at {rms_db(tail):.1f} dBFS vs {rms_db(td):.1f} dBFS dry")
    # echo period: autocorrelation of the echo-only part of the gap region at the dotted-eighth (375 ms at 120 bpm)
    seg = np.abs(m[int(8.2 * r):int(11.2 * r)])
    dec = 48   # envelope at r/48 = 1 kHz
    env = np.convolve(seg, np.ones(dec) / dec, "same")[::dec]
    env = env - env.mean()
    spec = np.fft.rfft(env, 2 * len(env))
    ac = np.fft.irfft(spec * np.conj(spec))[:len(env)]
    ac /= ac[0]
    rate = r / dec
    k = int(0.375 * rate)
    near = ac[k - 10:k + 10].max()
    med = np.median(ac[int(0.05 * rate):int(1.0 * rate)])
    lag = (int(0.05 * rate) + int(np.argmax(ac[int(0.05 * rate):int(1.0 * rate)]))) / rate
    check("period", near > med + 0.1, f"envelope autocorrelation {near:.2f} at the dotted-eighth (375 ms) vs median {med:.2f} over 50-1000 ms (strongest lag {lag * 1000:.0f} ms, the half-period of the head spacing)")

    w, _ = render(a, "dub-stabs", write_midi("dub_wheel", lambda t: stab_bar(t, wheel=True)), ["reverb_mix=0"], tail=8.0)
    q, _ = render(a, "dub-stabs", write_midi("dub_nowheel", lambda t: stab_bar(t, wheel=False)), ["reverb_mix=0"], tail=8.0)
    tw, tq = mono(w)[int(5 * r):int(9 * r)], mono(q)[int(5 * r):int(9 * r)]
    check("wheel", rms_db(tw) - rms_db(tq) > 3, f"mod wheel (-> Dream) lifts the echo tail 5-9 s by {rms_db(tw) - rms_db(tq):+.1f} dB ({rms_db(tw):.1f} vs {rms_db(tq):.1f} dBFS)")


def stab_bar(t, wheel):
    if wheel:
        t.cc(0, 1, 127)
    for b in (0, 1.5, 2.5):
        for n in (57, 60, 64, 67):
            t.on(mm.beat(b), n, 100)
            t.off(mm.beat(b) + mm.beat(0.15), n)
    return mm.beat(4)


def basement(a):
    silent = write_midi("silent", lambda t: (t.cc(0, 7, 100), mm.secs(1))[1])
    x, r = render(a, "basement-tape", silent, [], tail=9.0)
    clean, _ = render(a, "basement-tape", silent, ["hiss=0", "hum=0", "crackle=0", "rumble=0"], tail=9.0)
    m, c = mono(x)[2 * r:], mono(clean)[2 * r:]
    check("floor", rms_db(m) - rms_db(c) > 15, f"empty-room level {rms_db(m):.1f} dBFS with the noise group vs {rms_db(c):.1f} dBFS with hiss, hum, crackle, rumble at 0")
    sp = np.abs(np.fft.rfft(m * np.hanning(len(m)))) ** 2
    f = np.fft.rfftfreq(len(m), 1 / r)
    hum = sp[(f > 59) & (f < 61)].sum() / max(sp[(f > 70) & (f < 90)].sum() / 20 * 2, 1e-20)
    check("hum", hum > 10, f"60 Hz line is {10 * np.log10(hum):.1f} dB above the neighbouring floor")
    rum = band_db(m, r, 5, 40) - band_db(c, r, 5, 40)
    check("rumble", rum > 6, f"5-40 Hz energy {rum:+.1f} dB over the control")
    hp = m - np.convolve(m, np.ones(24) / 24, "same")   # high-passed residual for impulsiveness
    kurt = float(np.mean(hp ** 4) / max(np.mean(hp ** 2) ** 2, 1e-30))
    nocrack, _ = render(a, "basement-tape", silent, ["crackle=0"], tail=9.0)
    hp2 = mono(nocrack)[2 * r:]
    hp2 = hp2 - np.convolve(hp2, np.ones(24) / 24, "same")
    kurt2 = float(np.mean(hp2 ** 4) / max(np.mean(hp2 ** 2) ** 2, 1e-30))
    check("crackle", kurt > kurt2 + 1.0, f"kurtosis of the high band {kurt:.1f} with crackle vs {kurt2:.1f} without (clicks are impulsive; Gaussian noise is 3)")


def brass(a):
    soft = write_midi("vel", lambda t: (t.on(0, 60, 40), t.off(mm.secs(2), 60), t.on(mm.secs(3), 60, 120), t.off(mm.secs(5), 60), mm.secs(5))[4])
    x, r = render(a, "bright-brass", soft, DRY)
    m = mono(x)
    ca = np.nanmedian(centroids(x, r, 0.05, 0.5, 1.5))
    cb = np.nanmedian(centroids(x, r, 0.05, 3.5, 4.5))
    check("velocity", cb > ca * 1.2, f"centroid {ca:.0f} Hz at velocity 40 vs {cb:.0f} Hz at velocity 120 (velocity -> filter)")

    def at(t):
        t.on(0, 60, 100)
        t.pressure(mm.secs(2), 127)
        t.off(mm.secs(4), 60)
        return mm.secs(4)

    y, _ = render(a, "bright-brass", write_midi("at", at), DRY)
    c1 = np.nanmedian(centroids(y, r, 0.05, 1.0, 1.9))
    c2 = np.nanmedian(centroids(y, r, 0.05, 2.6, 3.5))
    check("aftertouch", c2 > c1 * 1.15, f"centroid {c1:.0f} Hz before pressure vs {c2:.0f} Hz after full pressure at 2 s (aftertouch -> cutoff)")


def glass(a):
    mid = MIDI / "chord_pad.mid"
    x, r = render(a, "glass-horizon", mid, [], tail=8.0)
    ns, _ = render(a, "glass-horizon", mid, ["reverb_shimmer=0"], tail=8.0)
    t0, t1 = int(4.3 * r), int(7.0 * r)   # the notes end at 4 s: the reverb tail, while it still rings

    ca = np.nanmedian(centroids(x, r, 0.25, 4.3, 7.0))
    cb = np.nanmedian(centroids(ns, r, 0.25, 4.3, 7.0))
    check("octave-up", 1.5 < ca / cb < 3.0, f"reverb tail 4.3-7 s (after the chord ends): centroid {ca:.0f} Hz with shimmer vs {cb:.0f} Hz without, a factor {ca / cb:.2f} (an octave is 2.0)")
    L, R = x[:, 0], x[:, 1]
    xs, _ = render(a, "glass-horizon", mid, ["mod1_amount=0", "lfo1_stereo=0", "width=1"], tail=2.0)
    stereo = np.sqrt(np.mean(x[r:] ** 2))
    monodb = 20 * np.log10(max(np.sqrt(np.mean(x[r:].mean(axis=1) ** 2)), 1e-12) / stereo)
    check("mono-safe", monodb > -3.0, f"mono sum (L+R)/2 is {monodb:+.1f} dB relative to the stereo RMS (must be no lower than -3 dB)")
    cor = float(np.corrcoef(L[int(r):4 * r], R[int(r):4 * r])[0, 1])
    corf = float(np.corrcoef(xs[int(r):4 * r, 0], xs[int(r):4 * r, 1])[0, 1])
    bal = [10 * np.log10((L[i:i + r // 2] ** 2).mean() / max((R[i:i + r // 2] ** 2).mean(), 1e-20)) for i in range(r, 4 * r, r // 2)]
    check("wide", cor < corf - 0.1 or cor < 0.5, f"L/R correlation {cor:.2f} (pan LFOs, stereo offset, the preset's width) vs {corf:.2f} with the pan route, stereo offset and width neutral; L-R balance wanders {min(bal):+.1f}..{max(bal):+.1f} dB over 3 s")


def vhs(a):
    mid = MIDI / "chord_pad.mid"
    x, r = render(a, "wobbly-vhs", mid, DRY + ["echo_mix=0"], tail=1.0)
    off, _ = render(a, "wobbly-vhs", mid, DRY + ["tracking=0", "tracking_drift=0"], tail=1.0)

    def flutter(sig):
        env = np.abs(mono(sig)[int(0.5 * r):int(4 * r)])
        env = np.convolve(env, np.ones(int(0.004 * r)) / int(0.004 * r), "same")[:: int(0.004 * r)]
        sp = np.abs(np.fft.rfft(env - env.mean()))
        f = np.fft.rfftfreq(len(env), 0.004)
        return sp[(f >= 12) & (f <= 30)].sum() / max(sp[(f >= 1) & (f < 10)].sum(), 1e-12)

    fa, fb = flutter(x), flutter(off)
    check("level flutter", fa > 1.2 * fb, f"12-30 Hz level flutter vs 1-10 Hz drift ratio {fa:.2f} with tracking vs {fb:.2f} without")

    # The head-switching buzz sits at -50 + 30 m dBFS, under the music, so isolate it on an empty tape with the noise off.
    silent = write_midi("silent_vhs", lambda t: (t.cc(0, 7, 100), mm.secs(1))[1])
    quiet = ["hiss=0", "hum=0", "chorus_mode=off", "echo_mix=0", "reverb_mix=0"]
    e_on, _ = render(a, "wobbly-vhs", silent, quiet, tail=10.0)
    e_off, _ = render(a, "wobbly-vhs", silent, quiet + ["tracking=0", "tracking_drift=0"], tail=10.0)

    def burst_db(sig):
        m = mono(sig)[int(1 * r):]
        n = int(0.01 * r)
        f = np.fft.rfftfreq(n, 1 / r)
        sel = (f > 2000) & (f < 6000)
        e = np.array([10 * np.log10((np.abs(np.fft.rfft(m[i:i + n] * np.hanning(n))[sel]) ** 2).sum() + 1e-20) for i in range(0, len(m) - n, n)])
        return float(e.max()), float(np.mean(e > -60))

    (pa, fa_), (pb, fb_) = burst_db(e_on), burst_db(e_off)
    check("head-switch bursts", pa > pb + 20, f"on an empty tape the 2-6 kHz band peaks at {pa:.1f} dB (bursting {100 * fa_:.0f}% of 10 ms frames) with tracking vs {pb:.1f} dB without")
    hs, hb = band_db(mono(x)[int(0.5 * r):int(4 * r)], r, 2000, 8000), band_db(mono(off)[int(0.5 * r):int(4 * r)], r, 2000, 8000)
    d = np.abs(mono(x)[: len(mono(off))] - mono(off)[: len(mono(x))])
    check("differs", rms_db(d) > rms_db(mono(off)) - 25, f"the tracking stage changes the signal: difference {rms_db(d):.1f} dBFS vs signal {rms_db(mono(off)):.1f} dBFS; 2-8 kHz {hs - hb:+.1f} dB (head-switch buzz)")


CHECKS = {"frozen-lake": lambda a: chord_pitches(a, "frozen-lake"), "velvet-hour": lambda a: chord_pitches(a, "velvet-hour"),
          "sync-sweep": sync_sweep, "acid-squelch": acid, "string-machine": strings, "iron-bell": bell, "data-bleeps": lambda a: (bleeps(a), bleeps_gate(a)),
          "dub-stabs": dub, "basement-tape": basement, "glass-horizon": lambda a: (glass(a), chord_pitches(a, "glass-horizon")), "wobbly-vhs": vhs, "bright-brass": brass}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--render", default=str(ROOT / "build" / "tapedream-render"))
    ap.add_argument("names", nargs="*")
    a = ap.parse_args()
    for name, fn in CHECKS.items():
        if a.names and name not in a.names:
            continue
        print(name)
        fn(a)
    print("feature checks:", "all ok" if all(RESULTS) else "FAILED")
    return 0 if all(RESULTS) else 1


if __name__ == "__main__":
    sys.exit(main())
