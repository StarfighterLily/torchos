#!/usr/bin/env python3
"""makecheck.py: make (cmd/make), built for the host with the sanitizers, for tools/hosttest.py.

    python tools/makecheck.py --make build/hearth/make.exe [--gnu mingw32-make] [--seed 1] [--runs 200]

What it would run (-n -B) must be what GNU make would, line for line: of each
makefile in tests/host/make, and of Torch's own Makefile, for both machines,
as the host has it and as Torch does (OS=torch, in what build/ARCH/src.tar
holds, which has to be all of it: built for both, or that machine is left out). tests/host/make/bad's are
refused, each with the line its first comment names. Then those makefiles
with random damage, which must bring no report from the sanitizers.
Nothing is run: tests/host/makeos.c stands in for the system, so
$(shell) prints nothing, for GNU make too (its commands print nothing here).
"""
import argparse
import concurrent.futures
import glob
import os
import random
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CASES = os.path.join(ROOT, "tests", "host", "make")
SAYS = re.compile(r"^(make|mingw32-make|\S*make\.exe)(\[\d+\])?: ")
REPORT = re.compile(r"AddressSanitizer|runtime error|UndefinedBehavior")


def clean(env):
    e = {k: v for k, v in env.items() if k not in ("MAKEFLAGS", "MAKELEVEL", "MFLAGS", "MAKEOVERRIDES", "ARCH", "DEBUG")}
    e["ASAN_OPTIONS"] = "detect_leaks=0"
    return e


def lines(text):
    """The commands, a recipe's joined as ours joins them, without what make says itself or blanks that don't matter"""
    text = re.sub(r"\\\r?\n\t?", "", text)
    return [" ".join(l.split()) for l in text.splitlines() if l.strip() and not SAYS.match(l)]


def run(cmd, cwd, env, timeout=120):
    r = subprocess.run(cmd, cwd=cwd, env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=timeout)
    return r.returncode, r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")


def differ(name, want, got):
    if want == got:
        return []
    for i, (w, g) in enumerate(zip(want, got)):
        if w != g:
            k = next((k for k, (x, y) in enumerate(zip(w, g)) if x != y), min(len(w), len(g)))
            k = max(0, k - 60)
            return [f"{name}: line {i + 1}:", "  GNU: ..." + w[k:k + 200], "  ours: ..." + g[k:k + 200]]
    return [f"{name}: GNU make has {len(want)} lines and ours {len(got)}",
            "  the first more: " + (want + got)[min(len(want), len(got))][:200]]


def compare(name, gnu, make, args, cwd, env):
    """[what's wrong], how many lines were the same"""
    quick = ["-r"] if name.startswith("Makefile") else []     # none of GNU's own rules: looking through them is most of its time
    grc, gout, gerr = run([gnu, "--no-print-directory", "-n", "-B"] + quick + args, cwd, env)
    rc, out, err = run([make, "-n", "-B"] + args, cwd, env)
    if REPORT.search(err):
        return [f"{name}: {err[:2000]}"], 0
    if grc != 0:
        return [f"{name}: GNU make: {gerr[:600]}"], 0
    if rc != 0:
        return [f"{name}: {err[:600]}"], 0
    want, got = lines(gout), lines(out)
    if "on Torch" in name:      # start.o is asked for by name there, and .SECONDARY: GNU make puts such a one off till it's used
        want, got = sorted(want), sorted(got)
    return differ(name, want, got), len(want)


def damage(rnd, text):
    b = bytearray(text)
    for _ in range(rnd.randint(1, 8)):
        i = rnd.randrange(len(b) + 1)
        k = rnd.randrange(5)
        if k == 0:
            b[i:i] = rnd.choice([b"$(", b")", b"$", b"%", b":", b"=", b"\\\n", b"\t", b"\n", b"#", b"|", b"&:", b"$$", b"${",
                                 b"ifeq (", b"else\n", b"endif\n", b"$(foreach x,", b"$(call a,", b"$(if ", b"[", b"\x00", b"\xff"])
        elif k == 1:
            del b[i:i + rnd.randint(1, 30)]
        elif k == 2 and i < len(b):
            b[i] = rnd.randrange(256)
        elif k == 3:
            j = rnd.randrange(len(b) + 1)
            b[i:i] = b[j:j + rnd.randint(1, 60)]
        else:
            del b[i:]
        if not b:
            b = bytearray(b"a")
    return bytes(b)


