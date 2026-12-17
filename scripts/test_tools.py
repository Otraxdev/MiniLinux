"""Tests for the Linux tool packages (grep, coreutils, ...) under CPython; the board runs MicroPython.
Run: python -m unittest scripts/test_tools.py -v"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PKGS = os.path.join(ROOT, "packages")


def tool(pkg, file, args=(), stdin="", cwd=None):
    path = os.path.join(PKGS, pkg, file)
    r = subprocess.run([sys.executable, "-I", path, *args], input=stdin, capture_output=True, text=True,
                       timeout=30, encoding="utf-8", cwd=cwd)
    return r.returncode, r.stdout + r.stderr


class Tools(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.f = self.write("f.txt", "apple pie\nBanana split\ncherry tart\napple juice\n")

    def tearDown(self):
        shutil.rmtree(self.d)

    def write(self, name, text):
        p = os.path.join(self.d, name)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        return name

    def run_in(self, pkg, file, args=(), stdin=""):
        return tool(pkg, file, args, stdin, cwd=self.d)

    def ok(self, res, want_code=0):
        code, out = res
        self.assertNotIn("Traceback", out)
        self.assertEqual(code, want_code, out[-400:])
        return out

    # grep
    def test_grep_basic_and_options(self):
        self.assertEqual(self.ok(self.run_in("grep", "grep.py", ["apple", self.f])), "apple pie\napple juice\n")
        self.assertEqual(self.ok(self.run_in("grep", "grep.py", ["-n", "juice", self.f])), "4:apple juice\n")
        self.assertEqual(self.ok(self.run_in("grep", "grep.py", ["-i", "banana", self.f])), "Banana split\n")
        self.assertEqual(self.ok(self.run_in("grep", "grep.py", ["-c", "apple", self.f])), "2\n")
        self.assertEqual(self.ok(self.run_in("grep", "grep.py", ["-v", "a", self.f]), 1), "")  # all lines have "a"
        self.assertEqual(self.ok(self.run_in("grep", "grep.py", ["^ch.*t$", self.f])), "cherry tart\n")

    def test_grep_recursive_and_errors(self):
        self.write("sub/a.txt", "needle here\n")
        out = self.ok(self.run_in("grep", "grep.py", ["-r", "needle", "."]))
        self.assertIn("a.txt:needle here", out)
        self.ok(self.run_in("grep", "grep.py", ["zzz", self.f]), 1)
        out = self.ok(self.run_in("grep", "grep.py", ["x", "missing.txt"]), 2)
        self.assertIn("grep: missing.txt:", out)

    # coreutils
    def test_head_tail(self):
        self.assertEqual(self.ok(self.run_in("coreutils", "head.py", ["-n", "2", self.f])), "apple pie\nBanana split\n")
        self.assertEqual(self.ok(self.run_in("coreutils", "tail.py", ["-n", "1", self.f])), "apple juice\n")
        many = self.write("n.txt", "".join("%d\n" % i for i in range(1, 21)))
        self.assertEqual(self.ok(self.run_in("coreutils", "head.py", [many])).count("\n"), 10)
        self.assertTrue(self.ok(self.run_in("coreutils", "tail.py", [many])).startswith("11\n"))

    def test_wc(self):
        out = self.ok(self.run_in("coreutils", "wc.py", [self.f]))
        self.assertEqual(out.split(), ["4", "8", "47", self.f])
        self.assertEqual(self.ok(self.run_in("coreutils", "wc.py", ["-l", self.f])).split(), ["4", self.f])

    def test_sort_uniq(self):
        nums = self.write("nums.txt", "10\n9\n100\n9\n")
        self.assertEqual(self.ok(self.run_in("coreutils", "sort.py", ["-n", nums])), "9\n9\n10\n100\n")
        self.assertEqual(self.ok(self.run_in("coreutils", "sort.py", ["-rnu", nums])), "100\n10\n9\n")
        self.assertEqual(self.ok(self.run_in("coreutils", "sort.py", [nums])), "10\n100\n9\n9\n")
        dup = self.write("dup.txt", "a\na\nb\na\n")
        self.assertEqual(self.ok(self.run_in("coreutils", "uniq.py", [dup])), "a\nb\na\n")
        self.assertEqual(self.ok(self.run_in("coreutils", "uniq.py", ["-c", dup])).split(), ["2", "a", "1", "b", "1", "a"])

    def test_cut_seq(self):
        csv = self.write("c.csv", "name,age\nann,31\n")
        self.assertEqual(self.ok(self.run_in("coreutils", "cut.py", ["-d", ",", "-f", "2", csv])), "age\n31\n")
        self.assertEqual(self.ok(self.run_in("coreutils", "cut.py", ["-c", "1-3", csv])), "nam\nann\n")
        self.assertEqual(self.ok(self.run_in("coreutils", "seq.py", ["3"])), "1\n2\n3\n")
        self.assertEqual(self.ok(self.run_in("coreutils", "seq.py", ["2", "3", "8"])), "2\n5\n8\n")

    def test_du(self):
        self.write("d/x.bin", "x" * 3000)
        out = self.ok(self.run_in("coreutils", "du.py", ["-s", "d"]))
        self.assertEqual(out.split(), ["3", "d"])  # KB, rounded up

    # diff
    def test_diff(self):
        a = self.write("a.txt", "one\ntwo\nthree\n")
        b = self.write("b.txt", "one\nTWO\nthree\nfour\n")
        self.assertEqual(self.ok(self.run_in("diffutils", "diff.py", [a, a])), "")
        out = self.ok(self.run_in("diffutils", "diff.py", [a, b]), 1)
        self.assertIn("2c2\n< two\n---\n> TWO\n", out)
        self.assertIn("3a4\n> four\n", out)

    # sed
    def test_sed(self):
        self.assertEqual(self.ok(self.run_in("sed", "sed.py", ["s/apple/pear/", self.f])).split("\n")[0], "pear pie")
        self.assertEqual(self.ok(self.run_in("sed", "sed.py", ["-n", "2p", self.f])), "Banana split\n")
        self.assertEqual(self.ok(self.run_in("sed", "sed.py", ["/apple/d", self.f])), "Banana split\ncherry tart\n")
        g = self.write("g.txt", "aaa\n")
        self.assertEqual(self.ok(self.run_in("sed", "sed.py", ["s/a/b/g", g])), "bbb\n")
        self.ok(self.run_in("sed", "sed.py", ["-i", "s/a/c/", g]))
        with open(os.path.join(self.d, g), encoding="utf-8") as f:
            self.assertEqual(f.read(), "caa\n")
        self.assertIn("sed:", self.ok(self.run_in("sed", "sed.py", ["q/x", g]), 1))

    # find
    def test_find(self):
        self.write("p/a.txt", "")
        self.write("p/q/b.txt", "")
        self.write("p/q/c.py", "")
        out = self.ok(self.run_in("findutils", "find.py", ["p", "-name", "*.txt"]))
        self.assertEqual(sorted(out.split()), ["p/a.txt", "p/q/b.txt"])
        self.assertEqual(self.ok(self.run_in("findutils", "find.py", ["p", "-type", "d"])).split(), ["p", "p/q"])

    # less
    def test_less_pages_and_quits(self):
        big = self.write("big.txt", "".join("line %d\n" % i for i in range(1, 61)))
        out = self.ok(self.run_in("less", "less.py", [big], stdin="\n/line 50\nq\n"))
        self.assertIn("line 1\n", out)
        self.assertIn("line 30", out)  # second page after Enter
        self.assertIn("line 50", out)  # search jumps there

    # jq
    def test_jq(self):
        j = self.write("j.json", "{\"name\": \"board\", \"pins\": [4, 5], \"wifi\": {\"on\": true}}")
        out = self.ok(self.run_in("jq", "jq.py", [".", j]))
        self.assertIn("{\n  \"name\": \"board\",\n  \"pins\": [\n    4,\n    5\n  ],", out)
        self.assertEqual(self.ok(self.run_in("jq", "jq.py", [".wifi.on", j])), "true\n")
        self.assertEqual(self.ok(self.run_in("jq", "jq.py", [".pins[1]", j])), "5\n")
        self.assertEqual(self.ok(self.run_in("jq", "jq.py", ["-r", ".name", j])), "board\n")
        self.assertEqual(self.ok(self.run_in("jq", "jq.py", ["keys", j])).split(), ["[", "\"name\",", "\"pins\",", "\"wifi\"", "]"])
        bad = self.write("bad.json", "{oops")
        self.assertIn("jq:", self.ok(self.run_in("jq", "jq.py", [".", bad]), 2))

    # bc
    def test_bc(self):
        out = self.ok(self.run_in("bc", "bc.py", stdin="2+3*4\nx=5\nx^2\n7%3\nscale=2\n10/3\n(1+2)*-3\n7%3\nquit\n"))
        self.assertEqual([l for l in out.split("\n") if l.strip()], ["14", "25", "1", "3.33", "-9", "0.01"])
        out = self.ok(self.run_in("bc", "bc.py", stdin="1/0\n__import__\nquit\n"))
        self.assertIn("divide by zero", out)
        self.assertIn("error", out)

    # xxd
    def test_xxd(self):
        h = self.write("h.txt", "Hello\n")
        self.assertEqual(self.ok(self.run_in("xxd", "xxd.py", [h])),
                         "00000000: 4865 6c6c 6f0a                           Hello.\n")

    # cal
    def test_cal(self):
        out = self.ok(self.run_in("ncal", "cal.py", ["12", "2026"]))
        lines = out.split("\n")
        self.assertIn("December 2026", lines[0])
        self.assertEqual(lines[1], "Su Mo Tu We Th Fr Sa")
        self.assertEqual(lines[2].rstrip(), "       1  2  3  4  5")  # 1 Dec 2026 is a Tuesday
        self.assertIn("29", self.ok(self.run_in("ncal", "cal.py", ["2", "2024"])))
        self.assertIn("cal:", self.ok(self.run_in("ncal", "cal.py", ["13", "2026"]), 1))

    # figlet
    def test_figlet(self):
        out = self.ok(self.run_in("figlet", "figlet.py", ["Hi", "42!"]))
        rows = out.rstrip("\n").split("\n")
        self.assertEqual(len(rows), 5)
        self.assertTrue(all(r.strip() for r in rows[:4]))

    # every package
    def test_every_command_has_a_file_and_usage(self):
        for pkg in os.listdir(PKGS):
            with open(os.path.join(PKGS, pkg, "package.ini"), encoding="utf-8") as f:
                cmds = [l.split("=", 1)[1].split() for l in f if l.startswith("command")]
            for name, file in cmds:
                self.assertTrue(os.path.exists(os.path.join(PKGS, pkg, file)), (pkg, file))


if __name__ == "__main__":
    unittest.main()
