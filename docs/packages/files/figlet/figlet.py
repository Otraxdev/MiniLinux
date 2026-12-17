# figlet for MiniLinux: print text as big letters. Own 5-row font.
import sys

FONT = {
    "A": " ## |#  #|####|#  #|#  #", "B": "### |#  #|### |#  #|### ", "C": " ###|#   |#   |#   | ###",
    "D": "### |#  #|#  #|#  #|### ", "E": "####|#   |### |#   |####", "F": "####|#   |### |#   |#   ",
    "G": " ###|#   |# ##|#  #| ###", "H": "#  #|#  #|####|#  #|#  #", "I": "###| # | # | # |###",
    "J": "  ##|   #|   #|#  #| ## ", "K": "#  #|# # |##  |# # |#  #", "L": "#   |#   |#   |#   |####",
    "M": "#   #|## ##|# # #|#   #|#   #", "N": "#   #|##  #|# # #|#  ##|#   #",
    "O": " ## |#  #|#  #|#  #| ## ", "P": "### |#  #|### |#   |#   ", "Q": " ## |#  #|#  #|# ##| ###",
    "R": "### |#  #|### |# # |#  #", "S": " ###|#   | ## |   #|### ", "T": "#####|  #  |  #  |  #  |  #  ",
    "U": "#  #|#  #|#  #|#  #| ## ", "V": "#   #|#   #|#   #| # # |  #  ", "W": "#   #|#   #|# # #|## ##|#   #",
    "X": "#   #| # # |  #  | # # |#   #", "Y": "#   #| # # |  #  |  #  |  #  ", "Z": "####|   #|  # | #  |####",
    "0": " ## |# ##|####|## #| ## ", "1": " # |## | # | # |###", "2": "### |   #| ## |#   |####",
    "3": "### |   #| ## |   #|### ", "4": "#  #|#  #|####|   #|   #", "5": "####|#   |### |   #|### ",
    "6": " ## |#   |### |#  #| ## ", "7": "####|   #|  # | #  | #  ", "8": " ## |#  #| ## |#  #| ## ",
    "9": " ## |#  #| ###|   #| ## ", "!": "#|#|#| |#", "?": "### |   #| ## |    | #  ", ".": " | | | |#",
    ",": "  |  |  | #|# ", "-": "    |    |####|    |    ", ":": " |#| |#| ", "+": "   | # |###| # |   ",
    "/": "    #|   # |  #  | #   |#    ", "=": "    |####|    |####|    ", "(": " #|# |# |# | #", ")": "# | #| #| #|# ",
    "_": "    |    |    |    |####", "@": " ### |#   #|# ###|#    | ### ", "#": " # # |#####| # # |#####| # # ",
    "*": "     |# # #| ### |# # #|     ", " ": "  |  |  |  |  ",
}
WIDTH = 79


def glyph(c):
    return FONT.get(c.upper(), FONT["?"]).split("|")


def render(text):
    rows = [""] * 5
    for c in text:
        g = glyph(c)
        for k in range(5):
            rows[k] += g[k] + " "
    return [r.rstrip() for r in rows]


def main(args):
    if not args:
        print("usage: figlet TEXT   e.g. figlet Hello")
        return 1
    words = " ".join(args).split(" ")
    blocks = []
    line = ""
    for w in words:
        test = (line + " " + w) if line else w
        if line and len(render(test)[0]) > WIDTH and max(len(r) for r in render(test)) > WIDTH:
            blocks.append(line)
            line = w
        else:
            line = test
    blocks.append(line)
    for k, b in enumerate(blocks):
        if k:
            print()
        for r in render(b):
            print(r)
    return 0


sys.exit(main(sys.argv[1:]))
