# tail for MiniLinux: print the last lines of files.
import sys


def parse(args):
    n = 10
    files = []
    i = 0
    while i < len(args):
        a = args[i]
        if a == "-n" and i + 1 < len(args):
            n = args[i + 1]
            i += 1
        elif a.startswith("-n"):
            n = a[2:]
        elif a.startswith("-") and a[1:].isdigit():
            n = a[1:]
        else:
            files.append(a)
        i += 1
    return int(n), files


def main(args):
    try:
        n, files = parse(args)
    except ValueError:
        print("tail: the line count must be a number, e.g. tail -n 5 FILE")
        return 1
    if not files:
        print("usage: tail [-n LINES] FILE...")
        return 1
    status = 0
    for k, name in enumerate(files):
        if len(files) > 1:
            print(("\n" if k else "") + "==> " + name + " <==")
        try:
            f = open(name)
        except OSError:
            print("tail: cannot open " + name + ": No such file or directory")
            status = 1
            continue
        last = []
        while True:
            line = f.readline()
            if not line:
                break
            last.append(line)
            if len(last) > n:
                last.pop(0)
        f.close()
        for line in last:
            print(line.rstrip("\n"))
    return status


sys.exit(main(sys.argv[1:]))
