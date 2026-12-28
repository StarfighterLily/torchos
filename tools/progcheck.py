#!/usr/bin/env python3
"""progcheck.py: diff, ed and the text tools, built for the host with the sanitizers (tools/hostlib/prog.h), for tools/hosttest.py.

What diff says is applied here, and must make the one file from the other:
its usual output, -u's, and -e's by way of ed; and on small files it must
be as short as can be. ed is typed at random, and what it prints must be
what a model of it here, written from its manual page, prints. grep, sed,
sort and the rest are textcheck.py's, the same way.
"""
import concurrent.futures
import os
import random
import re
import subprocess
import sys

import textcheck

DIFFS = 120
EDS = 300


class Prog:
    def __init__(self, d, env):
        self.d = os.path.abspath(d)
        self.env = env
        self.bad = []

    def run(self, name, args, stdin=b""):
        exe = os.path.join(self.d, name + (".exe" if os.name == "nt" else ""))
        p = subprocess.run([exe] + args, input=stdin, env=self.env, capture_output=True, timeout=120, cwd=self.d)
        if b"Sanitizer" in p.stderr or b"runtime error" in p.stderr:
            self.bad.append(f"{name} {args}: " + p.stderr.decode("utf-8", "replace")[-1500:])
        return p.returncode, p.stdout

    def file(self, name, data):
        with open(os.path.join(self.d, name), "wb") as f:
            f.write(data)
        return name

    def read(self, name):
        try:
            with open(os.path.join(self.d, name), "rb") as f:
                return f.read()
        except FileNotFoundError:
            return None

    def remove(self, *names):
        for name in names:
            if os.path.exists(os.path.join(self.d, name)):
                os.remove(os.path.join(self.d, name))

    def each(self, f, cases):
        """f of each case, several at once, till one fails: how many there were"""
        n = 0
        with concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 2) - 1)) as pool:
            for wrong in pool.map(lambda c: f(*c), cases):
                n += 1
                if wrong:
                    self.bad.append(wrong)
                    if len(self.bad) == 3:
                        pool.shutdown(cancel_futures=True)
                        break
        return n


def lcs(a, b):
    row = [0] * (len(b) + 1)
    for x in a:
        prev = 0
        for j, y in enumerate(b, 1):
            row[j], prev = (prev + 1 if x == y else max(row[j], row[j - 1])), row[j]
    return row[-1]


NONL = b"\\ No newline at end of file\n"


def outlines(out):
    """diff's output a line at a time, a "No newline" line taken off the line before it"""
    lines = []
    for s in out.splitlines(keepends=True):
        if s == NONL:
            lines[-1] = lines[-1][:-1]
        else:
            lines.append(s)
    return lines


def applynormal(a, out):
    b, at, changed = [], 0, 0
    lines = outlines(out)
    i = 0
    while i < len(lines):
        m = re.fullmatch(rb"(\d+)(?:,(\d+))?([acd])(\d+)(?:,(\d+))?\n", lines[i])
        if not m:
            return None, 0
        i += 1
        a0 = int(m[1])
        a1 = int(m[2] or m[1])
        if m[3] != b"a":
            a0 -= 1
        else:
            a0 = a1
        b += a[at:a0]
        for s in a[a0:a1]:
            if lines[i] != b"< " + s:
                return None, 0
            i += 1
        if m[3] == b"c":
            if lines[i] != b"---\n":
                return None, 0
            i += 1
        if len(b) + (m[3] != b"d") != int(m[4]):
            return None, 0
        while i < len(lines) and lines[i][:2] == b"> ":
            b.append(lines[i][2:])
            i += 1
            changed += 1
        changed += a1 - a0
        at = a1
    return b + a[at:], changed


def applyunified(a, out):
    b, at = [], 0
    lines = outlines(out)
    if len(lines) < 2 or lines[0][:4] != b"--- " or lines[1][:4] != b"+++ ":
        return None
    i = 2
    while i < len(lines):
        m = re.fullmatch(rb"@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@\n", lines[i])
        if not m:
            return None
        i += 1
        n, k = int(m[2] or 1), int(m[4] or 1)
        a0 = int(m[1]) - (n > 0)
        b += a[at:a0]
        at = a0
        if len(b) != int(m[3]) - (k > 0):
            return None
        while n or k:
            c, s = lines[i][:1], lines[i][1:]
            i += 1
            if c in b" -":
                if a[at] != s:
                    return None
                at += 1
                n -= 1
            if c in b" +":
                b.append(s)
                k -= 1
    return b + a[at:]


