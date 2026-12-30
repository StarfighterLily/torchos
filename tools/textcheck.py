#!/usr/bin/env python3
"""textcheck.py: the text tools, built for the host with the sanitizers, for tools/progcheck.py.

grep, sed, sort, uniq, head, tail, tee, tr, cut, seq, xd, fmt and join on
random text with random options, and cal for random dates: what each prints must be what a model of
it here, written from its manual page, prints. Arguments are ASCII, since
Windows gives a program its own encoding of them; scripts for sed are
files, so they needn't be.
"""
import re
import textwrap
from decimal import Decimal
from fractions import Fraction

CASES = 60      # of each tool

WORDS = ["a", "b", "ab", "A", "B", "foo", "10", "9", "-3", "2.5", "002", "", "x y", "é", "日本", "a\tb", ".", "a:b:c",
         ":", "abc abc", "\\", "aab"]
PATS = ["a", "^a", "b$", "^$", "a|b", "[0-9]+", "(a|b)+c?", ".", "x y", "a.*b", "^[^a]*$", "[a-c]b", "foo|^b", "[\t-a]b",
        "b*", "$", "(a)(b)?", "\\.", "[/a]", " +"]


def text(rnd, n=None, last=True):
    n = rnd.choice([0, 1, 3, 8, 30]) if n is None else n
    t = "".join(" ".join(rnd.choice(WORDS) for _ in range(rnd.randint(0, 4))) + "\n" for _ in range(n)).encode()
    return t[:-1] if last and t[-2:-1] not in (b"", b"\n") and rnd.random() < 0.2 else t


def lines(data):
    """without their newlines; the last may have none"""
    t = data.split(b"\n")
    return t[:-1] if t[-1] == b"" else t


def out(ls):
    return b"".join(s + b"\n" for s in ls)


class Case:
    """one run: what's typed, the files there are first, and the model's answer (and files after, and success)"""

    def __init__(self, args, want, stdin=b"", files=None, after=None, ok=True):
        self.args, self.want, self.stdin, self.files, self.after, self.ok = args, want, stdin, files or {}, after or {}, ok


def grep(rnd, f):
    pat = rnd.choice(PATS)
    o = {c for c in "chilnsv" if rnd.random() < 0.2}
    data = [text(rnd), text(rnd)] if rnd.random() < 0.02 else [text(rnd) for _ in range(rnd.choice([1, 1, 2]))]
    if rnd.random() < 0.05:
        data[0] = text(rnd, 20000)      # more than is read at once
    c = re.compile(pat.encode(), re.IGNORECASE if "i" in o else 0)
    named = len(data) > 1 and "h" not in o
    res, found = [], False
    for i, d in enumerate(data):
        pre = f(i).encode() + b":" if named else b""
        hit = [(n, s) for n, s in enumerate(lines(d), 1) if bool(c.search(s)) != ("v" in o)]
        found |= bool(hit)
        if "s" in o:
            continue
        if "l" in o:
            res += [f(i).encode()] if hit else []
        elif "c" in o:
            res.append(pre + b"%d" % len(hit))
        else:
            res += [pre + (b"%d:" % n if "n" in o else b"") + s for n, s in hit]
    args = ["-" + x for x in sorted(o)] + rnd.choice([[pat], ["-e", pat]])
    if pat == "a|b" and args[-2:-1] == ["-e"]:
        args[-1:] = ["a", "-e", "b"]
    if len(data) == 1 and "l" not in o and rnd.random() < 0.5:
        return Case(args, out(res), data[0], ok=found)
    return Case(args + [f(i) for i in range(len(data))], out(res), files={f(i): d for i, d in enumerate(data)}, ok=found)


def decimal(s):
    m = re.match(rb"[ \t]*([-+]?)(\d*)\.?(\d*)", s)
    if not m[2] and not m[3]:
        return Fraction(0)
    v = Fraction(Decimal((m[2] or b"0").decode() + "." + (m[3] or b"0").decode()))
    return -v if m[1] == b"-" else v


class Backwards:
    def __init__(self, v):
        self.v = v

    def __lt__(self, o):
        return o.v < self.v

    def __eq__(self, o):
        return o.v == self.v


