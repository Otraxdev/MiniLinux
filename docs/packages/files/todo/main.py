# todo - a small to-do list kept in /root/.todo. MiniLinux package.
#   todo                 show the list
#   todo add TEXT        add an item
#   todo done N          remove item N
#   todo clear           remove everything
import sys

FILE = "/root/.todo"


def load():
    try:
        with open(FILE) as f:
            return [line.rstrip("\n") for line in f if line.strip()]
    except OSError:
        return []


def save(items):
    with open(FILE, "w") as f:
        for it in items:
            f.write(it + "\n")


def show(items):
    if not items:
        print("Nothing to do. Add something: todo add buy milk")
    for i, it in enumerate(items):
        print("%d. %s" % (i + 1, it))


def main():
    args = sys.argv[1:]
    items = load()
    if not args or args[0] == "list":
        show(items)
    elif args[0] == "add" and len(args) > 1:
        text = " ".join(args[1:]).replace("\n", " ")[:120]
        items.append(text)
        save(items)
        print("Added %d. %s" % (len(items), text))
    elif args[0] == "done" and len(args) == 2:
        try:
            n = int(args[1])
            assert 1 <= n <= len(items)
        except (ValueError, AssertionError):
            print("todo: no item %s" % args[1])
            sys.exit(1)
        print("Done: " + items.pop(n - 1))
        save(items)
    elif args[0] == "clear":
        save([])
        print("List cleared.")
    else:
        print("usage: todo | todo add TEXT | todo done N | todo clear")
        sys.exit(2)


main()