def diffcases(rnd):
    for i in range(DIFFS):
        alphabet = [bytes([c]) * rnd.randint(0, 3) + b"\n" for c in range(97, 97 + rnd.choice([1, 2, 4, 20]))]
        alphabet += [b".\n", b"\n", b"..\n"]
        a = [rnd.choice(alphabet) for _ in range(rnd.choice([0, 1, 2, 10, 40, 150]))]
        if rnd.random() < 0.6:
            b = list(a)
            for _ in range(rnd.randint(0, 8)):
                at = rnd.randint(0, len(b))
                if rnd.random() < 0.5:
                    b[at:at + rnd.randint(1, 5)] = []
                else:
                    b[at:at] = [rnd.choice(alphabet) for _ in range(rnd.randint(1, 5))]
        else:
            b = [rnd.choice(alphabet) for _ in range(rnd.choice([0, 1, 10, 40, 150]))]
        for x in (a, b):
            if x and rnd.random() < 0.2:
                x[-1] = x[-1][:-1]
                if not x[-1]:
                    x.pop()
        yield a, b, True
    # far apart: more differences than are followed to the end
    nums = [b"%d\n" % rnd.randrange(50) for _ in range(30000)]
    yield nums[:15000], nums[15000:], False
    yield nums, [b"%d\n" % i for i in range(30000)], False
    mixed = list(nums)
    rnd.shuffle(mixed)
    yield nums, mixed, False


def onediff(p, i, a, b, small):
    fa, fb, fc = p.file(f"diff{i}.a", b"".join(a)), p.file(f"diff{i}.b", b"".join(b)), f"diff{i}.c"
    what = f"diff of {a!r} and {b!r}"[:600]
    rv, out = p.run("diff", [fa, fb])
    got, changed = applynormal(a, out)
    if got != b or rv != (a != b):
        return f"{what}: exit {rv}, {out!r}"[:1500]
    if small and changed != len(a) + len(b) - 2 * lcs(a, b):
        return f"{what}: {changed} lines, {len(a) + len(b) - 2 * lcs(a, b)} would do"
    rv, out = p.run("diff", ["-u", fa, fb])
    if a != b and applyunified(a, out) != b:
        return f"-u {what}: {out!r}"[:1500]
    rv, out = p.run("diff", ["-e", fa, fb])
    # ed ends every line
    want = b"".join(s if s.endswith(b"\n") else s + b"\n" for s in b)
    if a != b:
        p.run("ed", ["-", fa], out + f"w {fc}\nq\n".encode())
        if p.read(fc) != want:
            return f"-e {what}: {out!r}"[:1500]
    p.remove(fa, fb, fc)


def checkdiff(p, rnd):
    n = p.each(lambda i, c: onediff(p, i, *c), enumerate(diffcases(rnd)))
    # blanks
    p.file("diff.a", b"a  b\nc\n\td e \nf\n")
    p.file("diff.b", b"a b\nc \n d\te\nf\n")
    if p.run("diff", ["-b", "diff.a", "diff.b"]) != (0, b""):
        p.bad.append("diff -b")
    p.file("diff.b", b"ab\nc\nde\n f\n")
    if p.run("diff", ["-w", "diff.a", "diff.b"]) != (0, b""):
        p.bad.append("diff -w")
    if p.run("diff", ["-b", "diff.a", "diff.b"])[0] != 1:
        p.bad.append("diff -b sees -w's")
    p.file("diff.b", b"a\0b\n")
    if p.run("diff", ["diff.a", "diff.b"]) != (1, b"binary files diff.a diff.b differ\n"):
        p.bad.append("diff of a binary file")
    p.remove("diff.a", "diff.b")
    return f"diff: {n} pairs"


class EdError(Exception):
    pass


