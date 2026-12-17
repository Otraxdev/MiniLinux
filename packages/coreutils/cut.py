# cut for MiniLinux: print chosen fields or characters of each line.
import sys

USAGE = "usage: cut -f LIST [-d DELIM] FILE...  or  cut -c LIST FILE...   (LIST like 1,3 or 2-4 or 3-)"


def ranges(spec):
    out = []
    for part in spec.split(","):
        if "-" in part:
            a, b = part.split("-", 1)
            lo = int(a) if a else 1
            hi = int(b) if b else 100000
        else:
            lo = hi = int(part)
        if lo < 1 or hi < lo:
            raise ValueError
        out.append((lo, hi))
    return out


def pick(items, rs):
    got = []
    for i in range(len(items)):
        for lo, hi in rs:
            if lo <= i + 1 <= hi:
                got.append(items[i])
                break
    return got


def main(args):
    delim = "\t"
    mode = None
    spec = None
    files = []
    i = 0
    while i < len(args):
        a = args[i]
        if a in ("-d", "-f", "-c") and i + 1 < len(args):
            val = args[i + 1]
            i += 1
        elif a[:2] in ("-d", "-f", "-c") and len(a) > 2:
            val = a[2:]
        else:
            files.append(a)
            i += 1
            continue
        if a[:2] == "-d":
            delim = val
        else:
            mode = a[1]
            spec = val
        i += 1
    if mode is None or not files or len(delim) != 1:
        print(USAGE)
        return 1
    try:
        rs = ranges(spec)
    except ValueError:
        print("cut: bad list: " + spec)
        print(USAGE)
        return 1
    status = 0
    for name in files:
        try:
            f = open(name)
        except OSError:
            print("cut: " + name + ": No such file or directory")
            status = 1
            continue
        for line in f:
            line = line.rstrip("\n")
            if mode == "c":
                print("".join(pick(line, rs)))
            elif delim not in line:
                print(line)
            else:
                print(delim.join(pick(line.split(delim), rs)))
        f.close()
    return status


sys.exit(main(sys.argv[1:]))
