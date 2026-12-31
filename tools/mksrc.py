#!/usr/bin/env python3
"""mksrc.py: src.tar, Torch's source for Torch's own make to build there (docs/design.md, D21).

    python tools/mksrc.py --arch x86_64 --out build/x86_64/src.tar

Everything the Makefile's libraries, programs and kernel are made of, under
torch/, and each third-party tree's licence with it. What only the host can
make is in it made, in torch/build/src, where mk/torch.mk looks: QBE, cproc
and cpp with Torch's changes, the kernel's font, and awk's grammar and
table. Text has Unix's line ends whatever the checkout's are; a file's time
is its own, so what's edited there is newer than what was made from it.
The fonts, images, tests and documents aren't in it: root.tar has what of
them Torch wants, and nothing here makes them.
"""
import argparse
import io
import os
import re
import sys
import tarfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LICENCE = re.compile(r"^(LICEN[SC]E|COPYING|COPYRIGHT|AUTHORS|NOTICES|README)", re.I)
CODE = (".c", ".h", ".s", ".S", ".inc")

OURS = ["cmd", "kernel", "lib", "mk", "ports"]
THEIRS = ["third_party/uacpi", "third_party/monocypher", "third_party/bearssl", "third_party/dtoa", "third_party/lua",
          "third_party/awk", "third_party/musl/src/math", "third_party/musl/src/fenv", "third_party/musl/src/internal",
          "third_party/musl/arch/generic", "third_party/musl/arch/x86_64", "third_party/musl/arch/aarch64"]
ALONE = ["Makefile", "tools/mksyms.awk", "third_party/README", "third_party/limine/limine.h", "third_party/limine/LICENSE",
         "third_party/musl/COPYRIGHT"]
NOTBUILT = {"test", "doc", "tools", "minic"}      # QBE's and cproc's own


def walk(top, want, skip=()):
    for d, dirs, files in os.walk(os.path.join(ROOT, top)):
        dirs[:] = sorted(x for x in dirs if x not in skip)
        for f in sorted(files):
            if want(f):
                yield os.path.relpath(os.path.join(d, f), ROOT).replace("\\", "/")


def files(arch):
    """(the file here, its name there), each once"""
    out = [(f, f) for f in ALONE]
    for top in OURS:
        out += [(f, f) for f in walk(top, lambda f: True)]
    for top in THEIRS:
        out += [(f, f) for f in walk(top, lambda f: f.endswith(CODE) or LICENCE.match(f))]
    for name in ("qbe", "cproc", "cpp"):
        out += [(f, f) for f in walk("build/src/" + name, lambda f: f.endswith(CODE) or f == "stamp" or LICENCE.match(f), NOTBUILT)]
    gen = f"build/{arch}/gen/"
    out.append((gen + "font.c", "build/src/font.c"))
    out += [(gen + "awk/" + f, "build/src/awk/" + f) for f in ("awkgram.tab.c", "awkgram.tab.h", "proctab.c")]
    return sorted(set(out), key=lambda x: x[1])


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--arch", required=True)
    p.add_argument("--out", required=True)
    a = p.parse_args()
    every = files(a.arch)
    tmp = a.out + ".new"
    with tarfile.open(tmp, "w", format=tarfile.PAX_FORMAT) as t:
        for src, name in every:
            path = os.path.join(ROOT, src)
            try:
                with open(path, "rb") as f:
                    b = f.read()
            except OSError as e:
                sys.exit(f"mksrc: {e}")
            if b"\0" not in b:
                b = b.replace(b"\r\n", b"\n")
            ti = tarfile.TarInfo("torch/" + name)
            ti.size = len(b)
            ti.mtime = int(os.stat(path).st_mtime)
            ti.mode = 0o644
            ti.uname = ti.gname = "torch"
            t.addfile(ti, io.BytesIO(b))
    os.replace(tmp, a.out)
    print(f"mksrc: {len(every)} files, {os.path.getsize(a.out) >> 10} KB")


if __name__ == "__main__":
    main()
