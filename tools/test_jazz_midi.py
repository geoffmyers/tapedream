import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_test_midi as m  # noqa: E402

PC = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}


def pcs(spelling):
    out = set()
    for name in spelling.split():
        out.add((PC[name[0]] + name[1:].count("#") - name[1:].count("b")) % 12)
    return out


# chord -> (root, every pitch class the voicing may use). Written independently of the generator's table.
CHORDS = {
    "Dm9": ("D", "D F A C E"), "G13": ("G", "G B D F A E"), "Cmaj9": ("C", "C E G B D"),
    "Dm7b5": ("D", "D F Ab C G"), "G7b9": ("G", "G B D F Ab"), "Cm9": ("C", "C Eb G Bb D"),
    "Cmaj7": ("C", "C E G B D"), "A7b9": ("A", "A C# E G Bb"), "Em7": ("E", "E G B D"),
    "A7": ("A", "A C# E G B"), "Dm7": ("D", "D F A C E"), "G7": ("G", "G B D F A E"),
    "F7": ("F", "F A C Eb G D"), "Bb7": ("Bb", "Bb D F Ab C G"), "Cm7": ("C", "C Eb G Bb D"),
    "Bdim7": ("B", "B D F Ab"), "Am7": ("A", "A C E G"), "D7": ("D", "D F# A C E B"),
    "Gm7": ("G", "G Bb D F"), "C7": ("C", "C E G Bb D A"), "Bbmaj7": ("Bb", "Bb D F A C"),
    "Ebmaj7": ("Eb", "Eb G Bb D F"), "Am7b5": ("A", "A C Eb G"), "D7b9": ("D", "D F# A C Eb"),
    "Db7#11": ("Db", "Db F Ab Cb G"),
    "Dq1": ("D", "D E F G A B C"), "Dq2": ("D", "D E F G A B C"), "Dq3": ("D", "D E F G A B C"),
    "Ebq1": ("Eb", "Eb F Gb Ab Bb C Db"), "Ebq2": ("Eb", "Eb F Gb Ab Bb C Db"), "Ebq3": ("Eb", "Eb F Gb Ab Bb C Db"),
}

EXPECTED = {  # slug -> chord:beats per chord change, in order
    "ii-v-i-major": "Dm9:4 G13:4 Cmaj9:4 Cmaj9:4",
    "ii-v-i-minor": "Dm7b5:4 G7b9:4 Cm9:4 Cm9:4",
    "turnaround": "Cmaj7:2 A7b9:2 Dm9:2 G13:2 Cmaj7:2 A7b9:2 Dm9:2 G13:2",
    "iii-vi-ii-v-i": "Em7:4 A7:4 Dm7:4 G7:4 Cmaj7:4 Cmaj7:4",
    "blues-in-f": "F7:4 Bb7:4 F7:4 Cm7:2 F7:2 Bb7:4 Bdim7:4 F7:4 Am7:2 D7:2 Gm7:4 C7:4 F7:2 D7:2 Gm7:2 C7:2",
    "fourths-cycle": "Cm7:4 F7:4 Bbmaj7:4 Ebmaj7:4 Am7b5:4 D7b9:4 Gm7:4 Gm7:4",
    "tritone-sub": "Dm9:4 Db7#11:4 Cmaj9:4 Cmaj9:4",
    "quartal-dorian": "Dq1:4 Dq2:4 Dq3:4 Dq1:4 Ebq1:4 Ebq2:4 Ebq3:4 Ebq1:4",
}


def parse(data):
    assert data[:4] == b"MThd"
    ppq = struct.unpack(">H", data[12:14])[0]
    assert data[14:18] == b"MTrk"
    n = struct.unpack(">I", data[18:22])[0]
    body, pos, tick, ev, end = data[22:22 + n], 0, 0, [], 0
    while pos < len(body):
        v = 0
        while True:
            c = body[pos]
            pos += 1
            v = (v << 7) | (c & 0x7F)
            if not c & 0x80:
                break
        tick += v
        st = body[pos]
        if st == 0xFF:
            ln = body[pos + 2]
            if body[pos + 1] == 0x2F:
                end = tick
            pos += 3 + ln
        else:
            ev.append((tick, st & 0xF0, body[pos + 1], body[pos + 2]))
            pos += 3
    return ppq, ev, end


class JazzMidiTests(unittest.TestCase):
    def test_every_progression_is_present_on_disk(self):
        self.assertEqual(sorted(p.stem for p in (ROOT / "test-midi" / "jazz").glob("*.mid")), sorted(EXPECTED))
        self.assertEqual(sorted(m.JAZZ_PROGRESSIONS), sorted(EXPECTED))

    def test_files_match_the_generator(self):
        for slug in EXPECTED:
            self.assertEqual((ROOT / "test-midi" / "jazz" / f"{slug}.mid").read_bytes(), m.jazz(slug), slug)

    def test_chords_whole_bars_and_no_hanging_notes(self):
        for slug, spec in EXPECTED.items():
            ppq, ev, end = parse(m.jazz(slug))
            chords = [(c.split(":")[0], int(c.split(":")[1])) for c in spec.split()]
            total = sum(b for _, b in chords) * ppq
            self.assertEqual(total % (4 * ppq), 0, slug)  # a whole number of 4/4 bars
            self.assertEqual(end, total, slug)
            ons = [e for e in ev if e[1] == 0x90]
            offs = [e for e in ev if e[1] == 0x80]
            self.assertEqual(len(ons), len(offs), slug)
            self.assertEqual(max(e[0] for e in offs), total, slug)  # last chord ends exactly on the bar line
            held = {}
            for tick, kind, note, vel in sorted(ev, key=lambda e: (e[0], e[1] == 0x90)):
                if kind == 0x90:
                    self.assertNotIn(note, held, slug)
                    held[note] = tick
                    self.assertTrue(70 <= vel <= 90, (slug, vel))
                else:
                    self.assertIn(note, held, slug)
                    del held[note]
            self.assertEqual(held, {}, slug)

            start = 0
            for i, (name, beats) in enumerate(chords):
                root, allowed = CHORDS[name]
                span = (start * ppq, (start + beats) * ppq)
                notes = sorted(n for t, k, n, _ in ons if span[0] <= t < span[1])
                self.assertEqual(len(notes), 5, (slug, i, name))  # bass + four upper notes
                bass, upper = notes[0], notes[1:]
                self.assertTrue(36 <= bass <= 48, (slug, name, bass))
                self.assertEqual(bass % 12, next(iter(pcs(root))), (slug, name))
                self.assertTrue(all(50 <= n <= 76 for n in upper), (slug, name, upper))
                self.assertLessEqual({n % 12 for n in upper}, pcs(allowed), (slug, name, upper))
                # legato: this chord's notes end just before the next chord starts (or on the bar line)
                last = i == len(chords) - 1
                ends = {t for t, k, n, _ in offs if n in notes and span[0] < t <= span[1] + 1}
                self.assertEqual(ends, {span[1]} if last else {span[1] - m.LEGATO_GAP}, (slug, i))
                start += beats

    def test_blues_is_twelve_bars_and_vamp_is_eight(self):
        self.assertEqual(sum(b for _, b in m.JAZZ_PROGRESSIONS["blues-in-f"]), 48)
        self.assertEqual(sum(b for _, b in m.JAZZ_PROGRESSIONS["quartal-dorian"]), 32)


if __name__ == "__main__":
    unittest.main()
