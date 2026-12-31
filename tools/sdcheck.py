#!/usr/bin/env python3
"""sdcheck.py: disk/sd (cmd/disk/sd.c), built for the host with the sanitizers, for tools/hosttest.py.

    python tools/sdcheck.py --sd build/hearth/sd.exe [--seed 1] [--runs 150]

Directories with a disk's ctl, identify and smart in them, as #S has (sd(3)),
filled in at random by a model of what they say; what disk/sd prints of each,
and the status it ends with, must be the model's. Some have files missing or
cut short, or a checksum wrong. Then random bytes for all three, which must
bring no report from the sanitizers.
"""
import argparse
import concurrent.futures
import os
import random
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

SMARTLEN = 512 + 512 + 2
BATCH = 15
SPEEDS = {1: "1.5", 2: "3", 3: "6"}
NAMES = {1: "read errors", 5: "sectors replaced", 9: "hours on", 12: "times turned on", 187: "errors not mended",
         190: "temperature of the air", 194: "temperature", 197: "sectors waiting to be replaced", 198: "sectors lost",
         199: "link errors", 100: "its maker's own", 254: "its maker's own"}


def swapped(s, n):
    """ATA's text: blanks to n bytes, the two of each word the other way round"""
    b = s.encode().ljust(n)
    return bytes(b[i ^ 1] for i in range(n))


def space(b):
    return f"{b >> 30} GB" if b >= 10 << 30 else f"{b >> 20} MB" if b >= 1 << 20 else f"{b >> 10} KB"


def line(what, s):
    return f"{what:<12} {s}"


def summed(b):
    b = bytearray(b)
    b[511] = -sum(b[:511]) & 0xFF
    return b


def many(n, what):
    return f"{n} {what}" + ("" if n == 1 else "s")


