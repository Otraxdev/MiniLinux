# diff for MiniLinux: show how two files differ (classic diff format).
import sys

MAX_CELLS = 250000  # memory guard: lines(a) * lines(b)


def read_lines(name):
    f = open(name)
    lines = [l.rstrip("\n") for l in f]
    f.close()
    return lines


def rng(lo, hi):
    return str(lo) if lo == hi else "%d,%d" % (lo, hi)


def ops(a, b):
    n, m = len(a), len(b)
    # lcs[i][j] = length of the longest common part of a[i:] and b[j:]
    lcs = [[0] * (m + 1) for _ in range(n + 1)]
    for i in range(n - 1, -1, -1):
        row, nxt = lcs[i], lcs[i + 1]
        for j in range(m - 1, -1, -1):
            row[j] = nxt[j + 1] + 1 if a[i] == b[j] else max(nxt[j], row[j + 1])
    out = []
    i = j = 0
    while i < n or j < m:
        if i < n and j < m and a[i] == b[j]:
            out.append(("=", i, j))
            i += 1
            j += 1
        elif j < m and (i == n or lcs[i][j + 1] >= lcs[i + 1][j]):
            out.append(("+", i, j))
            j += 1
        else:
            out.append(("-", i, j))
            i += 1
    return out


def main(args):
    if len(args) != 2:
        print("usage: diff FILE1 FILE2")
        return 2
    files = []
    for name in args:
        try:
            files.append(read_lines(name))
        except OSError:
            print("diff: " + name + ": No such file or directory")
            return 2
    a, b = files
    if a == b:
        return 0
    if len(a) * len(b) > MAX_CELLS:
        print("diff: files too large to compare on this board")
        return 2
    seq = ops(a, b) + [("=", len(a), len(b))]
    dels, adds = [], []
    start = None
    for op, i, j in seq:
        if op == "-":
            if start is None:
                start = (i, j)
            dels.append(i)
        elif op == "+":
            if start is None:
                start = (i, j)
            adds.append(j)
        elif start is not None:
            ai, bj = start
            if dels and adds:
                print("%sc%s" % (rng(dels[0] + 1, dels[-1] + 1), rng(adds[0] + 1, adds[-1] + 1)))
            elif dels:
                print("%sd%d" % (rng(dels[0] + 1, dels[-1] + 1), bj))
            else:
                print("%da%s" % (ai, rng(adds[0] + 1, adds[-1] + 1)))
            for k in dels:
                print("< " + a[k])
            if dels and adds:
                print("---")
            for k in adds:
                print("> " + b[k])
            dels, adds = [], []
            start = None
    return 1


sys.exit(main(sys.argv[1:]))
