#!/usr/bin/env python3
"""budget.py: the kernel's line counts against docs/design.md §6.

    python tools/budget.py

Lines of C and assembly, without comments and blank lines. Exits 1 if a part
is over its budget, or a driver is over 3,000 lines (which needs a note in
design.md, and then an entry in NOTED below).
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUDGET = {"kernel/port": 30000, "kernel/x86_64": 8000, "kernel/arm64": 8000}
DRIVER_LIMIT = 3000
NOTED = set()           # drivers design.md §6 allows over the limit


def count(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        text = f.read()
    # comments out (a string holding /* would fool this; the kernel has none), then blank lines
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    return sum(1 for line in text.split("\n") if line.strip())


def tree(rel):
    total = 0
    for dirpath, _, names in os.walk(os.path.join(ROOT, rel)):
        for name in names:
            if name.endswith((".c", ".h", ".S")):
                total += count(os.path.join(dirpath, name))
    return total


def main():
    over = False
    for rel, budget in BUDGET.items():
        n = tree(rel)
        mark = ""
        if n > budget:
            mark = "  OVER"
            over = True
        print(f"{rel + '/':18} {n:6} of {budget:6}  {100 * n // budget:3}%{mark}")
    print(f"{'kernel/include/':18} {tree('kernel/include'):6}")
    drivers = os.path.join(ROOT, "kernel", "drivers")
    total = 0
    for name in sorted(os.listdir(drivers)):
        n = count(os.path.join(drivers, name))
        total += n
        if n > DRIVER_LIMIT and name not in NOTED:
            print(f"kernel/drivers/{name}: {n} lines, over {DRIVER_LIMIT} with no note in design.md")
            over = True
    print(f"{'kernel/drivers/':18} {total:6}  (no budget)")
    sys.exit(1 if over else 0)


if __name__ == "__main__":
    main()
