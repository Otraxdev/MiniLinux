# tictactoe - you are X, the board is O. Squares are numbered 1-9. MiniLinux package.
import random

LINES = ((0, 1, 2), (3, 4, 5), (6, 7, 8), (0, 3, 6), (1, 4, 7), (2, 5, 8), (0, 4, 8), (2, 4, 6))


def ask(prompt):
    try:
        return input(prompt)
    except EOFError:
        raise SystemExit(0)


def show(b):
    for r in range(3):
        print(" " + " | ".join(b[3 * r + c] if b[3 * r + c] != " " else str(3 * r + c + 1) for c in range(3)))
        if r < 2:
            print("---+---+---")


def winner(b):
    for a, c, d in LINES:
        if b[a] != " " and b[a] == b[c] == b[d]:
            return b[a]
    return None


def finishing_move(b, who):
    for a, c, d in LINES:
        cells = (b[a], b[c], b[d])
        if cells.count(who) == 2 and cells.count(" ") == 1:
            return (a, c, d)[cells.index(" ")]
    return None


def board_move(b):
    m = finishing_move(b, "O")
    if m is None:
        m = finishing_move(b, "X")
    if m is None and b[4] == " ":
        m = 4
    if m is None:
        m = random.choice([i for i in range(9) if b[i] == " "])
    return m


def main():
    b = [" "] * 9
    print("TIC-TAC-TOE: you are X. Type a square number. (q quits)")
    while True:
        show(b)
        t = ask("Your move: ").strip()
        if t == "q":
            return
        if len(t) != 1 or t not in "123456789" or b[int(t) - 1] != " ":
            print("Pick a free square 1-9.")
            continue
        b[int(t) - 1] = "X"
        if winner(b) or " " not in b:
            break
        b[board_move(b)] = "O"
        if winner(b) or " " not in b:
            break
    show(b)
    w = winner(b)
    print("You win!" if w == "X" else "I win!" if w == "O" else "Draw.")


try:
    main()
except KeyboardInterrupt:
    print()