def sort(rnd, f):
    glob = {c for c in "fnr" if rnd.random() < 0.3}
    u = rnd.random() < 0.3
    sep = rnd.choice([None, ":"])
    args = ["-" + c for c in sorted(glob)] + (["-u"] if u else []) + (["-t", sep] if sep else [])
    keys = []
    for _ in range(rnd.choice([0, 0, 1, 1, 2])):
        a, c = rnd.randint(1, 3), rnd.choice([None, 1, 2])
        b, d = rnd.choice([(None, None), (rnd.randint(1, 3), rnd.choice([None, 1, 2]))])
        own = {x for x in "fnr" if rnd.random() < 0.2}
        args += ["-k", f"{a}" + (f".{c}" if c else "") + "".join(sorted(own)) +
                 (f",{b}" + (f".{d}" if d else "") if b else "")]
        keys.append((a, c or 1, b, d, own or glob))

    def field(s, n):
        """where field n of the line starts and ends"""
        at = [(m.start(), m.end()) for m in re.finditer(r"[^ \t]+" if sep is None else f"[^{sep}]*(?={sep}|$)", s)]
        if sep:
            at, p = [], 0
            for w in s.split(sep):
                at.append((p, p + len(w)))
                p += len(w) + 1
        return at[n - 1] if n <= len(at) else (len(s), len(s))

    def key(s):
        s = s.decode()
        k = []
        for a, c, b, d, how in keys or [(None, 1, None, None, glob)]:
            t = s
            if a:
                x = field(s, a)
                y = field(s, b) if b else None
                e = len(s) if not b else min(y[1], y[0] + d) if d else y[1]
                t = s[min(x[1], x[0] + c - 1):e]
            t = t.encode()
            v = decimal(t) if "n" in how else t.upper() if "f" in how else t
            k.append(Backwards(v) if "r" in how else v)
        return k
    data = b"".join(rnd.choice([":", " ", "  "]).join(rnd.choice(["a", "b", "B", "10", "9", "-1", "", "é1", "0.50", "ab"])
                    for _ in range(rnd.randint(0, 4))).encode() + b"\n" for _ in range(rnd.choice([0, 1, 2, 7, 60])))
    res = sorted(lines(data), key=key)
    if u:
        res = [s for i, s in enumerate(res) if i == 0 or key(s) != key(res[i - 1])]
    if rnd.random() < 0.2:
        ls = lines(data)
        good = all(not key(b) < key(a) and not (u and key(a) == key(b)) for a, b in zip(ls, ls[1:]))
        return Case(["-c"] + args, b"", data, ok=good)
    if rnd.random() < 0.2:
        return Case(args + ["-o", f(0), f(0)], b"", files={f(0): data}, after={f(0): out(res)})
    return Case(args, out(res), data)


def uniq(rnd, f):
    data = b"".join(rnd.choice([b"a\n", b"b\n", b"\n", b"ab\n"]) for _ in range(rnd.randint(0, 15)))
    o = rnd.choice(["", "c", "d", "u"])
    runs = []
    for s in lines(data):
        if runs and runs[-1][1] == s:
            runs[-1][0] += 1
        else:
            runs.append([1, s])
    res = [(b"%4d " % n if o == "c" else b"") + s for n, s in runs if not (o == "d" and n == 1 or o == "u" and n > 1)]
    return Case(["-" + o] if o else [], out(res), data)


def several(rnd, f, args, model):
    """head and tail: of standard input, or of files, with their names if there are more than one"""
    data = [text(rnd, rnd.choice([None, None, 4000])) for _ in range(rnd.choice([1, 1, 2]))]
    if len(data) == 1 and rnd.random() < 0.5:
        return Case(args, model(data[0]), data[0])
    want = b"\n".join((b"==> %s <==\n" % f(i).encode() if len(data) > 1 else b"") + model(d) for i, d in enumerate(data))
    return Case(args + [f(i) for i in range(len(data))], want, files={f(i): d for i, d in enumerate(data)})


def head(rnd, f):
    n = rnd.randint(0, 12)
    if rnd.random() < 0.3:
        return several(rnd, f, ["-c", str(n * 900)], lambda d: d[:n * 900])
    if rnd.random() < 0.3:
        return several(rnd, f, [], lambda d: b"".join(d.splitlines(True)[:10]))
    return several(rnd, f, rnd.choice([["-n", str(n)], [f"-{n}"]]), lambda d: b"".join(re.findall(rb"[^\n]*\n|[^\n]+$", d)[:n]))