class Ed:
    """What ed(1) says, for the commands typed() makes; each line kept with a serial number, for g."""

    def __init__(self, lines):
        self.serial = 0
        self.t = [self.mk(s) for s in lines]
        self.dot = len(lines)
        self.marks = {}
        self.old = None
        self.out = []
        self.pat = None

    def mk(self, s):
        self.serial += 1
        return (self.serial, s)

    def save(self):
        if not self.saved:
            self.saved = True
            self.old = (list(self.t), self.wasdot)

    def insert(self, k, lines):
        self.save()
        self.t[k:k] = lines
        for m in self.marks:
            if self.marks[m] > k:
                self.marks[m] += len(lines)

    def delete(self, a, b):
        self.save()
        del self.t[a - 1:b]
        for m in list(self.marks):
            if self.marks[m] > b:
                self.marks[m] -= b - a + 1
            elif self.marks[m] >= a:
                del self.marks[m]

    def find(self, pat, back):
        pat = pat or self.pat
        if pat is None:
            raise EdError
        self.pat = pat
        n = len(self.t)
        for i in range(1, n + 1):
            k = (self.dot - i - 1) % n + 1 if back else (self.dot + i - 1) % n + 1
            if re.search(pat, self.t[k - 1][1]):
                return k
        raise EdError

    def addr(self, a):
        kind, v, off = a
        if kind == ".":
            n = self.dot
        elif kind == "$":
            n = len(self.t)
        elif kind == ",":
            return 1
        elif kind == "n":
            n = v
        elif kind == "/":
            n = self.find(v, False)
        elif kind == "?":
            n = self.find(v, True)
        else:
            if v not in self.marks:
                raise EdError
            n = self.marks[v]
        n += off
        if n < 0 or n > len(self.t):
            raise EdError
        return n

    def range(self, a, b, default, lo=1):
        if b is not None:
            a1, a2 = self.addr(a), self.addr(b)
        elif a is not None:
            a1 = a2 = self.addr(a)
        else:
            a1, a2 = default
        if a1 > a2 or a1 < lo or a2 > len(self.t):
            raise EdError
        return a1, a2

    def put(self, i, how):
        s = self.t[i - 1][1]
        self.out.append(f"{i}\t{s}" if how == "n" else s)

    def last(self):
        if self.dot == 0:
            raise EdError
        self.put(self.dot, "p")

    def do(self, c, a=None, b=None, text=None, to=None, pat=None, rep=None, flags="", sub=None, mark=None, p=False):
        dot = (self.dot, self.dot)
        if c == "":
            if a is None and b is None:
                a2 = self.dot + 1
            elif b is None:
                a2 = self.addr(a)
            else:
                a2 = (self.addr(a), self.addr(b))[1]
            if not 1 <= a2 <= len(self.t):
                raise EdError
            self.dot = a2
            self.put(a2, "p")
        elif c in "aic":
            a1, a2 = self.range(a, b, dot, 1 if c == "c" else 0)
            if c == "c":
                self.delete(a1, a2)
                a2 = a1 - 1
            elif c == "i" and a2:
                a2 -= 1
            self.dot = a2
            for s in text:
                self.insert(self.dot, [self.mk(s)])
                self.dot += 1
            if c == "c" and self.dot == 0 and self.t:
                self.dot = 1
        elif c == "d":
            a1, a2 = self.range(a, b, dot)
            self.delete(a1, a2)
            self.dot = min(a1, len(self.t))
            if p:
                self.last()
        elif c in "pn":
            a1, a2 = self.range(a, b, dot)
            for i in range(a1, a2 + 1):
                self.put(i, c)
            self.dot = a2
        elif c == "=":
            self.out.append(str(len(self.t) if a is None else (self.addr(a), self.addr(b))[1] if b else self.addr(a)))
        elif c == "j":
            if b is None:
                a1 = self.addr(a) if a else self.dot
                a2 = a1 + 1
                if a1 < 1 or a2 > len(self.t):
                    raise EdError
            else:
                a1, a2 = self.range(a, b, dot)
            if a1 != a2:
                s = "".join(x[1] for x in self.t[a1 - 1:a2])
                self.save()
                self.t[a1 - 1] = (self.t[a1 - 1][0], s)
                self.delete(a1 + 1, a2)
                self.dot = a1
        elif c in "mt":
            a1, a2 = self.range(a, b, dot)
            k = self.addr(to)
            if c == "m" and a1 <= k < a2:
                raise EdError
            n = a2 - a1 + 1
            self.insert(k, [self.mk(x[1]) for x in self.t[a1 - 1:a2]])
            if c == "m":
                if k < a1:
                    self.delete(a1 + n, a2 + n)
                else:
                    self.delete(a1, a2)
                    k -= n
            self.dot = k + n
        elif c == "k":
            self.marks[mark] = self.range(a, b, dot)[1]
        elif c == "s":
            a1, a2 = self.range(a, b, dot)
            self.subst(a1, a2, pat, rep, flags)
        elif c == "u":
            if self.old is None:
                raise EdError
            now = (self.t, self.dot)
            self.t, self.dot = self.old
            self.old = now
            for m in list(self.marks):
                if self.marks[m] > len(self.t):
                    del self.marks[m]
        else:
            a1, a2 = self.range(a, b, (1, len(self.t)))
            pat = pat or self.pat
            if pat is None:
                raise EdError
            self.pat = pat
            todo = [x[0] for x in self.t[a1 - 1:a2] if bool(re.search(pat, x[1])) == (c == "g")]
            # a line copied or moved is another line, so isn't come to again
            for serial in todo:
                at = [i for i, x in enumerate(self.t, 1) if x[0] == serial]
                if at:
                    self.dot = at[0]
                    self.do(**sub)

    def subst(self, a1, a2, pat, rep, flags):
        pat = pat or self.pat
        if pat is None:
            raise EdError
        self.pat = pat
        self.parsed = True
        nth = int(re.sub("[^0-9]", "", flags) or 1)
        hit = False
        i = a1
        while i <= a2:
            s = self.t[i - 1][1]
            count = 0

            def one(m):
                nonlocal count
                count += 1
                if count != nth and "g" not in flags:
                    return m[0]
                return re.sub(r"\\(.)|&", lambda r: m[0] if r[0] == "&" else (m[int(r[1])] or "") if r[1].isdigit()
                              else r[1], rep, flags=re.DOTALL)
            # Python finds an empty match beside one that isn't, which ed doesn't
            done, frm, res = False, 0, ""
            while frm <= len(s):
                m = re.compile(pat).search(s, frm)
                if not m:
                    break
                res += s[frm:m.start()]
                before = count
                res += one(m)
                done |= count > before and (count == nth or "g" in flags)
                frm = m.end()
                if m.end() == m.start():
                    res += s[frm:frm + 1]
                    frm += 1
                if done and "g" not in flags:
                    break
            if done:
                res += s[frm:]
                parts = res.split("\n")
                self.save()
                self.t[i - 1] = (self.t[i - 1][0], parts[0])
                if len(parts) > 1:
                    self.insert(i, [self.mk(x) for x in parts[1:]])
                i += len(parts) - 1
                a2 += len(parts) - 1
                self.dot = i
                hit = True
            i += 1
        if not hit:
            raise EdError
        if "p" in flags:
            self.last()

    def command(self, **kw):
        """whether it went well"""
        self.saved = self.parsed = False
        self.wasdot = self.dot
        try:
            self.do(**kw)
        except EdError:
            self.out.append("?")
            return False
        return True


