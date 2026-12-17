"""Builds lib/micropython (the `python` package) from a MicroPython checkout.

MicroPython's own build uses make; this PC has none, so this script does the
same steps in Python: copy the sources we use, then generate genhdr/ (version,
qstrs, module and root-pointer tables) with the ESP32 toolchain's preprocessor.

Run it again after changing lib/micropython/mpconfigport.h or the port/ files
in a way that adds new MP_QSTR_ names or modules:

    python scripts/gen_micropython.py

Source: third_party/micropython (git clone of micropython/micropython, tag v1.29.0,
sparse: py extmod shared ports/embed lib/re1.5).
"""

import glob
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MP = os.path.join(ROOT, "third_party", "micropython")
OUT = os.path.join(ROOT, "lib", "micropython")
GEN = os.path.join(OUT, "genhdr")
# The ESP32 toolchain's C compiler (only its preprocessor is used). MLPY_CC overrides it.
CC = os.environ.get("MLPY_CC", "C:/pio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-gcc.exe")

EXTMOD_C = [
    "modbinascii.c", "modheapq.c", "modjson.c", "modos.c", "modplatform.c",
    "modrandom.c", "modre.c", "modtime.c", "vfs.c", "vfs_posix.c",
    "vfs_posix_file.c", "vfs_reader.c",
]
SHARED = {
    "readline": ["readline.c", "readline.h"],
    "runtime": ["pyexec.c", "pyexec.h", "interrupt_char.c", "interrupt_char.h",
                "stdout_helpers.c", "sys_stdio_mphal.c", "gchelper.h", "gchelper_generic.c"],
    "timeutils": ["timeutils.c", "timeutils.h"],
}
# Our wrappers for paths: see port/posix_wrap.h.
PATCH_TOP = {"extmod/vfs_posix.c", "extmod/vfs_posix_file.c"}


def run(cmd, **kw):
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", **kw)
    if r.returncode != 0:
        sys.exit("failed: %s\n%s%s" % (" ".join(cmd[:3]), r.stdout, r.stderr))
    return r.stdout


def copy_sources():
    for d in ("py", "extmod", "shared", "lib", "genhdr"):
        shutil.rmtree(os.path.join(OUT, d), ignore_errors=True)
    os.makedirs(os.path.join(OUT, "py"))
    for f in glob.glob(os.path.join(MP, "py", "*.[ch]")):
        shutil.copy(f, os.path.join(OUT, "py"))
    os.makedirs(os.path.join(OUT, "extmod"))
    for f in glob.glob(os.path.join(MP, "extmod", "*.h")) + [
            os.path.join(MP, "extmod", n) for n in EXTMOD_C]:
        shutil.copy(f, os.path.join(OUT, "extmod"))
    for sub, names in SHARED.items():
        os.makedirs(os.path.join(OUT, "shared", sub))
        for n in names:
            shutil.copy(os.path.join(MP, "shared", sub, n), os.path.join(OUT, "shared", sub))
    # The regex engine is #included by modre.c; library.json keeps lib/ out of the build.
    shutil.copytree(os.path.join(MP, "lib", "re1.5"), os.path.join(OUT, "lib", "re1.5"))
    shutil.copy(os.path.join(MP, "LICENSE"), os.path.join(OUT, "LICENSE"))
    # REPL: a blank line (only the auto-indent spaces) ends a block, as in CPython.
    # Stock MicroPython needs Enter three times.
    p = os.path.join(OUT, "py", "repl.c")
    with open(p, encoding="utf-8") as f:
        src = f.read()
    old = "if (starts_with_compound_keyword && i[-1] != '\\n') {"
    assert old in src, "py/repl.c changed: update the blank-line patch"
    src = src.replace(old, "if (starts_with_compound_keyword && !mlpy_last_line_blank(input, i)) {")
    helper = ("// MiniLinux: true if the last line holds nothing but spaces.\n"
              "static bool mlpy_last_line_blank(const char *start, const char *end) {\n"
              "    while (end > start && end[-1] == ' ') {\n"
              "        end--;\n"
              "    }\n"
              "    return end > start && end[-1] == '\\n';\n"
              "}\n\n")
    src = src.replace("bool mp_repl_continue_with_input(const char *input) {",
                      helper + "bool mp_repl_continue_with_input(const char *input) {", 1)
    with open(p, "w", encoding="utf-8", newline="\n") as f:
        f.write(src)
    for rel in PATCH_TOP:
        p = os.path.join(OUT, rel)
        with open(p, encoding="utf-8") as f:
            src = f.read()
        with open(p, "w", encoding="utf-8", newline="\n") as f:
            src = src.replace("#include <poll.h>", '#include "port/poll_compat.h"')
            # sys.stdin/stdout/stderr come from shared/runtime/sys_stdio_mphal.c (the
            # terminal), not from POSIX fds 0-2 (the UART).
            stdio = "mp_obj_vfs_posix_file_t mp_sys_stdin_obj = {{&mp_type_vfs_posix_textio}"
            if stdio in src:
                i = src.index(stdio)
                j = src.index("\n\n", i)
                src = src[:i] + "#if 0  // MiniLinux\n" + src[i:j] + "\n#endif" + src[j:]
            f.write('#include "port/posix_wrap.h"  // MiniLinux: map paths to /littlefs\n' + src)


