#!/usr/bin/env python3
"""ldcheck.py: ld (cmd/ld, built for the host with the sanitizers) against lld, for tools/hosttest.py.

    python tools/ldcheck.py --ld build/hearth/ld.exe [--ar build/hearth/ar.exe] [--make mingw32-make] [--machine M] [--keep DIR] [--only NAME|cases|kernel]
    python tools/ldcheck.py --share build/x86_64/ldshare --machine x86_64

What ld makes of a program's objects and archives must be what ld.lld makes
of them with lib/libc/MACHINE/user.ld and --gc-sections, byte for byte, and
what ld -k makes of the kernel's what lld makes with kernel/MACHINE/kernel.ld
(its two links, before the symbol table and with it)
(design.md D18): the whole executable, its headers, its sections with their
merged strings and settled relocations, DWARF's sections with their
tombstones, and its symbol table. With --ar, every library the
build makes (llvm-ar rcs, by tools/mkar.py) is made again by Torch's ar
(cmd/ar.c) and must be the same bytes too. The programs are every one the build
links for each machine, x86-64 and AArch64, from the same inputs the
build gives lld (its link lines, as `make -n -B` prints them): /bin's
programs, the ports (lua, awk, qbe, cproc, cpp) with --wrap=main, and the
directories' (rc, as, ld itself), and rc again with -s. Each is linked again by both linkers into
a scratch directory, so a stale build's binary doesn't count.

  cases     small programs of clang's assembly that reach what the
            programs don't: weak symbols, an archive member wanted by
            another member, merged strings aligned beyond a byte,
            constants merged across objects, a hidden symbol, AArch64's
            adrp and add beyond adr's reach, strings and constants of
            every length xxh3 hashes its own way, and with -s, without them; and what both must
            refuse (an undefined symbol, one defined twice)

Where an executable differs, the first byte that differs is named by the
section lld's output has there.

--share makes what the case ld_link finds at /n/host (torchrun.py's
share@ARCH:), for Torch's own ld to link and compare: in ld/, a few of the
machine's programs' objects as the build made them (obj/, debug information
and all), start.o and the libraries without theirs as root.tar has them
(lib/, mkroot.py's llvm-objcopy --strip-debug), what lld makes of those
(NAME.lld), and link, an rc script of a line per program (l NAME ARGS...),
rc's twice, the second time with -s; stamp last.
"""
import argparse
import concurrent.futures
import os
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TARGET = {"x86_64": "x86_64-unknown-none-elf", "arm64": "aarch64-unknown-none-elf"}


MADE = {}


def makelines(make, machine):
    """The build's commands for a machine, as make -n -B prints them (once)."""
    if machine not in MADE:
        env = {k: v for k, v in os.environ.items() if k not in ("MAKEFLAGS", "MAKELEVEL", "MFLAGS", "MAKEOVERRIDES")}
        out = subprocess.run([make, "-n", "-B", "--no-print-directory", "ARCH=" + machine,
                              "build/%s/root.tar" % machine], cwd=ROOT, env=env, capture_output=True, text=True)
        MADE[machine] = (out.stdout.splitlines(), out.stderr)
    return MADE[machine]


def linklines(make, machine):
    """The build's lld lines for a machine's programs."""
    out, err = makelines(make, machine)
    lines = []
    for line in out:
        w = line.split()
        if w and w[0].endswith("ld.lld") and "lib/libc/%s/user.ld" % machine in w:
            lines.append(w)
    if not lines:
        sys.exit("ldcheck: no link lines from make -n: %s" % err[-2000:])
    return lines