WORDS = ["a", "b", "ab", "aab", "x y", "é", "", "abcabc", "日本", "ba.b", "xx"]
PATS = ["a", "b", "ab", "a*", "^a", "b$", ".", "(a)(b)", "[^a]", "x|y", "é", "^$", "a+b?", "(b|c)+"]
REPS = ["", "X", "&&", "<&>", r"\1-\2", r"\&", "é", "a\\\nb"]


def typed(rnd):
    """a random command: (what's typed, what the model is told)"""
    def addr():
        kind = rnd.choice("..$nnnnnnn/?'")
        off = rnd.choice([0, 0, 0, 1, -1, 2])
        v = None
        s = kind
        if kind == "n":
            v = rnd.randint(0, 9)
            s = str(v)
        elif kind in "/?":
            v = rnd.choice([p for p in PATS if kind != "?" or "?" not in p] + [""])
            s = kind + v + kind
        elif kind == "'":
            v = rnd.choice("ab")
            s = "'" + v
        return s + (f"{off:+d}" if off else ""), (kind, v, off)

    def some(line):
        s = ""
        kw = {}
        r = rnd.random()
        if not line and r < 0.4:
            # past the line g is at, which a range made at random seldom is
            n = rnd.randint(1, 3)
            s, kw["a"], kw["b"] = f".,.+{n}", (".", None, 0), (".", None, n)
        elif r < 0.7:
            s, kw["a"] = addr()
            if r < 0.35:
                t, kw["b"] = addr()
                s += "," + t
        elif r < 0.8:
            s, kw["a"], kw["b"] = ",", (",", 1, 0), ("$", None, 0)
        c = rnd.choice(["", "a", "i", "c", "d", "d", "p", "n", "=", "j", "m", "t", "k", "s", "s", "s"] +
                       (["u", "u", "g", "g", "v"] if line else []))
        kw["c"] = c
        if c == "u":
            s = ""
        s += c
        if c in ("a", "i", "c"):
            kw["text"] = [rnd.choice(WORDS) for _ in range(rnd.randint(0, 3))]
            s += "\n" + "".join(t + "\n" for t in kw["text"]) + "."
        elif c == "d" and rnd.random() < 0.2:
            kw["p"] = True
            s += "p"
        elif c in ("m", "t"):
            t, kw["to"] = addr()
            s += t
        elif c == "k":
            kw["mark"] = rnd.choice("ab")
            s += kw["mark"]
        elif c == "s":
            kw["pat"] = rnd.choice(PATS + [""])
            kw["rep"] = rnd.choice(REPS if line else REPS[:-1])
            if "(" not in kw["pat"] and "\\1" in kw["rep"]:
                kw["rep"] = "Y"
            if "\\2" in kw["rep"]:
                kw["pat"] = "(a)(b)"
            kw["flags"] = rnd.choice(["", "", "g", "p", "gp", "2"])
            s += f"/{kw['pat']}/{kw['rep']}/{kw['flags']}"
        elif c in ("g", "v"):
            kw["pat"] = rnd.choice(PATS)
            while True:
                t, sub = some(False)
                # one command, and not one that could go on for ever, nor with nothing to say
                if sub["c"] not in ("", "a", "i", "c", "k") and "\n" not in t:
                    break
            kw["sub"] = sub
            s += f"/{kw['pat']}/{t}"
        return s, kw
    return some(True)