def tail(rnd, f):
    n = rnd.choice([0, 1, 2, 5, 12, 2500])
    ls = lambda d: re.findall(rb"[^\n]*\n|[^\n]+$", d)      # noqa: E731
    r = rnd.random()
    if r < 0.2:
        return several(rnd, f, ["-c", str(n * 9)], lambda d: d[max(0, len(d) - n * 9):])
    if r < 0.4:
        return several(rnd, f, ["-c", f"+{n * 9}"], lambda d: d[max(n * 9 - 1, 0):])
    if r < 0.7:
        return several(rnd, f, rnd.choice([["-n", f"+{n}"], [f"+{n}"]]), lambda d: b"".join(ls(d)[max(n - 1, 0):]))
    return several(rnd, f, rnd.choice([["-n", str(n)], [f"-{n}"]]), lambda d: b"".join(ls(d)[-n:] if n else []))


def tee(rnd, f):
    data, was = text(rnd), text(rnd)
    a = rnd.random() < 0.5
    return Case((["-a"] if a else []) + [f(0), f(1)], data, data, {f(0): was},
                {f(0): was + data if a else data, f(1): data})


def tr(rnd, f):
    data = text(rnd)
    s = data.decode()
    low, up = "abcdefghijklmnopqrstuvwxyz", "ABCDEFGHIJKLMNOPQRSTUVWXYZ"

    def squeeze(t, of):
        return re.sub("([" + re.escape(of) + "])\\1+", r"\1", t)
    args, want = rnd.choice([
        (["a-z", "A-Z"], s.translate(str.maketrans(low, up))),
        (["abc", "x"], s.translate(str.maketrans("abc", "xxx"))),
        (["-d", "ab"], s.replace("a", "").replace("b", "")),
        (["-cd", "a-z\\n"], re.sub("[^a-z\n]", "", s)),
        (["-cs", "a-z", "\\n"], squeeze(re.sub("[^a-z]", "\n", s), "\n")),
        (["-s", "a "], squeeze(s, "a ")),
        (["-s", "ab", "xx"], squeeze(re.sub("[ab]", "x", s), "x")),
        (["-ds", "a", "b"], squeeze(s.replace("a", ""), "b")),
        (["\\n\\t", ",\\\\"], s.replace("\n", ",").replace("\t", "\\")),
        (["\\141", "\\-"], s.replace("a", "-")),
    ])
    want = want.encode()
    if args == ["a-z", "A-Z"]:
        # what isn't UTF-8 is as it was
        data, want = data + b"\xff\xe6\x97a", want + b"\xff\xe6\x97A"
    return Case(args, want, data)


def cut(rnd, f):
    data = text(rnd)
    items = [(a, rnd.choice([a, a + 1, None])) for a in (rnd.randint(1, 5) for _ in range(rnd.randint(1, 3)))]
    spec = ",".join(f"{a}" if b == a else f"{a}-{b or ''}" for a, b in items)
    if rnd.random() < 0.2:
        items, spec = [(1, 2)], "-2"
    want = lambda n: any(a <= n and (b is None or n <= b) for a, b in items)    # noqa: E731
    pick = lambda t: [x for n, x in enumerate(t, 1) if want(n)]                 # noqa: E731
    how = rnd.choice("bcff")
    if how == "b":
        return Case(["-b", spec], out(bytes(pick(s)) for s in lines(data)), data)
    if how == "c":
        return Case(["-c", spec], out("".join(pick(s.decode())).encode() for s in lines(data)), data)
    sep, sflag = rnd.choice([None, ":", " "]), rnd.random() < 0.4
    d = (sep or "\t").encode()
    res = []
    for s in lines(data):
        if d in s:
            res.append(d.join(pick(s.split(d))))
        elif not sflag:
            res.append(s)
    return Case((["-d", sep] if sep else []) + (["-s"] if sflag else []) + ["-f", spec], out(res), data)


