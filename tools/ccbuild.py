#!/usr/bin/env python3
"""ccbuild.py: Torch's userland built on the host by Torch's own compiler, and the same build for Torch to do.

    python tools/ccbuild.py --machine x86_64 --cpp build/hearth/cpp.exe --cproc build/hearth/cproc-qbe.exe
        --qbe build/hearth/qbe.exe --cc E:/LLVM/bin/clang --ar E:/LLVM/bin/llvm-ar --lld E:/LLVM/bin/ld.lld
        --out build/x86_64/ccshare [--only NAME]

N14's proof (roadmap.md; design.md D18): Torch's userland rebuilt on Torch
is the same, byte for byte, as the host's build of it with the same
compiler. The image's userland is clang's, so this is a second build of it,
which the host makes here with cproc's passes built for the host: Plan 9's
cpp (tools/hostlib/cpp), cproc-qbe (build/src/cproc, with Torch's changes)
and QBE (with Torch's qsort), then clang's assembler, llvm-ar and ld.lld,
which Torch's as, ar and ld are each the same bytes as. Torch does the same
with its own cpp, cproc-qbe, qbe, as, ar and ld.

What is built is what the build builds: the libraries (tools/mkar.py's
lines) and the programs (ld.lld's with user.ld), as `make -n -B` prints
them, every object they're made of compiled again from the source the line
compiles, with the -D, -U and -I it gives and the definitions cproc's
driver gives cpp (ports/cproc/config.h), ape's headers last, where clang
finds its own stddef.h and stdint.h. A C file is
    cpp -N DEFINITIONS -I... FILE | cproc-qbe -s -t TARGET | qbe -t TARGET | as
an assembly file with a preprocessor (.S) is cpp -N -P's output assembled,
and a .s is assembled as it is. clang's -include (musl's features.h) is a
file of two #includes in its place (inc/), with the source's directory
searched as clang searches the includer's. What cproc can't compile is left
out, and so is what's made of it:

    cmd/calls.c, fault.c, spin.c     inline assembly: tests that make the
                                     CPU do one particular thing
    musl's MACHINE/*.c               inline assembly: the generic C files
                                     they stand in for are used, as for a
                                     machine musl has none for
    musl's arch/MACHINE/fp_arch.h    inline assembly: arch/generic's, which
                                     is found first (inc/musl)
    musl's nexttoward.c, nexttowardf.c   long double is double here, and
                                     ape's math.h makes nexttoward
                                     nextafter itself (D18)

The share (OUT) is what the case cc_rebuild finds at /n/host:

  src/      the sources and headers the build reads, with Unix's line ends,
            at their paths in the tree (build/src/cproc's and the
            generated awk's too); inc/ the -include stand-ins. src.tar is
            the same, which the build takes out into /tmp/cc/src to read
            there (cpp reading headers over 9P was most of its time)
  host/     the host's libraries (lib/) and programs (bin/)
  build     an rc script: src.tar into /tmp, then everything again with Torch's tools
            into /tmp/cc (objects in four lists at once, c0 to c3, then
            the libraries, then the programs four at a time), then each
            library and program compared with host/'s, the ones that
            differ named
  stamp     written last
"""
import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TARGET = {"x86_64": ("x86_64-sysv", "amd64_sysv"), "arm64": ("aarch64", "arm64")}
CLANG = {"x86_64": "x86_64-unknown-elf", "arm64": "aarch64-unknown-elf"}
MUSLARCH = {"x86_64": "x86_64", "arm64": "aarch64"}
NOCPROC = {"cmd/calls.c", "cmd/fault.c", "cmd/spin.c"}
NOLIBM = {"third_party/musl/src/math/nexttoward.c", "third_party/musl/src/math/nexttowardf.c"}
NPAR = 4


def die(msg):
    sys.exit("ccbuild: " + msg)


def defines(machine):
    """What cproc's driver gives cpp (ports/cproc/config.h): its -D list, the machine's ARCHDEFS among them."""
    text = open(os.path.join(ROOT, "ports", "cproc", "config.h"), encoding="utf-8").read()
    arch = re.search(r'#ifdef __aarch64__(.*?)#else(.*?)#endif', text, re.S)
    own = arch.group(1) if machine == "arm64" else arch.group(2)
    body = text[text.index("preprocesscmd"):]
    body = body[:body.index("};")].replace("ARCHDEFS", re.search(r'#define ARCHDEFS\s+(.*)', own).group(1))
    words = re.findall(r'"([^"]*)"', body)[1:]
    out = []
    i = 0
    while i < len(words):
        if words[i] in ("-D", "-I"):
            if words[i] == "-D":
                out.append("-D" + words[i + 1])
            i += 2
        else:
            out.append(words[i])
            i += 1
    return out


