import sys
import unittest
from pathlib import Path

import math
import random

sys.path.insert(0, str(Path(__file__).resolve().parent))
import chord_check as cc  # noqa: E402

RATE = 48000
C3, E3, G3 = 130.81, 164.81, 196.00


def tone(freqs, secs=2.0, harmonics=4):
    n = int(secs * RATE)
    return [sum(math.sin(2 * math.pi * f * h * i / RATE) / h for f in freqs for h in range(1, harmonics + 1)) / len(freqs)
            for i in range(n)]


class ChordPitchTests(unittest.TestCase):
    def test_a_three_note_chord_has_three_pitches_and_one_note_has_one(self):
        self.assertEqual(cc.count_pitches(tone([C3, E3, G3]), RATE, [C3, E3, G3]), 3)
        self.assertEqual(cc.count_pitches(tone([C3]), RATE, [C3, E3, G3]), 1)

    def test_a_voice_stack_on_one_note_is_not_a_chord(self):
        # What a unison preset does: every voice on the last key, so the chord collapses to one pitch.
        self.assertEqual(cc.count_pitches(tone([G3, G3 * 1.004, G3 * 0.996]), RATE, [C3, E3, G3]), 1)

    def test_a_detuned_chord_still_counts(self):
        cents = lambda f, c: f * 2 ** (c / 1200)  # noqa: E731
        x = tone([cents(C3, 30), cents(E3, -40), cents(G3, 25)])
        self.assertEqual(cc.count_pitches(x, RATE, [C3, E3, G3]), 3)

    def test_a_sub_oscillators_third_harmonic_is_not_a_second_key(self):
        # A square sub at 65.4 Hz has its 3rd harmonic at 196 Hz (G3): a major triad would be fooled, which is why
        # the feature check holds a diminished triad. The single-note render then lifts the G3 band, so no gain.
        sub = [sum(math.sin(2 * math.pi * 65.405 * h * i / RATE) / h for h in (1, 3, 5)) for i in range(2 * RATE)]
        ok, detail = cc.verdict(sub, sub, RATE, [C3, E3, G3])
        self.assertFalse(ok, detail)

    def test_noise_alone_has_no_pitch(self):
        rng = random.Random(1)
        n = [rng.gauss(0, 1) for _ in range(2 * RATE)]
        self.assertLessEqual(cc.count_pitches(n, RATE, [C3, E3, G3]), 1)

    def test_verdict_needs_the_chord_to_gain_the_other_two_notes(self):
        chord, single = tone([C3, E3, G3]), tone([C3])
        ok, detail = cc.verdict(chord, single, RATE, [C3, E3, G3])
        self.assertTrue(ok, detail)
        ok, detail = cc.verdict(single, single, RATE, [C3, E3, G3])
        self.assertFalse(ok, detail)
        ok, detail = cc.verdict(tone([G3]), single, RATE, [C3, E3, G3])   # the last key only: a mono voice
        self.assertFalse(ok, detail)


if __name__ == "__main__":
    unittest.main()