def seq(rnd, f):
    a = [rnd.choice(["1", "5", "-3", "0.5", "10", "0", "-1.25", "2.0", "100", ".1", "-20", "007"])
         for _ in range(rnd.randint(1, 3))]
    v = [Decimal(x) for x in a]
    first, step, last = v[0] if len(v) > 1 else Decimal(1), v[1] if len(v) > 2 else Decimal(1), v[-1]
    if step == 0:
        return Case(a, b"", ok=False)
    places = max(len(x.partition(".")[2]) for x in a[:-1]) if len(a) > 1 else 0
    w = rnd.random() < 0.4

    def show(x):
        scaled = abs(x).scaleb(places)
        n = int(scaled)     # last may have more places than are shown
        s = str(n).zfill(places + 1)
        return ("-" if x < 0 else "") + (s[:-places] + "." + s[-places:] if places else s)
    res = []
    x = first
    while x <= last if step > 0 else x >= last:
        res.append(show(x))
        x += step
    if w:
        width = max(len(show(first)), len(show(last)))
        res = [s.zfill(width) for s in res]
    return Case((["-w"] if w else []) + a, out(s.encode() for s in res))


def xd(rnd, f):
    data = [bytes(rnd.choice([rnd.randrange(256), 0, 65]) for _ in range(rnd.randint(0, 50))) +
            bytes(rnd.choice([0, 16, 100])) for _ in range(rnd.choice([1, 2]))]
    d = b"".join(data)
    res, last, star = [], None, False
    for i in range(0, len(d), 16):
        s = d[i:i + 16]
        if s == last:
            res += [] if star else ["*"]
            star = True
            continue
        last, star = s, False
        h = [f"{b:02X}" for b in s] + ["  "] * (16 - len(s))
        res.append(f"{i:07X}  {' '.join(h[:8])}  {' '.join(h[8:])}  " + "".join(chr(b) if 32 <= b < 127 else "." for b in s))
    res.append(f"{len(d):07X}")
    return Case([f(i) for i in range(len(data))], out(s.encode() for s in res), files={f(i): x for i, x in enumerate(data)})


def fmt(rnd, f):
    width, j = rnd.choice([1, 10, 30, 70]), rnd.random() < 0.3
    ls = [rnd.choice(["", "", "  ", "\t"]) + rnd.choice([" ", "  "]).join(rnd.choice(["a", "bb", "ééé", "long-word", "x"])
          for _ in range(rnd.randint(0, 12))) for _ in range(rnd.randint(0, 12))]
    res, para, indent = [], [], None

    def end():
        if para:
            wide = len(indent.expandtabs(8))
            t = textwrap.wrap(" ".join(para), max(width - wide, 1), break_long_words=False, break_on_hyphens=False)
            res.extend(indent + s for s in t)
            para.clear()
    for s in ls:
        body = s.lstrip(" \t")
        if not body:
            end()
            res.append("")
            continue
        if j or s[:len(s) - len(body)] != indent:
            end()
            indent = s[:len(s) - len(body)]
        para += body.split()
    end()
    return Case((["-j"] if j else []) + (["-w", str(width)] if width != 70 else []), out(s.encode() for s in res),
                out(s.encode() for s in ls))


def join(rnd, f):
    sep, key = rnd.choice([None, ":"]), (rnd.choice([1, 1, 2]), rnd.choice([1, 1, 2]))
    alone = {n for n in (1, 2) if rnd.random() < 0.3}
    v = bool(alone) and rnd.random() < 0.4
    files, parsed = {}, []
    for i in (0, 1):
        rows = []
        for _ in range(rnd.randint(0, 7)):
            row = [rnd.choice(["x", "y1", "é"]) for _ in range(rnd.randint(1, 2))]
            row.insert(key[i] - 1, rnd.choice("abcd"))
            rows.append(row)
        rows.sort(key=lambda r: r[key[i] - 1])
        files[f(i)] = out((sep or rnd.choice([" ", "  "])).join(r).encode() for r in rows)
        parsed.append([(r[key[i] - 1], r[:key[i] - 1] + r[key[i]:]) for r in rows])
    res = []
    for k in sorted({k for p in parsed for k, _ in p}):
        x, y = ([r for q, r in p if q == k] for p in parsed)
        if x and y:
            res += [] if v else [[k] + a + b for a in x for b in y]
        else:
            res += [[k] + r for n, g in ((1, x), (2, y)) if n in alone for r in g]
    args = (["-t", sep] if sep else []) + [z for n in sorted(alone) for z in ("-v" if v else "-a", str(n))]
    args += [z for n in (0, 1) if key[n] != 1 for z in (f"-{n + 1}", str(key[n]))]
    return Case(args + [f(0), f(1)], out((sep or " ").join(r).encode() for r in res), files=files)


