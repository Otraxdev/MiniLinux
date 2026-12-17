# xxd for MiniLinux: show the bytes of a file as hex and text.
import sys

USAGE = "usage: xxd [-p] [-l LENGTH] [-s OFFSET] FILE"


def main(args):
    plain = False
    length = -1
    skip = 0
    files = []
    i = 0
    try:
        while i < len(args):
            a = args[i]
            if a == "-p":
                plain = True
            elif a in ("-l", "-s"):
                v = int(args[i + 1], 0)
                i += 1
                if a == "-l":
                    length = v
                else:
                    skip = v
            else:
                files.append(a)
            i += 1
    except (IndexError, ValueError):
        print(USAGE)
        return 1
    if len(files) != 1:
        print(USAGE)
        return 1
    try:
        f = open(files[0], "rb")
    except OSError:
        print("xxd: " + files[0] + ": No such file or directory")
        return 2
    if skip:
        f.read(skip)
    pos = skip
    left = length
    hexline = ""
    while left != 0:
        want = 16 if left < 0 else min(16, left)
        chunk = f.read(want)
        if not chunk:
            break
        if left > 0:
            left -= len(chunk)
        if plain:
            hexline += "".join("%02x" % b for b in chunk)
            while len(hexline) >= 60:
                print(hexline[:60])
                hexline = hexline[60:]
            continue
        groups = []
        for k in range(0, len(chunk), 2):
            groups.append("".join("%02x" % b for b in chunk[k:k + 2]))
        hexpart = " ".join(groups)
        text = "".join(chr(b) if 32 <= b < 127 else "." for b in chunk)
        print("%08x: %s%s  %s" % (pos, hexpart, " " * (39 - len(hexpart)), text))
        pos += len(chunk)
    if plain and hexline:
        print(hexline)
    f.close()
    return 0


sys.exit(main(sys.argv[1:]))
