# jq for MiniLinux: pretty-print JSON files and pick values out of them.
# Own JSON reader so key order is kept (MicroPython dicts are not ordered).
import sys

USAGE = "usage: jq [-r] [-c] FILTER FILE   filters: .  .key  .a.b  .list[0]  .list[]  keys  length"


class Obj:
    def __init__(self, items):
        self.items = items  # list of (key, value)

    def get(self, k):
        for key, v in self.items:
            if key == k:
                return v
        return None


class Num:
    def __init__(self, text):
        self.text = text


class JsonError(Exception):
    pass


class Reader:
    def __init__(self, s):
        self.s = s
        self.i = 0

    def ws(self):
        while self.i < len(self.s) and self.s[self.i] in " \t\r\n":
            self.i += 1

    def fail(self, what):
        line = self.s.count("\n", 0, self.i) + 1
        raise JsonError(what + " at line %d" % line)

    def value(self, depth=0):
        if depth > 40:
            self.fail("nested too deep")
        self.ws()
        if self.i >= len(self.s):
            self.fail("unexpected end of file")
        c = self.s[self.i]
        if c == "{":
            self.i += 1
            items = []
            self.ws()
            if self.s[self.i:self.i + 1] == "}":
                self.i += 1
                return Obj(items)
            while True:
                self.ws()
                if self.s[self.i:self.i + 1] != "\"":
                    self.fail("expected a quoted key")
                k = self.string()
                self.ws()
                if self.s[self.i:self.i + 1] != ":":
                    self.fail("expected :")
                self.i += 1
                items.append((k, self.value(depth + 1)))
                self.ws()
                c = self.s[self.i:self.i + 1]
                self.i += 1
                if c == "}":
                    return Obj(items)
                if c != ",":
                    self.fail("expected , or }")
        if c == "[":
            self.i += 1
            out = []
            self.ws()
            if self.s[self.i:self.i + 1] == "]":
                self.i += 1
                return out
            while True:
                out.append(self.value(depth + 1))
                self.ws()
                c = self.s[self.i:self.i + 1]
                self.i += 1
                if c == "]":
                    return out
                if c != ",":
                    self.fail("expected , or ]")
        if c == "\"":
            return self.string()
        for word, val in (("true", True), ("false", False), ("null", None)):
            if self.s.startswith(word, self.i):
                self.i += len(word)
                return val
        j = self.i
        while j < len(self.s) and self.s[j] in "+-0123456789.eE":
            j += 1
        if j == self.i:
            self.fail("unexpected character " + c)
        text = self.s[self.i:j]
        try:
            float(text)
        except ValueError:
            self.fail("bad number " + text)
        self.i = j
        return Num(text)

    def string(self):
        self.i += 1
        out = ""
        esc = {"n": "\n", "t": "\t", "r": "\r", "b": "\b", "f": "\f", "/": "/", "\\": "\\", "\"": "\""}
        while True:
            if self.i >= len(self.s):
                self.fail("unterminated string")
            c = self.s[self.i]
            self.i += 1
            if c == "\"":
                return out
            if c == "\\":
                e = self.s[self.i:self.i + 1]
                self.i += 1
                if e == "u":
                    out += chr(int(self.s[self.i:self.i + 4], 16))
                    self.i += 4
                elif e in esc:
                    out += esc[e]
                else:
                    self.fail("bad escape")
            else:
                out += c


def quote(s):
    out = "\""
    for c in s:
        if c == "\"" or c == "\\":
            out += "\\" + c
        elif c == "\n":
            out += "\\n"
        elif c == "\t":
            out += "\\t"
        elif c == "\r":
            out += "\\r"
        elif ord(c) < 32:
            out += "\\u%04x" % ord(c)
        else:
            out += c
    return out + "\""


def dump(v, ind, compact):
    pad = "" if compact else "\n" + "  " * (ind + 1)
    end = "" if compact else "\n" + "  " * ind
    if isinstance(v, Obj):
        if not v.items:
            return "{}"
        sep = ":" if compact else ": "
        return "{" + ",".join(pad + quote(k) + sep + dump(x, ind + 1, compact) for k, x in v.items) + end + "}"
    if isinstance(v, list):
        if not v:
            return "[]"
        return "[" + ",".join(pad + dump(x, ind + 1, compact) for x in v) + end + "]"
    if v is True:
        return "true"
    if v is False:
        return "false"
    if v is None:
        return "null"
    if isinstance(v, Num):
        return v.text
    return quote(v)


def steps(f):
    # ".a.b[0][]" -> ["a", "b", 0, "[]"]
    if not f.startswith("."):
        raise ValueError
    out = []
    i = 1
    while i < len(f):
        if f[i] == ".":
            i += 1
        elif f[i] == "[":
            j = f.find("]", i)
            if j < 0:
                raise ValueError
            inner = f[i + 1:j]
            out.append("[]" if inner == "" else int(inner))
            i = j + 1
        else:
            j = i
            while j < len(f) and f[j] not in ".[":
                j += 1
            out.append(f[i:j])
            i = j
    return out


def apply(vals, step):
    out = []
    for v in vals:
        if step == "[]":
            if isinstance(v, Obj):
                out.extend(x for _, x in v.items)
            elif isinstance(v, list):
                out.extend(v)
            else:
                raise TypeError("cannot iterate over " + dump(v, 0, True))
        elif isinstance(step, int):
            if v is None:
                out.append(None)
            elif not isinstance(v, list):
                raise TypeError("cannot index with a number here")
            else:
                out.append(v[step] if -len(v) <= step < len(v) else None)
        else:
            if v is None:
                out.append(None)
            elif not isinstance(v, Obj):
                raise TypeError("cannot index " + dump(v, 0, True)[:30] + " with " + step)
            else:
                out.append(v.get(step))
    return out


def main(args):
    raw = compact = False
    rest = []
    for a in args:
        if a == "-r":
            raw = True
        elif a == "-c":
            compact = True
        else:
            rest.append(a)
    if len(rest) == 1:
        print("jq: no file given (MiniLinux has no pipes yet). Example: jq . data.json")
        return 2
    if len(rest) != 2:
        print(USAGE)
        return 2
    filt, name = rest
    try:
        f = open(name)
        text = f.read()
        f.close()
    except OSError:
        print("jq: " + name + ": No such file or directory")
        return 2
    try:
        r = Reader(text)
        data = r.value()
        r.ws()
        if r.i != len(text):
            r.fail("extra text after the JSON")
    except JsonError as e:
        print("jq: error: " + str(e))
        return 2
    try:
        if filt == "keys":
            if not isinstance(data, Obj):
                raise TypeError("keys needs an object")
            vals = [sorted(k for k, _ in data.items)]
        elif filt == "length":
            n = len(data.items) if isinstance(data, Obj) else len(data) if isinstance(data, (list, str)) else 0
            vals = [Num(str(n))]
        else:
            vals = [data]
            for s in steps(filt):
                vals = apply(vals, s)
    except ValueError:
        print("jq: bad filter: " + filt)
        print(USAGE)
        return 3
    except TypeError as e:
        print("jq: error: " + str(e))
        return 5
    for v in vals:
        print(v if raw and isinstance(v, str) else dump(v, 0, compact))
    return 0


sys.exit(main(sys.argv[1:]))
