# less for MiniLinux: read a long file page by page.
import sys

PAGE = 22
HELP = """Type a command, then press Enter:
  Enter or f  next page      b  previous page
  g  first page   G  last page   NUMBER  go to that line
  /TEXT  search forward      n  next match
  q  quit                    h  this help"""


def show(lines, top, name):
    for line in lines[top:top + PAGE]:
        print(line)
    end = min(top + PAGE, len(lines))
    if end >= len(lines):
        return "(END) q to quit, b back, h help: "
    return "%s lines %d-%d of %d (%d%%) - Enter next, q quit, h help: " % (
        name, top + 1, end, len(lines), end * 100 // max(1, len(lines)))


def find(lines, text, start):
    for k in range(start, len(lines)):
        if text in lines[k]:
            return k
    return -1


def main(args):
    if len(args) != 1:
        print("usage: less FILE")
        return 1
    name = args[0]
    try:
        f = open(name)
        lines = [l.rstrip("\n").rstrip("\r") for l in f]
        f.close()
    except OSError:
        print("less: " + name + ": No such file or directory")
        return 1
    top = 0
    last = ""
    msg = ""
    while True:
        prompt = show(lines, top, name)
        if msg:
            print(msg)
            msg = ""
        try:
            cmd = input(prompt).strip()
        except EOFError:
            return 0
        bottom = max(0, len(lines) - PAGE)
        if cmd in ("q", "Q", ":q"):
            return 0
        elif cmd in ("", "f", " "):
            if top + PAGE >= len(lines):
                return 0
            top = min(top + PAGE, bottom)
        elif cmd == "b":
            top = max(0, top - PAGE)
        elif cmd == "g":
            top = 0
        elif cmd == "G":
            top = bottom
        elif cmd.isdigit():
            top = min(max(0, int(cmd) - 1), bottom)
        elif cmd.startswith("/") or cmd == "n":
            if cmd != "n":
                last = cmd[1:]
            if not last:
                msg = "less: nothing to search for (type /TEXT)"
                continue
            k = find(lines, last, top + 1 if cmd == "n" else top)
            if k < 0:
                msg = "less: pattern not found: " + last
            else:
                top = k
        elif cmd == "h":
            msg = HELP
        else:
            msg = "less: unknown command (h for help)"


sys.exit(main(sys.argv[1:]))