def oneed(p, seed):
    rnd = random.Random(seed)
    lines = [rnd.choice(WORDS) for _ in range(rnd.choice([0, 1, 5, 12]))]
    m = Ed(lines)
    ft, fo = p.file(f"ed{seed}.t", "".join(s + "\n" for s in lines).encode()), f"ed{seed}.o"
    text = ""
    for _ in range(rnd.randint(1, 40)):
        if len(m.t) > 500:
            break
        s, kw = typed(rnd)
        # the lines after the first of a command refused before they're read would be commands: not typed then
        if not m.command(**kw) and not m.parsed:
            s = s.split("\n")[0]
        text += s + "\n"
    text += f",n\nw {fo}\nq\n"
    want = m.out + ([f"{i}\t{x[1]}" for i, x in enumerate(m.t, 1)] if m.t else ["?"])
    rv, out = p.run("ed", ["-", ft], text.encode())
    got = out.decode("utf-8", "replace").split("\n")[:-1]
    if got != want or rv != 0:
        at = next((i for i in range(min(len(got), len(want))) if got[i] != want[i]), min(len(got), len(want)))
        return (f"ed, exit {rv}, on {lines}:\n{text}\nline {at} of the output: got {got[at:at+3]}, "
                f"want {want[at:at+3]}; before {want[max(0, at-3):at]}")
    if p.read(fo) != "".join(x[1] + "\n" for x in m.t).encode():
        return f"ed's w, on {lines}:\n{text}"
    p.remove(ft, fo)


def checked(p, seed):
    return f"ed: {p.each(lambda s: oneed(p, s), [(seed * 1000000 + i,) for i in range(EDS)])} sessions"


def check(d, env, seed=1):
    """What's wrong: [] if nothing; and a line to say."""
    p = Prog(d, env)
    rnd = random.Random(seed)
    line = checked(p, seed) + "; " + checkdiff(p, rnd) + "; " + textcheck.check(p, rnd)
    return p.bad, line


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    problems, said = check(sys.argv[1], None, int(sys.argv[2]) if len(sys.argv) > 2 else 1)
    print("\n".join(problems[:10]))
    print(said)
