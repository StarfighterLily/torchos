#!/usr/bin/env python3
"""crashtest.py: Hearth's crash test (docs/build.md, "Crash tests"; roadmap N5: "the crash test passes 200 runs").

    python tools/crashtest.py                    200 runs, 4 at a time, BIOS
    python tools/crashtest.py --runs 20 --seed 7 --jobs 2 --fw uefi
    python tools/crashtest.py --runs 1 --seed 123 --keep     one run again, its disk and logs kept

Each run makes a fresh disk with a Hearth partition (the host's mkhearth) and boots Torch with
init=/bin/crashfs (cmd/crashfs.c) and crash=write: it attaches the partition and changes it, op after op, printing
"synced K" after each fsync. At a random moment after "crash: go" QEMU is killed: the power cut. Then a second boot
with crash=check attaches it, which replays the journal, lists every directory and file (its length and an FNV-1a
hash) and detaches it. The listing must be what this script's model of the same op sequence has after some K ops, K
no less than the last "synced" seen; then hearthck of the partition must find nothing wrong.

The model here and cmd/crashfs.c's op() make the same sequence from the seed: change one, change the other.
The logs of a failed run are kept in build/ARCH/crash/.
"""
import argparse
import concurrent.futures
import os
import random
import re
import shutil
import sys
import time
import types

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkimage
import qemu
import torchrun

ROOT = qemu.ROOT

# as cmd/crashfs.c
NOPS = 3000
MAXFILES = 200
MAXLEN = 400000
CHUNK = 70000
DIRS = ["", "a/", "b/"]
M32 = 0xFFFFFFFF

# small file systems, so their journals are too: on the smaller (odd seeds), 79 blocks, so a run's transactions
# reach a quarter of it and checkpoints come every few dozen ops; on the other, 288. The disk's size, and what
# crashfs's files may hold (crashmax=)
SIZES = [(20 * 1024 * 1024, 8 * 1024 * 1024), (6 * 1024 * 1024, 2 * 1024 * 1024 + 512 * 1024)]


class Model:
    """crashfs's op sequence, and the file system it should leave after each op."""

    def __init__(self, seed, maxbytes):
        self.seed = seed or 1
        self.maxbytes = maxbytes
        self.files = []                 # [path, op, length], in crashfs's order
        self.next = 0
        self.total = 0
        self.dirs = set()

    def rnd(self):
        x = self.seed
        x ^= (x << 13) & M32
        x ^= x >> 17
        x ^= (x << 5) & M32
        self.seed = x
        return x

    def op(self, k):
        if k <= 2:
            self.dirs.add("a" if k == 1 else "b")
            return
        r = self.rnd() % 100
        if not self.files or (r < 25 and len(self.files) < MAXFILES):
            path = DIRS[self.rnd() % 3] + f"f{self.next}"
            self.next += 1
            self.files.append([path, k, 0])
            return
        i = self.rnd() % len(self.files)
        f = self.files[i]
        if r < 60:
            n = self.rnd()
            n = 1 + n % (CHUNK if self.rnd() % 8 == 0 else 9000)
            if f[2] + n > MAXLEN:
                n = MAXLEN - f[2]
            if self.total + n > self.maxbytes:
                n = 0
            f[2] += n
            self.total += n
        elif r < 75:
            self.total -= f[2]
            self.files[i] = self.files[-1]
            self.files.pop()
        elif r < 97:
            d = f[0][:f[0].rfind("/") + 1]
            f[0] = d + f"f{self.next}"
            self.next += 1

    def state(self):
        return self.dirs.copy(), {p: (n, op) for p, op, n in self.files}


def pattern(op, n):
    head = f"op{op:010d}".encode()
    return bytes(head[i] if i < 12 else (op * 31 + i * 7 + (i >> 8)) & 0xFF for i in range(n))


def fnv(data):
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & M32
    return h


def parse(listing):
    dirs, files = set(), {}
    for line in listing:
        w = line.split()
        if w[0] == "dir":
            dirs.add(w[1])
        else:
            files[w[1]] = (int(w[2]), int(w[3], 16))
    return dirs, files


def matches(seed, maxbytes, synced, listing):
    """The K at or after synced whose state the listing is, or None."""
    want_dirs, want = parse(listing)
    model = Model(seed, maxbytes)
    hashes = {}
    for k in range(0, NOPS + 1):
        if k > 0:
            model.op(k)
        if k < synced:
            continue
        dirs, files = model.state()
        if dirs != want_dirs or files.keys() != want.keys():
            continue
        if any(files[p][0] != want[p][0] for p in files):
            continue
        ok = True
        for p, (n, op) in files.items():
            if (op, n) not in hashes:
                hashes[(op, n)] = fnv(pattern(op, n))
            if hashes[(op, n)] != want[p][1]:
                ok = False
                break
        if ok:
            return k
    return None


