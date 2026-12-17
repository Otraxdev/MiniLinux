# sort for MiniLinux: sort the lines of files.
import sys


def number(line):
    s = line.strip()
    end = 0
    if s[:1] in ("-", "+"):
        end = 1
    while end < len(s) and (s[end].isdigit() or s[end] == "."):
        end += 1
    try:
        return float(s[:end])
    except ValueError:
        return 0.0


def main(args):
    opts = ""
    files = []
    for a in args:
        if a.startswith("-") and len(a) > 1:
            opts += a[1:]
        else:
            files.append(a)
    for c in opts:
        if c not in "rnuf":
            print("sort: unknown option -" + c + " (use -r reverse, -n numbers, -u unique, -f ignore case)")
            return 2
    if not files:
        print("usage: sort [-r -n -u -f] FILE...")
        return 2
    lines = []
    for name in files:
        try:
            f = open(name)
        except OSError:
            print("sort: cannot read: " + name + ": No such file or directory")
            return 2
        for line in f:
            lines.append(line.rstrip("\n"))
        f.close()
    if "n" in opts:
        key = number
    elif "f" in opts:
        key = lambda s: s.lower()
    else:
        key = lambda s: s
    lines.sort(key=key, reverse="r" in opts)
    last = None
    first = True
    for line in lines:
        k = key(line)
        if "u" in opts and not first and k == last:
            continue
        print(line)
        last = k
        first = False
    return 0


sys.exit(main(sys.argv[1:]))