def archives(ar, make, machine, tmp):
    """Every library the build makes (tools/mkar.py's llvm-ar rcs), made again by Torch's ar: the same bytes."""
    same, n, bad = 0, 0, []
    for line in makelines(make, machine)[0]:
        w = line.split()
        if len(w) < 5 or not w[1].endswith("mkar.py"):
            continue
        n += 1
        out, objs = w[3], w[4:]
        mine = os.path.join(tmp, "ar-" + os.path.basename(out))
        r = run([ar, "rcs", mine] + objs)
        if r.returncode != 0:
            bad.append("%s: ar %s: %s" % (machine, os.path.basename(out), r.stderr[-1000:]))
        elif open(mine, "rb").read() != open(os.path.join(ROOT, out), "rb").read():
            bad.append("%s: ar's %s isn't llvm-ar's" % (machine, os.path.basename(out)))
        else:
            same += 1
    return same, n, bad


def torchargs(words):
    """lld's line as ld's: the inputs, -o and --wrap; what Torch's layout is, ld knows."""
    args = []
    out = None
    i = 1
    while i < len(words):
        w = words[i]
        if w in ("-m", "-z", "-T"):
            i += 2
            continue
        if w == "-o":
            out = words[i + 1]
            i += 2
            continue
        if w in ("-nostdlib", "-static", "--build-id=none", "--gc-sections"):
            i += 1
            continue
        args.append(w)
        i += 1
    return out, args


def sections(path):
    d = open(path, "rb").read()
    shoff, = struct.unpack_from("<Q", d, 0x28)
    shnum, shstrndx = struct.unpack_from("<HH", d, 0x3c)
    shs = [struct.unpack_from("<IIQQQQIIQQ", d, shoff + i * 64) for i in range(shnum)]
    so = shs[shstrndx][4] if shstrndx < shnum else 0
    res = []
    for s in shs:
        e = d.index(b"\0", so + s[0])
        res.append((d[so + s[0]:e].decode(), s[4], s[5] if s[1] != 8 else 0))
    return res, shoff, shnum


def firstdiff(a, b):
    da, db = open(a, "rb").read(), open(b, "rb").read()
    n = min(len(da), len(db))
    for i in range(n):
        if da[i] != db[i]:
            return i, len(da), len(db)
    return n, len(da), len(db)


def explain(lldout, ldout):
    off, na, nb = firstdiff(lldout, ldout)
    what = "the ELF header" if off < 64 else "the program headers"
    try:
        secs, shoff, shnum = sections(lldout)
        if off >= shoff:
            what = "the section headers (section %d)" % ((off - shoff) // 64)
        else:
            for name, so, size in secs:
                if so <= off < so + size:
                    what = "%s+0x%x" % (name, off - so)
                    break
    except Exception as e:
        what += " (%s)" % e
    return "first differs at 0x%x, in %s; lld's %d bytes, ld's %d" % (off, what, na, nb)


ENV = None


def run(cmd, cwd=ROOT):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, env=ENV)


def linkboth(lld, ld, args, name, dirn, lldargs, ldargs=()):
    """Both linkers on the same inputs: (None, None) if the same, else what differs."""
    a = os.path.join(dirn, name + ".lld")
    b = os.path.join(dirn, name + ".ld")
    r1 = run([lld] + lldargs + ["-o", a] + args)
    r2 = run([ld] + list(ldargs) + ["-o", b] + args)
    if r1.returncode != 0 or r2.returncode != 0:
        if r1.returncode != 0 and r2.returncode != 0:
            return "refused", "%s: both refused it\n%s" % (name, r1.stderr[-400:])
        return "error", "%s: lld %s, ld %s\n%s%s" % (name, "refused" if r1.returncode else "linked",
                                                   "refused" if r2.returncode else "linked",
                                                   r1.stderr[-800:], r2.stderr[-800:])
    if open(a, "rb").read() == open(b, "rb").read():
        return "same", None
    return "differ", "%s: %s" % (name, explain(a, b))