class Model:
    """a disk: what's in its files, and what disk/sd is to say of it"""

    def __init__(self, rnd):
        self.rnd = rnd
        self.nsect = rnd.choice([2048, 131072, 156301488, 976773168, 7814037168])
        self.secsize = rnd.choice([512, 512, 4096])
        self.model = rnd.choice(["ST98823AS", "Samsung SSD 970", "a b", "W" * 40])
        self.lines = []
        self.files = {"ctl": (f"# model {self.model}\n# sectors {self.nsect} {self.secsize}\n"
                              f"# partitions esp hearth\nreadonly\n").encode()}
        self.bad = False           # the status isn't nil
        self.keeps = rnd.random() < 0.8       # SMART, says IDENTIFY
        self.deaf = rnd.random() < 0.1
        if self.deaf:           # it was asked, and didn't say: not asked for the rest
            self.files["identify"] = rnd.randbytes(rnd.choice([0, 1, 511]))
            self.files["smart"] = rnd.randbytes(SMARTLEN)
            self.lines += [line("model", self.model), line("size", self.size()), line("health", "not known: the disk said too little")]
            self.bad = True
        elif rnd.random() < 0.85:
            self.identity()
        else:
            self.keeps = False
            self.lines += [line("model", self.model), line("size", self.size())]
        if not self.deaf:
            self.smart()

    def size(self):
        return f"{space(self.nsect * self.secsize)}, {self.nsect} sectors of {self.secsize} bytes"

    def identity(self):
        rnd = self.rnd
        w = [rnd.getrandbits(16) for _ in range(256)]
        serial, firmware = rnd.choice(["QM00003", "", "x" * 20]), rnd.choice(["2.5+", "3.03"])
        b = bytearray(struct.pack("<256H", *w))
        b[20:40], b[46:54], b[54:94] = swapped(serial, 20), swapped(firmware, 8), swapped(self.model, 40)
        cache, phys = rnd.choice([None, "on", "off"]), rnd.choice([None, 1, 3])
        rate, now, best = rnd.choice([0, 1, 5400, 7200, 0x400, 0xFFFF]), rnd.choice([0, 1, 2, 0xFFFF]), rnd.choice([0, 1, 2, 3, 0xFFFF])

        def put(n, v):
            struct.pack_into("<H", b, 2 * n, v)
        put(82, (32 if cache else 0) | self.keeps)
        put(83, 0x4000 | rnd.getrandbits(14))
        put(85, 32 if cache == "on" else 0)
        put(106, 0x6000 | phys if phys else rnd.choice([0, 0xFFFF, 0x2003, 0x4003]))
        put(217, rate)
        put(76, best if best in (0, 0xFFFF) else (2 << best) - 2)
        put(77, now if now == 0xFFFF else now << 1)
        self.files["identify"] = bytes(b)
        L = self.lines
        L.append(line("model", self.model))
        if serial:
            L.append(line("serial", serial))
        L.append(line("firmware", firmware))
        L.append(line("size", self.size() + (f", {self.secsize << phys} inside" if phys else "")))
        if rate in (1, 5400, 7200):
            L.append(line("kind", "solid state" if rate == 1 else f"turns, {rate} rpm"))
        if best in SPEEDS:
            L.append(line("link", f"SATA, {SPEEDS[now]} Gb/s of {SPEEDS[best]}" if now in SPEEDS else f"SATA, {SPEEDS[best]} Gb/s"))
        if cache:
            L.append(line("write cache", cache))

    def smart(self):
        rnd, L = self.rnd, self.lines
        how = rnd.choice(["whole"] * 8 + ["short", "none"]) if self.keeps else rnd.choice(["none", "none", "whole"])
        if how == "none":
            L.append(line("health", "not known: the disk doesn't keep track"))
            self.table = []
            return
        ids = rnd.sample(sorted(NAMES), rnd.randrange(len(NAMES) + 1))
        slots = sorted(rnd.sample(range(30), len(ids)))
        data, limits = bytearray(512), bytearray(512)
        attrs = []
        order = rnd.sample(range(30), 30)       # a threshold is found by its attribute, not its place
        for n, (i, slot) in enumerate(zip(ids, slots)):
            limit, flags = rnd.choice([0, 0, 1, 10, 97, 253, 254, 255]), rnd.getrandbits(16)
            value, worst = rnd.choice([1, 10, 97, 100, 253]), rnd.choice([1, 10, 100])
            raw = rnd.choice([0, 0, 1, 3, 31, 0x0014_0000_001F, 0xFFFFFFFFFFFF, rnd.getrandbits(48)])
            struct.pack_into("<BHBB", data, 2 + 12 * slot, i, flags, value, worst)
            data[2 + 12 * slot + 5:2 + 12 * slot + 11] = raw.to_bytes(6, "little")
            if limit or rnd.random() < 0.5:
                limits[2 + 12 * order[n]:4 + 12 * order[n]] = bytes([i, limit])
            limit = 0 if limit > 253 else limit
            state = "" if not limit else (": FAILING" if flags & 1 else ": worn out") if value <= limit \
                else ": has been past its limit" if worst <= limit else ""
            attrs.append((i, value, worst, limit, raw, state))
        data, limits = summed(data), summed(limits)
        badsum = rnd.random() < 0.1
        if badsum:
            rnd.choice([data, limits])[511] ^= 1 << rnd.randrange(8)
        verdict = rnd.choice([b"\x4f\xc2"] * 4 + [b"\xf4\x2c", b"\0\0", b"\x4f\x2c"])
        self.files["smart"] = bytes(data + limits) + verdict
        if how == "short":
            self.files["smart"] = self.files["smart"][:rnd.choice([0, 512, SMARTLEN - 1])]
            L.append(line("health", "not known: the disk said too little"))
            self.bad = True
            self.table = []
            return
        self.bad = verdict == b"\xf4\x2c"
        L.append(line("health", {b"\x4f\xc2": "good", b"\xf4\x2c": "FAILING"}.get(verdict, "not known: the disk's answer makes no sense")))
        if badsum:
            L.append("# what follows may be wrong: its checksum is")
        self.past = any(a[5] for a in attrs)
        raw = {a[0]: a[4] for a in attrs}
        self.after = []
        t = raw.get(194, raw.get(190, 0)) & 0xFF
        if t:
            self.after.append(line("temperature", f"{t - 256 if t > 127 else t} C"))
        low = {k: v & 0xFFFFFFFF for k, v in raw.items()}
        if 9 in low:
            self.after.append(line("used", many(low[9], "hour") + (", turned on " + many(low[12], "time") if 12 in low else "")))
        if low.keys() & {5, 197, 198}:
            self.after.append(line("bad sectors", f"{low.get(5, 0)} replaced, {low.get(197, 0)} waiting, {low.get(198, 0)} lost"))
        self.table = ["# id value worst limit             raw  what"] if attrs else []
        self.table += [f"{i:4} {v:5} {w:5} {m:5} {r:15}  {NAMES[i]}{s}" for i, v, w, m, r, s in attrs]

    def want(self, name, every):
        if not hasattr(self, "after"):
            return self.lines
        past = [f"# an attribute is or was past its limit: disk/sd -a {name}"] if self.past and not every else []
        return self.lines + past + self.after + (self.table if every else [])


