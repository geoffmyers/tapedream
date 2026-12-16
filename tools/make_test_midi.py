#!/usr/bin/env python3
"""Writes the Tapedream test phrases to test-midi/*.mid and test-midi/jazz/*.mid as raw SMF bytes (no dependencies).

All files are format 0, 480 ticks per beat. Run: python3 tools/make_test_midi.py [outdir]
"""
import struct
import sys
from pathlib import Path

PPQ = 480


def vlq(n):
    out = [n & 0x7F]
    n >>= 7
    while n:
        out.append((n & 0x7F) | 0x80)
        n >>= 7
    return bytes(reversed(out))


class Track:
    def __init__(self, bpm=120):
        self.events = []  # (tick, order, bytes)
        self.tempo(0, bpm)

    def _add(self, tick, data):
        self.events.append((int(tick), len(self.events), bytes(data)))

    def tempo(self, tick, bpm):
        us = round(60_000_000 / bpm)
        self._add(tick, [0xFF, 0x51, 3, us >> 16, (us >> 8) & 255, us & 255])

    def on(self, tick, note, vel, ch=0):
        self._add(tick, [0x90 | ch, note, vel])

    def off(self, tick, note, ch=0):
        self._add(tick, [0x80 | ch, note, 0])

    def cc(self, tick, num, val, ch=0):
        self._add(tick, [0xB0 | ch, num, val])

    def pressure(self, tick, val, ch=0):
        self._add(tick, [0xD0 | ch, val])  # channel pressure (aftertouch)

    def bytes(self, end_tick=None):
        ev = sorted(self.events, key=lambda e: (e[0], e[1]))
        body = bytearray()
        last = 0
        for tick, _, data in ev:
            body += vlq(tick - last) + data
            last = tick
        end = max(last, end_tick or 0)
        body += vlq(end - last) + bytes([0xFF, 0x2F, 0])
        header = b"MThd" + struct.pack(">IHHH", 6, 0, 1, PPQ)
        return header + b"MTrk" + struct.pack(">I", len(body)) + bytes(body)


def secs(s, bpm=120):
    return round(s * bpm / 60 * PPQ)


def beat(b):
    return round(b * PPQ)


CMAJ9 = [48, 52, 55, 59, 62]  # C3 E3 G3 B3 D4


def chord_pad():
    t = Track()
    for n in CMAJ9:
        t.on(0, n, 90)
        t.off(secs(4), n)
    return t.bytes(secs(4))


def melody():
    # 8 bars of 4/4 at 200 BPM = 9.6 s. Each tuple: (beat, length in beats, note); lengths past the next
    # onset make legato overlaps. Phrase in A minor, repeated with a variation.
    bpm = 200
    t = Track(bpm)
    bar = [(0, 1.1, 69), (1, 0.5, 72), (1.5, 0.5, 71), (2, 1.2, 69), (3, 0.9, 67)]
    alt = [(0, 1.1, 72), (1, 0.5, 74), (1.5, 0.5, 72), (2, 1.2, 71), (3, 0.9, 69)]
    for i in range(8):
        for b, ln, note in (bar if i % 2 == 0 else alt):
            t.on(beat(i * 4 + b), note + (12 if i == 6 else 0), 80 + (i % 3) * 8)
            t.off(beat(i * 4 + b + ln), note + (12 if i == 6 else 0))
    return t.bytes(beat(32))


def stabs():
    t = Track(120)
    chords = [[57, 60, 64, 67], [53, 57, 60, 64], [55, 59, 62, 65], [52, 55, 59, 62]]
    for bar in range(4):
        for b in (0, 1.5, 2.5):  # staccato syncopated stabs
            start = beat(bar * 4 + b)
            for n in chords[bar]:
                t.on(start, n, 100)
                t.off(start + beat(0.15), n)
    return t.bytes(beat(16))


def bass():
    t = Track(120)
    line = [36, 36, 43, 36, 38, 38, 45, 41]  # eighth-note groove, one note per half beat
    for bar in range(4):
        for i, n in enumerate(line):
            start = beat(bar * 4 + i * 0.5)
            t.on(start, n + (0 if bar < 2 else 5), 100 if i % 2 == 0 else 80)
            t.off(start + beat(0.4), n + (0 if bar < 2 else 5))
    return t.bytes(beat(16))


def sweep_age():
    t = Track(120)
    chord = [48, 52, 55, 59, 62]
    for n in chord:
        t.on(0, n, 90)
        t.off(secs(20), n)
    steps = 200  # every 100 ms
    for i in range(steps):
        t.cc(secs(i * 0.1), 83, round(i * 127 / (steps - 1)))
    return t.bytes(secs(20))


