"""Tests for scripts/pkg_publish.py.  Run: python -m unittest scripts/test_pkg_publish.py -v"""
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pkg_publish as pp  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def make_pkg(src, name, files, ini=None):
    d = os.path.join(src, name)
    os.makedirs(d)
    for fname, data in files.items():
        with open(os.path.join(d, fname), "wb") as f:
            f.write(data)
    with open(os.path.join(d, "package.ini"), "w", encoding="utf-8") as f:
        f.write(ini or "version = 1.0\nsummary = says hi\ncommand = %s main.py\n" % name)


class PublishTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.src = os.path.join(self.tmp, "packages")
        self.out = os.path.join(self.tmp, "out")
        os.makedirs(self.src)
        os.makedirs(self.out)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_build_index_format(self):
        body = b'print("hi")\n'
        make_pkg(self.src, "hello", {"main.py": body})
        text = pp.build_index(pp.read_packages(self.src),
                              [{"name": "lynx", "version": "1.0", "summary": "text web browser"}], 7)
        self.assertTrue(text.startswith("minilinux-packages 1\nserial 7\n"))
        self.assertIn("package hello\nversion 1.0\nkind python\n", text)
        self.assertIn("command hello main.py\n", text)
        self.assertIn("file main.py 12 %s\n" % hashlib.sha256(body).hexdigest(), text)
        self.assertIn("package lynx\nversion 1.0\nkind builtin\n", text)

    def test_rejects_bad_package_name(self):
        make_pkg(self.src, "Bad_Name", {"main.py": b"x=1\n"}, "version = 1\nsummary = s\ncommand = bad main.py\n")
        with self.assertRaises(ValueError):
            pp.read_packages(self.src)

    def test_rejects_bad_file_name(self):
        make_pkg(self.src, "ok", {"main.py": b"x=1\n"}, "version = 1\nsummary = s\ncommand = ok ../x.py\n")
        with self.assertRaises(ValueError):
            pp.read_packages(self.src)

    def test_rejects_big_file(self):
        make_pkg(self.src, "big", {"main.py": b"#" * 65537})
        with self.assertRaises(ValueError):
            pp.read_packages(self.src)

    def test_rejects_name_clash_with_builtin(self):
        make_pkg(self.src, "lynx", {"main.py": b"x=1\n"})
        with self.assertRaises(ValueError):
            pp.build_index(pp.read_packages(self.src), [{"name": "lynx", "version": "1.0", "summary": "s"}], 1)

    def test_rejects_rules_the_board_enforces(self):
        for ini in ("version = 1 0\nsummary = s\ncommand = p main.py\n",       # space in version
                    "version = 1\nsummary = %s\ncommand = p main.py\n" % ("x" * 101),
                    "version = 1\nsummary = s\n" + "".join("command = c%d main.py\n" % i for i in range(9))):
            src = tempfile.mkdtemp()
            make_pkg(src, "p", {"main.py": b"x=1\n"}, ini)
            with self.assertRaises(ValueError, msg=ini[:40]):
                pp.read_packages(src)
            shutil.rmtree(src)

    def test_serial_increments(self):
        self.assertEqual(pp.next_serial(self.out), 1)
        with open(os.path.join(self.out, "index.txt"), "w") as f:
            f.write("minilinux-packages 1\nserial 41\n")
        self.assertEqual(pp.next_serial(self.out), 42)

    def test_read_builtins(self):
        names = [b["name"] for b in pp.read_builtins(os.path.join(ROOT, "src", "pkg", "apt.cpp"))]
        for n in ("lynx", "nano", "python3"):
            self.assertIn(n, names)

    def test_sign_and_verify(self):
        key = os.path.join(self.tmp, "key")
        subprocess.run([pp.SSH_KEYGEN, "-q", "-t", "ed25519", "-N", "", "-C", "test", "-f", key], check=True)
        idx = os.path.join(self.out, "index.txt")
        with open(idx, "w", newline="\n") as f:
            f.write("minilinux-packages 1\nserial 1\n")
        pp.sign(idx, key)
        pub = pp.read_text(key + ".pub").strip()
        self.assertTrue(pp.verify(idx, pub))
        with open(idx, "a", newline="\n") as f:
            f.write("package evil\n")
        self.assertFalse(pp.verify(idx, pub))

    def test_pubkey_c_array(self):
        key = os.path.join(self.tmp, "key")
        subprocess.run([pp.SSH_KEYGEN, "-q", "-t", "ed25519", "-N", "", "-C", "test", "-f", key], check=True)
        arr = pp.pubkey_c_array(pp.read_text(key + ".pub"))
        self.assertEqual(arr.count("0x"), 32)


if __name__ == "__main__":
    unittest.main()
