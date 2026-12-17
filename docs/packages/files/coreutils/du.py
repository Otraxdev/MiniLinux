# du for MiniLinux: show how much space files and folders use (in KB).
import sys
import os


def size(path, show, depth, opts):
    try:
        st = os.stat(path)
    except OSError:
        print("du: cannot access " + path + ": No such file or directory")
        return 0
    if st[0] & 0x4000 == 0:
        if "a" in opts and depth > 0:
            show.append((st[6], path))
        return st[6]
    total = 0
    try:
        names = sorted(os.listdir(path))
    except OSError:
        names = []
    for n in names:
        total += size(path.rstrip("/") + "/" + n if path != "/" else "/" + n, show, depth + 1, opts)
    if "s" not in opts or depth == 0:
        show.append((total, path))
    return total


def human(n):
    for unit in ("", "K", "M"):
        if n < 1024:
            return ("%d" % n if unit == "" else "%.1f" % n) + unit
        n /= 1024
    return "%.1fG" % n


def main(args):
    opts = ""
    paths = []
    for a in args:
        if a.startswith("-") and len(a) > 1:
            opts += a[1:]
        else:
            paths.append(a)
    for c in opts:
        if c not in "sah":
            print("du: unknown option -" + c + " (use -s summary, -a all files, -h human sizes)")
            return 1
    if not paths:
        paths = ["."]
    for p in paths:
        show = []
        size(p, show, 0, opts)
        for n, name in show:
            print((human(n) if "h" in opts else str((n + 1023) // 1024)) + "\t" + name)
    return 0


sys.exit(main(sys.argv[1:]))