def programs(lld, ld, make, machine, tmp, only):
    jobs = []
    for w in linklines(make, machine):
        out, args = torchargs(w)
        name = os.path.basename(out)
        if only and name != only:
            continue
        # lld's own options: all but its -o and the inputs
        opts = []
        i = 1
        while i < len(w):
            if w[i] in ("-m", "-z", "-T"):
                opts += w[i:i + 2]
                i += 2
            elif w[i] in ("-nostdlib", "-static", "--build-id=none", "--gc-sections"):
                opts.append(w[i])
                i += 1
            elif w[i] == "-o":
                i += 2
            else:
                i += 1
        jobs.append((name, args, opts))
        if name == "rc":
            jobs.append(("rc-s", ["-s"] + args, opts))	# cproc -s: no DWARF, no symbol table
    bad = []
    same = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        futs = [ex.submit(linkboth, lld, ld, args, name, tmp, opts) for name, args, opts in jobs]
        for f in futs:
            r, why = f.result()
            if r == "same":
                same += 1
            else:
                bad.append("%s: %s" % (machine, why or r))
    return same, len(jobs), bad


def kernels(ld, make, machine, tmp):
    """The kernel's two links (without its symbol table, then with it) of the build's objects: lld's with
    kernel/MACHINE/kernel.ld, and ld -k's."""
    env = {k: v for k, v in os.environ.items() if k not in ("MAKEFLAGS", "MAKELEVEL", "MFLAGS", "MAKEOVERRIDES")}
    out = subprocess.run([make, "-n", "-B", "--no-print-directory", "ARCH=" + machine, "build/%s/torch" % machine],
                         cwd=ROOT, env=env, capture_output=True, text=True)
    same, n, bad = 0, 0, []
    for line in out.stdout.splitlines():
        w = line.split()
        if not w or not w[0].endswith("ld.lld") or "kernel/%s/kernel.ld" % machine not in w:
            continue
        n += 1
        o = w.index("-o")
        name = "kernel-" + os.path.basename(w[o + 1])
        objs = [x for x in w[1:] if x.endswith(".o")]
        if not all(os.path.exists(os.path.join(ROOT, x)) for x in objs):
            bad.append("%s: %s: the kernel isn't built" % (machine, name))
            continue
        opts = [x for x in w[1:o] + w[o + 2:] if not x.endswith(".o")]
        r, why = linkboth(w[0], ld, objs, name, tmp, opts, ["-k"])
        if r == "same":
            same += 1
        else:
            bad.append("%s: %s" % (machine, why or r))
    if n == 0:
        bad.append("%s: no kernel link lines from make -n: %s" % (machine, out.stderr[-1000:]))
    return same, n, bad


# the cases: (name, sources by file name, files linked in order, refused)
CASES = {
    "weak": ({
        "a.s": ".globl _start\n_start:\n call f\n call g\n .weak g\n",
        "b.s": ".weak f\nf:\n ret\n",
        "c.s": ".globl f\nf:\n nop\n ret\n",
    }, ["a.o", "b.o", "c.o"], False),
    "members": ({
        "a.s": ".globl _start\n_start:\n call f\n",
        "m1.s": ".globl f\nf:\n call g\n ret\n",
        "m2.s": ".globl g\ng:\n ret\n.globl h\nh:\n ret\n",
        "m3.s": ".globl unused\nunused:\n ret\n",
    }, ["a.o", "lib.a(m3.o m2.o m1.o)"], False),
    "strings": ({
        "a.s": ".globl _start\n_start:\n leaq .Ls1(%rip), %rax\n leaq .Ls2(%rip), %rax\n leaq x(%rip), %rax\n"
               " .section .rodata.str1.16,\"aMS\",@progbits,1\n .p2align 4\n.Ls1: .asciz \"sixteen\"\n"
               " .p2align 4\n.Ls2: .asciz \"aligned\"\n .p2align 4\n.Ls3: .asciz \"dropped\"\n"
               " .section .rodata.cst8,\"aM\",@progbits,8\n .p2align 3\nx: .quad 7\n .quad 8\n",
        "b.s": ".globl g\ng:\n leaq y(%rip), %rax\n ret\n .section .rodata.cst8,\"aM\",@progbits,8\n .p2align 3\ny: .quad 7\n"
               " .section .rodata.str1.1,\"aMS\",@progbits,1\nz: .asciz \"sixteen\"\n",
    }, ["a.o", "b.o"], False),
    "hidden": ({
        "a.s": ".globl _start\n_start:\n call h\n call k\n",
        "b.s": ".globl h\n.hidden h\nh:\n ret\n.globl k\nk:\n ret\nlocal:\n ret\n",
    }, ["a.o", "b.o"], False),
    "undefined": ({
        "a.s": ".globl _start\n_start:\n call nowhere\n",
    }, ["a.o"], True),
    "twice": ({
        "a.s": ".globl _start\n_start:\n ret\n.globl f\nf:\n ret\n",
        "b.s": ".globl f\nf:\n ret\n",
    }, ["a.o", "b.o"], True),
}