def messy():
    """Sequence (channels 1 and 2 mixed): stray note-off; same key twice; velocity-0 note-on as note-off;
    sustain pedal with 20 notes; a chord interrupted by CC123; then 2 s of nothing."""
    t = Track(120)
    now = 0
    t.off(now, 40, 0)                            # note-off for a key never pressed
    now += beat(0.5)
    t.on(now, 60, 100, 0)                        # key pressed twice without a release
    now += beat(0.5)
    t.on(now, 60, 90, 0)
    now += beat(1)
    t.off(now, 60, 0)
    now += beat(0.5)
    t.on(now, 62, 100, 1)                        # note-on velocity 0 used as note-off
    now += beat(1)
    t.on(now, 62, 0, 1)
    now += beat(1)
    t.cc(now, 64, 127, 0)                        # sustain down
    t.cc(now, 64, 127, 1)
    now += beat(0.25)
    for i in range(20):
        ch = i % 2
        note = 50 + i
        t.on(now, note, 80, ch)
        t.off(now + beat(0.2), note, ch)         # released while the pedal holds them
        now += beat(0.25)
    now += beat(1)
    t.cc(now, 64, 0, 0)                          # pedal up
    t.cc(now, 64, 0, 1)
    now += beat(1)
    for k, n in enumerate([48, 52, 55, 59]):     # a chord, CC123 in the middle of it
        t.on(now, n, 95, k % 2)
    now += beat(1)
    t.cc(now, 123, 0, 0)
    t.cc(now, 123, 0, 1)
    now += beat(0.5)
    t.on(now, 64, 95, 0)                         # the rest of the chord arrives after the all-notes-off
    t.on(now, 67, 95, 1)
    now += beat(1)
    t.off(now, 64, 0)
    t.off(now, 67, 1)
    now += secs(2)                               # nothing for 2 s (CC1 = 0 only carries the time)
    t.cc(now, 1, 0, 0)
    return t.bytes(now)


def tape_stop():
    t = Track(120)
    for n in CMAJ9:
        t.on(0, n, 90)
        t.off(secs(6), n)
    t.cc(secs(2), 80, 127)
    t.cc(secs(4), 80, 0)
    return t.bytes(secs(6))


def freeze():
    """A short chord, then CC81 (reverb freeze) held for 4 s: the frozen tail is rendered, then released."""
    t = Track(120)
    for n in CMAJ9:
        t.on(0, n, 90)
        t.off(secs(1), n)
    t.cc(secs(1.2), 81, 127)
    t.cc(secs(5.2), 81, 0)
    return t.bytes(secs(8))


PHRASES = {
    "chord_pad": chord_pad, "melody": melody, "stabs": stabs, "bass": bass,
    "sweep_age": sweep_age, "messy": messy, "tape_stop": tape_stop, "freeze": freeze,
}


# ---------------------------------------------------------------------------------------------------------
# Jazz chord progressions (test-midi/jazz/*.mid, outside the parity glob). 84 BPM, 4/4, whole bars.
#
# Spelling of every chord (tones, then tensions the voicing may use). Pitch classes the voicings are checked
# against in tools/test_jazz_midi.py, which keeps its own copy of this table:
#   Dm9 D F A C E         G13 G B D F A E        Cmaj9 C E G B D       Dm7b5 D F Ab C (G)
#   G7b9 G B D F Ab       Cm9 C Eb G Bb D        Cmaj7 C E G B (D)     A7b9 A C# E G Bb
#   Em7 E G B D           A7 A C# E G (B)        Dm7 D F A C (E)       G7 G B D F (A, E)
#   F7 F A C Eb (G, D)    Bb7 Bb D F Ab (C, G)   Cm7 C Eb G Bb (D)     Bdim7 B D F Ab
#   Am7 A C E G          D7 D F# A C (E, B)      Gm7 G Bb D F         C7 C E G Bb (D, A)
#   Bbmaj7 Bb D F A (C)   Ebmaj7 Eb G Bb D (F)   Am7b5 A C Eb G       D7b9 D F# A C Eb
#   Db7#11 Db F Ab Cb G   quartal D Dorian: D E F G A B C   quartal Eb Dorian: Eb F Gb Ab Bb C Db
# Each chord is a bass note (MIDI 36-48) plus four upper notes (52-76 except the rootless low ones), rootless
# or drop-2 style, moved the shortest way from chord to chord.
BPM_JAZZ = 84

