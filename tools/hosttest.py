#!/usr/bin/env python3
"""hosttest.py: the host tests of TCP's engine, Hearth, libfat, libregexp, libflate, libgfx, libip, libsec, ed, diff, as and ld (docs/build.md, "Host unit tests").

    python tools/hosttest.py --dir build/hearth --root build/x86_64/root.tar [--seeds 8] [--steps 4000] [--only regexp]

Runs hearthtest (built with ASan and UBSan) for seeds 1..n, a few at a
time; then makes a file system from root.tar with the sanitized mkhearth
and checks it with the sanitized hearthck, and makes it twice more with
the plain mkhearth to see that the same input gives the same bytes.
Then fattest (the same sanitizers) for the seeds: what each left is checked
by fatck.py, against what its model holds, and what it left part way
through its writes, as a machine stopped there would (fatck.py --crash).
Then libregexp against Python's re (regexpgen.py makes the cases) and
libflate against zlib, its size against classic zlib's (flatecheck.py, zsize), and ed, diff and the text tools against what
they should do (progcheck.py, textcheck.py), disk/part on images of disks against a table's parser in Python
(partcheck.py), stopped at each of its writes too, disk/sd on disks' answers made up here (sdcheck.py), as against clang's assembler, byte for byte
(ascheck.py), and ld against lld, byte for byte, on every program each
built machine links (ldcheck.py); make's -n against GNU make's, on makefiles written for it and on Torch's
own (makecheck.py); then the userland and the kernel compiled by cproc's passes, for
each built machine, assembled, archived and linked by Torch's as, ar and ld, to be what LLVM's
make of it, and each library and kernel listed by Torch's nm as llvm-nm lists it (ccbuild.py --check:
what cc_rebuild does on Torch). TCP's engine talks to itself over a wire that
loses, repeats and reorders (tcptest), and libip's DNS and DHCP parsers are
given damaged messages (netmsgtest), as what USB devices say of themselves is
(usbtest), for the seeds; and rc's functions, random ones, are read back from the text a
shell gives its children of them (rctest). ec, Ember's compiler (sanitized), on Torch's Ember
programs for both machines, through the host's cpp and QBE, and on wrong ones
(tests/host/ec), each of which it must refuse without a sanitizer's report
libsec (sectest) against the published answers of
Monocypher's primitives and of Noise's handshakes, then handshakes and sealed
messages, damaged on the way, between random keys. libgfx's PNG against one
written in Python (gfxcheck.py), and its drawing against a plain model.
On Windows the sanitizers' runtime is a DLL beside LLVM-MinGW's MinGW
libraries (--hostcc says which clang), which is put on the PATH here.
"""
import argparse
import concurrent.futures
import glob
import os
import random
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ascheck  # noqa: E402
import fatck  # noqa: E402
import flatecheck  # noqa: E402
import gfxcheck  # noqa: E402
import ldcheck  # noqa: E402
import makecheck  # noqa: E402
import ccbuild  # noqa: E402
import partcheck  # noqa: E402
import sdcheck  # noqa: E402
import progcheck  # noqa: E402
import regexpgen  # noqa: E402


def defaulthostcc():
    """The Makefile's HOSTCC when run by hand: LLVM_MINGW_DIR's clang, or E:/LLVM-MinGW-UCRT's, or the PATH's."""
    d = os.environ.get("LLVM_MINGW_DIR")
    if d is None and os.path.exists("E:/LLVM-MinGW-UCRT/bin/clang.exe"):
        d = "E:/LLVM-MinGW-UCRT"
    return os.path.join(d, "bin", "clang") if d else "clang"


def runtimepath(hostcc):
    """The PATH with the ASan DLL's directory first, where the host needs it.

    The DLL is the one beside the clang that built the tests (LLVM-MinGW's:
    the official LLVM for Windows has none for MinGW)."""
    path = os.environ.get("PATH", "")
    if os.name != "nt":
        return path
    clang = shutil.which(hostcc)
    if clang is not None:
        top = os.path.dirname(os.path.dirname(clang))
        for sub in ("x86_64-w64-mingw32/bin", "bin"):
            d = os.path.join(top, sub)
            if os.path.exists(os.path.join(d, "libclang_rt.asan_dynamic-x86_64.dll")):
                return d + os.pathsep + path
    # Without it every sanitized test exits 0xC0000135 (3221225781), a DLL not found, and says nothing more.
    print(f"hosttest: no ASan runtime beside {hostcc}: the sanitized tests won't start (set LLVM_MINGW_DIR or --hostcc)",
          file=sys.stderr)
    return path


