# guess - find the secret number from 1 to 100. MiniLinux package.
import random


def ask(prompt):
    try:
        return input(prompt)
    except EOFError:
        raise SystemExit(0)


def main():
    secret = random.randint(1, 100)
    tries = 0
    print("I am thinking of a number from 1 to 100. (q quits)")
    while True:
        t = ask("Your guess: ").strip()
        if t == "q":
            print("It was %d." % secret)
            return
        try:
            n = int(t)
        except ValueError:
            n = 0
        if not 1 <= n <= 100:
            print("Please type a number from 1 to 100.")
            continue
        tries += 1
        if n < secret:
            print("Higher.")
        elif n > secret:
            print("Lower.")
        else:
            print("Got it in %d tries!" % tries)
            return


try:
    main()
except KeyboardInterrupt:
    print()
