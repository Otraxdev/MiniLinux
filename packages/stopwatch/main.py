# stopwatch - Enter records a lap, q (then Enter) stops. MiniLinux package.
import time

try:
    ticks = time.ticks_ms  # MicroPython

    def diff(a, b):
        return time.ticks_diff(a, b)
except AttributeError:  # other Pythons
    def ticks():
        return int(time.time() * 1000)

    def diff(a, b):
        return a - b


def fmt(ms):
    s, ms = divmod(ms, 1000)
    m, s = divmod(s, 60)
    return "%02d:%02d.%03d" % (m, s, ms)


def main():
    print("Stopwatch running. Enter = lap, q + Enter = stop.")
    start = last = ticks()
    lap = 0
    while True:
        try:
            k = input().strip().lower()
        except EOFError:
            k = "q"
        now = ticks()
        if k == "q":
            break
        lap += 1
        print("Lap %d  %s   (total %s)" % (lap, fmt(diff(now, last)), fmt(diff(now, start))))
        last = now
    print("Total  %s" % fmt(diff(ticks(), start)))


try:
    main()
except KeyboardInterrupt:
    print()