class Sed:
    """What sed(1) says. A command is (address, not, letter, the rest); { has its commands in it."""

    def __init__(self, prog, nflag, data):
        self.prog, self.nflag, self.input = prog, nflag, lines(data)
        self.n = 0
        self.hold = b""
        self.out = []
        self.later = []
        self.on = {}
        self.last = None
        self.stop = False

    def re(self, pat, multi=True):
        if pat != "":
            self.last = re.compile(pat.encode(), re.MULTILINE | re.DOTALL)
        return self.last

    def at(self, a):
        if a == "$":
            return self.n == len(self.input)
        if isinstance(a, int):
            return self.n == a
        return bool(self.re(a[1]).search(self.space))

    def chosen(self, c):
        adr = c[0]
        if adr is None:
            return True
        if not isinstance(adr, list):
            return self.at(adr)
        a, b = adr
        k = id(c)
        if self.on.get(k):
            if isinstance(b, int):
                if self.n >= b:
                    self.on[k] = False
                return self.n <= b or self.at(a)
            if self.at(b):
                self.on[k] = False
            return True
        if not self.at(a):
            return False
        self.on[k] = self.n < b if isinstance(b, int) else self.n < len(self.input) if b == "$" else True
        return True

    def show(self):
        self.out.append(self.space + b"\n")

    def flush(self):
        self.out += self.later
        self.later = []

    def read(self):
        """n and N: a line more, or the end"""
        if self.n == len(self.input):
            self.stop = True
            return None
        self.flush()
        self.n += 1
        return self.input[self.n - 1]

    def sub(self, pat, rep, g, nth):
        c = self.re(pat)
        n, did = 0, False
        res, p, end = [], 0, None
        while p <= len(self.space):
            m = c.search(self.space, p)
            if not m:
                break
            res.append(self.space[p:m.start()])
            p = m.end()
            if m.start() != p or p != end:
                n += 1
                if n == nth or n > nth and g:
                    res.append(b"".join(x if isinstance(x, bytes) else m[x] or b"" for x in rep))
                    did = True
                else:
                    res.append(m[0])
                end = p
                if did and not g:
                    break
            if m.start() == p:
                s = self.space[p:].decode()[:1].encode()
                res.append(s)
                p += max(len(s), 1)
        if did:
            self.space = b"".join(res) + self.space[p:]
        return did

    def block(self, cmds):
        """None to go on, or how the line ends: next, again (D), end"""
        for c in cmds:
            if self.chosen(c) == c[1]:
                continue
            k = c[2]
            if k == "{":
                r = self.block(c[3])
                if r:
                    return r
            elif k == "=":
                self.out.append(b"%d\n" % self.n)
            elif k == "a":
                self.later.append(c[3])
            elif k == "i":
                self.out.append(c[3])
            elif k == "c":
                if not isinstance(c[0], list) or c[1] or not self.on.get(id(c)):
                    self.out.append(c[3])
                return "next"
            elif k == "d":
                return "next"
            elif k == "D":
                if b"\n" not in self.space:
                    return "next"
                self.space = self.space.split(b"\n", 1)[1]
                return "again"
            elif k == "g":
                self.space = self.hold
            elif k == "G":
                self.space += b"\n" + self.hold
            elif k == "h":
                self.hold = self.space
            elif k == "H":
                self.hold += b"\n" + self.space
            elif k == "x":
                self.space, self.hold = self.hold, self.space
            elif k == "p":
                self.show()
            elif k == "P":
                self.out.append(self.space.split(b"\n", 1)[0] + b"\n")
            elif k == "q":
                self.stop = True
                return "end"
            elif k == "b":
                return "end"
            elif k in "nN":
                if k == "n" and self.n < len(self.input) and not self.nflag:
                    self.show()
                s = self.read()
                if s is None:
                    return "end"
                self.space = s if k == "n" else self.space + b"\n" + s
            elif k == "s":
                pat, rep, g, nth, p = c[3]
                if self.sub(pat, rep, g, nth) and p:
                    self.show()
            elif k == "y":
                self.space = self.space.decode().translate(str.maketrans(*c[3])).encode()
        return None

    def run(self):
        """what it prints, or None if it doesn't end: G;D never does, in any sed"""
        r = None
        turns = 0
        while not self.stop:
            turns += 1
            if turns > 200:
                return None
            if r != "again":
                if self.n == len(self.input):
                    break
                self.n += 1
                self.space = self.input[self.n - 1]
            r = self.block(self.prog)
            if r in (None, "end") and not self.nflag:
                self.show()
            self.flush()
        return b"".join(self.out)