def exe(d, name):
    return os.path.join(d, name + (".exe" if os.name == "nt" else ""))


def run(cmd, env, timeout=1800):
    p = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=timeout)
    return p.returncode, p.stdout + p.stderr


def hearth(a, env):
    """Hearth's tests: how many passed, and failed."""
    failed = 0
    passed = 0

    def seed(n):
        return n, run([exe(a.dir, "hearthtest"), str(n), str(a.steps)], env)

    workers = max(1, (os.cpu_count() or 2) - 1)
    with concurrent.futures.ThreadPoolExecutor(workers) as pool:
        for n, (rc, out) in pool.map(seed, range(1, a.seeds + 1)):
            last = out.strip().splitlines()[-1] if out.strip() else "(no output)"
            if rc == 0:
                passed += 1
                print(f"ok    hearthtest {n}: {last}")
            else:
                failed += 1
                print(f"FAIL  hearthtest {n} (exit {rc}):")
                print("\n".join(out.strip().splitlines()[-30:]))

    img = os.path.join(a.dir, "root.img")
    uuid = "0123456789abcdef0123456789abcdef"
    mk = ["-s", "64M", "-t", "0", "-u", uuid, "-r", a.root]
    steps = [
        ("mkhearth -r root.tar", [exe(a.dir, "mkhearth-san")] + mk + [img]),
        ("hearthck of it", [exe(a.dir, "hearthck-san"), "-v", img]),
    ]
    for what, cmd in steps:
        rc, out = run(cmd, env)
        if rc == 0:
            passed += 1
            print(f"ok    {what}" + (f": {out.strip()}" if out.strip() else ""))
        else:
            failed += 1
            print(f"FAIL  {what} (exit {rc}):\n{out}")

    # the same input, the same bytes (the build's disk.img depends on it)
    one, two = img + ".1", img + ".2"
    for f in (one, two):
        rc, out = run([exe(a.dir, "mkhearth")] + mk + [f], env)
        if rc != 0:
            print(f"FAIL  mkhearth (exit {rc}):\n{out}")
            failed += 1
    with open(img, "rb") as f0, open(one, "rb") as f1, open(two, "rb") as f2:
        a0, a1, a2 = f0.read(), f1.read(), f2.read()
    if a0 == a1 == a2:
        passed += 1
        print("ok    mkhearth twice, and sanitized: the same bytes")
    else:
        failed += 1
        print("FAIL  mkhearth made different bytes from the same input")
    for f in (img, one, two):
        os.remove(f)
    return passed, failed


def volume(name, crash=False):
    with open(name, "rb") as f:
        return fatck.Fat(f.read(), crash)


