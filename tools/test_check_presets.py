import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_presets as c  # noqa: E402

PARAMS = c.load_params()


def good(**over):
    p = {"format": "tapedream-preset", "version": 1, "name": "Slow Tide", "author": "Tapedream", "tags": ["pad"],
         "notes": "A slow pad.", "params": {"age": 0.5, "osc2_wave": "saw", "pulse_on": True}}
    p.update(over)
    return p


class CheckPresetTests(unittest.TestCase):
    def errs(self, preset, factory=True):
        return c.check_preset(preset, PARAMS, factory=factory)

    def test_good_preset_has_no_errors(self):
        self.assertEqual(self.errs(good()), [])

    def test_missing_name_or_tags(self):
        self.assertTrue(self.errs(good(name="")))
        p = good()
        del p["tags"]
        self.assertTrue(self.errs(p))
        self.assertTrue(self.errs(good(tags=[])))  # factory presets need at least one tag
        self.assertEqual(self.errs(good(tags=[]), factory=False), [])  # Init has none

    def test_unknown_id(self):
        e = self.errs(good(params={"age": 0.5, "no_such_param": 1}))
        self.assertTrue(any("no_such_param" in x for x in e))

    def test_out_of_range_and_bad_enum(self):
        self.assertTrue(any("age" in x for x in self.errs(good(params={"age": 1.5}))))
        self.assertTrue(any("cutoff" in x for x in self.errs(good(params={"cutoff": 5}))))
        self.assertTrue(any("osc2_wave" in x for x in self.errs(good(params={"osc2_wave": "mellow"}))))
        self.assertTrue(any("osc1_octave" in x for x in self.errs(good(params={"osc1_octave": 0.5}))))  # int param

    def test_enum_index_and_bool_accepted(self):
        self.assertEqual(self.errs(good(params={"osc2_wave": 2, "osc2_sync": 1})), [])
        self.assertTrue(self.errs(good(params={"osc2_wave": 9})))

    def test_deny_list_in_name_tags_notes(self):
        for field, val in [("name", "Juno Pad"), ("tags", ["pad", "Roland"]), ("notes", "like a space echo")]:
            self.assertTrue(any("trademark" in x for x in self.errs(good(**{field: val}))), field)
        self.assertEqual(self.errs(good(name="Junction")), [])  # not inside a longer word
        for val in ["Juno106 Pad", "SpaceEcho", "Space-Echo Tape", "DX7 Bell", "Roland JX", "Junos"]:
            self.assertTrue(any("trademark" in x for x in self.errs(good(name=val))), val)

    def test_factory_owner_constraints(self):
        self.assertTrue(self.errs(good(params={"tape_sag": 0.2})))
        self.assertTrue(self.errs(good(params={"tape_dropouts": 0.1})))
        self.assertTrue(self.errs(good(params={"tape_stop": True})))
        self.assertTrue(self.errs(good(params={"tracking": 0.3})))
        self.assertTrue(any("tapestop" in x for x in self.errs(good(params={"tape_stop_time": 1.2}))))
        self.assertTrue(any("tracking" in x for x in self.errs(good(params={"tracking_drift": 0.2}))))
        self.assertEqual(self.errs(good(params={"tape_stop_time": 1.2}), factory=False), [])
        self.assertEqual(self.errs(good(params={"tape_sag": 0, "tape_dropouts": 0})), [])
        self.assertEqual(self.errs(good(params={"tape_sag": 0.2}), factory=False), [])

    def test_factory_rejects_momentary_params(self):
        momentary = [pid for pid, p in PARAMS.items() if p.get("momentary")]
        self.assertIn("reverb_freeze", momentary)
        for pid in momentary:
            e = self.errs(good(params={pid: 0}))
            self.assertTrue(any(pid in x and "momentary" in x for x in e), pid)
            self.assertEqual(self.errs(good(params={pid: 0}), factory=False), [])  # Init lists them

    def test_factory_needs_notes(self):
        p = good()
        del p["notes"]
        self.assertTrue(self.errs(p))

    def test_files(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td) / "factory" / "pads"
            d.mkdir(parents=True)
            (d / "a.json").write_text('{"name": "x"')
            self.assertTrue(c.check_tree(Path(td), PARAMS))  # unparseable file is reported
            (d / "a.json").write_text('{"format":"tapedream-preset","version":1,"name":"A","tags":["pad"],"notes":"n","params":{}}')
            self.assertEqual(c.check_tree(Path(td), PARAMS), [])

    def test_repo_presets_are_clean(self):
        self.assertEqual(c.check_tree(c.PRESETS_DIR, PARAMS), [])


if __name__ == "__main__":
    unittest.main()