def sedcmd(rnd, deep=0):
    """a command, and as it's written"""
    adrs = [2, 4, "$", ("re", "a"), ("re", "^b"), ("re", "b$"), ("re", "^$"), ("re", "foo|10")]
    r = rnd.random()
    adr = None if r < 0.4 else rnd.choice(adrs) if r < 0.75 else [rnd.choice(adrs), rnd.choice(adrs)]

    def write(a):
        return f"/{a[1]}/" if isinstance(a, tuple) else str(a)
    t = "" if adr is None else write(adr) if not isinstance(adr, list) else ",".join(map(write, adr))
    no = rnd.random() < 0.15
    t += "!" if no else ""
    k = rnd.choice("====aicdDgGhHxpPqbnNssssssssyy{{"[4 * (deep > 1):])
    if k == "{" and deep > 1:
        k = "p"
    if k == "{":
        inner = [sedcmd(rnd, deep + 1) for _ in range(rnd.randint(1, 3))]
        return (adr, no, k, [c for c, _ in inner]), t + "{" + "".join(s for _, s in inner) + "}" + rnd.choice([";", "\n"])
    if k in "aic":
        s = rnd.choice(["hi", "é\\\nthere", "a\\\\b"])
        w = k + rnd.choice(["\\\n", " ", ""]) + s + "\n"
        return (adr, no, k, (s.replace("\\\n", "\n").replace("\\\\", "\\") + "\n").encode()), t + w
    if k == "y":
        return (adr, no, k, ("ab/é\n", "xy|a,")), t + "y/ab\\/é\\n/xy|a,/" + rnd.choice([";", "\n"])
    if k == "s":
        pat = rnd.choice(["a", "b*", "(a)(b)?", "[/a]", "\\n", " +", "é|10", "x*$", "^", ".*", "", "a.b"])
        d = "/" if pat != "" and rnd.random() < 0.7 else rnd.choice(",|") if "|" not in pat else ","
        rep = rnd.choice([("", []), ("<&>", [b"<", 0, b">"]), ("é", ["é".encode()]), ("\\n", [b"\n"]), ("\\&\\\\", [b"&\\"]),
                          ("x\\\ny", [b"x\ny"])] + ([("[\\2\\1]", [b"[", 2, 1, b"]"])] if pat == "(a)(b)?" else []))
        if d == "/" and rnd.random() < 0.2:
            rep = (rep[0] + "\\/", rep[1] + [b"/"])
        g, p, nth = rnd.random() < 0.5, rnd.random() < 0.2, rnd.choice([1, 1, 1, 2, 3])
        # // is the last expression that was used: one has been, for this comes after an address's
        if pat == "" and not isinstance(adr, tuple):
            adr, t = ("re", "a"), "/a/" + ("!" if no else "")
        fl = (str(nth) if nth > 1 else "") + ("g" if g else "") + ("p" if p else "")
        return (adr, no, k, (pat, rep[1], g, nth, p)), t + f"s{d}{pat}{d}{rep[0]}{d}{fl}" + rnd.choice([";", "\n", " ; "])
    return (adr, no, k, None), t + k + rnd.choice([";", "\n"])


