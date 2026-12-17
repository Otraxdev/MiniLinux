"""Plays every package in packages/ with scripted input (CPython; the board runs MicroPython).
Run: python -m unittest scripts/test_packages.py -v"""
import os
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PKGS = os.path.join(ROOT, "packages")


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def run(pkg, args=(), stdin="", source_patch=None):
    path = os.path.join(PKGS, pkg, "main.py")
    if source_patch:
        src = read(path)
        for a, b in source_patch.items():
            src = src.replace(a, b)
        fd, path = tempfile.mkstemp(suffix=".py")
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            f.write(src)
    r = subprocess.run([sys.executable, "-I", path, *args], input=stdin, capture_output=True, text=True,
                       timeout=30, encoding="utf-8")
    return r.returncode, r.stdout + r.stderr


class Packages(unittest.TestCase):
    def assertRuns(self, code, out):
        self.assertNotIn("Traceback", out)
        self.assertEqual(code, 0, out[-500:])

    def test_hangman_ends(self):
        code, out = run("hangman", stdin="\n".join("etaoinshrdlcumwfgypbvkjxqz") + "\n")
        self.assertRuns(code, out)
        self.assertRegex(out, r"You (win|lose)")

    def test_guess_finds_number(self):
        code, out = run("guess", stdin="\n".join(str(i) for i in range(1, 101)) + "\n")
        self.assertRuns(code, out)
        self.assertRegex(out, r"Got it in \d+ tries")

    def test_guess_rejects_junk(self):
        code, out = run("guess", stdin="abc\n" + "\n".join(str(i) for i in range(1, 101)) + "\n")
        self.assertRuns(code, out)
        self.assertIn("a number from 1 to 100", out)

    def test_tictactoe_ends(self):
        code, out = run("tictactoe", stdin="\n".join("123456789" * 2) + "\n")
        self.assertRuns(code, out)
        self.assertRegex(out, r"(You win|I win|Draw)")

    def test_minesweeper_ends(self):
        moves = "\n".join("r %d %d" % (r, c) for r in range(1, 9) for c in range(1, 9))
        code, out = run("minesweeper", stdin=moves + "\n")
        self.assertRuns(code, out)
        self.assertRegex(out, r"(BOOM|You cleared the field)")

    def test_2048_quits(self):
        code, out = run("2048", stdin="w\na\ns\nd\n" * 50 + "q\n")
        self.assertRuns(code, out)
        self.assertRegex(out, r"Score: \d+")

    def test_calc_expressions(self):
        for expr, want in (("2+3*4", "14"), ("(1+2)^3", "27"), ("10/4", "2.5"), ("-3+5", "2"), ("7%3", "1")):
            code, out = run("calc", [expr])
            self.assertRuns(code, out)
            self.assertEqual(out.strip(), want, expr)

    def test_calc_refuses_code(self):
        code, out = run("calc", ["__import__('os').system('x')"])
        self.assertNotEqual(code, 0)
        self.assertIn("calc:", out)
        self.assertNotIn("Traceback", out)

    def test_calc_division_by_zero(self):
        code, out = run("calc", ["1/0"])
        self.assertNotEqual(code, 0)
        self.assertIn("division by zero", out)

    def test_todo_add_done_list(self):
        store = os.path.join(tempfile.mkdtemp(), "todo").replace("\\", "/")
        patch = {"/root/.todo": store}
        self.assertRuns(*run("todo", ["add", "buy", "milk"], source_patch=patch))
        self.assertRuns(*run("todo", ["add", "flash board"], source_patch=patch))
        self.assertRuns(*run("todo", ["done", "1"], source_patch=patch))
        code, out = run("todo", [], source_patch=patch)
        self.assertRuns(code, out)
        self.assertNotIn("buy milk", out)
        self.assertIn("1. flash board", out)

    def test_dice(self):
        code, out = run("dice", ["3d6"])
        self.assertRuns(code, out)
        m = re.search(r"= (\d+)", out)
        self.assertTrue(m and 3 <= int(m.group(1)) <= 18, out)
        code, out = run("dice", ["coin"])
        self.assertRuns(code, out)
        self.assertRegex(out, r"(heads|tails)")

    def test_stopwatch_laps(self):
        code, out = run("stopwatch", stdin="\n\nq\n")
        self.assertRuns(code, out)
        self.assertIn("Lap 2", out)
        self.assertIn("Total", out)

    def test_quote(self):
        code, out = run("quote")
        self.assertRuns(code, out)
        self.assertTrue(len(out.strip()) > 10)

    def test_board_friendly_sources(self):
        files = [(pkg, f) for pkg in os.listdir(PKGS) for f in os.listdir(os.path.join(PKGS, pkg)) if f.endswith(".py")]
        self.assertGreater(len(files), 10)
        for pkg, fname in files:
            pkg = pkg + "/" + fname
            src = read(os.path.join(PKGS, pkg))
            self.assertLess(len(src.encode()), 8192, pkg)
            self.assertNotIn("eval(", src, pkg)
            self.assertNotIn("exec(", src, pkg)
            self.assertTrue(all(len(l) < 200 for l in src.split("\n")), pkg)
            self.assertNotIn("'", src, pkg + ": use double quotes (serial upload helper)")


if __name__ == "__main__":
    unittest.main()