CASES_ARM = {
    "weak": ({
        "a.s": ".globl _start\n_start:\n bl f\n bl g\n .weak g\n",
        "b.s": ".weak f\nf:\n ret\n",
        "c.s": ".globl f\nf:\n nop\n ret\n",
    }, ["a.o", "b.o", "c.o"], False),
    "adrp": ({
        "a.s": ".globl _start\n_start:\n adrp x0, near\n add x0, x0, :lo12:near\n adrp x1, far\n add x1, x1, :lo12:far\n"
               " adrp x2, near\n add x3, x2, :lo12:near\n adrp x4, near+8\n add x4, x4, :lo12:near+8\n"
               " adrp x5, s\n ldr x5, [x5, :lo12:s]\n ret\n"
               " .data\nnear: .quad 1\n .quad 2\ns: .quad 3\n .bss\n .zero 0x200000\nfar: .zero 8\n",
    }, ["a.o"], False),
    "strings": ({
        "a.s": ".globl _start\n_start:\n adrp x0, .Ls1\n add x0, x0, :lo12:.Ls1\n adrp x1, x\n ldr x1, [x1, :lo12:x]\n"
               " .section .rodata.str1.1,\"aMS\",@progbits,1\n.Ls1: .asciz \"one\"\n.Ls2: .asciz \"two\"\n"
               " .section .rodata.cst8,\"aM\",@progbits,8\n .p2align 3\nx: .quad 7\n",
        "b.s": ".globl g\ng:\n adrp x0, .Lt\n add x0, x0, :lo12:.Lt\n ret\n"
               " .section .rodata.str1.1,\"aMS\",@progbits,1\n.Lt: .asciz \"one\"\n",
    }, ["a.o", "b.o"], False),
    "undefined": ({
        "a.s": ".globl _start\n_start:\n bl nowhere\n",
    }, ["a.o"], True),
}


def hashes(machine):
    """Strings and constants of every length xxh3 treats differently, some twice, in sections that
    aren't loaded (so every piece is kept): where each lands is the hash's top bits."""
    pb = "@progbits" if machine == "x86_64" else "%progbits"
    start = ".globl _start\n_start:\n ret\n" if machine == "x86_64" else ".globl _start\n_start:\n ret\n"
    lines = [start, ' .section .debug_str,"MS",%s,1\n' % pb]
    lens = [0, 1, 2, 3, 4, 5, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 96, 97, 127, 128, 129, 200, 239, 240,
            241, 255, 256, 500, 1023, 1024, 1025, 1100, 2000]
    for k, n in enumerate(lens):
        for v in range(3):
            text = "".join(chr(ord("a") + (i * 7 + k + v) % 26) for i in range(n))
            lines.append(' .asciz "%s"\n' % text)
        lines.append(' .asciz "%s"\n' % "".join(chr(ord("a") + (i * 7 + k) % 26) for i in range(n)))
    lines.append(' .section .debug_cst,"M",%s,16\n' % pb)
    for k in range(64):
        lines.append(" .quad %d, %d\n" % (k * 0x9e3779b97f4a7c15 % (1 << 63), k % 5))
    return "".join(lines)


