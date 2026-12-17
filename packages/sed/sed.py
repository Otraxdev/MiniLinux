# sed for MiniLinux: a small stream editor (s, p, d, q, = with line or /regex/ addresses).
import sys
import os
import re

USAGE = "usage: sed [-n] [-i] SCRIPT FILE...   e.g. sed s/old/new/g notes.txt   sed -n 2,5p notes.txt"


class Bad(Exception):
    pass


def parse_addr(s, i):
    if i < len(s) and s[i] == "$":
        return ("last",), i + 1
    if i < len(s) and s[i].isdigit():
        j = i
        while j < len(s) and s[j].isdigit():
            j += 1
        return ("line", int(s[i:j])), j
    if i < len(s) and s[i] == "/":
        j = s.find("/", i + 1)
        if j < 0:
            raise Bad("unterminated address regex")
        return ("re", re.compile(s[i + 1:j])), j + 1
    return None, i


def parse(script):
    cmds = []
    i = 0
    s = script
    while i < len(s):
        if s[i] in " ;\n":
            i += 1
            continue
        a1, i = parse_addr(s, i)
        a2 = None
        if a1 and i < len(s) and s[i] == ",":
            a2, i = parse_addr(s, i + 1)
            if a2 is None:
                raise Bad("bad address after ,")
        if i >= len(s):
            raise Bad("missing command")
        c = s[i]
        i += 1
        arg = None
        if c == "s":
            if i >= len(s):
                raise Bad("unterminated s command")
            d = s[i]
            parts = []
            j = i + 1
            cur = ""
            while j < len(s) and len(parts) < 2:
                if s[j] == "\\" and j + 1 < len(s) and s[j + 1] == d:
                    cur += d
                    j += 2
                elif s[j] == d:
                    parts.append(cur)
                    cur = ""
                    j += 1
                else:
                    cur += s[j]
                    j += 1
            if len(parts) < 2:
                raise Bad("unterminated s command")
            flags = ""
            while j < len(s) and s[j] in "gpI0123456789":
                flags += s[j]
                j += 1
            i = j
            arg = (re.compile(parts[0]), parts[1], flags)
        elif c not in "pdq=":
            raise Bad("unknown command: " + c)
        if i < len(s) and s[i] not in " ;\n":
            raise Bad("extra characters after command")
        cmds.append([a1, a2, c, arg, False])
    return cmds


def matches(addr, n, line, last):
    if addr[0] == "line":
        return n == addr[1]
    if addr[0] == "last":
        return last
    return addr[1].search(line) is not None


def selected(cmd, n, line, last):
    a1, a2 = cmd[0], cmd[1]
    if a1 is None:
        return True
    if a2 is None:
        return matches(a1, n, line, last)
    if cmd[4]:  # inside a range
        if matches(a2, n, line, last) or (a2[0] == "line" and n >= a2[1]):
            cmd[4] = False
        return True
    if matches(a1, n, line, last):
        cmd[4] = not (a2[0] == "line" and a2[1] <= n)
        return True
    return False


def substitute(arg, line):
    rx, rep, flags = arg

    def expand(m):
        out = ""
        k = 0
        while k < len(rep):
            ch = rep[k]
            if ch == "\\" and k + 1 < len(rep):
                nx = rep[k + 1]
                if nx.isdigit():
                    try:
                        out += m.group(int(nx)) or ""
                    except Exception:
                        pass
                elif nx == "n":
                    out += "\n"
                else:
                    out += nx
                k += 2
                continue
            out += m.group(0) if ch == "&" else ch
            k += 1
        return out
    new = rx.sub(expand, line, 0 if "g" in flags else 1)
    return new, new != line


def run(cmds, lines, quiet, out):
    n = 0
    total = len(lines)
    for line in lines:
        n += 1
        last = n == total
        deleted = False
        stop = False
        for cmd in cmds:
            if not selected(cmd, n, line, last):
                continue
            c = cmd[2]
            if c == "p":
                out.append(line)
            elif c == "d":
                deleted = True
                break
            elif c == "q":
                stop = True
                break
            elif c == "=":
                out.append(str(n))
            elif c == "s":
                line, done = substitute(cmd[3], line)
                if done and "p" in cmd[3][2]:
                    out.append(line)
        if not deleted and not quiet:
            out.append(line)
        if stop:
            break


def main(args):
    quiet = inplace = False
    scripts = []
    files = []
    i = 0
    while i < len(args):
        a = args[i]
        if a == "-n":
            quiet = True
        elif a == "-i":
            inplace = True
        elif a == "-e" and i + 1 < len(args):
            scripts.append(args[i + 1])
            i += 1
        elif not scripts and not a.startswith("-"):
            scripts.append(a)
        else:
            files.append(a)
        i += 1
    if not scripts or not files:
        print(USAGE)
        return 1
    try:
        cmds = parse(";".join(scripts))
    except Bad as e:
        print("sed: " + str(e))
        return 1
    except Exception:
        print("sed: bad regular expression")
        return 1
    status = 0
    for name in files:
        try:
            f = open(name)
            lines = [l.rstrip("\n") for l in f]
            f.close()
        except OSError:
            print("sed: can not read " + name + ": No such file or directory")
            status = 2
            continue
        for c in cmds:
            c[4] = False
        out = []
        run(cmds, lines, quiet, out)
        if inplace:
            tmp = name + ".sed-tmp"
            f = open(tmp, "w")
            for line in out:
                f.write(line + "\n")
            f.close()
            os.remove(name)
            os.rename(tmp, name)
        else:
            for line in out:
                print(line)
    return status


sys.exit(main(sys.argv[1:]))
