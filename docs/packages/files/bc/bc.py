# bc for MiniLinux: a calculator with variables and exact decimals (own parser, no eval).
# A number is (digits, scale): value = digits / 10**scale, like real bc.
import sys

HELP = "Type sums like 2+3*4, x=5, x^2, sqrt(2). scale=N sets decimals for /. quit to exit."


class Err(Exception):
    pass


def tdiv(a, b):
    q = abs(a) // abs(b)
    return -q if (a < 0) != (b < 0) else q


def rescale(n, s):
    d, sc = n
    if s >= sc:
        return (d * 10 ** (s - sc), s)
    return (tdiv(d, 10 ** (sc - s)), s)


class Calc:
    def __init__(self):
        self.vars = {"scale": (0, 0)}

    def scale(self):
        return self.vars["scale"][0] // 10 ** self.vars["scale"][1]

    def add(self, a, b, sign):
        s = max(a[1], b[1])
        return (rescale(a, s)[0] + sign * rescale(b, s)[0], s)

    def mul(self, a, b):
        s = min(a[1] + b[1], max(self.scale(), a[1], b[1]))
        return rescale((a[0] * b[0], a[1] + b[1]), s)

    def div(self, a, b, s=None):
        if b[0] == 0:
            raise Err("divide by zero")
        s = self.scale() if s is None else s
        shift = s + b[1] - a[1]
        if shift >= 0:
            return (tdiv(a[0] * 10 ** shift, b[0]), s)
        return (tdiv(a[0], b[0] * 10 ** -shift), s)

    def mod(self, a, b):
        q = self.div(a, b)
        return self.add(a, self.mul_full(q, b), -1)

    def mul_full(self, a, b):
        return (a[0] * b[0], a[1] + b[1])

    def power(self, a, b):
        if b[1] and b[0] % 10 ** b[1]:
            raise Err("exponent must be a whole number")
        e = tdiv(b[0], 10 ** b[1])
        if abs(e) > 5000:
            raise Err("exponent too large")
        r = (1, 0)
        for _ in range(abs(e)):
            r = self.mul_full(r, a)
        if e < 0:
            return self.div((1, 0), r)
        return rescale(r, min(a[1] * e, max(self.scale(), a[1])))

    def sqrt(self, a):
        if a[0] < 0:
            raise Err("square root of a negative number")
        s = max(self.scale(), a[1])
        n = rescale(a, 2 * s)[0]
        x = n
        y = (x + 1) // 2
        while y < x:
            x = y
            y = (x + n // x) // 2
        return (x, s)

    # parser: tokens -> value
    def tokens(self, line):
        out = []
        i = 0
        while i < len(line):
            c = line[i]
            if c in " \t":
                i += 1
            elif c.isdigit() or c == ".":
                j = i
                while j < len(line) and (line[j].isdigit() or line[j] == "."):
                    j += 1
                t = line[i:j]
                if t.count(".") > 1 or t == ".":
                    raise Err("syntax error")
                whole, _, frac = t.partition(".")
                out.append(("n", (int((whole or "0") + frac), len(frac))))
                i = j
            elif "a" <= c <= "z":
                j = i
                while j < len(line) and ("a" <= line[j] <= "z" or line[j].isdigit() or line[j] == "_"):
                    j += 1
                out.append(("v", line[i:j]))
                i = j
            elif c in "+-*/%^()=":
                out.append(("o", c))
                i += 1
            else:
                raise Err("syntax error")
        return out

    def run(self, line):
        self.t = self.tokens(line)
        self.p = 0
        if not self.t:
            return None
        if len(self.t) > 2 and self.t[0][0] == "v" and self.t[1] == ("o", "="):
            name = self.t[0][1]
            self.p = 2
            v = self.expr()
            self.end()
            if name == "scale":
                if v[0] < 0:
                    raise Err("scale must be 0 or more")
                v = rescale(v, 0)
            self.vars[name] = v
            return None
        v = self.expr()
        self.end()
        return v

    def end(self):
        if self.p != len(self.t):
            raise Err("syntax error")

    def peek(self):
        return self.t[self.p] if self.p < len(self.t) else (None, None)

    def expr(self):
        v = self.term()
        while self.peek() in (("o", "+"), ("o", "-")):
            op = self.t[self.p][1]
            self.p += 1
            v = self.add(v, self.term(), 1 if op == "+" else -1)
        return v

    def term(self):
        v = self.power_expr()
        while self.peek() in (("o", "*"), ("o", "/"), ("o", "%")):
            op = self.t[self.p][1]
            self.p += 1
            r = self.power_expr()
            v = self.mul(v, r) if op == "*" else self.div(v, r) if op == "/" else self.mod(v, r)
        return v

    def power_expr(self):
        v = self.unary()
        if self.peek() == ("o", "^"):
            self.p += 1
            v = self.power(v, self.power_expr())
        return v

    def unary(self):
        if self.peek() == ("o", "-"):
            self.p += 1
            v = self.unary()
            return (-v[0], v[1])
        if self.peek() == ("o", "+"):
            self.p += 1
            return self.unary()
        return self.atom()

    def atom(self):
        k, v = self.peek()
        self.p += 1
        if k == "n":
            return v
        if k == "o" and v == "(":
            r = self.expr()
            if self.peek() != ("o", ")"):
                raise Err("syntax error")
            self.p += 1
            return r
        if k == "v":
            if v == "sqrt" and self.peek() == ("o", "("):
                return self.sqrt(self.atom())
            return self.vars.get(v, (0, 0))
        raise Err("syntax error")


def show(n):
    d, s = n
    sign = "-" if d < 0 else ""
    d = abs(d)
    if s == 0:
        return sign + str(d)
    text = str(d)
    if len(text) <= s:
        text = "0" * (s + 1 - len(text)) + text
    return sign + text[:-s] + "." + text[-s:]


def main(args):
    calc = Calc()
    lines = []
    for a in args:
        if a == "-l":
            calc.vars["scale"] = (20, 0)
            continue
        try:
            f = open(a)
            lines.extend(l.rstrip("\n") for l in f)
            f.close()
        except OSError:
            print("bc: " + a + ": No such file or directory")
            return 1
    k = 0
    while True:
        if k < len(lines):
            line = lines[k]
            k += 1
        else:
            try:
                line = input()
            except EOFError:
                return 0
        for stmt in line.split(";"):
            stmt = stmt.strip()
            if stmt in ("quit", "exit"):
                return 0
            if stmt == "help":
                print(HELP)
                continue
            try:
                v = calc.run(stmt)
                if v is not None:
                    print(show(v))
            except Err as e:
                print("error: " + str(e))
            except Exception:
                print("error: syntax error")


sys.exit(main(sys.argv[1:]))