def cases(lld, ld, cc, ar, machine, tmp):
    bad = []
    same = 0
    table = dict(CASES if machine == "x86_64" else CASES_ARM)
    table["hashes"] = ({"a.s": hashes(machine)}, ["a.o"], False)
    table["stripped"] = ({"a.s": hashes(machine)}, ["-s", "a.o"], False)
    opts = ["-m", "elf_x86_64" if machine == "x86_64" else "aarch64elf", "-z", "max-page-size=0x1000",
            "-nostdlib", "-static", "--build-id=none", "--gc-sections", "-T",
            os.path.join(ROOT, "lib", "libc", machine, "user.ld")]
    for name, (srcs, order, refused) in table.items():
        d = os.path.join(tmp, "case-" + machine + "-" + name)
        os.makedirs(d, exist_ok=True)
        for f, text in srcs.items():
            open(os.path.join(d, f), "w", newline="\n").write(text)
            r = run([cc, "--target=" + TARGET[machine], "-c", "-o", os.path.join(d, f[:-2] + ".o"), f], cwd=d)
            if r.returncode != 0:
                bad.append("%s: case %s: clang: %s" % (machine, name, r.stderr[-500:]))
        args = []
        for o in order:
            if o.startswith("-"):
                args.append(o)
            elif "(" in o:
                lib, members = o[:-1].split("(")
                if os.path.exists(os.path.join(d, lib)):
                    os.remove(os.path.join(d, lib))
                run([ar, "rcs", lib] + members.split(), cwd=d)
                args.append(os.path.join(d, lib))
            else:
                args.append(os.path.join(d, o))
        r, why = linkboth(lld, ld, args, name, d, opts)
        if (r == "refused") != refused or r in ("differ", "error"):
            bad.append("%s: case %s: %s" % (machine, name, why or r))
        else:
            same += 1
    return same, len(table), bad


def check(ld, cc, env, keep=None, machines=("x86_64", "arm64"), only=None, make="mingw32-make", arexe=None):
    """For hosttest.py too: a machine not built (no build/MACHINE/root.tar) is said to be, not checked.
    arexe, Torch's ar built for the host, makes the build's libraries again, to be llvm-ar's."""
    global ENV
    ENV = env
    ar = os.path.join(os.path.dirname(cc), "llvm-ar" + (".exe" if os.name == "nt" else ""))
    tmp = keep or tempfile.mkdtemp(prefix="ldcheck")
    os.makedirs(tmp, exist_ok=True)
    bad = []
    report = []
    try:
        for m in machines:
            if not os.path.exists(os.path.join(ROOT, "build", m, "root.tar")):
                report.append("%s: not built" % m)
                continue
            sub = os.path.join(tmp, m)
            os.makedirs(sub, exist_ok=True)
            lld = linklines(make, m)[0][0]
            if only not in ("cases", "kernel"):
                s, n, b = programs(lld, os.path.abspath(ld), make, m, sub, only)
                bad += b
                report.append("%s: %d of %d programs the same" % (m, s, n))
            if not only or only == "kernel":
                s, n, b = kernels(os.path.abspath(ld), make, m, sub)
                bad += b
                report.append("%s: %d of %d kernel links the same" % (m, s, n))
            if not only and arexe:
                s, n, b = archives(os.path.abspath(arexe), make, m, sub)
                bad += b
                report.append("%s: %d of %d libraries ar made as llvm-ar" % (m, s, n))
            if (not only or only == "cases") and cc:
                s, n, b = cases(lld, os.path.abspath(ld), cc, ar, m, sub)
                bad += b
                report.append("%s: %d of %d cases as lld's" % (m, s, n))
    finally:
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)
    return bad, "ldcheck: " + "; ".join(report)