def boot(image, disk, work, fw, until, timeout):
    """Run QEMU until the serial log has until (then stop it), or it ends; the log."""
    q = qemu.Qemu(image, "x86_64", fw, smp=1, mem="256M", workdir=work,
                  extra=["-drive", f"file={disk},if=none,id=disk0,format=raw",
                         "-device", "virtio-blk-pci,drive=disk0"])
    for attempt in range(3):
        try:
            q.start()
            break
        except (OSError, SystemExit):
            q.kill()
            time.sleep(5)
    else:
        return None
    try:
        if until is not None:
            needle, after = until
            if q.wait_for(needle, 0, time.time() + timeout) >= 0:
                time.sleep(after)
        else:
            q.wait(timeout)
    finally:
        q.kill()
    time.sleep(0.1)
    return q.text()


def run(n, seed, args, build, work):
    """One run: (seed, problem or None, a line about it)."""
    tag = f"crash{n}-{args.fw}"
    disk = os.path.join(work, tag + "-disk.img")
    size, maxbytes = SIZES[seed % 2]
    case = types.SimpleNamespace(name=tag, disk=size, hearth=["1", "-n", "main"],
                                 parts=[("linux", 2048, size // 512 - 2048, "hearth")])
    torchrun.testdisk(disk, size, "gpt", case.parts)
    torchrun.mkfs(disk, case, build)
    rng = random.Random(seed)
    after = rng.uniform(0, args.within)
    logs = {}

    def image(mode):
        path = os.path.join(work, f"{tag}-{mode}.img")
        mkimage.build(path, os.path.join(build, "torch"), [os.path.join(build, "root.tar")],
                      f"root=rom init=/bin/crashfs crash={mode} crashseed={seed} crashmax={maxbytes}",
                      limine_dir=os.path.join(ROOT, "third_party", "limine"))
        return path

    def done(problem, line):
        if problem is not None or args.keep:
            for mode, text in logs.items():
                with open(os.path.join(work, f"{tag}-{mode}.log"), "w", encoding="utf-8", newline="\n") as f:
                    f.write((text or "").replace("\r", ""))
        if problem is None and not args.keep:
            torchrun.discard(disk)
        for mode in ("write", "check"):
            p = os.path.join(work, f"{tag}-{mode}.img")
            if os.path.exists(p):
                torchrun.discard(p)
        return seed, problem, line

    w = boot(image("write"), disk, work, args.fw, ("crash: go", after), 120)
    logs["write"] = w
    if w is None:
        return done("QEMU didn't start", "")
    if "crash: go" not in w:
        return done("the writer never started", "")
    if "crash: op failed" in w:
        return done("an op failed while writing", re.search(r"crash: op failed.*", w).group(0))
    stats = re.findall(r"^stats commits (\d+) checkpoints (\d+)", w, re.M)
    stats = f", {stats[-1][0]} commits and {stats[-1][1]} checkpoints by then" if stats else ""
    synced = [int(s) for s in re.findall(r"^synced (\d+)", w, re.M)]
    synced = synced[-1] if synced else 0

    c = boot(image("check"), disk, work, args.fw, None, 120)
    logs["check"] = c
    if c is None:
        return done("QEMU didn't start", "")
    c = c.replace("\r", "")
    if "crash: listed" not in c:
        bad = re.search(r"(crash: |hearth: |panic).*", c)
        return done("the check didn't finish", bad.group(0) if bad else "")
    lines = c.split("\n")
    errors = [l for l in lines if l.startswith("crash: ") and l != "crash: listed"]
    if errors:
        return done("the check found a file it couldn't read", errors[0])
    listing = [l for l in lines if l.startswith("dir ") or l.startswith("file ")]
    replayed = re.search(r"torch: hearth: main: .*replayed (\d+)", c)
    k = matches(seed, maxbytes, synced, listing)
    if k is None:
        return done("the file system matches no state of the model at or after the last fsync",
                    f"synced {synced}, {len(listing)} entries")
    if "torch: init ended: ok" not in c and "init ended" in c:
        return done("the check ended badly", "")
    bad = torchrun.fsck(disk, *torchrun.fsplace(case, case.hearth[0]))
    if bad is not None:
        return done(bad, "")
    return done(None, f"killed {after:.1f} s in: synced {synced}, found as after op {k}, "
                      f"replayed {replayed.group(1) if replayed else '?'}" + stats)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--runs", type=int, default=200)
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--seed", type=int, default=None, help="the first run's seed (the rest follow it)")
    ap.add_argument("--within", type=float, default=12.0, help="kill within this many seconds of the start")
    ap.add_argument("--fw", default="bios", choices=["bios", "uefi"])
    ap.add_argument("--arch", default="x86_64")
    ap.add_argument("--keep", action="store_true", help="keep every run's disk and logs")
    args = ap.parse_args()
    build = os.path.join(ROOT, "build", args.arch)
    work = os.path.join(build, "crash")
    os.makedirs(work, exist_ok=True)
    first = args.seed if args.seed is not None else random.randrange(1, 1 << 31)
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        futures = [pool.submit(run, i, first + i, args, build, work) for i in range(args.runs)]
        for f in concurrent.futures.as_completed(futures):
            seed, problem, line = f.result()
            if problem is None:
                print(f"ok    seed {seed}: {line}", flush=True)
            else:
                failed += 1
                print(f"FAIL  seed {seed}: {problem}" + (f"\n    {line}" if line else ""), flush=True)
    print(f"{args.runs - failed} passed, {failed} failed (seeds {first} to {first + args.runs - 1})")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