def powercuts(vol, writes, n, rng):
    """The power cut n times among the writes: all before the last flush is there, and of those since any sectors."""
    flushes = [i for i, (off, _) in enumerate(writes) if off < 0]
    moments = sorted([rng.randrange(len(writes)) for _ in range(n // 2)] + [rng.choice(flushes) for _ in range(n - n // 2)])
    done = 0
    for m in moments:
        last = max([i for i in flushes if i < m], default=-1)
        for off, data in writes[done:last + 1]:
            if off >= 0:
                vol[off:off + len(data)] = data
        done = max(done, last + 1)
        sectors = [(off + s, data[s:s + 512]) for off, data in writes[last + 1:m] if off >= 0 for s in range(0, len(data), 512)]
        for _ in range(3):
            cut = bytearray(vol)
            if rng.random() < 0.5 and sectors:
                gone = set(rng.sample(range(len(sectors)), min(len(sectors), rng.randrange(1, 4))))
            else:
                share = rng.random()
                gone = set(i for i in range(len(sectors)) if rng.random() < share)
            for i, (off, data) in enumerate(sectors):
                if i not in gone:
                    cut[off:off + len(data)] = data
            problems = fatck.Fat(cut, True).problems
            if problems:
                return [f"the power cut at write {m}, {len(gone)} of {len(sectors)} sectors since flush {last} lost: {p}"
                        for p in problems]
    return []


def crashes(img):
    """The volume as a machine stopped after each Kth write would leave it: what's wrong."""
    with open(img, "rb") as f:
        vol = bytearray(f.read())
    with open(img[:-5] + ".log", "rb") as f:
        log = f.read()
    writes = []
    at = 0
    while at < len(log):
        off, n = struct.unpack_from("<qi", log, at)
        writes.append((off, log[at + 12:at + 12 + n]))
        at += 12 + n
    # a FAT32 volume's FAT is large: fewer of them
    every = max(1, len(writes) // (40 if len(vol) > 16 << 20 else 250))
    problems = powercuts(bytearray(vol), writes, 20 if len(vol) > 16 << 20 else 120, random.Random(len(writes)))
    if problems:
        return [f"{img}: {p}" for p in problems]
    for k, (off, data) in enumerate(writes, 1):
        if off < 0:
            continue
        vol[off:off + len(data)] = data
        if k % every == 0:
            problems = fatck.Fat(vol, True).problems
            if problems:
                return [f"{img}: stopped after write {k}: {p}" for p in problems]
    return []


def fattest(d, n, steps, env):
    """One seed of fattest, and fatck of the volumes it leaves: what went wrong ([] if nothing), and its last line."""
    prefix = os.path.join(d, f"fattest{n}")
    rc, out = run([exe(d, "fattest"), str(n), str(steps), prefix], env)
    last = out.strip().splitlines()[-1] if out.strip() else "(no output)"
    if rc != 0:
        return [f"exit {rc}"] + out.strip().splitlines()[-30:], last
    bad = []
    for img in sorted(glob.glob(prefix + ".*.img")):
        fat = volume(img)
        bad += [f"{img}: {p}" for p in fat.problems]
        with open(img[:-4] + ".lst", encoding="utf-8") as f:
            want = sorted(f.read().splitlines())
        if sorted(fat.listing()) != want:
            bad.append(f"{img}: not what the model has")
    for img in sorted(glob.glob(prefix + ".*.base")):
        bad += crashes(img)
    if not bad:
        for f in glob.glob(prefix + ".*"):
            os.remove(f)
    return bad, last


ECDEFS = {"x86_64": ["-D__x86_64__", "-D__amd64__"], "arm64": ["-D__aarch64__"]}
QBET = {"x86_64": "amd64_sysv", "arm64": "arm64"}


def ectest(a, env):
    """ec on the host: what's wrong, and a line. The headers are root.tar's /sys/include."""
    bad = []
    n = 0
    # / even on Windows: a file's name is __FILE__, in a string, where \ is an escape
    tests = sorted(f.replace(os.sep, "/") for f in glob.glob("root/sys/src/ember/test/*.em"))
    wrong = sorted(f.replace(os.sep, "/") for f in glob.glob("tests/host/ec/*.em") + glob.glob("tests/host/ec/*.i"))
    with tempfile.TemporaryDirectory() as tmp:
        with tarfile.open(a.root) as t:
            members = [m for m in t.getmembers() if m.name.startswith("sys/include/") and m.name.count("/") == 2]
            t.extractall(tmp, members=members, filter="data")
        inc = os.path.join(tmp, "sys", "include")
        for m in ECDEFS:
            made = []
            for f in tests + wrong:
                n += 1
                name = os.path.basename(f)
                i, q, o = (os.path.join(tmp, name + "." + m + x) for x in (".i", ".qbe", ".s"))
                if f.endswith(".i"):
                    i = f
                else:
                    cpp = [exe(a.dir, "cpp"), "-+", "-D__EMBER__=3", "-D__torch__"] + ECDEFS[m] + \
                        ["-D__LP64__", "-I" + os.path.dirname(f), "-I" + inc, f]
                    p = subprocess.run(cpp, env=dict(env, objtype=m), capture_output=True, text=True, timeout=60)
                    if p.returncode != 0:
                        bad.append(f"{m} {f}: cpp: {p.stderr.strip()}")
                        continue
                    with open(i, "w", encoding="utf-8", newline="") as w:
                        w.write(p.stdout)
                rc, out = run([exe(a.dir, "ec"), "-t", m, "-emit-qbe", "-o", q, i], env, timeout=60)
                if "Sanitizer" in out or "runtime error" in out:
                    bad.append(f"{m} {f}: " + out.strip()[-2000:])
                elif f in wrong:
                    if rc == 0 or ":" not in out:
                        bad.append(f"{m} {f}: ec took it (exit {rc}): {out.strip()}")
                    elif os.path.exists(q):
                        bad.append(f"{m} {f}: ec -o left {os.path.basename(q)} after its errors")
                    else:
                        # without -o: nothing made beside it either
                        d = os.path.join(tmp, "wrong-" + m)
                        os.makedirs(d, exist_ok=True)
                        subprocess.run([os.path.abspath(exe(a.dir, "ec")), "-t", m, "-emit-qbe", os.path.abspath(i)],
                                       cwd=d, env=env, capture_output=True, timeout=60)
                        if os.listdir(d):
                            bad.append(f"{m} {f}: ec left {os.listdir(d)} after its errors")
                            for x in os.listdir(d):
                                os.remove(os.path.join(d, x))
                elif rc != 0:
                    bad.append(f"{m} {f}: ec: {out.strip()}")
                else:
                    rc, out = run([exe(a.dir, "qbe"), "-t", QBET[m], "-o", o, q], env, timeout=60)
                    if rc != 0:
                        bad.append(f"{m} {f}: qbe: {out.strip()}")
                    made.append(os.path.abspath(i))
            # every program in one run, as ec a.em b.em is: nothing of one file may be left for the next
            n += 1
            d = os.path.join(tmp, "all-" + m)
            os.makedirs(d)
            p = subprocess.run([os.path.abspath(exe(a.dir, "ec")), "-t", m, "-emit-qbe"] + made, cwd=d, env=env,
                               capture_output=True, text=True, timeout=120)
            if p.returncode != 0:
                bad.append(f"{m} all in one run: ec: {(p.stdout + p.stderr).strip()[-2000:]}")
            for q in sorted(os.listdir(d)):
                rc, out = run([exe(a.dir, "qbe"), "-t", QBET[m], "-o", os.path.join(d, q + ".s"), os.path.join(d, q)], env, timeout=60)
                if rc != 0:
                    bad.append(f"{m} all in one run: qbe {q}: {out.strip()}")
    return bad, f"{n} compiled: {len(tests)} programs and {len(wrong)} wrong ones, for each machine, and the programs in one run"


def retest(a, env):
    """libregexp: what's wrong, and a line."""
    cases = list(regexpgen.FIXED)
    for seed in range(1, a.seeds + 1):
        cases += regexpgen.cases(1500, seed) + regexpgen.cases(1000, seed + 1000, True)
    p = subprocess.run([os.path.abspath(exe(a.dir, "retest"))], input=("\n".join(cases) + "\n").encode(errors="surrogateescape"),
                       env=env, capture_output=True, timeout=600)
    out = (p.stdout + p.stderr).decode("utf-8", "replace").strip().splitlines() or ["(no output)"]
    return ([] if p.returncode == 0 else out[-30:]), out[-1]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--hostcc", default=defaulthostcc(),
                    help="the clang the tests were built with (the Makefile's HOSTCC; found as it finds it)")
    ap.add_argument("--dir", required=True)
    ap.add_argument("--root", required=True)
    ap.add_argument("--fonts", help="/lib/font as built, for fonttest")
    ap.add_argument("--seeds", type=int, default=8)
    ap.add_argument("--steps", type=int, default=4000)
    ap.add_argument("--only", choices=["hearth", "fat", "net", "sec", "regexp", "flate", "gfx", "prog", "part", "sd", "rc", "as", "ld", "make", "ec", "cc"])
    a = ap.parse_args()

    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    env = dict(os.environ, PATH=runtimepath(a.hostcc))
    passed = failed = 0
    if a.only in (None, "hearth"):
        passed, failed = hearth(a, env)
    if a.only in (None, "fat"):
        workers = max(1, (os.cpu_count() or 2) - 1)
        with concurrent.futures.ThreadPoolExecutor(workers) as pool:
            seeds = range(1, a.seeds + 1)
            for n, (bad, last) in zip(seeds, pool.map(lambda n: fattest(a.dir, n, a.steps, env), seeds)):
                if bad:
                    failed += 1
                    print(f"FAIL  fattest {n}:")
                    print("\n".join(bad[:30]))
                else:
                    passed += 1
                    print(f"ok    fattest {n}: {last}")

    groups = {"net": (("netmsgtest", a.steps), ("usbtest", a.steps), ("tcptest", a.steps // 8)),
              "sec": (("sectest", a.steps // 4),),
              "rc": (("rctest", a.steps // 4),)}
    tests = [t for g, ts in groups.items() if a.only in (None, g) for t in ts]
    if tests:
        workers = max(1, (os.cpu_count() or 2) - 1)
        jobs = [(t, n, rounds) for t, rounds in tests for n in range(1, a.seeds + 1)]
        with concurrent.futures.ThreadPoolExecutor(workers) as pool:
            for (t, n, _), (rc, out) in zip(jobs, pool.map(lambda j: run([exe(a.dir, j[0]), str(j[1]), str(j[2])], env), jobs)):
                last = out.strip().splitlines()[-1] if out.strip() else "(no output)"
                if rc == 0:
                    passed += 1
                    print(f"ok    {t} {n}: {last}")
                else:
                    failed += 1
                    print(f"FAIL  {t} {n} (exit {rc}):")
                    print("\n".join(out.strip().splitlines()[-30:]))

    if a.only in (None, "gfx"):
        for n in range(1, a.seeds + 1):
            rc, out = run([exe(a.dir, "gfxtest"), "draw", str(n)], env)
            if rc == 0:
                passed += 1
                print(f"ok    gfxtest draw {n}")
            else:
                failed += 1
                print(f"FAIL  gfxtest draw {n} (exit {rc}):")
                print("\n".join(out.strip().splitlines()[-30:]))

    if a.only in (None, "gfx") and a.fonts:
        for n in range(1, a.seeds + 1):
            rc, out = run([exe(a.dir, "fonttest"), a.fonts, str(n), "60"], env)
            if rc == 0:
                passed += 1
                print(f"ok    fonttest {n}: {out.strip()}")
            else:
                failed += 1
                print(f"FAIL  fonttest {n} (exit {rc}):")
                print("\n".join(out.strip().splitlines()[-30:]))

    for name, test in (("regexp", lambda: retest(a, env)),
                       ("gfx", lambda: gfxcheck.check(exe(a.dir, "gfxtest"), env)),
                       ("flate", lambda: flatecheck.check(exe(a.dir, "flatetest"), exe(a.dir, "zsize"), a.root, env)),
                       ("prog", lambda: progcheck.check(a.dir, env)),
                       ("part", lambda: partcheck.check(exe(a.dir, "part"), env)),
                       ("sd", lambda: sdcheck.check(exe(a.dir, "sd"), env)),
                       ("as", lambda: ascheck.check(exe(a.dir, "as"), exe(a.dir, "qbe"), a.hostcc, env)),
                       ("ld", lambda: ldcheck.check(exe(a.dir, "ld"), a.hostcc, env, arexe=exe(a.dir, "ar"))),
                       ("make", lambda: makecheck.check(exe(a.dir, "make"), env)),
                       ("ec", lambda: ectest(a, env)),
                       ("cc", lambda: ccbuild.check(a.dir))):
        if a.only not in (None, name):
            continue
        what = {"prog": "programs", "part": "disk/part", "sd": "disk/sd", "as": "as", "ld": "ld", "make": "make", "ec": "ec", "cc": "cproc's build"}.get(name, "lib" + name)
        bad, last = test()
        if bad:
            failed += 1
            print(f"FAIL  {what}:")
            print("\n".join(bad[:30]))
        else:
            passed += 1
            print(f"ok    {what}: {last}")

    print(f"{passed} passed, {failed} failed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
