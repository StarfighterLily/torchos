#!/usr/bin/env python3
"""hosttest.py: Hearth's host tests (docs/build.md, "Host unit tests").

    python tools/hosttest.py --dir build/hearth --root build/x86_64/root.tar [--seeds 8] [--steps 4000]

Runs hearthtest (built with ASan and UBSan) for seeds 1..n, a few at a
time; then makes a file system from root.tar with the sanitized mkhearth
and checks it with the sanitized hearthck, and makes it twice more with
the plain mkhearth to see that the same input gives the same bytes.
On Windows the sanitizers' runtime is a DLL beside clang's MinGW
libraries, which is put on the PATH here.
"""
import argparse
import concurrent.futures
import os
import shutil
import subprocess
import sys


def runtimepath():
    """The PATH with the ASan DLL's directory first, where the host needs it."""
    path = os.environ.get("PATH", "")
    if os.name != "nt":
        return path
    clang = shutil.which("clang")
    if clang is None:
        return path
    top = os.path.dirname(os.path.dirname(clang))
    for sub in ("x86_64-w64-mingw32/bin", "bin"):
        d = os.path.join(top, sub)
        if os.path.exists(os.path.join(d, "libclang_rt.asan_dynamic-x86_64.dll")):
            return d + os.pathsep + path
    return path


def exe(d, name):
    return os.path.join(d, name + (".exe" if os.name == "nt" else ""))


def run(cmd, env, timeout=1800):
    p = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=timeout)
    return p.returncode, p.stdout + p.stderr


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", required=True)
    ap.add_argument("--root", required=True)
    ap.add_argument("--seeds", type=int, default=8)
    ap.add_argument("--steps", type=int, default=4000)
    a = ap.parse_args()

    env = dict(os.environ, PATH=runtimepath())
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

    print(f"{passed} passed, {failed} failed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
