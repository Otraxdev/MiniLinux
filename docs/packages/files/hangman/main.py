# hangman - guess the word one letter at a time. MiniLinux package.
import random

WORDS = ("python", "linux", "kernel", "terminal", "network", "router", "keyboard", "monitor",
         "battery", "circuit", "voltage", "antenna", "wireless", "browser", "package", "install",
         "folder", "editor", "compile", "memory", "processor", "sensor", "display", "signal",
         "pixel", "button", "server", "client", "packet", "binary", "hexagon", "rocket",
         "planet", "galaxy", "comet", "volcano", "island", "jungle", "desert", "glacier",
         "pumpkin", "noodle", "pancake", "biscuit", "lemonade", "giraffe", "penguin", "dolphin")

STAGES = (
    ("", "", "", ""),
    ("", "", "", "  ====="),
    ("   |", "   |", "   |", "  ====="),
    ("   +---+", "   |", "   |", "  ====="),
    ("   +---+", "   |   O", "   |", "  ====="),
    ("   +---+", "   |   O", "   |  /|\\", "  ====="),
    ("   +---+", "   |   O", "   |  /|\\", "  ===/=\\"),
)


def ask(prompt):
    try:
        return input(prompt)
    except EOFError:
        raise SystemExit(0)


def main():
    word = random.choice(WORDS)
    guessed = []
    misses = 0
    print("HANGMAN - guess the word. You may miss %d times. (q quits)" % (len(STAGES) - 1))
    while True:
        for line in STAGES[misses]:
            print(line)
        shown = " ".join(c if c in guessed else "_" for c in word)
        print("\n  " + shown + "\n")
        if all(c in guessed for c in word):
            print("You win! The word was %s." % word)
            return
        if misses == len(STAGES) - 1:
            print("You lose. The word was %s." % word)
            return
        g = ask("Letter: ").strip().lower()
        if g == "q":
            print("The word was %s." % word)
            return
        if len(g) != 1 or not ("a" <= g <= "z"):
            print("Type one letter a-z.")
            continue
        if g in guessed:
            print("You already tried %s." % g)
            continue
        guessed.append(g)
        if g not in word:
            misses += 1
            print("No %s in the word." % g)


try:
    main()
except KeyboardInterrupt:
    print()
