# uniq for MiniLinux: drop repeated neighbouring lines.
import sys


def main(args):
    opts = ""
    files = []
    for a in args:
        if a.startswith("-") and len(a) > 1:
            opts += a[1:]
        else:
            files.append(a)
    for c in opts:
        if c not in "cdu":
            print("uniq: unknown option -" + c + " (use -c count, -d only repeated, -u only unique)")
            return 1
    if len(files) != 1:
        print("usage: uniq [-c -d -u] FILE")
        return 1
    try:
        f = open(files[0])
    except OSError:
        print("uniq: " + files[0] + ": No such file or directory")
        return 1
    prev = None
    count = 0
    for line in f:
        line = line.rstrip("\n")
        if line == prev:
            count += 1
            continue
        if prev is not None:
            emit(prev, count, opts)
        prev = line
        count = 1
    f.close()
    if prev is not None:
        emit(prev, count, opts)
    return 0


def emit(line, count, opts):
    if "d" in opts and count < 2:
        return
    if "u" in opts and count > 1:
        return
    print(("%7d " % count + line) if "c" in opts else line)


sys.exit(main(sys.argv[1:]))
