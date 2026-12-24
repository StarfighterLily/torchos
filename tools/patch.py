#!/usr/bin/env python3
"""patch.py: a third-party tree copied with Torch's changes to it applied.

    python tools/patch.py SRC DIFF OUT

SRC's files, its subdirectories' too, are copied to OUT, then DIFF, a
unified diff (diff -u, git diff, a commit's patch) of SRC's files against
their changed selves, its paths from SRC's top, is applied to the copies. Each hunk's context and removed
lines must be there exactly where the hunk says: a diff that no longer fits
the tree it was made against is an error, not a guess. The tree in
third_party/ is never touched (third_party/README: not ours). OUT/stamp is
written last, for make. Line ends are taken as they come (a checkout with
core.autocrlf has \\r\\n) and the copies are written with \\n alone.
"""
import os
import re
import shutil
import sys

HUNK = re.compile(r"^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@")


def die(msg):
    sys.exit("patch: " + msg)


def readlines(path):
    with open(path, "rb") as f:
        return f.read().replace(b"\r\n", b"\n").decode("utf-8").split("\n")


def target(line):
    """the file a ---/+++ line names, without git's a/ or b/ and the date diff -u adds"""
    name = line[4:].split("\t")[0].strip()
    if name.startswith(("a/", "b/")):
        name = name[2:]
    return name


def parse(lines):
    """[(file, [(oldstart, [hunk lines])])]"""
    files = []
    i = 0
    while i < len(lines):
        if lines[i].startswith("--- ") and i + 1 < len(lines) and lines[i + 1].startswith("+++ "):
            files.append((target(lines[i + 1]), []))
            i += 2
            continue
        m = HUNK.match(lines[i])
        if m:
            if not files:
                die("a hunk before any file")
            old = int(m.group(2) or 1)
            new = int(m.group(4) or 1)
            body = []
            i += 1
            while old > 0 or new > 0:
                if i >= len(lines):
                    die(f"{files[-1][0]}: a hunk cut short")
                l = lines[i]
                if l.startswith("\\"):
                    i += 1
                    continue
                c = l[:1] or " "
                if c == " ":
                    old -= 1
                    new -= 1
                elif c == "-":
                    old -= 1
                elif c == "+":
                    new -= 1
                else:
                    die(f"{files[-1][0]}: not a hunk's line: {l!r}")
                body.append((c, l[1:]))
                i += 1
            files[-1][1].append((int(m.group(1)), body))
            continue
        i += 1
    return files


def apply(name, text, hunks):
    out = []
    at = 0
    for start, body in hunks:
        want = [s for c, s in body if c != "+"]
        pos = start - 1 if want else start
        if pos < at or text[pos:pos + len(want)] != want:
            die(f"{name}: the hunk at line {start} doesn't fit")
        out += text[at:pos]
        out += [s for c, s in body if c != "-"]
        at = pos + len(want)
    return out + text[at:]


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    src, diff, dst = sys.argv[1:]
    if os.path.isdir(dst):
        shutil.rmtree(dst)
    for root, _, files in os.walk(src):
        out = os.path.join(dst, os.path.relpath(root, src))
        os.makedirs(out, exist_ok=True)
        for f in sorted(files):
            with open(os.path.join(root, f), "rb") as r, open(os.path.join(out, f), "wb") as w:
                w.write(r.read().replace(b"\r\n", b"\n"))
    for name, hunks in parse(readlines(diff)):
        p = os.path.join(dst, name)
        if not os.path.exists(p):
            die(f"{name}: not in {src}")
        text = apply(name, readlines(p), hunks)
        with open(p, "w", encoding="utf-8", newline="\n") as w:
            w.write("\n".join(text))
    with open(os.path.join(dst, "stamp"), "w", newline="\n") as w:
        w.write(diff + "\n")


if __name__ == "__main__":
    main()
