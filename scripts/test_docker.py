"""Tests for the board-independent parts of docker, built with the PC's compiler:
  dockerfile.cpp  Dockerfile parser, names, command checks
  oci.cpp         Docker Hub manifests, configs, tar and .wasm reading (fixtures/ hold real data)
  gunzip.cpp      layer unpacking; needs miniz sources: MINIZ_DIR=/path/to/miniz (github.com/richgel999/miniz)
Skipped when there is no g++. Run: python -m unittest scripts/test_docker.py -v"""
import gzip
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GXX = shutil.which("g++") or shutil.which("clang++")
GCC = shutil.which("gcc") or shutil.which("clang")
TESTS = os.path.join(ROOT, "scripts", "docker_test")
PKG = os.path.join(ROOT, "src", "pkg", "packages")
MINIZ = os.environ.get("MINIZ_DIR", "")


def build(test, sources, out_dir, extra=()):
    exe = os.path.join(out_dir, test)
    cmd = [GXX, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-o", exe] + list(extra) + \
        [os.path.join(TESTS, test + ".cpp")] + [os.path.join(PKG, s) for s in sources]
    return exe, subprocess.run(cmd, capture_output=True, text=True)


@unittest.skipUnless(GXX, "needs g++ or clang++")
class Dockerfile(unittest.TestCase):
    def test_parser(self):
        with tempfile.TemporaryDirectory() as d:
            exe, b = build("dockerfile_test", ["dockerfile.cpp"], d)
            self.assertEqual(b.returncode, 0, b.stderr)
            run = subprocess.run([exe], capture_output=True, text=True, timeout=30)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)


@unittest.skipUnless(GXX, "needs g++ or clang++")
class Oci(unittest.TestCase):
    def test_registry_data(self):
        with tempfile.TemporaryDirectory() as d:
            exe, b = build("oci_test", ["oci.cpp"], d, ["-DOCI_TEST_NO_GUNZIP"])
            self.assertEqual(b.returncode, 0, b.stderr)
            run = subprocess.run([exe, os.path.join(TESTS, "fixtures")], capture_output=True, text=True,
                                 timeout=30)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertIn("all oci checks passed", run.stdout)

    @unittest.skipUnless(MINIZ and GCC, "set MINIZ_DIR to a miniz checkout")
    def test_gunzip(self):
        with tempfile.TemporaryDirectory() as d:
            tinfl = os.path.join(d, "tinfl.o")
            with open(os.path.join(d, "miniz_export.h"), "w") as f:
                f.write("#define MINIZ_EXPORT\n")
            c = subprocess.run([GCC, "-c", "-O1", "-I" + MINIZ, "-I" + d, "-o", tinfl,
                                os.path.join(MINIZ, "miniz_tinfl.c")], capture_output=True, text=True)
            self.assertEqual(c.returncode, 0, c.stderr)
            exe, b = build("oci_test", ["oci.cpp", "gunzip.cpp"], d, ["-I" + MINIZ, "-I" + d, tinfl])
            self.assertEqual(b.returncode, 0, b.stderr)
            data = os.urandom(5000) + b"hello " * 40000 + bytes(range(256)) * 300
            for i, name in enumerate([None, "layer.tar"]):  # with and without a file name in the header
                src, out = os.path.join(d, "x%d.gz" % i), os.path.join(d, "x%d.out" % i)
                with open(src, "wb") as f:
                    with gzip.GzipFile(filename=name or "", mode="wb", fileobj=f, mtime=0) as g:
                        g.write(data)
                run = subprocess.run([exe, "gunzip", src, out], capture_output=True, text=True, timeout=30)
                self.assertEqual(run.returncode, 0, run.stdout)
                with open(out, "rb") as f:
                    self.assertEqual(f.read(), data)
            bad = os.path.join(d, "bad.gz")
            with open(os.path.join(d, "x0.gz"), "rb") as f:
                broken = bytearray(f.read())
            broken[-3] ^= 0xff  # the size in the trailer
            with open(bad, "wb") as f:
                f.write(broken)
            run = subprocess.run([exe, "gunzip", bad, bad + ".out"], capture_output=True, text=True, timeout=30)
            self.assertNotEqual(run.returncode, 0)


if __name__ == "__main__":
    unittest.main()
