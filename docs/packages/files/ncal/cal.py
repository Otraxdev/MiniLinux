# cal for MiniLinux: show a calendar for a month or a whole year.
import sys
import time

NAMES = ("January", "February", "March", "April", "May", "June", "July", "August", "September",
         "October", "November", "December")
HEAD = "Su Mo Tu We Th Fr Sa"


def leap(y):
    return y % 4 == 0 and (y % 100 != 0 or y % 400 == 0)


def days_in(m, y):
    return 29 if m == 2 and leap(y) else (31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31)[m - 1]


def weekday(y, m, d):
    # 0 = Sunday (Gregorian calendar)
    t = (0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4)
    if m < 3:
        y -= 1
    return (y + y // 4 - y // 100 + y // 400 + t[m - 1] + d) % 7


def center(s, w):
    left = (w - len(s)) // 2
    return " " * left + s + " " * (w - len(s) - left)


def month_lines(m, y, title):
    out = [center(title, 20), HEAD]
    row = "   " * weekday(y, m, 1)
    for d in range(1, days_in(m, y) + 1):
        row += "%2d " % d
        if len(row) >= 21:
            out.append(row[:-1])
            row = ""
    if row:
        out.append(row[:-1] + " " * (20 - len(row) + 1))
    while len(out) < 8:
        out.append(" " * 20)
    return out


def main(args):
    try:
        nums = [int(a) for a in args]
    except ValueError:
        print("usage: cal [[MONTH] YEAR]   e.g. cal 12 2026   or   cal 2026")
        return 1
    if not nums:
        now = time.localtime()
        if now[0] < 2024:
            print("cal: this board does not know the date (no internet clock yet).")
            print("Try: cal MONTH YEAR, e.g. cal 12 2026")
            return 1
        nums = [now[1], now[0]]
    if len(nums) > 2:
        print("usage: cal [[MONTH] YEAR]")
        return 1
    y = nums[-1]
    if not 1 <= y <= 9999:
        print("cal: %d is not a year (1-9999)" % y)
        return 1
    if len(nums) == 2:
        m = nums[0]
        if not 1 <= m <= 12:
            print("cal: %d is not a month (1-12)" % m)
            return 1
        for line in month_lines(m, y, "%s %d" % (NAMES[m - 1], y)):
            if line.strip():
                print(line.rstrip())
        return 0
    print(center(str(y), 64).rstrip())
    print()
    for q in range(4):
        blocks = [month_lines(m, y, NAMES[m - 1]) for m in range(q * 3 + 1, q * 3 + 4)]
        for k in range(8):
            line = "  ".join(b[k] for b in blocks).rstrip()
            if line or k < 7:
                print(line)
    return 0


sys.exit(main(sys.argv[1:]))
