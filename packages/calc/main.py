# calc - evaluate an arithmetic expression. MiniLinux package.
#   calc "(2+3)*4"      or just calc for a prompt (q quits)
# Supports + - * / % ^ (power), parentheses and decimals. It reads numbers and
# operators only: it never runs the text as Python code.
import sys


class CalcError(Exception):
    pass


def tokens(s):
    out, i = [], 0
    while i < len(s):
        ch = s[i]
        if ch in " \t":
            i += 1
        elif ch in "0123456789.":
            j = i
            while j < len(s) and s[j] in "0123456789.":
                j += 1
            try:
                out.append(float(s[i:j]))
            except ValueError:
                raise CalcError("bad number " + s[i:j])
            i = j
        elif ch in "+-*/%^()":
            out.append(ch)
            i += 1
        else:
            raise CalcError("unexpected character " + ch)
    return out


class Parser:
    def __init__(self, toks):
        self.t, self.i = toks, 0

    def peek(self):
        return self.t[self.i] if self.i < len(self.t) else None

    def take(self):
        v = self.peek()
        self.i += 1
        return v

    def expr(self):  # sum := term (("+"|"-") term)*
        v = self.term()
        while self.peek() in ("+", "-"):
            v = v + self.term() if self.take() == "+" else v - self.term()
        return v

    def term(self):  # term := unary (("*"|"/"|"%") unary)*
        v = self.unary()
        while self.peek() in ("*", "/", "%"):
            op, w = self.take(), self.unary()
            if op != "*" and w == 0:
                raise CalcError("division by zero")
            v = v * w if op == "*" else v / w if op == "/" else v % w
        return v

    def unary(self):  # unary := "-" unary | power
        if self.peek() == "-":
            self.take()
            return -self.unary()
        if self.peek() == "+":
            self.take()
            return self.unary()
        return self.power()

    def power(self):  # power := atom ("^" unary)?
        v = self.atom()
        if self.peek() == "^":
            self.take()
            e = self.unary()
            if abs(e) > 1000:
                raise CalcError("exponent too large")
            try:
                v = v ** e
            except (OverflowError, ZeroDivisionError, ValueError):
                raise CalcError("result out of range")
        return v

    def atom(self):
        t = self.take()
        if isinstance(t, float):
            return t
        if t == "(":
            v = self.expr()
            if self.take() != ")":
                raise CalcError("missing )")
            return v
        raise CalcError("expected a number")


def calc(s):
    p = Parser(tokens(s))
    if p.peek() is None:
        raise CalcError("empty expression")
    v = p.expr()
    if p.peek() is not None:
        raise CalcError("unexpected " + str(p.peek()))
    if isinstance(v, complex):
        raise CalcError("result is not a real number")
    if v == int(v) and abs(v) < 1e15:
        return str(int(v))
    return "%.10g" % v


def main():
    if len(sys.argv) > 1:
        try:
            print(calc(" ".join(sys.argv[1:])))
        except CalcError as e:
            print("calc: " + str(e))
            sys.exit(1)
        return
    print("calc - type an expression, q quits")
    while True:
        try:
            s = input("> ").strip()
        except EOFError:
            return
        if s == "q":
            return
        if s:
            try:
                print(calc(s))
            except CalcError as e:
                print("calc: " + str(e))


try:
    main()
except KeyboardInterrupt:
    print()
