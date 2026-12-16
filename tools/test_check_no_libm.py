import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_no_libm as c  # noqa: E402


class LibmLintTests(unittest.TestCase):
    def flagged(self, src):
        return [m for _, m in c.scan_text(src)]

    def test_flags_banned_calls(self):
        for src in ["float a = std::sin(x);", "y = expf(x);", "z = pow (a, b);", "t = ::tanh(x);",
                    "q = std::log10f(v);", "r = atan2(y, x);", "s = std::exp2(1.f);"]:
            self.assertTrue(self.flagged(src), src)

    def test_flags_the_wider_family(self):
        for src in ["a = std::asin(x);", "b = acosf(x);", "c = std::atanh(x);", "d = expm1(x);", "e = std::cbrt(x);",
                    "f = std::hypot(a, b);", "g = log1pf(x);", "h = std::erf(x);", "i = asinh(x);", "j = tgamma(x);"]:
            self.assertTrue(self.flagged(src), src)

    def test_scans_every_c_plus_plus_suffix(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            for name in ("a.hpp", "b.cc", "c.cxx", "d.hh", "e.h", "f.cpp"):
                (Path(d) / name).write_text("float x = std::sin(1.f);\n")
            (Path(d) / "notes.txt").write_text("std::sin(1)")
            self.assertEqual(len(c.scan_tree(d)), 6)

    def test_allows_exact_functions(self):
        for src in ["std::frexp(x, &e);", "std::ldexp(m, e);", "std::floor(x);", "std::sqrt(x);",
                    "std::fabs(x);", "fmin(a, b);", "fastExp2(x);", "fastSin2Pi(p);", "my_exp(x);"]:
            self.assertFalse(self.flagged(src), src)

    def test_ignores_comments_and_strings(self):
        self.assertFalse(self.flagged("// std::sin(x) is banned\nint a;"))
        self.assertFalse(self.flagged("/* tanh(x)\n exp(y) */ int a;"))
        self.assertFalse(self.flagged('const char* s = "pow(a)";'))

    def test_line_numbers_survive_comments(self):
        self.assertEqual(c.scan_text("/* a\nb */\nx = cos(1);")[0][0], 3)

    def test_core_tree_is_clean(self):
        core = Path(__file__).resolve().parent.parent / "core"
        self.assertEqual(c.scan_tree(core), [])


if __name__ == "__main__":
    unittest.main()