def sed(rnd, f):
    want = None
    while want is None:
        prog = [sedcmd(rnd) for _ in range(rnd.randint(1, 4))]
        script = "".join(s for _, s in prog)
        data = text(rnd, rnd.choice([0, 1, 2, 5, 9]))
        nflag = rnd.random() < 0.25
        want = Sed([c for c, _ in prog], nflag, data).run()
    c = Case((["-n"] if nflag else []) + ["-f", f(0)], want, data, {f(0): script.encode()})
    c.what = script
    return c


def jan1s():
    """the weekday, 0 for Sunday, 1 January of each year fell on, counted out from the 14th of September 1752, a Thursday"""
    start, n = {}, 0
    for y in range(1, 10000):
        start[y] = n
        n += sum(len(month(y, m)) for m in range(1, 13))
    n = start[1752] + sum(len(month(1752, m)) for m in range(1, 9)) + 2
    return {y: (s - n + 4) % 7 for y, s in start.items()}


def month(y, m):
    """its days"""
    leap = y % 4 == 0 and (y <= 1752 or y % 100 != 0 or y % 400 == 0)
    if (y, m) == (1752, 9):
        return [1, 2] + list(range(14, 31))
    return list(range(1, [31, 29 if leap else 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31][m - 1] + 1))


MONTHS = "January February March April May June July August September October November December".split()
JAN1 = jan1s()


def calmonth(y, m, title):
    """a month's eight lines, 20 wide"""
    at = (JAN1[y] + sum(len(month(y, k)) for k in range(1, m))) % 7
    cells = ["  "] * at + [f"{d:2}" for d in month(y, m)]
    cells += ["  "] * (42 - len(cells))
    # what's left over goes to the right, as the program's rounding has it
    pad = (20 - len(title)) // 2
    return [(" " * pad + title).ljust(20), "Su Mo Tu We Th Fr Sa"] + [" ".join(cells[i:i + 7]) for i in range(0, 42, 7)]


