"""Tests for the board-independent part of docker (src/pkg/packages/dockerfile.cpp): builds a
small C++ test program with the PC's compiler and runs it. Skipped when there is no g++.
Run: python -m unittest scripts/test_docker.py -v"""
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GXX = shutil.which("g++") or shutil.which("clang++")


@unittest.skipUnless(GXX, "needs g++ or clang++")
class Dockerfile(unittest.TestCase):
    def test_parser(self):
        with tempfile.TemporaryDirectory() as d:
            exe = os.path.join(d, "dockerfile_test")
            build = subprocess.run(
                [GXX, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-o", exe,
                 os.path.join(ROOT, "scripts", "docker_test", "dockerfile_test.cpp"),
                 os.path.join(ROOT, "src", "pkg", "packages", "dockerfile.cpp")],
                capture_output=True, text=True)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([exe], capture_output=True, text=True, timeout=30)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)


if __name__ == "__main__":
    unittest.main()