def check(make, env, gnu="mingw32-make", seed=1, runs=200):
    """(bad, report)"""
    make = os.path.abspath(make)
    gnu = shutil.which(gnu, path=env.get("PATH")) or gnu
    env = clean(env)
    bad, same = [], 0
    jobs = []
    for f in sorted(glob.glob(os.path.join(CASES, "*.mk"))):
        jobs.append((os.path.basename(f), ["-f", os.path.basename(f)], CASES))
    ncases = len(jobs)
    src = tempfile.TemporaryDirectory(prefix="makesrc")
    for arch in ("x86_64", "arm64"):
        args = ["ARCH=" + arch, "MKDIRS=python -c pass", "all"]
        jobs.append((f"Makefile {arch} here", ["OS=Windows_NT"] + args, ROOT))
        tar = os.path.join(ROOT, "build", arch, "src.tar")
        if os.path.exists(tar):
            with tarfile.open(tar) as t:
                t.extractall(os.path.join(src.name, arch), filter="data")
            jobs.append((f"Makefile {arch} on Torch", ["OS=torch"] + args, os.path.join(src.name, arch, "torch")))
    workers = max(1, (os.cpu_count() or 2) - 1)
    with concurrent.futures.ThreadPoolExecutor(workers) as pool:
        for b, n in pool.map(lambda j: compare(j[0], gnu, make, j[1], j[2], env), jobs):
            bad += b
            same += n

        def refuse(f):
            with open(f, encoding="utf-8") as h:
                want = re.match(r"# (\d+): (.*)", h.readline())
            name = os.path.basename(f)
            rc, _, err = run([make, "-n", "-f", name], os.path.dirname(f), env)
            if rc != 1 or f"{name}:{want[1]}: " not in err or want[2] not in err or REPORT.search(err):
                return [f"bad/{name}: status {rc}, wanted {want[1]}: {want[2]}: {err[:600]}"]
            return []
        wrong = sorted(glob.glob(os.path.join(CASES, "bad", "*.mk")))
        for b in pool.map(refuse, wrong):
            bad += b

        with tempfile.TemporaryDirectory(prefix="makecheck") as tmp:
            texts = []
            for f in glob.glob(os.path.join(CASES, "*.mk")) + wrong:
                with open(f, "rb") as h:
                    texts.append(h.read())

            def fuzz(n):
                rnd = random.Random(seed * 100000 + n)
                name = os.path.join(tmp, f"{n}.mk")
                text = damage(rnd, rnd.choice(texts))
                with open(name, "wb") as h:
                    h.write(text)
                try:
                    rc, _, err = run([make, "-n", "-B", "-k", "-f", name], tmp, env, 20)
                except subprocess.TimeoutExpired:
                    return [f"damaged {n} (seed {seed}): still running after 20 s: {text[:300]!r}"]
                if REPORT.search(err) or rc not in (0, 1):
                    return [f"damaged {n} (seed {seed}): status {rc}: {err[:1500]}"]
                return []
            for b in pool.map(fuzz, range(runs)):
                bad += b
    src.cleanup()
    return bad, f"{same} lines as GNU make's, of {ncases} makefiles and Torch's {len(jobs) - ncases} ways; {len(wrong)} refused; {runs} damaged"


def main():
    import hosttest
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--make", required=True)
    p.add_argument("--gnu", default="mingw32-make")
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--runs", type=int, default=200)
    a = p.parse_args()
    env = dict(os.environ, PATH=hosttest.runtimepath(hosttest.defaulthostcc()))
    bad, report = check(a.make, env, a.gnu, a.seed, a.runs)
    print("\n".join(bad[:40]) if bad else "ok: " + report)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
