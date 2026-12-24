#!/usr/bin/env python3
"""ccshare.py: what the cc_ cases find at /n/host (tools/torchrun.py's share:).

The compiler's passes on Torch are checked against the same sources' answers
elsewhere:

  qbe/        QBE's own tests (third_party/qbe/test/*.ssa), and what the host's
              build of the same QBE writes for each on both of Torch's targets:
              NAME.amd64.s and NAME.arm64.s, and what clang's assembler makes
              of each, NAME.amd64.o and NAME.arm64.o (as's answers, cc_as). list: the names. That QBE has
              Torch's qsort (the Makefile's), since how ties are ordered
              changes what QBE spills: with the host's, two tests differ.
  cproc/      cproc's own tests (third_party/cproc/test, constraint/ too) with
              the answers its authors recorded: NAME.qbe (cproc-qbe -t TARGET),
              NAME.pp (-E) or NAME.err (the message, after its place). qbe.list,
              pp.list and err.list: a name and its target on each line, the
              target from the name (+aarch64) as cproc's runtests has it.
              For each of qbe.list's on x86-64, NAME.s, its NAME.qbe through
              the host's QBE, and NAME.o, clang's assembler's of that (cc_as);
              for each on x86-64 or AArch64 that QBE can make AArch64's of,
              NAME.arm64.s and NAME.arm64.o, the same for AArch64, and
              arm64.list their names.
              Not Torch's QBE's: QBE reads s_nan with the C library's
              fscanf, and the host's gives NaN other bits than Torch's.
  stamp       written last: the case waits for it

  python tools/ccshare.py --qbe build/hearth/qbe.exe --cc E:/LLVM/bin/clang --out build/hearth/ccshare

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


CLANGTARGET = {"amd64": "x86_64-unknown-elf", "arm64": "aarch64-unknown-elf"}


def assemble(cc, src, obj, short="amd64"):
    """clang's assembler's object for src: what as must make of it"""
    r = subprocess.run([cc, "--target=" + CLANGTARGET[short], "-c", "-x", "assembler", "-o", obj, src],
                       capture_output=True)
    if r.returncode != 0:
        sys.exit(f"ccshare: clang -c {src} failed: {r.stderr.decode(errors='replace')}")


def qbe(exe, cc, out):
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
            assemble(cc, os.path.join(dst, f"{n}.{short}.s"), os.path.join(dst, f"{n}.{short}.o"), short)
    with open(os.path.join(dst, "list"), "w", newline="\n") as f:
        f.write("".join(n + "\n" for n in names))


def cproc(exe, cc, out):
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
    arm = []
    for line in lists["qbe"]:
        name, target = line.split()
        if target not in ("x86_64-sysv", "aarch64"):
            continue
        for short, qtarget, suffix in (("amd64", "amd64_sysv", ""), ("arm64", "arm64", ".arm64")):
            if short == "amd64" and target != "x86_64-sysv":
                continue
            r = subprocess.run([exe, "-t", qtarget, os.path.join(dst, name + ".qbe")], capture_output=True)
            if r.returncode != 0 and short == "arm64":
                break       # x86-64's IL that QBE can't make AArch64's of (an extern thread-local)
            if r.returncode != 0:
                sys.exit(f"ccshare: the host's qbe -t {qtarget} {name}.qbe failed: {r.stderr.decode(errors='replace')}")
            s = os.path.join(dst, name + suffix + ".s")
            with open(s, "wb") as f:
                f.write(lf(r.stdout))
            assemble(cc, s, os.path.join(dst, name + suffix + ".o"), short)
            if short == "arm64":
                arm.append(name + "\n")
    with open(os.path.join(dst, "arm64.list"), "w", newline="\n") as f:
        f.write("".join(arm))


def main():
    a = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    a.add_argument("--qbe", required=True, help="the host's QBE")
    a.add_argument("--cc", required=True, help="the clang whose assembler as is checked against")
    a.add_argument("--out", required=True)
    args = a.parse_args()
    shutil.rmtree(args.out, True)
    os.makedirs(args.out)
    exe = os.path.abspath(args.qbe)     # CreateProcess won't run a relative path with a / in it
    qbe(exe, args.cc, args.out)
    cproc(exe, args.cc, args.out)
    with open(os.path.join(args.out, "stamp"), "w", newline="\n") as f:
        f.write("ccshare\n")


if __name__ == "__main__":
    main()