# the programs ld_link links on Torch: one of a file, a directory's, libsec's and libip's, libthread's and libgfx's,
# a port's (--wrap=main, ape and libm), and the compiler's
SHARE = ["echo", "ed", "rc", "hget", "lantern", "awk", "qbe", "as", "ld"]


def share(make, machine, out):
    shutil.rmtree(out, True)
    top = os.path.join(out, "ld")
    os.makedirs(os.path.join(top, "lib"))
    build = os.path.join(ROOT, "build", machine)
    lines = {}
    lld = None
    for w in linklines(make, machine):
        o, args = torchargs(w)
        name = os.path.basename(o)
        if name in SHARE:
            lines[name] = args
            lld = w[0]
    missing = [n for n in SHARE if n not in lines]
    if missing:
        sys.exit("ldcheck: no link lines for %s" % " ".join(missing))
    objcopy = os.path.join(os.path.dirname(lld), "llvm-objcopy" + (".exe" if os.name == "nt" else ""))
    opts = ["-m", "elf_x86_64" if machine == "x86_64" else "aarch64elf", "-z", "max-page-size=0x1000",
            "-nostdlib", "-static", "--build-id=none", "--gc-sections", "-T",
            os.path.join(ROOT, "lib", "libc", machine, "user.ld")]
    script = []
    for name in SHARE + ["rc"]:
        args = []
        for a in lines[name]:
            if a.startswith("-"):
                args.append(a)
                continue
            rel = os.path.relpath(os.path.join(ROOT, a), build).replace("\\", "/")
            if a.endswith(".a") or rel.endswith("/start.o"):
                dst = "lib/" + os.path.basename(a)
                if not os.path.exists(os.path.join(top, dst)):
                    r = run([objcopy, "--strip-debug", os.path.join(ROOT, a), os.path.join(top, dst)])
                    if r.returncode != 0:
                        sys.exit("ldcheck: %s: %s" % (objcopy, r.stderr))
            else:
                dst = "obj/" + rel
                os.makedirs(os.path.dirname(os.path.join(top, dst)), exist_ok=True)
                shutil.copyfile(os.path.join(ROOT, a), os.path.join(top, dst))
            args.append(dst)
        label = name
        if name == "rc" and any(l.split()[1] == "rc" for l in script):
            label, args = "rc-s", ["-s"] + args
        r = run([lld] + opts + ["-o", label + ".lld"] + args, cwd=top)
        if r.returncode != 0:
            sys.exit("ldcheck: lld %s: %s" % (label, r.stderr[-2000:]))
        script.append("l %s %s\n" % (label, " ".join(args)))
    with open(os.path.join(top, "link"), "w", newline="\n") as f:
        f.write("".join(script))
    with open(os.path.join(top, "stamp"), "w", newline="\n") as f:
        f.write("ldshare\n")


def main():
    a = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    a.add_argument("--ld")
    a.add_argument("--ar", help="Torch's ar built for the host: the build's libraries made again (cmd/ar.c)")
    a.add_argument("--share", help="make ld_link's share here instead (with --machine)")
    a.add_argument("--make", default="mingw32-make")
    a.add_argument("--cc", default=None, help="the clang to assemble the cases (LLVM-MinGW's, as hosttest.py's)")
    a.add_argument("--keep", help="a directory to leave the executables in")
    a.add_argument("--machine", choices=["x86_64", "arm64"], help="only this machine's")
    a.add_argument("--only", help="only this program, or only the cases, or only the kernel")
    args = a.parse_args()
    if args.share:
        if not args.machine:
            a.error("--share wants --machine")
        share(args.make, args.machine, args.share)
        return
    if not args.ld:
        a.error("--ld or --share")
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import hosttest
    cc = args.cc or hosttest.defaulthostcc()
    env = dict(os.environ, PATH=hosttest.runtimepath(cc))
    bad, last = check(args.ld, cc, env, args.keep, (args.machine,) if args.machine else ("x86_64", "arm64"),
                      args.only, args.make, args.ar)
    for b in bad:
        print(b[:1500])
    print(last)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
