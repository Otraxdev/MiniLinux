# find for MiniLinux: list files under folders, filtered by name or type.
import sys
import os
import re

USAGE = "usage: find [PATH...] [-name PATTERN] [-iname PATTERN] [-type f|d] [-maxdepth N]"


def glob_to_re(pat):
    out = "^"
    i = 0
    while i < len(pat):
        c = pat[i]
        if c == "*":
            out += ".*"
        elif c == "?":
            out += "."
        elif c == "[":
            j = pat.find("]", i + 1)
            if j < 0:
                out += "\\["
            else:
                out += "[" + pat[i + 1:j].replace("!", "^", 1) + "]"
                i = j
        elif c in ".^$+()|{}\\":
            out += "\\" + c
        else:
            out += c
        i += 1
    return re.compile(out + "$")


def walk(path, depth, opt):
    try:
        mode = os.stat(path)[0]
    except OSError:
        print("find: " + path + ": No such file or directory")
        return
    is_dir = mode & 0x4000 != 0
    base = path.rstrip("/").split("/")[-1] or path
    ok = True
    if opt["type"] == "f" and is_dir or opt["type"] == "d" and not is_dir:
        ok = False
    if opt["name"] is not None:
        name = base.lower() if opt["icase"] else base
        if opt["name"].match(name) is None:
            ok = False
    if ok and depth >= opt["min"]:
        print(path)
    if is_dir and (opt["max"] is None or depth < opt["max"]):
        try:
            names = sorted(os.listdir(path))
        except OSError:
            return
        for n in names:
            walk(path + n if path.endswith("/") else path + "/" + n, depth + 1, opt)


def main(args):
    paths = []
    opt = {"name": None, "icase": False, "type": None, "max": None, "min": 0}
    i = 0
    while i < len(args) and not args[i].startswith("-"):
        paths.append(args[i])
        i += 1
    try:
        while i < len(args):
            a = args[i]
            v = args[i + 1]
            if a in ("-name", "-iname"):
                opt["icase"] = a == "-iname"
                opt["name"] = glob_to_re(v.lower() if opt["icase"] else v)
            elif a == "-type" and v in ("f", "d"):
                opt["type"] = v
            elif a == "-maxdepth":
                opt["max"] = int(v)
            elif a == "-mindepth":
                opt["min"] = int(v)
            else:
                raise ValueError
            i += 2
    except (IndexError, ValueError):
        print("find: bad option near: " + " ".join(args[i:i + 2]))
        print(USAGE)
        return 1
    for p in paths or ["."]:
        walk(p, 0, opt)
    return 0


sys.exit(main(sys.argv[1:]))
