#!/usr/bin/env python3
"""mkxorriso.py: build xorriso, which makes the ISO, from third_party/xorriso-1.5.8.

    python tools/mkxorriso.py [--out build/host/xorriso.exe] [--jobs N]

xorriso is a POSIX program: on Windows it is built with Cygwin's gcc and make
(E:\\cygwin64 or C:\\cygwin64, or where CYGWIN_DIR says; packages gcc-core,
binutils, make, libiconv-devel, zlib-devel) and the result needs Cygwin's DLLs
(cygwin1, cygz, cygiconv-2), so run() below puts Cygwin's bin on the PATH. Once
built, only those DLLs are needed. Elsewhere it is built with the host's cc.

The source is configured and compiled outside itself, in build/host/xorriso:
nothing is written under third_party/. Also a module: mkiso.py calls run().
"""
import argparse
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "third_party", "xorriso-1.5.8")
OUT = os.path.join(ROOT, "build", "host", "xorriso.exe")

# What an ISO of files doesn't need: line editing, ACLs and extended attributes, burning through libcdio,
# and running other programs as filters or frontends.
CONFIGURE = ["--disable-libreadline", "--disable-libedit", "--disable-libacl", "--disable-xattr",
             "--disable-libbz2", "--disable-libcdio", "--disable-external-filters", "--disable-launch-frontend"]

# sh -c SCRIPT sh BUILDDIR SRCDIR JOBS. cygpath, where there is one, turns E:\x into /cygdrive/e/x.
SCRIPT = r"""
set -e
if command -v cygpath >/dev/null; then b=$(cygpath -u "$1"); s=$(cygpath -u "$2"); else b=$1; s=$2; fi
shift 2; jobs=$1; shift
cd "$b"
if ! test -f Makefile; then "$s/configure" "$@" >configure.log 2>&1 || { tail -n 30 configure.log; exit 1; }; fi
make -j"$jobs" >make.log 2>&1 || { tail -n 40 make.log; exit 1; }
"""


# Where Cygwin is looked for when CYGWIN_DIR doesn't say: this PC's, then Cygwin's own default.
CYGWIN_PLACES = [r"E:\cygwin64", r"C:\cygwin64"]


def cygwin_bin():
    """Cygwin's bin directory on Windows, None elsewhere."""
    if os.name != "nt":
        return None
    places = [os.environ["CYGWIN_DIR"]] if os.environ.get("CYGWIN_DIR") else CYGWIN_PLACES
    for place in places:
        d = os.path.join(place, "bin")
        if os.path.exists(os.path.join(d, "cygwin1.dll")):
            return d
    sys.exit(f"mkxorriso.py: no Cygwin in {' or '.join(places)} (set CYGWIN_DIR): xorriso needs its DLLs")


def environ():
    """The environment for Cygwin's programs: its bin first, and nothing of MSYS or MinGW to confuse it."""
    env = dict(os.environ)
    cyg = cygwin_bin()
    if cyg:
        env["PATH"] = cyg + os.pathsep + os.path.join(env.get("SystemRoot", r"C:\Windows"), "System32")
    return env


def build(out=OUT, jobs=None):
    work = os.path.join(os.path.dirname(os.path.abspath(out)), "xorriso")
    os.makedirs(work, exist_ok=True)
    cyg = cygwin_bin()
    sh = os.path.join(cyg, "bash.exe") if cyg else "sh"
    if cyg and not os.path.exists(os.path.join(cyg, "gcc.exe")):
        sys.exit("mkxorriso.py: Cygwin has no gcc: install gcc-core binutils make libiconv-devel zlib-devel "
                 "with its setup-x86_64.exe")
    print(f"mkxorriso: building {os.path.relpath(SRC, ROOT)} in {os.path.relpath(work, ROOT)} (a few minutes)",
          flush=True)
    r = subprocess.run([sh, "-c", SCRIPT, "sh", work, SRC, str(jobs or os.cpu_count() or 2)] + CONFIGURE,
                       env=environ())
    if r.returncode:
        sys.exit(f"mkxorriso.py: the build failed: see configure.log and make.log in {work}")
    # libtool leaves the program in .libs on Cygwin, and a wrapper beside it
    for exe in (os.path.join(work, "xorriso", ".libs", "xorriso.exe"), os.path.join(work, "xorriso", "xorriso")):
        if os.path.exists(exe):
            shutil.copyfile(exe, out)
            os.chmod(out, 0o755)
            return out
    sys.exit(f"mkxorriso.py: built, but no xorriso in {work}")


def run(args, exe=OUT, **kw):
    """Run xorriso with args; paths in args are relative, with forward slashes."""
    return subprocess.run([exe] + list(args), env=environ(), **kw)


def main():
    ap = argparse.ArgumentParser(description="build xorriso from third_party")
    ap.add_argument("--out", default=OUT)
    ap.add_argument("--jobs", type=int)
    a = ap.parse_args()
    out = build(a.out, a.jobs)
    r = run(["-version"], out, capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"mkxorriso.py: {out} doesn't run: {r.stderr.strip()}")
    print("mkxorriso:", r.stdout.strip().splitlines()[0])


if __name__ == "__main__":
    main()
