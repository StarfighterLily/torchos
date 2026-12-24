#!/usr/bin/env python3
"""mksyms.py: the kernel's own symbol table, for panic's backtraces.

    python tools/mksyms.py --empty out.c          a table with nothing in it, for the first link
    python tools/mksyms.py [--nm NM] kernel-elf out.c   the table for that kernel's functions

NM is the llvm-nm to run (the Makefile passes its own: on Windows LLVM
isn't on the PATH); llvm-nm on the PATH by default.

The kernel is linked twice. The first link, with the empty table, fixes every
function's address; this reads them (with llvm-nm) and writes the real table;
the second link includes it. The table lives in the section .syms, which
kernel.ld places after everything else, so adding it moves nothing and two
links are enough.

On Torch, where tools/ccbuild.py's build links the kernel with Torch's
own ld, tools/mksyms.awk makes the same file from Torch's nm -n.

Layout (kernel/port/panic.c reads it): nsym; symaddr[], ascending; symname[],
each symbol's offset into symnames; symnames, the names, each ending in 0.
"""
import subprocess
import sys

HEAD = """/* the kernel's symbol table, made from its first link's functions (tools/mksyms.py; mksyms.awk on Torch): do not edit */
#include "u.h"

#define SYMS __attribute__((section(".syms"), used))
"""


def main():
    args = sys.argv[1:]
    nm = "llvm-nm"
    if len(args) == 4 and args[0] == "--nm":
        nm = args[1]
        args = args[2:]
    if len(args) != 2:
        sys.exit(__doc__)
    sys.argv[1:] = args
    syms = []
    if sys.argv[1] != "--empty":
        out = subprocess.run([nm, "-n", "--defined-only", sys.argv[1]],
                             check=True, capture_output=True, text=True).stdout
        for line in out.splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[1] in "Tt":
                syms.append((int(parts[0], 16), parts[2]))
        syms.sort()
    lines = [HEAD, f"SYMS const u32 nsym = {len(syms)};"]
    lines.append("SYMS const u64 symaddr[] = {")
    lines += [f"\t0x{addr:016x}ULL," for addr, _ in syms] or ["\t0,"]
    lines.append("};")
    lines.append("SYMS const u32 symname[] = {")
    off = 0
    for _, name in syms:
        lines.append(f"\t{off},")
        off += len(name) + 1
    if not syms:
        lines.append("\t0,")
    lines.append("};")
    lines.append("SYMS const char symnames[] =")
    lines += [f'\t"{name}\\0"' for _, name in syms] or ['\t""']
    lines.append(";")
    with open(sys.argv[2], "w", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