def makelines(make, machine):
    env = {k: v for k, v in os.environ.items() if k not in ("MAKEFLAGS", "MAKELEVEL", "MFLAGS", "MAKEOVERRIDES")}
    r = subprocess.run([make, "-n", "-B", "--no-print-directory", "ARCH=" + machine, "build/%s/root.tar" % machine],
                       cwd=ROOT, env=env, capture_output=True, text=True)
    if r.returncode != 0:
        die("make -n: " + r.stderr[-2000:])
    return [l.split() for l in r.stdout.splitlines() if l.strip()]


class Obj:
    def __init__(self, out, src, flags, include):
        self.out = out          # the build's object (build/M/...)
        self.src = src          # its source, from the tree's top
        self.flags = flags      # -D -U -I, in order
        self.include = include  # clang's -include, or None
        self.kind = os.path.splitext(src)[1]


def objects(lines, machine):
    """Each object the build compiles for the machine, by its output."""
    objs = {}
    for w in lines:
        if not w[0].endswith("clang") or "-c" not in w or "-o" not in w:
            continue
        out = w[w.index("-o") + 1]
        src = w[-1]
        if not out.startswith("build/%s/" % machine) or "/kernel/" in out:
            continue
        flags, include = [], None
        i = 1
        while i < len(w) - 1:
            a = w[i]
            if a == "-include":
                include = w[i + 1]
                i += 2
                continue
            if a in ("-I", "-D", "-U"):
                flags.append(a + w[i + 1])
                i += 2
                continue
            if a.startswith(("-I", "-D", "-U")):
                flags.append(a)
            i += 1
        objs[out] = Obj(out, src, flags, include)
    return objs


def substitute(objs, machine, o):
    """The object the cproc build has in o's place: o, its generic stand-in, or None."""
    ob = objs.get(o)
    if ob is None:
        die("%s: the build uses it, but no line of make's compiles it" % o)
    if ob.src in NOCPROC or ob.src in NOLIBM:
        return None
    arch = "/math/%s/" % MUSLARCH[machine]
    if arch in ob.src and ob.kind == ".c":
        generic = ob.src.replace(arch, "/math/")
        new = o.replace("/math/%s/" % MUSLARCH[machine], "/math/")
        objs.setdefault(new, Obj(new, generic, ob.flags, ob.include))
        return new
    return o


def jobs(lines, machine):
    """(objects, libraries, programs): what to compile, and what to make of it."""
    objs = objects(lines, machine)
    libs, progs = [], []
    used = {}
    for w in lines:
        if len(w) > 4 and w[1].endswith("mkar.py"):
            members = []
            for o in w[4:]:
                s = substitute(objs, machine, o)
                if s is not None:
                    members.append(s)
                    used[s] = objs[s]
            libs.append((w[3], members))
    for w in lines:
        if not (w[0].endswith("ld.lld") and "lib/libc/%s/user.ld" % machine in w):
            continue
        out = w[w.index("-o") + 1]
        opts, args, ok = [], [], True
        i = 1
        while i < len(w):
            a = w[i]
            if a in ("-m", "-z", "-T"):
                opts += w[i:i + 2]
                i += 2
                continue
            if a == "-o":
                i += 2
                continue
            if a.startswith("-"):
                (opts if a in ("-nostdlib", "-static", "--build-id=none", "--gc-sections") else args).append(a)
                i += 1
                continue
            if a.endswith(".o"):
                s = substitute(objs, machine, a)
                if s is None:
                    ok = False
                    break
                used[s] = objs[s]
                args.append(s)
            else:
                args.append(a)
            i += 1
        if ok:
            progs.append((os.path.basename(out), opts, args))
    return used, libs, progs


