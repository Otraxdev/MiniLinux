# seq for MiniLinux: print a sequence of numbers.
import sys

USAGE = "usage: seq LAST  or  seq FIRST LAST  or  seq FIRST STEP LAST"


def num(s):
    return int(s) if s.lstrip("-+").isdigit() else float(s)


def main(args):
    if not 1 <= len(args) <= 3:
        print(USAGE)
        return 1
    try:
        vals = [num(a) for a in args]
    except ValueError:
        print("seq: not a number: " + " ".join(args))
        return 1
    first, step, last = 1, 1, vals[-1]
    if len(vals) >= 2:
        first = vals[0]
    if len(vals) == 3:
        step = vals[1]
    if step == 0:
        print("seq: the step cannot be 0")
        return 1
    if abs((last - first) / step) > 100000:
        print("seq: too many numbers (at most 100000)")
        return 1
    x = first
    k = 0
    while (step > 0 and x <= last) or (step < 0 and x >= last):
        print(x)
        k += 1
        x = first + k * step
    return 0


sys.exit(main(sys.argv[1:]))
