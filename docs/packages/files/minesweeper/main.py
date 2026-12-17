# minesweeper - clear the field without hitting a mine. MiniLinux package.
#   r ROW COL   reveal a square      f ROW COL   flag / unflag      q   quit
import random

SIZE = 8
MINES = 10


def ask(prompt):
    try:
        return input(prompt)
    except EOFError:
        raise SystemExit(0)


def neighbours(r, c):
    for dr in (-1, 0, 1):
        for dc in (-1, 0, 1):
            rr, cc = r + dr, c + dc
            if (dr or dc) and 0 <= rr < SIZE and 0 <= cc < SIZE:
                yield rr, cc


def place(first):
    cells = [(r, c) for r in range(SIZE) for c in range(SIZE) if (r, c) != first]
    mines = set()
    while len(mines) < MINES:
        mines.add(random.choice(cells))
    return mines


def show(shown, flags, mines, all_visible):
    print("    " + " ".join(str(c + 1) for c in range(SIZE)))
    for r in range(SIZE):
        row = []
        for c in range(SIZE):
            if (r, c) in shown or (all_visible and (r, c) in mines):
                if (r, c) in mines:
                    row.append("*")
                else:
                    n = sum(1 for p in neighbours(r, c) if p in mines)
                    row.append(str(n) if n else ".")
            else:
                row.append("F" if (r, c) in flags else "#")
        print(" %d  %s" % (r + 1, " ".join(row)))


def reveal(start, shown, mines):
    todo = [start]
    while todo:
        p = todo.pop()
        if p in shown:
            continue
        shown.add(p)
        if not any(q in mines for q in neighbours(*p)):
            todo.extend(q for q in neighbours(*p) if q not in shown)


def main():
    shown, flags, mines = set(), set(), None
    print("MINESWEEPER %dx%d, %d mines. r ROW COL reveals, f ROW COL flags, q quits." % (SIZE, SIZE, MINES))
    while True:
        show(shown, flags, mines or set(), False)
        parts = ask("> ").split()
        if parts and parts[0] == "q":
            return
        try:
            cmd, r, c = parts[0], int(parts[1]) - 1, int(parts[2]) - 1
            assert cmd in ("r", "f") and 0 <= r < SIZE and 0 <= c < SIZE
        except (IndexError, ValueError, AssertionError):
            print("Type r ROW COL or f ROW COL, e.g. r 3 4")
            continue
        p = (r, c)
        if cmd == "f":
            if p in flags:
                flags.discard(p)
            elif p not in shown:
                flags.add(p)
            continue
        if p in flags:
            print("That square is flagged; unflag it first.")
            continue
        if mines is None:
            mines = place(p)
        if p in mines:
            show(shown, flags, mines, True)
            print("BOOM! You hit a mine.")
            return
        reveal(p, shown, mines)
        if len(shown) == SIZE * SIZE - MINES:
            show(shown, flags, mines, True)
            print("You cleared the field!")
            return


try:
    main()
except KeyboardInterrupt:
    print()
