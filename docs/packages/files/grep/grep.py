# grep for MiniLinux: print lines that match a pattern.
import sys
import os
import re

USAGE = "usage: grep [-i -n -v -c -l -h -r] PATTERN FILE..."


def lower_pattern(p):
    # lower-case the pattern but keep escapes like \S or \W as they are
    out = ""
    i = 0
    while i < len(p):
        if p[i] == "\\" and i + 1 < len(p):
            out += p[i:i + 2]
            i += 2
        else:
            out += p[i].lower()
            i += 1
    return out


def is_dir(path):
    try:
        return os.stat(path)[0] & 0x4000 != 0
    except OSError:
        return False


def walk(path, out):
    if is_dir(path):
        try:
            names = sorted(os.listdir(path))
        except OSError:
            names = []
        for n in names:
            walk(path.rstrip("/") + "/" + n if path != "/" else "/" + n, out)
    else:
        out.append(path)


def main(args):
    opts = ""
    i = 0
    while i < len(args) and args[i].startswith("-") and len(args[i]) > 1:
        if args[i] == "--":
            i += 1
            break
        opts += args[i][1:]
        i += 1
    for c in opts:
        if c not in "invclhr":
            print("grep: unknown option -" + c)
            print(USAGE)
            return 2
    if i >= len(args):
        print(USAGE)
        return 2
    pat = args[i]
    files = args[i + 1:]
    if "r" in opts:
        if not files:
            files = ["."]
        found = []
        for f in files:
            walk(f, found)
        files = found
    elif not files:
        print("grep: no file given (MiniLinux has no pipes yet). Example: grep word notes.txt")
        return 2
    if "i" in opts:
        pat = lower_pattern(pat)
    try:
        rx = re.compile(pat)
    except Exception:
        print("grep: bad pattern: " + pat)
        return 2
    show_name = (len(files) > 1 or "r" in opts) and "h" not in opts
    matched = False
    error = False
    for name in files:
        if is_dir(name):
            print("grep: " + name + ": is a directory (use -r)")
            error = True
            continue
        try:
            f = open(name)
        except OSError:
            print("grep: " + name + ": No such file or directory")
            error = True
            continue
        count = 0
        n = 0
        try:
            for line in f:
                n += 1
                line = line.rstrip("\n").rstrip("\r")
                hit = rx.search(line.lower() if "i" in opts else line) is not None
                if hit == ("v" in opts):
                    continue
                count += 1
                matched = True
                if "c" in opts or "l" in opts:
                    continue
                prefix = (name + ":") if show_name else ""
                if "n" in opts:
                    prefix += str(n) + ":"
                print(prefix + line)
        except Exception:
            pass  # binary or unreadable file: skip the rest
        f.close()
        if "l" in opts and count:
            print(name)
        elif "c" in opts:
            print((name + ":" if show_name else "") + str(count))
    if error:
        return 2
    return 0 if matched else 1


sys.exit(main(sys.argv[1:]))