def cal(rnd, f):
    y = rnd.choice([1, 4, 100, 1582, 1700, 1751, 1752, 1752, 1753, 1800, 1900, 2000, 2026, 2100, 9999, rnd.randint(13, 9999)])
    m = rnd.choice([0, 9, rnd.randint(1, 12), rnd.randint(1, 12)])
    if m == 0 and y > 12:
        t = [(" " * ((66 - len(str(y))) // 2) + str(y))]
        for q in (1, 4, 7, 10):
            t.append("")
            t += ["   ".join(r) for r in zip(*(calmonth(y, k, MONTHS[k - 1]) for k in range(q, q + 3)))]
        args = [str(y)]
    else:
        m = m or 1
        t = calmonth(y, m, f"{MONTHS[m - 1]} {y}")
        name = MONTHS[m - 1]
        args = [rnd.choice([str(m), name, name.lower(), name[:3].upper(), name[:rnd.randint(3, len(name))]]), str(y)]
    return Case(args, out(s.rstrip().encode() for s in t))


TOOLS = [cal, grep, sed, sort, uniq, head, tail, tee, tr, cut, seq, xd, fmt, join]


def one(p, name, i, case):
    for n, d in case.files.items():
        p.file(n, d)
    rv, got = p.run(name, case.args, case.stdin)
    after = {n: p.read(n) for n in case.after}
    p.remove(*case.files, *case.after)
    if got == case.want and (rv == 0) == case.ok and after == case.after:
        return None
    given = case.stdin or b"".join(case.files.values())
    return (f"{name} {case.args} {getattr(case, 'what', '')!r} of {given[:300]!r}: exit {rv}\n  got  {got[:300]!r}\n"
            f"  want {case.want[:300]!r} {'' if case.ok else 'and a status'}"
            + ("" if after == case.after else f"\n  the files: {str(after)[:300]}"))


# what the models don't have: typed, what's printed, exit (3 a usage message)
FIXED = [
    ("grep", ["("], b"", b"", 1), ("grep", [], b"", b"", 3), ("grep", ["-Z", "a"], b"", b"", 3),
    ("grep", ["a", "nothing.there"], b"", b"", 1), ("grep", ["a"], b"b\0a\nc\0\n", b"b\0a\n", 0),
    ("grep", ["a"], b"x" * 200000 + b"a\n", b"x" * 200000 + b"a\n", 0),
    ("sed", ["4q"], b"1\n2\n3\n4\n5\n", b"1\n2\n3\n4\n", 0),
    ("sed", ["-n", "l"], b"a\tb\\\x01\xff\xc3\xa9\n", b"a\\tb\\\\\\x01\\xff\xc3\xa9$\n", 0),
    ("sed", [":a;s/^([0-9]+)([0-9][0-9][0-9])/\\1,\\2/;ta"], b"1234567\n", b"1,234,567\n", 0),
    ("sed", [":a;N;$!ba;s/\\n/+/g"], b"1\n2\n3\n", b"1+2+3\n", 0),
    ("sed", ["-e", "/a/b x", "-e", "s/$/!/", "-e", ":x"], b"a\nb\n", b"a\nb!\n", 0),
    ("sed", ["\\,a/b,d"], b"a/b\nc\n", b"c\n", 0), ("sed", ["s/[/]/x/ # it goes"], b"a/b\n", b"axb\n", 0),
    ("sed", ["k"], b"", b"", 1), ("sed", ["s/a/b"], b"", b"", 1), ("sed", ["{p"], b"", b"", 1), ("sed", ["p}"], b"", b"", 1),
    ("sed", ["bx"], b"", b"", 1), ("sed", ["y/ab/c/"], b"", b"", 1), ("sed", ["s/(/x/"], b"", b"", 1), ("sed", ["0p"], b"", b"", 1),
    ("sed", ["2,"], b"", b"", 1), ("sed", ["p p"], b"", b"", 1), ("sed", ["//p"], b"a\n", b"", 1), ("sed", ["2"], b"", b"", 1),
    ("sed", [], b"", b"", 3), ("sort", ["-k", "0"], b"", b"", 3), ("sort", ["-t", "ab"], b"", b"", 3),
    ("sort", ["-n"], b"100000000000000000000000\n99999999999999999999999\n-0\n0.0\n-.5\n",
     b"-.5\n-0\n0.0\n99999999999999999999999\n100000000000000000000000\n", 0),
    ("uniq", ["-c", "-d"], b"", b"", 3), ("head", ["-n", "x"], b"", b"", 3), ("tail", ["-f"], b"", b"", 3),
    ("tr", ["z-a", "x"], b"", b"", 1), ("tr", ["a"], b"", b"", 3), ("tr", ["a", ""], b"", b"", 1),
    ("cal", ["0"], b"", b"", 1), ("cal", ["10000"], b"", b"", 1), ("cal", ["13", "2000"], b"", b"", 1), ("cal", ["ju", "2000"], b"", b"", 1),
    ("cal", ["june", "x"], b"", b"", 1), ("cal", ["junes", "2000"], b"", b"", 1), ("cal", ["1", "2", "3"], b"", b"", 3),
    ("cut", ["-f", "0"], b"", b"", 1), ("cut", ["-f", "3-1"], b"", b"", 1), ("cut", [], b"", b"", 3),
    ("seq", ["1x"], b"", b"", 1), ("seq", ["1234567890123456789"], b"", b"", 1), ("seq", [], b"", b"", 3),
    ("seq", ["999999999999999997", "2", "999999999999999999"], b"", b"999999999999999997\n999999999999999999\n", 0),
    ("fmt", ["-w", "0"], b"", b"", 3),
]


def check(p, rnd):
    """every tool's cases, several at once: how many there were"""
    cases = []
    for t in TOOLS:
        for i in range(CASES * (6 if t is sed else 1)):
            name = t.__name__
            cases.append((name, i, t(rnd, lambda k, i=i, name=name: f"{name}{i}.{k}")))
    n = p.each(lambda name, i, c: one(p, name, i, c), cases)

    def fixed(name, args, stdin, want, status):
        rv, got = p.run(name, args, stdin)
        if (got, rv) != (want, status):
            return f"{name} {args} of {stdin[:100]!r}: exit {rv}, {got[:200]!r}, not {status}, {want[:200]!r}"
    n += p.each(fixed, FIXED)
    for unsorted in (b"b\na\n",):
        p.file("join.a", unsorted)
        p.file("join.b", b"a\nb\n")
        if p.run("join", ["join.a", "join.b"])[0] != 1:
            p.bad.append("join of a file out of order")
        p.remove("join.a", "join.b")
    return f"text tools: {n + 1} runs"