def run(sd, env, *args):
    p = subprocess.run([sd, *args], env=env, capture_output=True, timeout=60)
    err = p.stderr.decode("utf-8", "replace")
    if p.returncode not in (0, 1, 3) or "Sanitizer" in err or "runtime error" in err:
        return None, "", f"exit {p.returncode}: {err[:2000]}"
    return p.returncode, p.stdout.decode("utf-8", "replace"), err


def fill(d, files):
    os.makedirs(d)
    for name, b in files.items():
        with open(os.path.join(d, name), "wb") as f:
            f.write(b)


def matches(got, want):
    return got == want


def disk(top, seed):
    """a disk of the model's and one of random bytes, in directories: (the first's, its model, the second's)"""
    rnd = random.Random(seed)
    m = Model(rnd)
    d = os.path.join(top, str(seed)).replace(os.sep, "/")
    fill(d, m.files)
    files = {"ctl": m.files["ctl"] if rnd.random() < 0.7 else rnd.randbytes(rnd.choice([0, 30, 5000])),
             "identify": rnd.randbytes(rnd.choice([0, 100, 512])), "smart": rnd.randbytes(rnd.choice([0, 512, SMARTLEN, 2000]))}
    fill(d + "x", files)
    return d, m, d + "x"


def batch(sd, env, top, seeds):
    """these seeds' disks: the first alone, then all in one run (starting the program is what takes the time); the problems"""
    made = [disk(top, s) for s in seeds]
    bad = []
    for every, some in ((False, made[:1]), (False, made), (True, made)):
        rc, out, err = run(sd, env, *(["-a"] if every else []), *(d for d, _, _ in some))
        want = []
        for i, (d, m, _) in enumerate(some):
            want += ([""] if i else []) + ([f"{d}:"] if len(some) > 1 else []) + m.want(d, every)
        got = out.splitlines()
        if rc != any(m.bad for _, m, _ in some) or err:
            bad.append(f"seeds {seeds}: exit {rc} {err}")
        elif not matches(got, want):
            n = next((i for i, (g, w) in enumerate(zip(got, want)) if not matches([g], [w])), min(len(got), len(want)))
            bad.append(f"seeds {seeds}: line {n+1}:\n" + "\n".join(got[max(0, n-8):n+1]) + "\nnot:\n"
                       + "\n".join(want[n:n+1]))
    rc, _, err = run(sd, env, "-a", *(x for _, _, x in made))
    return bad + ([] if rc is not None else [f"seeds {seeds}, random bytes: {err}"])


def check(sd, env, seed=1, runs=150):
    """([problems], what was done)"""
    sd = os.path.abspath(sd)
    seeds = range(seed, seed + runs)
    with tempfile.TemporaryDirectory() as top, concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 2) - 1)) as pool:
        bad = [b for bs in pool.map(lambda k: batch(sd, env, top, seeds[k:k+BATCH]), range(0, runs, BATCH)) for b in bs]
        for args, status in ((["-x"], 3), (["-a"], 3), ([top.replace(os.sep, "/") + "/nosuch"], 1)):
            if run(sd, env, *args)[0] != status:
                bad.append(f"disk/sd {args}: not exit {status}")
    return bad, f"{runs} disks' answers, and {runs} of random bytes"


def main():
    import hosttest
    ap = argparse.ArgumentParser()
    ap.add_argument("--sd", required=True)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--runs", type=int, default=150, help="how many disks, a few at a time")
    a = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    bad, last = check(a.sd, dict(os.environ, PATH=hosttest.runtimepath(hosttest.defaulthostcc())), a.seed, a.runs)
    print("\n".join(bad[:5]) if bad else last)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
