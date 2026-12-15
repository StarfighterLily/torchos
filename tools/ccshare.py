#!/usr/bin/env python3
"""ccshare.py: what the cc_ cases find at /n/host (tools/torchrun.py's share:).

The compiler's passes on Torch are checked against the same sources' answers
elsewhere:

  qbe/        QBE's own tests (third_party/qbe/test/*.ssa), and what the host's
              build of the same QBE writes for each on both of Torch's targets:
              NAME.amd64.s and NAME.arm64.s. list: the names. That QBE has
              Torch's qsort (the Makefile's), since how ties are ordered
              changes what QBE spills: with the host's, two tests differ.
  cproc/      cproc's own tests (third_party/cproc/test, constraint/ too) with
              the answers its authors recorded: NAME.qbe (cproc-qbe -t TARGET),
              NAME.pp (-E) or NAME.err (the message, after its place). qbe.list,
              pp.list and err.list: a name and its target on each line, the
              target from the name (+aarch64) as cproc's runtests has it.
  stamp       written last: the case waits for it

  python tools/ccshare.py --qbe build/hearth/qbe.exe --out build/hearth/ccshare

The host's QBE writes text with Windows's line ends where the host is Windows,
and a checkout with core.autocrlf gives the tests them: neither QBE's nor
cproc's has a carriage return of its own, so they're taken out of everything.
_slow.qbe, a test of how long QBE takes, is left out: it's minutes under QEMU.
"""
import argparse
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TARGETS = {"amd64": "amd64_sysv", "arm64": "arm64"}


def lf(b):
    return b.replace(b"\r\n", b"\n")


def copy(src, dst):
    with open(src, "rb") as f:
        b = f.read()
    with open(dst, "wb") as f:
        f.write(lf(b))


def qbe(exe, out):
    src = os.path.join(ROOT, "third_party", "qbe", "test")
    dst = os.path.join(out, "qbe")
    os.makedirs(dst)
    names = sorted(f[:-4] for f in os.listdir(src) if f.endswith(".ssa"))
    for n in names:
        copy(os.path.join(src, n + ".ssa"), os.path.join(dst, n + ".ssa"))
        for short, target in TARGETS.items():
            r = subprocess.run([exe, "-t", target, os.path.join(src, n + ".ssa")], capture_output=True)
            if r.returncode != 0:
                sys.exit(f"ccshare: the host's qbe -t {target} {n}.ssa failed: {r.stderr.decode(errors='replace')}")
            with open(os.path.join(dst, f"{n}.{short}.s"), "wb") as f:
                f.write(lf(r.stdout))
    with open(os.path.join(dst, "list"), "w", newline="\n") as f:
        f.write("".join(n + "\n" for n in names))


def cproc(out):
    src = os.path.join(ROOT, "third_party", "cproc", "test")
    dst = os.path.join(out, "cproc")
    lists = {"qbe": [], "pp": [], "err": []}
    for sub in ("", "constraint"):
        d = os.path.join(src, sub)
        os.makedirs(os.path.join(dst, sub), exist_ok=True)
        for f in sorted(os.listdir(d)):
            if os.path.isfile(os.path.join(d, f)):
                copy(os.path.join(d, f), os.path.join(dst, sub, f))
        for f in sorted(os.listdir(d)):
            if not f.endswith(".c"):
                continue
            name = (sub + "/" if sub else "") + f[:-2]
            target = name.split("+")[-1] if "+" in name else "x86_64-sysv"
            for kind in lists:
                if os.path.exists(os.path.join(d, f[:-2] + "." + kind)):
                    lists[kind].append(f"{name} {target}\n")
                    break
            else:
                sys.exit(f"ccshare: cproc's test {name} has no answer")
    for kind, lines in lists.items():
        with open(os.path.join(dst, kind + ".list"), "w", newline="\n") as f:
            f.write("".join(lines))


def main():
    a = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    a.add_argument("--qbe", required=True, help="the host's QBE")
    a.add_argument("--out", required=True)
    args = a.parse_args()
    shutil.rmtree(args.out, True)
    os.makedirs(args.out)
    qbe(os.path.abspath(args.qbe), args.out)     # CreateProcess won't run a relative path with a / in it
    cproc(args.out)
    with open(os.path.join(args.out, "stamp"), "w", newline="\n") as f:
        f.write("ccshare\n")


if __name__ == "__main__":
    main()
