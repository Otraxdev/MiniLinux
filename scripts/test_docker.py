"""Tests for the board-independent parts of docker, built with the PC's compiler:
  dockerfile.cpp  Dockerfile parser, names, command checks
  oci.cpp         Docker Hub manifests, configs, tar and .wasm reading (fixtures/ hold real data)
  gunzip.cpp      layer unpacking; needs miniz sources: MINIZ_DIR=/path/to/miniz (github.com/richgel999/miniz)
  wasi.cpp        WebAssembly system calls and sockets, run with WAMR on the PC: needs a WAMR 2.4.1 checkout
                  (WAMR_DIR, for its Linux platform files) and zig (ZIG) to build fixtures/web.c
Skipped when there is no g++. Run: python -m unittest scripts/test_docker.py -v"""
import gzip
import json
import os
import shutil
import socket
import subprocess
import tempfile
import time
import unittest
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GXX = shutil.which("g++") or shutil.which("clang++")
GCC = shutil.which("gcc") or shutil.which("clang")
TESTS = os.path.join(ROOT, "scripts", "docker_test")
PKG = os.path.join(ROOT, "src", "pkg", "packages")
MINIZ = os.environ.get("MINIZ_DIR", "")
WAMR = os.environ.get("WAMR_DIR", "")
ZIG = os.environ.get("ZIG", "") or shutil.which("zig")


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


def build_wasi_runner(d):
    """wasi_test: WAMR's interpreter (lib/wamr) with its Linux platform layer, wasi.cpp and a PC host."""
    lib = os.path.join(ROOT, "lib", "wamr", "core")
    with open(os.path.join(ROOT, "lib", "wamr", "library.json")) as f:
        flags = json.load(f)["build"]["flags"]
    defs = [f for f in flags if f.startswith("-D") and "ESP_IDF" not in f]
    defs += ["-DBH_PLATFORM_LINUX", "-DBUILD_TARGET_X86_64"]
    inc = ["-I" + os.path.join(lib, p) for p in
           ["", "iwasm/include", "iwasm/common", "iwasm/interpreter", "shared/utils", "shared/mem-alloc",
            "shared/platform/include", "shared/platform/common/libc-util"]]
    inc.append("-I" + os.path.join(WAMR, "core/shared/platform/linux"))
    srcs = []
    for folder in ["iwasm/common", "iwasm/common/arch", "iwasm/interpreter", "shared/utils", "shared/mem-alloc",
                   "shared/mem-alloc/ems", "shared/platform/common/libc-util"]:
        srcs += [os.path.join(lib, folder, n) for n in sorted(os.listdir(os.path.join(lib, folder)))]
    for folder in ["core/shared/platform/linux", "core/shared/platform/common/posix"]:
        srcs += [os.path.join(WAMR, folder, n) for n in sorted(os.listdir(os.path.join(WAMR, folder)))
                 if "socket" not in n and "file" not in n]
    objs = []
    for i, src in enumerate(s for s in srcs if s.endswith(".c")):
        obj = os.path.join(d, "%d.o" % i)
        c = subprocess.run([GCC, "-c", "-O1", "-w"] + defs + inc + [src, "-o", obj], capture_output=True, text=True)
        if c.returncode:
            return None, c
        objs.append(obj)
    return build("wasi_test", ["wasi.cpp", "dockerfile.cpp"], d,
                 defs + ["-I" + PKG] + inc + objs + ["-lm", "-lpthread"])


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


@unittest.skipUnless(WAMR and ZIG and GCC and GXX, "set WAMR_DIR to a WAMR 2.4.1 checkout and install zig")
class Wasi(unittest.TestCase):
    def test_web_servers_at_once(self):
        """Three copies of a WebAssembly web server, each on its own socket, answer at the same time."""
        with tempfile.TemporaryDirectory() as d:
            exe, b = build_wasi_runner(d)
            self.assertEqual(b.returncode, 0, b.stderr)
            wasm = os.path.join(d, "web.wasm")
            c = subprocess.run([ZIG, "cc", "-target", "wasm32-wasi", "-O2", "-s", "-Wl,-z,stack-size=16384",
                                "-Wl,--initial-memory=131072", "-o", wasm, os.path.join(TESTS, "fixtures", "web.c")],
                               capture_output=True, text=True)
            self.assertEqual(c.returncode, 0, c.stderr)
            root = os.path.join(d, "root")
            os.mkdir(root)
            port = free_port()
            env = dict(os.environ, WASI_COPIES="3", WASI_LISTEN=str(port))
            run = subprocess.Popen([exe, root, wasm, "2"], env=env, stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, text=True)
            try:
                answers = []
                for i in [0, 1, 2, 0, 1, 2]:
                    for attempt in range(50):
                        try:
                            with urllib.request.urlopen("http://127.0.0.1:%d/x%d" % (port + i, i), timeout=5) as r:
                                answers.append(r.read().decode())
                            break
                        except OSError:
                            time.sleep(0.1)
                out, _ = run.communicate(timeout=30)
            finally:
                if run.poll() is None:
                    run.kill()
            self.assertEqual(run.returncode, 0, out)
            self.assertEqual(len(answers), 6, out)
            for n, a in enumerate(answers):
                self.assertIn("copy %d, path /x%d, request %d" % (n % 3, n % 3, n // 3 + 1), a)
            with open(os.path.join(root, "served.txt")) as f:
                self.assertEqual(f.read().strip(), "2")


if __name__ == "__main__":
    unittest.main()
