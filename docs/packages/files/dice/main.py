# dice - roll dice or flip a coin. MiniLinux package.
#   dice          one six-sided die
#   dice 3d6      three six-sided dice (up to 20 dice, 2-100 sides)
#   dice coin     heads or tails
import random
import sys


def main():
    arg = sys.argv[1].lower() if len(sys.argv) > 1 else "1d6"
    if arg == "coin":
        print("The coin says: " + random.choice(("heads", "tails")))
        return
    try:
        n, sides = arg.split("d")
        n = int(n) if n else 1
        sides = int(sides)
        assert 1 <= n <= 20 and 2 <= sides <= 100
    except (ValueError, AssertionError):
        print("usage: dice [NdS] | dice coin   (e.g. dice 2d6)")
        sys.exit(2)
    rolls = [random.randint(1, sides) for _ in range(n)]
    print("%s: %s = %d" % (arg, " + ".join(str(r) for r in rolls), sum(rolls)))


main()