# chord name -> (bass, [four upper notes])
JAZZ_VOICINGS = {
    "Dm9": (38, [53, 57, 60, 64]), "G13": (43, [53, 57, 59, 64]), "Cmaj9": (36, [52, 55, 59, 62]),
    "Dm7b5": (38, [53, 56, 60, 62]), "G7b9": (43, [53, 56, 59, 62]), "Cm9": (36, [51, 55, 58, 62]),
    "Cmaj7": (36, [52, 55, 59, 62]), "A7b9": (45, [55, 58, 61, 64]),
    "Em7": (40, [55, 59, 62, 64]), "A7": (45, [55, 59, 61, 64]), "Dm7": (38, [53, 57, 60, 64]),
    "G7": (43, [53, 59, 62, 64]),
    "F7": (41, [51, 57, 60, 62]), "Bb7": (46, [50, 56, 60, 65]), "Cm7": (36, [51, 55, 58, 62]),
    "Bdim7": (47, [50, 53, 56, 59]), "Am7": (45, [52, 55, 60, 64]), "D7": (38, [54, 57, 60, 64]),
    "Gm7": (43, [53, 58, 62, 65]), "C7": (36, [52, 58, 62, 67]),
    "Bbmaj7": (46, [53, 57, 60, 62]), "Ebmaj7": (39, [55, 58, 62, 65]), "Am7b5": (45, [55, 57, 60, 63]),
    "D7b9": (38, [54, 57, 60, 63]), "Db7#11": (37, [53, 56, 59, 67]),
    "Dq1": (38, [52, 57, 62, 67]), "Dq2": (38, [50, 55, 60, 65]), "Dq3": (38, [57, 62, 67, 72]),
    "Ebq1": (39, [53, 58, 63, 68]), "Ebq2": (39, [51, 56, 61, 66]), "Ebq3": (39, [58, 63, 68, 73]),
}

# slug -> list of (chord name, beats); every progression adds up to a whole number of 4/4 bars
JAZZ_PROGRESSIONS = {
    "ii-v-i-major": [("Dm9", 4), ("G13", 4), ("Cmaj9", 4), ("Cmaj9", 4)],
    "ii-v-i-minor": [("Dm7b5", 4), ("G7b9", 4), ("Cm9", 4), ("Cm9", 4)],
    "turnaround": [("Cmaj7", 2), ("A7b9", 2), ("Dm9", 2), ("G13", 2)] * 2,
    "iii-vi-ii-v-i": [("Em7", 4), ("A7", 4), ("Dm7", 4), ("G7", 4), ("Cmaj7", 4), ("Cmaj7", 4)],
    "blues-in-f": [("F7", 4), ("Bb7", 4), ("F7", 4), ("Cm7", 2), ("F7", 2), ("Bb7", 4), ("Bdim7", 4), ("F7", 4),
                   ("Am7", 2), ("D7", 2), ("Gm7", 4), ("C7", 4), ("F7", 2), ("D7", 2), ("Gm7", 2), ("C7", 2)],
    "fourths-cycle": [("Cm7", 4), ("F7", 4), ("Bbmaj7", 4), ("Ebmaj7", 4), ("Am7b5", 4), ("D7b9", 4),
                      ("Gm7", 4), ("Gm7", 4)],
    "tritone-sub": [("Dm9", 4), ("Db7#11", 4), ("Cmaj9", 4), ("Cmaj9", 4)],
    "quartal-dorian": [(c, 4) for c in ("Dq1", "Dq2", "Dq3", "Dq1", "Ebq1", "Ebq2", "Ebq3", "Ebq1")],
}

JAZZ_TITLES = {
    "ii-v-i-major": "ii-V-I major", "ii-v-i-minor": "ii-V-i minor", "turnaround": "I-vi-ii-V turnaround",
    "iii-vi-ii-v-i": "iii-VI-ii-V-I", "blues-in-f": "Jazz blues in F", "fourths-cycle": "Fourths cycle",
    "tritone-sub": "Tritone substitution", "quartal-dorian": "Quartal Dorian vamp",
}

LEGATO_GAP = 6  # ticks between a chord's release and the next chord (the last chord ends on the bar line)


def jazz(slug):
    t = Track(BPM_JAZZ)
    now = 0
    chords = JAZZ_PROGRESSIONS[slug]
    for i, (name, beats) in enumerate(chords):
        bass, upper = JAZZ_VOICINGS[name]
        end = now + beat(beats)
        off = end if i == len(chords) - 1 else end - LEGATO_GAP
        for k, note in enumerate([bass] + upper):
            vel = 70 + (i * 5 + k * 3) % 21  # fixed pattern, 70..90
            t.on(now + k * 2, note, vel)  # a 2-tick roll keeps the chord from striking in one sample
            t.off(off, note)
        now = end
    return t.bytes(now)


def main():
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / "test-midi"
    out.mkdir(parents=True, exist_ok=True)
    for name, fn in PHRASES.items():
        (out / f"{name}.mid").write_bytes(fn())
        print(f"wrote {out / (name + '.mid')}")
    (out / "jazz").mkdir(exist_ok=True)
    for slug in JAZZ_PROGRESSIONS:
        (out / "jazz" / f"{slug}.mid").write_bytes(jazz(slug))
        print(f"wrote {out / 'jazz' / (slug + '.mid')}")


if __name__ == "__main__":
    main()
