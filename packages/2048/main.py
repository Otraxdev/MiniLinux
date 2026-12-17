# 2048 - slide tiles with w a s d (then Enter); equal tiles merge. MiniLinux package.
import random


def ask(prompt):
    try:
        return input(prompt)
    except EOFError:
        raise SystemExit(0)


def add_tile(g):
    free = [(r, c) for r in range(4) for c in range(4) if g[r][c] == 0]
    if free:
        r, c = random.choice(free)
        g[r][c] = 4 if random.randint(1, 10) == 1 else 2


def slide_row(row):
    tiles = [v for v in row if v]
    out, gained, i = [], 0, 0
    while i < len(tiles):
        if i + 1 < len(tiles) and tiles[i] == tiles[i + 1]:
            out.append(tiles[i] * 2)
            gained += tiles[i] * 2
            i += 2
        else:
            out.append(tiles[i])
            i += 1
    return out + [0] * (4 - len(out)), gained


def move(g, key):
    # Turn every move into "slide left" on rows read in the right order.
    def rows():
        if key == "a":
            return [[(r, c) for c in range(4)] for r in range(4)]
        if key == "d":
            return [[(r, c) for c in range(3, -1, -1)] for r in range(4)]
        if key == "w":
            return [[(r, c) for r in range(4)] for c in range(4)]
        return [[(r, c) for r in range(3, -1, -1)] for c in range(4)]

    moved, gained = False, 0
    for cells in rows():
        new, g2 = slide_row([g[r][c] for r, c in cells])
        gained += g2
        for (r, c), v in zip(cells, new):
            if g[r][c] != v:
                moved = True
                g[r][c] = v
    return moved, gained


def can_move(g):
    for r in range(4):
        for c in range(4):
            if g[r][c] == 0:
                return True
            if c < 3 and g[r][c] == g[r][c + 1]:
                return True
            if r < 3 and g[r][c] == g[r + 1][c]:
                return True
    return False


def show(g, score):
    print("Score: %d" % score)
    for row in g:
        print(" ".join(("%5d" % v) if v else "    ." for v in row))


def main():
    g = [[0] * 4 for _ in range(4)]
    add_tile(g)
    add_tile(g)
    score, won = 0, False
    print("2048: w=up a=left s=down d=right, then Enter. q quits.")
    while True:
        show(g, score)
        if not can_move(g):
            print("No moves left. Game over.")
            return
        k = ask("> ").strip().lower()
        if k == "q":
            return
        if k not in ("w", "a", "s", "d"):
            print("Use w, a, s or d.")
            continue
        moved, gained = move(g, k)
        score += gained
        if moved:
            add_tile(g)
        if not won and any(2048 in row for row in g):
            won = True
            print("You made 2048! Keep going if you like.")


try:
    main()
except KeyboardInterrupt:
    print()
