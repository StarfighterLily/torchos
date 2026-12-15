#!/usr/bin/env python3
"""guidecheck.py: the user's guide against what Torch prints.

    python tools/guidecheck.py [guide.md]

The guide (docs/userguide/users guide.md) shows sessions at rc, and each is quoted from a transcript test. A fenced
block is preceded by one of two comments, which a reader of the rendered page doesn't see:

    <!-- transcript: guide_files -->     its lines must be found, in order and together, in
                                          tests/expected/guide_files.out; a line that is just ... stands
                                          for any number of lines, so a block can leave some out
    <!-- unchecked: why -->               not compared, and the reason says why (two machines on a real
                                          network, a fault's address, the host's own commands...)

A block with a line beginning "% " (a session) must have one of them. Lines are compared with tabs expanded and
blanks at their ends dropped. Pictures and relative links must name files that exist, and #anchors headings that
do. Every tests/cases/guide_* case should be quoted somewhere; one that isn't is reported too.

Exits 1 if anything doesn't hold. `make test` and `make test-all` run it after the transcripts; `make guide` alone.
"""
import os
import re
import sys
import urllib.parse

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GUIDE = os.path.join(ROOT, "docs", "userguide", "users guide.md")
EXPECTED = os.path.join(ROOT, "tests", "expected")
CASES = os.path.join(ROOT, "tests", "cases")
MARK = re.compile(r"^<!--\s*(transcript|unchecked):\s*(.*?)\s*-->\s*$")


def norm(line):
    return line.expandtabs(8).rstrip()


def blocks(lines):
    """Each fenced block: (line number of its fence, the comment before it or None, its lines)."""
    out = []
    i = 0
    while i < len(lines):
        if lines[i].startswith("```"):
            start = i
            j = i - 1
            while j >= 0 and not lines[j].strip():
                j -= 1
            mark = MARK.match(lines[j]) if j >= 0 else None
            i += 1
            body = []
            while i < len(lines) and not lines[i].startswith("```"):
                body.append(lines[i])
                i += 1
            out.append((start + 1, mark, body))
        i += 1
    return out


def find(hay, needle, at):
    """Where needle's lines are found together in hay, at or after at; -1 if not."""
    for k in range(at, len(hay) - len(needle) + 1):
        if hay[k:k + len(needle)] == needle:
            return k
    return -1


def match(transcript, body):
    """None if the block's lines are in the transcript, else what went wrong."""
    hay = [norm(l) for l in transcript]
    parts = [[]]
    for l in body:
        if l.strip() == "...":
            parts.append([])
        else:
            parts[-1].append(norm(l))
    at = 0
    for n, part in enumerate(parts):
        if not part:
            continue
        k = find(hay, part, at)
        if k < 0:
            # say how far the part does match, from its best start, to show the line that differs
            best, bestk = 0, -1
            for k in range(at, len(hay)):
                m = 0
                while m < len(part) and k + m < len(hay) and hay[k + m] == part[m]:
                    m += 1
                if m > best:
                    best, bestk = m, k
            if bestk < 0:
                return "its line %r isn't in the transcript%s" % (part[0], " after the part before" if n else "")
            got = hay[bestk + best] if bestk + best < len(hay) else "(the end)"
            return "after %d line(s) that match, the guide has %r where the transcript has %r" % (best, part[best], got)
        at = k + len(part)
    return None


def slug(heading):
    """GitHub's anchor for a heading."""
    s = heading.strip().lower()
    s = re.sub(r"[^\w\- ]", "", s)
    return s.replace(" ", "-")


def main():
    guide = sys.argv[1] if len(sys.argv) > 1 else GUIDE
    with open(guide, encoding="utf-8") as f:
        lines = f.read().split("\n")
    rel = os.path.relpath(guide, ROOT)
    bad = []
    quoted = set()
    checked = 0

    for at, mark, body in blocks(lines):
        session = any(l.startswith("% ") for l in body)
        if mark is None:
            if session:
                bad.append("%s:%d: a session with neither <!-- transcript: CASE --> nor <!-- unchecked: why --> before it" % (rel, at))
            continue
        kind, what = mark.group(1), mark.group(2)
        if kind == "unchecked":
            if not what:
                bad.append("%s:%d: <!-- unchecked: --> must say why" % (rel, at))
            continue
        case = what
        quoted.add(case)
        path = os.path.join(EXPECTED, case + ".out")
        if not os.path.exists(os.path.join(CASES, case)):
            bad.append("%s:%d: there's no case tests/cases/%s" % (rel, at, case))
            continue
        if not os.path.exists(path):
            bad.append("%s:%d: tests/expected/%s.out isn't recorded" % (rel, at, case))
            continue
        with open(path, encoding="utf-8", errors="replace") as f:
            transcript = f.read().split("\n")
        why = match(transcript, body)
        checked += 1
        if why:
            bad.append("%s:%d: the block doesn't match tests/expected/%s.out: %s" % (rel, at, case, why))

    # pictures, links and anchors (outside code blocks and inline code)
    anchors = set()
    text = []
    fence = False
    for l in lines:
        if l.startswith("```"):
            fence = not fence
            continue
        if fence:
            continue
        if l.startswith("#"):
            anchors.add(slug(l.lstrip("#")))
        text.append(re.sub(r"`[^`]*`", "", l))
    here = os.path.dirname(guide)
    for n, l in enumerate(text):
        for target in re.findall(r"\]\(([^)\s]+)\)", l):
            if re.match(r"[a-z]+:", target):
                continue
            path, _, anchor = target.partition("#")
            if not path:
                if anchor not in anchors:
                    bad.append("%s: a link to #%s, which no heading makes" % (rel, anchor))
                continue
            if not os.path.exists(os.path.join(here, urllib.parse.unquote(path))):
                bad.append("%s: a link to %s, which isn't there" % (rel, path))

    for name in sorted(os.listdir(CASES)):
        if name.startswith("guide_") and name not in quoted:
            bad.append("tests/cases/%s: the guide quotes nothing of it" % name)

    for b in bad:
        print(b)
    print("guidecheck: %d blocks compared with their transcripts, %d problems" % (checked, len(bad)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
