#!/usr/bin/env python3
"""regexpgen.py: random cases for retest (tests/host/retest.c), with the answers Python's re gives.

    python tools/regexpgen.py N SEED [big] > cases

A case is made as a tree and written twice, in libregexp's syntax and in
Python's, which differ: Python's [^a] takes a newline, refuses a** and
means something else by a++. big: deeper patterns, longer subjects.
Loops are few, and nest little, since Python's matcher backtracks.
Groups inside a loop round what can match nothing are left out of the
answer (?): libregexp never takes an empty turn after another, which Python
does (lib/libregexp/regexec.c). A pattern with a loop round choices of
which one before the last can match nothing, (|a)+, isn't a case at all:
the two may find different matches. Flare's regexp_gen.py, with UTF-8.
"""
import random
import re
import sys


class Gen:
    def __init__(self, seed, big):
        self.rnd = random.Random(seed)
        self.depth, self.group, self.atoms, self.subject = (5, 0.25, 4, 40) if big else (3, 0.18, 3, 10)
        self.height, self.loops = (1, 6) if big else (2, 5)
        self.ngroup = 0
        self.fold = False

    def atom(self, d):
        """(libregexp's, Python's, can match nothing, the groups in it, how deep its loops nest)"""
        r = self.rnd.random()
        if d < self.depth and r < self.group:
            self.ngroup += 1
            g = self.ngroup
            t, p, nul, groups, high = self.alt(d + 1)
            return f"({t})", f"({p})", nul, groups | {g}, high
        if r < 0.28:
            return ".", ".", False, set(), 0
        if r < 0.36:
            t = self.rnd.choice(["[ab]", "[^a]", "[a-c]", "[^bc]", "[]a]", "[^é]", "[a-é]", "[\\]日]", "[-a]"] + (["[B-Z]", "[^A-B]", "[Z-b]", "[^X-a]"] if self.fold else []))
            return t, t[:-1] + "\\n]" if t[1] == "^" else t.replace("[]", "[\\]"), False, set(), 0
        if r < 0.40:
            t = self.rnd.choice(["^", "$"])
            return t, t, True, set(), 0
        t = self.rnd.choice(["a", "a", "a", "b", "b", "c", "é", "日", "\\.", "\\*"])
        if self.fold and self.rnd.random() < 0.5:
            t = t.replace("é", "a").upper()
        return t, t, False, set(), 0

    def rep(self, d):
        t, p, nul, groups, high = self.atom(d)
        while self.rnd.random() < 0.3:
            q = self.rnd.choice("*+?")
            if q != "?":
                if high == self.height or self.nloop == self.loops:
                    break
                high += 1
                self.nloop += 1
            t += q
            p = f"(?:{p}){q}"
            if nul and q != "?":
                self.skip |= groups
                self.odd |= self.early
            nul = nul or q != "+"
        return t, p, nul, groups, high

    def cat(self, d):
        parts = [self.rep(d) for _ in range(self.rnd.randint(0 if d else 1, self.atoms))]
        groups = set().union(*(x[3] for x in parts))
        return ("".join(x[0] for x in parts), "".join(x[1] for x in parts), all(x[2] for x in parts), groups,
                max((x[4] for x in parts), default=0))

    def alt(self, d):
        t, p, nul, groups, high = self.cat(d)
        while self.rnd.random() < 0.2:
            t1, p1, nul1, g1, high1 = self.cat(d)
            self.early |= nul
            t, p, nul, groups, high = t + "|" + t1, p + "|" + p1, nul or nul1, groups | g1, max(high, high1)
        return t, p, nul, groups, high

    def case(self):
        self.fold = self.rnd.random() < 0.2
        while True:
            self.ngroup = self.nloop = 0
            self.skip = set()
            self.early = self.odd = False
            t, p, _, _, _ = self.alt(0)
            if self.odd or self.ngroup >= 32:
                continue
            try:
                c = re.compile(p, re.MULTILINE | (re.IGNORECASE | re.ASCII if self.fold else 0))
            except re.error:
                continue
            break
        s = "".join(self.rnd.choice("aaabbbccé日.*\n" if self.rnd.random() < 0.5 else "abc")
                    for _ in range(self.rnd.randint(0, self.subject)))
        flags = ""
        if self.fold:
            flags = "i"
            s = "".join(x.upper() if x in "abc" and self.rnd.random() < 0.5 else x for x in s)
        at = 0
        if self.rnd.random() < 0.2:
            flags += "e"
        if self.rnd.random() < 0.2:
            at = self.rnd.randint(0, len(s))
            flags += f"a{len(s[:at].encode())}"

        def off(n):
            return -1 if n < 0 else len(s[:n].encode())
        m = c.search(s, at)
        if not m:
            ans = "-1"
        else:
            v = [f"{off(m.start())} {off(m.end())}"]
            for g in range(1, c.groups + 1):
                v.append("?" if g in self.skip else f"{off(m.start(g))} {off(m.end(g))}")
            ans = " ".join(v)
        return "\t".join([flags or "-", t, s.replace("\n", "\\n"), ans])


# what Python has no word on, or says differently
FIXED = [
    "-\t(\t\tbad", "-\t)\t\tbad", "-\ta)\t\tbad", "-\t(a\t\tbad", "-\t[a\t\tbad", "-\t[]\t\tbad", "-\t[\t\tbad",
    "-\t[a-\t\tbad", "-\t[a\\\t\tbad", "-\t[b-a]\t\tbad", "-\t*\t\tbad", "-\ta|*\t\tbad", "-\t(+a)\t\tbad",
    "-\ta\\\t\tbad", "-\t" + "(" * 300 + "\t\tbad", "-\t" + "(a)" * 32 + "\t\tbad",
    "-\t" + "(a)" * 31 + "\t" + "a" * 31 + "\t0 31 " + " ".join(f"{i} {i+1}" for i in range(31)),
    "-\t\tabc\t0 0", "l\ta.b*(\txa.b*(y\t1 6", "l\ta.b\taxb\t-1",
    "-\ta.b\ta\\nb\t-1", "n\ta.b\ta\\nb\t0 3", "-\ta[^x]b\ta\\nb\t-1", "n\ta[^x]b\ta\\nb\t0 3",
    "e\ta.b\ta\\0b\t0 3", "e\t\\0$\t\\0\t-1", "e\tb$\ta\\0b\t2 3", "e\ta\\0\ta\\0\t-1",
    "-\t^b\ta\\nb\t2 3", "a1\t^b\tab\t-1", "a0\t^a\taa\t0 1", "a2\t^b\ta\\nb\t2 3", "-\ta$\ta\\nb\t0 1",
    # a character cut short by the end (\udcXX is the byte XX)
    "e\t.$\ta\udce6\t1 2", "e\t^..$\t\udce6\udc97\t0 2", "e\t^.$\t\udce6\udc97\udca5\t0 3",
    "-\t^*ab\tab\t0 2",
    "i\tÉa\téa\t-1", "i\tÉa\tÉA\t0 3",
    # a match that backtracking would take for ever over
    "-\t" + "a?" * 30 + "a" * 30 + "\t" + "a" * 30 + "\t0 30",
    "-\t(a*)*b\t" + "a" * 5000 + "\t-1", "-\t(a|aa)+$\t" + "a" * 5000 + "b\t-1",
]


def cases(n, seed, big=False):
    g = Gen(seed, big)
    return [g.case() for _ in range(n)]


def main():
    out = cases(int(sys.argv[1]), int(sys.argv[2]), "big" in sys.argv[3:])
    sys.stdout.buffer.write(("\n".join(out) + "\n").encode())


if __name__ == "__main__":
    main()