def sources():
    pats = ["py/*.c", "extmod/*.c", "shared/*/*.c", "port/*.c"]
    return sorted(f for p in pats for f in glob.glob(os.path.join(OUT, p)))


def generate():
    os.makedirs(GEN)
    py = os.path.join(MP, "py")
    run([sys.executable, os.path.join(py, "makeversionhdr.py"), os.path.join(GEN, "mpversion.h")])

    cflags = ["-I" + OUT, "-std=gnu11"]
    # 1. Preprocess every source with NO_QSTR and collect the markers.
    pp = os.path.join(GEN, "qstr.i.last")
    with open(pp, "w", encoding="utf-8") as out:
        for src in sources():
            out.write(run([CC, "-E", "-DNO_QSTR"] + cflags + [src]))
    tool = os.path.join(py, "makeqstrdefs.py")
    for mode, name in (("qstr", "qstrdefs.collected.h"), ("module", "moduledefs.collected"),
                       ("root_pointer", "root_pointers.collected")):
        d = os.path.join(GEN, mode)
        run([sys.executable, tool, "split", mode, pp, d, "_"])
        run([sys.executable, tool, "cat", mode, "_", d, os.path.join(GEN, name)])

    # 2. qstrdefs: core list + collected, through the preprocessor (keeps Q(...) lines).
    lines = []
    for f in (os.path.join(OUT, "py", "qstrdefs.h"), os.path.join(GEN, "qstrdefs.collected.h")):
        with open(f, encoding="utf-8") as fh:
            for line in fh:
                lines.append('"%s"' % line.rstrip("\n") if line.startswith("Q(") else line.rstrip("\n"))
    r = subprocess.run([CC, "-E"] + cflags + ["-x", "c", "-"], input="\n".join(lines) + "\n",
                       capture_output=True, text=True, encoding="utf-8")
    if r.returncode != 0:
        sys.exit("qstr preprocessing failed:\n" + r.stderr)
    pre = [l[1:-1] if l.startswith('"Q(') and l.endswith(')"') else l for l in r.stdout.splitlines()]
    with open(os.path.join(GEN, "qstrdefs.preprocessed.h"), "w", encoding="utf-8") as f:
        f.write("\n".join(pre) + "\n")
    with open(os.path.join(GEN, "qstrdefs.generated.h"), "w", encoding="utf-8", newline="\n") as f:
        f.write(run([sys.executable, os.path.join(py, "makeqstrdata.py"),
                     os.path.join(GEN, "qstrdefs.preprocessed.h")]))
    with open(os.path.join(GEN, "moduledefs.h"), "w", encoding="utf-8", newline="\n") as f:
        f.write(run([sys.executable, os.path.join(py, "makemoduledefs.py"),
                     os.path.join(GEN, "moduledefs.collected")]))
    with open(os.path.join(GEN, "root_pointers.h"), "w", encoding="utf-8", newline="\n") as f:
        f.write(run([sys.executable, os.path.join(py, "make_root_pointers.py"),
                     os.path.join(GEN, "root_pointers.collected")]))
    # Keep only the headers the build needs.
    for p in glob.glob(os.path.join(GEN, "*")):
        if not p.endswith(("mpversion.h", "qstrdefs.generated.h", "moduledefs.h", "root_pointers.h")):
            shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)


if __name__ == "__main__":
    copy_sources()
    generate()
    n = len(sources())
    print("lib/micropython ready: %d C files, headers in genhdr/" % n)