def lf(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    with open(src, "rb") as f:
        b = f.read()
    with open(dst, "wb") as f:
        f.write(b.replace(b"\r\n", b"\n"))


def tree(objs, srcdir):
    """The sources, and every header in the directories they're searched for in, at their paths."""
    dirs = set()
    for o in objs.values():
        lf(os.path.join(ROOT, o.src), os.path.join(srcdir, o.src))
        dirs.add(os.path.dirname(o.src))
        if o.include:
            lf(os.path.join(ROOT, o.include), os.path.join(srcdir, o.include))
        for f in o.flags:
            if f.startswith("-I"):
                dirs.add(f[2:])
    for d in sorted(dirs):
        full = os.path.join(ROOT, d)
        for root, _, files in os.walk(full):
            for f in files:
                if f.endswith(".h"):
                    p = os.path.join(root, f)
                    lf(p, os.path.join(srcdir, os.path.relpath(p, ROOT)))


def stand_in(o, srcdir):
    """For clang's -include: inc/PATH, the included file then the source, which Plan 9's cpp has no option for.
    Sets o.cpp, what cpp is given: the definitions, the line's -D -U -I, then the file."""
    src, extra = o.src, []
    if o.include:
        src = "inc/" + o.src
        path = os.path.join(srcdir, src)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", newline="\n") as f:
            f.write('#include "%s"\n#include "%s"\n' % (o.include, o.src))
        extra = ["-I.", "-I" + os.path.dirname(o.src)]
    if "-Ilib/ape/include" not in o.flags:
        extra.append("-Ilib/ape/include")
    flags = o.flags
    arch = "-Ithird_party/musl/arch/" + MUSLARCH[o.machine]
    if arch in flags and os.path.exists(os.path.join(ROOT, arch[2:], "fp_arch.h")):
        # its fp_arch.h is inline assembly: the generic one, found first
        lf(os.path.join(ROOT, "third_party/musl/arch/generic/fp_arch.h"), os.path.join(srcdir, "inc/musl/fp_arch.h"))
        i = flags.index(arch)
        flags = flags[:i] + ["-Iinc/musl"] + flags[i:]
    o.cpp = ["-N"] + defines(o.machine) + flags + extra + [src]


def ccout(o):
    """An object's path in the cproc build: the build's, under cc/."""
    return "obj/" + o.out.split("/", 2)[2]


def run(cmd, cwd, input=None, env=None, what=None):
    r = subprocess.run(cmd, cwd=cwd, input=input, capture_output=True, env=env)
    if r.returncode != 0:
        die("%s: %s: %s" % (what or "", os.path.basename(cmd[0]), r.stderr.decode(errors="replace")[-3000:]))
    return r.stdout


def compile1(o, a, machine, srcdir, hostdir):
    ctarget, qtarget = TARGET[machine]
    env = dict(os.environ, objtype=machine)
    obj = os.path.join(hostdir, ccout(o))
    os.makedirs(os.path.dirname(obj), exist_ok=True)
    if o.kind == ".c":
        i = run([a.cpp] + o.cpp, srcdir, env=env, what=o.src)
        q = run([a.cproc, "-s", "-t", ctarget], srcdir, input=i, what=o.src)
        s = run([a.qbe, "-t", qtarget], srcdir, input=q, what=o.src).replace(b"\r\n", b"\n")
    elif o.kind == ".S":
        s = run([a.cpp, "-P"] + o.cpp, srcdir, env=env, what=o.src)
    else:
        s = open(os.path.join(srcdir, o.src), "rb").read()
    asm = obj[:-2] + ".s"
    with open(asm, "wb") as f:
        f.write(s)
    run([a.cc, "--target=" + CLANG[machine], "-c", "-x", "assembler", "-o", obj, asm], srcdir, what=o.src)
    if a.check:
        same(a, [exe(a.check, "as"), "-t", machine, "-o", obj + ".t", asm], obj, srcdir, "as")
    if not a.keep:
        os.remove(asm)


def exe(d, name):
    return os.path.join(os.path.abspath(d), name + (".exe" if os.name == "nt" else ""))


def same(a, cmd, want, cwd, tool):
    """--check: Torch's tool, built for the host, makes cmd's -o (want.t); is it want, byte for byte?"""
    r = subprocess.run(cmd, cwd=cwd, capture_output=True)
    got = os.path.join(cwd, want + ".t")
    ok = r.returncode == 0 and open(got, "rb").read() == open(os.path.join(cwd, want), "rb").read()
    a.checked.append((tool, want, ok, r.stderr.decode(errors="replace").strip()))
    if os.path.exists(got):
        os.remove(got)


def script(objs, libs, progs, machine, ccpath, where):
    """The rc that does it all on Torch."""
    ctarget, qtarget = TARGET[machine]
    out = ["# made by tools/ccbuild.py: Torch's userland by Torch's compiler, compared with the host's\n",
           # the sources in /tmp, read there: from the share, cpp's every header was a walk to the host
           "mkdir -p /tmp/cc/src\n",
           "cd /tmp/cc/src\n",
           "tar xf /n/host/cc/src.tar\n",
           "fn c { o=$1; shift; cpp $* | cproc-qbe -s -t %s | qbe -t %s | as -o /tmp/cc/$o || echo failed: $o }\n" % (ctarget, qtarget),
           "fn S { o=$1; shift; cpp -P $* | as -o /tmp/cc/$o || echo failed: $o }\n",
           "fn s { as -o /tmp/cc/$1 $2 || echo failed: $1 }\n"]
    dirs = sorted({os.path.dirname(ccout(o)) for o in objs.values()} | {"lib", "bin"})
    out.append("mkdir -p " + " ".join("/tmp/cc/" + d for d in dirs) + "\n")
    lists = [[] for _ in range(NPAR)]
    for n, o in enumerate(sorted(objs.values(), key=lambda o: o.out)):
        if o.kind == ".s":
            line = "s %s %s\n" % (ccout(o), o.src)
        else:
            line = "%s %s %s\n" % (o.kind[1], ccout(o), " ".join(quote(x) for x in o.cpp))
        lists[n % NPAR].append(line)
    for n, l in enumerate(lists):
        out.append("{\n" + "".join(l) + "} >/tmp/cc/c%d.log >[2=1] &\n" % n)
    out.append("wait\ncat /tmp/cc/c*.log\n")
    for lib, members in libs:
        out.append("ar rcs /tmp/cc/lib/%s %s\n" % (os.path.basename(lib), " ".join("/tmp/cc/" + ccpath[m] for m in members)))
    groups = [[] for _ in range(NPAR)]
    for n, (name, opts, args) in enumerate(progs):
        ld = " ".join(("/tmp/cc/" + where(x)) if x.endswith((".o", ".a")) else x for x in args)
        groups[n % NPAR].append("ld -o /tmp/cc/bin/%s %s || echo failed: ld %s\n" % (name, ld, name))
    for n, g in enumerate(groups):
        out.append("{\n" + "".join(g) + "} >/tmp/cc/l%d.log >[2=1] &\n" % n)
    out.append("wait\ncat /tmp/cc/l*.log\n")
    # each library and program compared; where one differs, the objects it's made of too
    out.append("fn same { x=$1; shift; if(! cmp -s /tmp/cc/$x /n/host/cc/host/$x){ echo differs: $x; "
               "for(o in $*) cmp -s /tmp/cc/$o /n/host/cc/host/$o || echo '  differs:' $o } }\n")
    for lib, members in libs:
        out.append("same lib/%s %s\n" % (os.path.basename(lib), " ".join(ccpath[m] for m in members)))
    for name, opts, args in progs:
        own = [ccpath[x] for x in args if x in ccpath]
        out.append("same bin/%s %s\n" % (name, " ".join(own)))
    out.append("echo %d libraries and %d programs compared with the host build\n" % (len(libs), len(progs)))
    return out


def quote(a):
    return "'" + a.replace("'", "''") + "'" if re.search(r"[^A-Za-z0-9_./=+:-]", a) else a


def llvm(lines, machine):
    """The build's own clang, llvm-ar and ld.lld, from its lines."""
    cc = next(w[0] for w in lines if w[0].endswith("clang") and "--target=" + CLANG[machine] in w)
    ar = next(w[2] for w in lines if len(w) > 2 and w[1].endswith("mkar.py"))
    lld = next(w[0] for w in lines if w[0].endswith("ld.lld"))
    return cc, ar, lld


def check(hearth, machines=("x86_64", "arm64"), make="mingw32-make", keep=None):
    """For hosttest.py: the userland by cproc's passes for each built machine, Torch's as, ar and ld (hearth's)
    to make what LLVM's do of it. (bad, report)"""
    bad, report = [], []
    tmp = keep or tempfile.mkdtemp(prefix="ccbuild")
    try:
        for m in machines:
            if not os.path.exists(os.path.join(ROOT, "build", m, "root.tar")):
                report.append("%s: not built" % m)
                continue
            a = argparse.Namespace(cpp=exe(hearth, "cpp"), cproc=exe(hearth, "cproc-qbe"), qbe=exe(hearth, "qbe"),
                                   cc=None, ar=None, lld=None, out=os.path.join(tmp, m), machine=m, make=make,
                                   only=None, keep=False, check=hearth)
            try:
                build(a, quiet=True)
            except SystemExit as e:
                bad.append("%s: %s" % (m, e))
                continue
            for tool in ("as", "ar", "ld"):
                n = [c for c in a.checked if c[0] == tool]
                report.append("%s: %d of %d %s" % (m, sum(c[2] for c in n), len(n), tool))
            bad += ["%s: %s's %s differs from LLVM's %s" % (m, c[0], c[1], c[3][:200]) for c in a.checked if not c[2]]
    finally:
        if not keep:
            shutil.rmtree(tmp, True)
    return bad, "the userland by cproc, then " + ", ".join(report) + " as LLVM's"


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    for o in ("cpp", "cproc", "qbe", "out"):
        p.add_argument("--" + o, required=True)
    for o in ("cc", "ar", "lld"):
        p.add_argument("--" + o, help="LLVM's (default: the build's own, from its lines)")
    p.add_argument("--machine", choices=list(TARGET), required=True)
    p.add_argument("--make", default="mingw32-make")
    p.add_argument("--only", help="only this program (and the objects it's made of)")
    p.add_argument("--keep", action="store_true", help="keep each object's assembly beside it (OBJ.s)")
    p.add_argument("--check", metavar="DIR", help="Torch's as, ar and ld built for the host (DIR/as...) must make what LLVM's do")
    a = p.parse_args()
    build(a)
    if a.checked and not all(c[2] for c in a.checked):
        sys.exit(1)


def build(a, quiet=False):
    a.checked = []
    for t in ("cpp", "cproc", "qbe"):
        setattr(a, t, os.path.abspath(getattr(a, t)))
    machine = a.machine
    lines = makelines(a.make, machine)
    cc, ar, lld = llvm(lines, machine)
    a.cc, a.ar, a.lld = a.cc or cc, a.ar or ar, a.lld or lld
    objs, libs, progs = jobs(lines, machine)
    if a.only:
        progs = [x for x in progs if x[0] == a.only]
    out = os.path.abspath(a.out)
    shutil.rmtree(out, True)
    srcdir = os.path.join(out, "cc", "src")
    hostdir = os.path.join(out, "cc", "host")
    tree(objs, srcdir)
    for o in objs.values():
        o.machine = machine
        stand_in(o, srcdir)

    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        for f in [ex.submit(compile1, o, a, machine, srcdir, hostdir) for o in objs.values()]:
            f.result()
    os.makedirs(os.path.join(hostdir, "lib"), exist_ok=True)
    os.makedirs(os.path.join(hostdir, "bin"), exist_ok=True)
    ccpath = {o.out: ccout(o) for o in objs.values()}
    for lib, members in libs:
        dst = os.path.join(hostdir, "lib", os.path.basename(lib))
        run([a.ar, "rcs", dst] + [ccpath[m] for m in members], hostdir)
        if a.check:
            same(a, [exe(a.check, "ar"), "rcs", dst + ".t"] + [ccpath[m] for m in members], "lib/" + os.path.basename(lib), hostdir, "ar")
    libpath = {lib: "lib/" + os.path.basename(lib) for lib, _ in libs}

    def where(x):
        return ccpath.get(x) or libpath.get(x) or x

    def link(name, opts, args):
        user = [o if not o.endswith("user.ld") else os.path.join(ROOT, o) for o in opts]
        run([a.lld] + user + ["-o", "bin/" + name] + [where(x) for x in args], hostdir)
        if a.check:
            same(a, [exe(a.check, "ld"), "-o", "bin/%s.t" % name] + [where(x) for x in args], "bin/" + name, hostdir, "ld")
    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        for f in [ex.submit(link, *x) for x in progs]:
            f.result()

    with tarfile.open(os.path.join(out, "cc", "src.tar"), "w") as t:
        for name in sorted(os.listdir(srcdir)):
            t.add(os.path.join(srcdir, name), name)
    with open(os.path.join(out, "cc", "build"), "w", newline="\n") as f:
        f.writelines(script(objs, libs, progs, machine, ccpath, where))
    with open(os.path.join(out, "cc", "stamp"), "w", newline="\n") as f:
        f.write("ccbuild %s: %d objects, %d libraries, %d programs\n" % (machine, len(objs), len(libs), len(progs)))
    if quiet:
        return
    print("ccbuild %s: %d objects, %d libraries, %d programs" % (machine, len(objs), len(libs), len(progs)))
    if a.check:
        bad = [c for c in a.checked if not c[2]]
        for tool, what, _, err in bad[:20]:
            print("ccbuild: %s's %s differs from LLVM's%s" % (tool, what, (": " + err[:300]) if err else ""))
        for tool in ("as", "ar", "ld"):
            n = [c for c in a.checked if c[0] == tool]
            print("ccbuild: %d of %d made by Torch's %s as LLVM's" % (sum(c[2] for c in n), len(n), tool))


if __name__ == "__main__":
    main()
