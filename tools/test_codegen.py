import json
import math
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import codegen  # noqa: E402

# Expected number of parameters per group (lfoN and modN rows expanded per N).
BASE_GROUPS = {
    "macro": 3, "osc1": 5, "osc2": 9, "voice": 9, "filter": 7, "fenv": 4, "aenv": 5,
    "pulse": 7, "chorus": 3, "echo": 9, "reverb": 9, "tape": 12, "tracking": 2,
    "tapestop": 3, "playback": 7, "output": 2,
}
LFO_ROWS = 6      # shape, rate, sync, delay, mode, stereo
MOD_ROWS = 3      # src, dst, amount


def expected_count():
    return sum(BASE_GROUPS.values()) + 2 * LFO_ROWS + 6 * MOD_ROWS


class CodegenTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.entries = codegen.load()
        cls.by_id = {e["id"]: e for e in cls.entries}

    def test_every_row_of_the_plan_table_present(self):
        ids = [e["id"] for e in self.entries]
        self.assertEqual(ids[:4], ["age", "dream", "variation", "osc1_octave"])
        for must in ("tracking", "tape_stop", "mod6_amount", "lfo2_stereo"):
            self.assertIn(must, ids)
        self.assertEqual(len(ids), len(set(ids)))
        self.assertEqual(len(ids), expected_count())

    def test_per_group_counts(self):
        expected = dict(BASE_GROUPS)
        expected.update({"lfo1": LFO_ROWS, "lfo2": LFO_ROWS, "mod": 6 * MOD_ROWS})
        counts = {}
        for e in self.entries:
            counts[e["group"]] = counts.get(e["group"], 0) + 1
        self.assertEqual(counts, expected)
        self.assertEqual([g["id"] for g in codegen.load_groups()], list(dict.fromkeys(e["group"] for e in self.entries)))

    def test_display_names(self):
        seen = set()
        for e in self.entries:
            key = (e["group"], e["name"])
            self.assertNotIn(key, seen, e["id"])
            seen.add(key)
            self.assertLessEqual(len(e["name"]), 16, e["id"])
            self.assertEqual(e["name"], e["name"].strip(), e["id"])
            self.assertTrue(e["name"][0].isupper(), e["id"])
        self.assertEqual(self.by_id["hpf"]["name"], "High-Pass")
        self.assertEqual(self.by_id["lfo1_rate"]["name"], "Rate")
        self.assertEqual({g["id"]: g["title"] for g in codegen.load_groups()}["lfo1"], "LFO 1")

    def test_clamp_plain_nan_returns_default(self):
        for e in self.entries:
            self.assertEqual(codegen.clamp_plain(e, float("nan")), e["def"], e["id"])

    def test_lfo_and_mod_expansion_order(self):
        ids = [e["id"] for e in self.entries]
        self.assertEqual(ids.index("lfo1_shape") + 6, ids.index("lfo2_shape"))
        self.assertEqual(ids[ids.index("mod1_src"):ids.index("mod1_src") + 4],
                         ["mod1_src", "mod1_dst", "mod1_amount", "mod2_src"])
        self.assertEqual(self.by_id["lfo1_rate"]["def"], 0.5)
        self.assertEqual(self.by_id["lfo2_rate"]["def"], 0.12)

    def test_lock_is_append_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = codegen.YAML.read_text().splitlines()
            idx = [i for i, line in enumerate(src) if '"id": "osc1_saw"' in line or '"id": "osc1_pulse"' in line]
            self.assertEqual(len(idx), 2)
            src[idx[0]], src[idx[1]] = src[idx[1]], src[idx[0]]
            bad = Path(tmp) / "params.yaml"
            bad.write_text("\n".join(src) + "\n")
            with self.assertRaises(codegen.LockViolation):
                codegen.check(yaml_path=bad)

    def test_removed_entry_violates_lock(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = [l for l in codegen.YAML.read_text().splitlines() if '"id": "width"' not in l]
            bad = Path(tmp) / "params.yaml"
            bad.write_text("\n".join(src) + "\n")
            with self.assertRaises(codegen.LockViolation):
                codegen.check(yaml_path=bad)

    def test_generated_files_are_current(self):
        self.assertEqual(codegen.check(), [])

    def test_exp_curve_roundtrip(self):
        e = self.by_id["cutoff"]
        self.assertAlmostEqual(codegen.from_normalised(e, 0.5), math.sqrt(20 * 20000), delta=1e-3)
        for i in range(11):
            x = i / 10
            self.assertAlmostEqual(codegen.to_normalised(e, codegen.from_normalised(e, x)), x, places=9)

    def test_defaults_within_range(self):
        for e in self.entries:
            self.assertLessEqual(e["min"], e["def"], e["id"])
            self.assertLessEqual(e["def"], e["max"], e["id"])
            if e["curve"] == "exp":
                self.assertGreater(e["min"], 0, e["id"])

    def test_enum_default_is_a_label(self):
        for e in self.entries:
            if e["type"] == "enum":
                self.assertEqual(e["def"], int(e["def"]), e["id"])
                self.assertLess(int(e["def"]), len(e["values"]), e["id"])
        self.assertEqual(self.by_id["pulse_rate"]["values"][int(self.by_id["pulse_rate"]["def"])], "1/8")
        self.assertEqual(self.by_id["hum_freq"]["values"][int(self.by_id["hum_freq"]["def"])], "60")

    def test_flags_from_the_table(self):
        aged = {e["id"] for e in self.entries if e["age"]}
        self.assertIn("tape_generations", aged)
        self.assertIn("tracking_drift", aged)
        self.assertNotIn("tape_dropout_depth", aged)
        self.assertEqual(self.by_id["reverb_decay"]["dream"], "decay")
        self.assertEqual(self.by_id["echo_feedback"]["dream"], "feedback")
        self.assertTrue(self.by_id["tape_stop"]["momentary"])
        self.assertTrue(self.by_id["reverb_freeze"]["momentary"])

    def test_init_preset_has_every_default(self):
        doc = json.loads(codegen.INIT.read_text())
        self.assertEqual(doc["format"], "tapedream-preset")
        self.assertEqual(list(doc["params"]), [e["id"] for e in self.entries])
        self.assertEqual(doc["params"]["cutoff"], 2500)

    @unittest.skipUnless(shutil.which("node"), "node not installed")
    def test_js_formulas_match_python(self):
        script = (
            "import {PARAMS, toNormalised, fromNormalised, clampPlain} from './params.mjs';"
            "const out = PARAMS.map(p => [fromNormalised(p.index, 0.37), toNormalised(p.index, p.def), clampPlain(p.index, NaN)]);"
            "console.log(JSON.stringify(out));"
        )
        with tempfile.TemporaryDirectory() as tmp:
            shutil.copy(codegen.JS, Path(tmp) / "params.mjs")  # .mjs: no package.json type needed
            mjs = Path(tmp) / "t.mjs"
            mjs.write_text(script)
            r = subprocess.run(["node", str(mjs)], capture_output=True, text=True, check=True)
        for e, (frm, to, nan) in zip(self.entries, json.loads(r.stdout)):
            self.assertEqual(nan, e["def"], e["id"])
            self.assertAlmostEqual(frm, codegen.from_normalised(e, 0.37), places=9, msg=e["id"])
            self.assertAlmostEqual(to, codegen.to_normalised(e, e["def"]), places=9, msg=e["id"])


if __name__ == "__main__":
    unittest.main()
