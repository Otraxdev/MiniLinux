# wc for MiniLinux: count lines, words and bytes.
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
        if c not in "lwc":
            print("wc: unknown option -" + c + " (use -l lines, -w words, -c bytes)")
            return 1
    if not opts:
        opts = "lwc"
    if not files:
        print("usage: wc [-l -w -c] FILE...")
        return 1
    total = [0, 0, 0]
    status = 0
    for name in files:
        try:
            f = open(name, "rb")
        except OSError:
            print("wc: " + name + ": No such file or directory")
            status = 1
            continue
        counts = [0, 0, 0]
        in_word = False
        while True:
            chunk = f.read(512)
            if not chunk:
                break
            counts[2] += len(chunk)
            for b in chunk:
                if b == 10:
                    counts[0] += 1
                if b in (32, 9, 10, 13, 11, 12):
                    in_word = False
                elif not in_word:
                    in_word = True
                    counts[1] += 1
        f.close()
        for k in range(3):
            total[k] += counts[k]
        show(counts, opts, name)
    if len(files) > 1:
        show(total, opts, "total")
    return status


def show(counts, opts, name):
    parts = []
    for k, c in enumerate("lwc"):
        if c in opts:
            parts.append("%7d" % counts[k])
    print(" ".join(parts) + " " + name)


sys.exit(main(sys.argv[1:]))
