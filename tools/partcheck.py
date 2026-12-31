#!/usr/bin/env python3
"""partcheck.py: disk/part (cmd/disk/part.c, on lib/libdisk), built for the host with the sanitizers, for tools/hosttest.py.

    python tools/partcheck.py --part build/hearth/part.exe [--seed 1] [--seeds 8] [--runs 2]

Images of disks with random GPTs, written by mkpart.py; random edits of each
by part, and the same edits of a model here. After each, both copies of the
table on the image are read by a parser of this file's own, which must find
what the model has; nothing outside the tables may have changed; and what
part prints is the model's. Then an edit stopped at each of its writes, half
of it made: the copy a kernel would use must be the old table or the new one,
whole. Then copies damaged, images made longer (fix), tables that are nonsense
and random bytes in a header with its CRC made right again: part must refuse
or manage, and never bring a sanitizer's report.
"""
import argparse
import concurrent.futures
import os
import random
import struct
import subprocess
import sys
import tempfile
import uuid
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkpart  # noqa: E402

SECT = 512
MIB = 2048
TYPES = dict(mkpart.TYPES, ash=uuid.UUID("2E3B67D4-90E3-41D8-8F30-FC462A3E3610"))
TYPENAME = {v: k for k, v in TYPES.items()}


class Bad(Exception):
    pass


def readcopy(img, lba):
    """(header fields, entries {slot: (type, first, last, name)}) of the copy with its header at lba, or None"""
    h = bytes(img[lba * SECT:(lba + 1) * SECT])
    if h[:8] != b"EFI PART":
        return None
    rev, hsize, crc, _, my, alt, first, last = struct.unpack_from("<IIIIQQQQ", h, 8)
    ents, nent, esize, ecrc = struct.unpack_from("<QIII", h, 72)
    if rev != 0x10000 or hsize != 92 or my != lba or zlib.crc32(h[:16] + bytes(4) + h[20:92]) != crc:
        return None
    # what the kernel asks of one too (sdpart.c)
    if esize < 128 or esize & (esize - 1) or nent * esize > 1 << 20 or not first <= last < len(img) // SECT:
        return None
    a = bytes(img[ents * SECT:ents * SECT + nent * esize])
    if zlib.crc32(a) != ecrc:
        return None
    parts = {}
    for i in range(nent):
        e = a[i * esize:(i + 1) * esize]
        if e[:16] == bytes(16):
            continue
        s, l = struct.unpack_from("<QQ", e, 32)
        name = e[56:128].decode("utf-16-le", "replace").split("\0")[0]
        parts[i + 1] = (uuid.UUID(bytes_le=e[:16]), s, l, name)
    return dict(alt=alt, first=first, last=last, ents=ents, nent=nent, esize=esize, guid=h[56:72], array=a), parts


def plain(s):
    ok = s and s[0].isascii() and s[0].isalnum() and all(c.isascii() and (c.isalnum() or c in ".-_") for c in s)
    return bool(ok) and len(s) < 28 and s not in ("ctl", "data", "identify", "smart") and not (s[0] == "p" and s[1:].isdigit())


def names(parts):
    """#S's names of the first 16, as docs/storage.md has them: {slot: name}"""
    n = {}
    for slot in sorted(parts)[:16]:
        kind, _, _, label = parts[slot]
        n[slot] = label if plain(label) else "esp" if kind == TYPES["esp"] else None
    return {k: v if v is not None and list(n.values()).count(v) == 1 else f"p{k}" for k, v in n.items()}


def free(parts, first, last):
    """the spaces of whole MiBs, by looking at every MiB there is"""
    r = []
    for m in range((first + MIB - 1) // MIB, (last + 1) // MIB):
        if any(s < (m + 1) * MIB and l >= m * MIB for _, s, l, _ in parts.values()):
            continue
        if r and r[-1][1] == m * MIB:
            r[-1][1] += MIB
        else:
            r.append([m * MIB, (m + 1) * MIB])
    return [(a, b - a) for a, b in r]


class Run:
    def __init__(self, part, env, d, rnd):
        self.part, self.env, self.rnd = os.path.abspath(part), env, rnd
        self.path = os.path.join(d, "disk.img").replace("\\", "/")
        self.count = 0

    def __call__(self, *args, writes=0, flags=()):
        env = dict(self.env, PROG_WRITES=str(writes))
        p = subprocess.run([self.part, *flags, self.path, *args], env=env, capture_output=True, timeout=60)
        self.count += 1
        err = p.stderr.decode("utf-8", "replace")
        if p.returncode not in (0, 1, 3, 9) or "Sanitizer" in err or "runtime error" in err:
            raise Bad(f"part {args}: exit {p.returncode}: {err[:2000]}")
        return p.returncode, p.stdout.decode("utf-8"), err

    def put(self, img):
        with open(self.path, "wb") as f:
            f.write(img)

    def get(self):
        with open(self.path, "rb") as f:
            return bytearray(f.read())


def randomdisk(rnd):
    """an image and its table: {slot: (type, first, last, name)}"""
    mb = rnd.choice([3, 5, 8, 12])
    img = bytearray(rnd.randbytes(SECT) * (mb * MIB))
    nent = rnd.choice([128, 128, 128, 52, 8, 256])
    first, last = 2 + nent // 4, mb * MIB - 2 - nent // 4
    cuts = sorted(rnd.sample(range(first, last + 1), 2 * rnd.choice([0, 1, 2, 3, 3, 5])))
    spans = list(zip(cuts[::2], cuts[1::2]))
    rnd.shuffle(spans)
    parts, slots = {}, []
    for s, l in spans:
        while len(slots) < nent - len(spans) and rnd.random() < 0.3:
            slots.append((None, 0, 0, ""))
        kind = rnd.choice(["esp", "data", "linux", "hearth"])
        name = rnd.choice(["hearth", "ash", "root", "EFI system partition", "", "p7", "data", "smart", "dépôt", "it's", "x" * 28, "a.b-c_d"])
        if parts and rnd.random() < 0.3:        # another's: #S then gives neither its name
            name = rnd.choice(list(parts.values()))[3]
        slots.append((kind, s, l, name))
        parts[len(slots)] = (TYPES[kind], s, l, name)
    if len(slots) > nent:
        return randomdisk(rnd)
    mkpart.gpt(img, slots, nent)
    return img, parts


def same(img, parts, before, what):
    """both copies are parts, and all but them is as it was"""
    nsect = len(img) // SECT
    one, two = readcopy(img, 1), readcopy(img, nsect - 1)
    if one is None or two is None:
        raise Bad(f"{what}: a copy isn't whole: {one is not None} {two is not None}")
    if one[1] != parts or two[1] != parts:
        raise Bad(f"{what}: the table is {one[1]} and {two[1]}, not {parts}")
    h, b = one[0], two[0]
    if h["array"] != b["array"] or h["guid"] != b["guid"] or (h["first"], h["last"]) != (b["first"], b["last"]) \
            or h["alt"] != nsect - 1 or b["alt"] != 1:
        raise Bad(f"{what}: the copies differ")
    arr = (h["nent"] * h["esize"] + SECT - 1) // SECT
    lo, hi = h["ents"] + arr, b["ents"]
    if img[:SECT] != before[:SECT] or img[lo * SECT:hi * SECT] != before[lo * SECT:hi * SECT] \
            or img[(hi + arr) * SECT:-SECT] != before[(hi + arr) * SECT:-SECT]:
        raise Bad(f"{what}: something that isn't the table was written")
    return h


def edit(rnd, parts, h):
    """an edit: its arguments, flags, and the table after (None if it's to be refused)"""
    n = names(parts)
    after = dict(parts)
    taken = set(n.values()) | {p[3] for p in parts.values()}
    op = rnd.choice(["add", "add", "del", "name"])
    if op == "add":
        name = rnd.choice(["ash", "hearth", "esp", "home", "b", "p3", "ctl", "identify", "a b", "y" * 27, "y" * 28, "-", ".x"])
        kind = rnd.choice([None, None, "data", "esp"])
        size = rnd.choice([None, "1M", "3M", "2000K", "1", "1G", "0", "x"])
        spaces = free(parts, h["first"], h["last"])
        want = {None: 0, "1M": 1, "3M": 3, "2000K": 2, "1": 1, "1G": 1024, "0": None, "x": None}[size]
        args = ["add", name] + ([size] if size else [])
        flags = ["-t", kind] if kind else []
        if want is None or not plain(name) or name in taken or len(parts) >= min(16, h["nent"]):
            return args, flags, None
        if want:
            at = next((s for s, k in spaces if k >= want * MIB), None)
            k = want * MIB
        else:
            k = max((k for _, k in spaces), default=0)
            at = next((s for s, j in spaces if j == k), None)
        if at is None:
            return args, flags, None
        slot = next(i for i in range(1, h["nent"] + 1) if i not in parts)
        after[slot] = (TYPES[kind or (name if name in ("esp", "hearth", "ash") else "linux")], at, at + k - 1, name)
        return args, flags, after
    who = rnd.choice(list(n.values()) + [f"p{s}" for s in parts] + ["nosuch"])
    slot = next((s for s in sorted(parts) if who in (n.get(s), f"p{s}")), None)
    if op == "del":
        after.pop(slot, None)
        return ["del", who], [], after if slot else None
    new = rnd.choice(["fresh", "ash", "p9", "z" * 27])
    if slot is None or not plain(new) or (new in taken and not (parts[slot][3] == new == n.get(slot))):
        return ["name", who, new], [], None
    after[slot] = parts[slot][:3] + (new,)
    return ["name", who, new], [], after


def size(k):
    b = k * SECT
    return f"{b >> 20} MB" if b >= 1 << 20 else f"{b >> 10} KB"


def listing(parts, h):
    """the lines part prints, but the first"""
    n = names(parts)
    out = []
    for s in sorted(parts):
        kind, a, b, label = parts[s]
        t = TYPENAME.get(kind) or str(kind).upper()
        line = f"{n.get(s, f'(p{s})'):<10} {size(b - a + 1):>8} {a:12} {b:12}  {t}"
        out.append(line + ("  '" + label.replace("'", "''") + "'" if label and label != n.get(s) else ""))
    return out + [f"{'-':<10} {size(k):>8} {a:12} {a + k - 1:12}  free" for a, k in free(parts, h["first"], h["last"])]


def edits(run, rnd):
    img, parts = randomdisk(rnd)
    run.put(img)
    h = readcopy(img, 1)[0]
    for _ in range(4):
        rc, out, err = run()
        if rc != 0 or out.splitlines()[1:] != listing(parts, h):
            raise Bad(f"printed (exit {rc} {err}):\n{out}not:\n" + "\n".join(listing(parts, h)))
        args, flags, after = edit(rnd, parts, h)
        if after is not None and rnd.random() < 0.3:
            stopped(run, args, flags, img, parts, after)
        rc, out, err = run(*args, flags=flags)
        now = run.get()
        if after is None:
            if rc == 0 or now != img:
                raise Bad(f"{args} of {parts}: not refused (exit {rc}), or the disk was written")
            continue
        if rc != 0:
            raise Bad(f"{args} of {parts}: {err}")
        h = same(now, after, img, f"{args} of {parts}")
        img, parts = now, after


def used(img):
    """the table a kernel would use"""
    c = readcopy(img, 1) or readcopy(img, len(img) // SECT - 1)
    return c and c[1]


def stopped(run, args, flags, img, old, new):
    """the edit stopped at each of its writes: from img, and from img with its first copy damaged"""
    hurt = bytearray(img)
    hurt[SECT + 30] ^= 0xFF
    for start in (img, hurt):
        for k in range(1, 20):
            run.put(start)
            rc, _, err = run(*args, flags=flags, writes=k)
            if rc == 0:
                break
            if rc != 9:
                raise Bad(f"{args}, stopped at write {k}: exit {rc}: {err}")
            if used(run.get()) not in (old, new):
                raise Bad(f"{args}, stopped at write {k}: the table is {used(run.get())}")
        if k != 5:
            raise Bad(f"{args}: {k-1} writes, not 4")
    run.put(img)


def fixes(run, rnd):
    img, parts = randomdisk(rnd)
    nsect = len(img) // SECT
    # a copy damaged, header or entries: part says which, and fix makes it as it was
    h = readcopy(img, 1)[0]
    for which, lba in (("first", 1), ("second", nsect - 1), ("first", 2), ("second", nsect - 1 - h["nent"] // 4)):
        hurt = bytearray(img)
        hurt[lba * SECT + rnd.randrange(92)] ^= 1 << rnd.randrange(8)
        run.put(hurt)
        rc, out, err = run()
        if rc != 0 or f"# the {which} copy of its GPT is damaged" not in out:
            raise Bad(f"the {which} copy damaged at {lba}, and part said (exit {rc} {err}):\n{out}")
        rc, _, err = run("fix")
        if rc != 0 or run.get() != img:
            raise Bad(f"the {which} copy damaged at {lba}, and fix didn't mend it: {err}")
    # an image on a bigger disk
    more = bytes(rnd.randint(1, 5 * MIB) * SECT)
    run.put(img + more)
    rc, out, err = run()
    if rc != 0 or "isn't at the disk's end" not in out:
        raise Bad(f"on a bigger disk (exit {rc} {err}):\n{out}")
    # an edit cut short there would leave no copy where it's looked for
    if run("add", "b", "1M")[0] == 0 or run("del", "p1")[0] == 0 or run.get() != img + more:
        raise Bad("an edit on a bigger disk before fix")
    rc, _, err = run("fix")
    if rc != 0:
        raise Bad(f"fix on a bigger disk: {err}")
    now = run.get()
    h = readcopy(now, len(now) // SECT - 1)
    first = readcopy(now, 1)
    if h is None or first is None or h[1] != parts or first[1] != parts or first[0]["last"] != first[0]["alt"] - first[0]["nent"] // 4 - 1:
        raise Bad("fix on a bigger disk: not the table, or not to the end")
    # both damaged: nothing to believe
    hurt = bytearray(img)
    hurt[SECT] ^= 1
    hurt[-SECT] ^= 1
    run.put(hurt)
    for args in ([], ["fix"], ["del", "p1"], ["new"]):
        rc, out, _ = run(*args)
        if run.get() != hurt or (rc == 0) != (args == []) or (not args and "both its copies damaged" not in out):
            raise Bad(f"both copies damaged: {args}: exit {rc}, {out}")
    # new: on nothing, on what's there, and with -f
    run.put(img)
    if (run("new")[0] == 0) != (not parts):
        raise Bad("new on a disk with partitions")
    run.put(bytes(len(img)) if rnd.random() < 0.5 else img)
    if run("new", flags=["-f"])[0] != 0:
        raise Bad("new -f failed")
    now = run.get()
    if used(now) != {} or now[450] != 0xEE or now[510:512] != b"\x55\xaa" or run("add", "b")[0] != 0:
        raise Bad("new -f didn't make an empty table")
    mb = bytearray(4 * MIB * SECT)
    mkpart.mbr(mb, [(0x0C, 63, 4000, ""), (None, 0, 0, ""), (0x05, 4100, 5000, "")])
    run.put(mb)
    rc, out, _ = run()
    if [w.split()[0] for w in out.splitlines()[1:]] != ["p1", "-"] or run("add", "x")[0] == 0 or run.get() != mb:
        raise Bad(f"an MBR: {out}")


def nonsense(run, rnd):
    """a header with random fields, or entries with random bytes, and every CRC right"""
    img, _ = randomdisk(rnd)
    nsect = len(img) // SECT
    for lba in rnd.choice([(1, nsect - 1), (1,)]):
        h = bytearray(img[lba * SECT:(lba + 1) * SECT])
        ents, nent, esize = struct.unpack_from("<QII", h, 72)
        if rnd.random() < 0.5:
            for _ in range(rnd.choice([1, 3, 50])):
                img[ents * SECT + rnd.randrange(min(nent, 8) * 128)] = rnd.randrange(256)
        if rnd.random() < 0.3:
            struct.pack_into("<Q", img, ents * SECT + rnd.randrange(min(nent, 4)) * 128 + 40, (1 << 64) - rnd.choice([1, 1, 2, 2048]))
        for _ in range(rnd.choice([0, 1, 2])):
            off, k = rnd.choice([(32, 8), (40, 8), (48, 8), (72, 8), (80, 4), (84, 4)])
            v = rnd.choice([0, 1, 2, 33, 34, 127, 128, 256, 65536, nsect - 1, nsect, nsect - 33, (1 << 8 * k) - 1, rnd.getrandbits(8 * k), rnd.randrange(nsect)])
            h[off:off + k] = v.to_bytes(k, "little")
        ents, nent, esize = struct.unpack_from("<QII", h, 72)
        if nent * esize <= 1 << 20 and ents < nsect:
            struct.pack_into("<I", h, 88, zlib.crc32(bytes(img[ents * SECT:ents * SECT + nent * esize])))
        struct.pack_into("<I", h, 16, 0)
        struct.pack_into("<I", h, 16, zlib.crc32(h[:92]))
        img[lba * SECT:(lba + 1) * SECT] = h
    for args in ([], ["add", "ash", "1M"], ["del", "p1"], ["name", "p2", "q"], ["fix"]):
        run.put(img)
        rc, out, err = run(*args)
        # free space is nobody's, whatever an entry says of itself
        for w in (x.split() for x in out.splitlines()[1:] if x.endswith("free") and x[0] == "-"):
            c = [t for t in (readcopy(img, 1), readcopy(img, nsect - 1)) if t]
            if c and all(any(s <= int(w[4]) and l >= int(w[3]) for _, s, l, _ in t[1].values() if s <= l) for t in c):
                raise Bad(f"free, and in a partition: {w}")
        if rc != 0 and run.get() != img:
            raise Bad(f"{args} on nonsense: refused ({err}), and the disk was written")


def checkseed(part, env, seed, runs):
    """(problem or None, runs of part)"""
    rnd = random.Random(seed)
    with tempfile.TemporaryDirectory() as d:
        run = Run(part, env, d, rnd)
        for n in range(runs):
            for what in (edits, fixes, nonsense):
                try:
                    what(run, rnd)
                except Bad as e:
                    return f"seed {seed}, run {n}, {what.__name__}: {e}", run.count
        return None, run.count


def check(part, env, seed=1, seeds=8, runs=2):
    """([problems], what was done)"""
    with concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 2) - 1)) as pool:
        done = list(pool.map(lambda s: checkseed(part, env, s, runs), range(seed, seed + seeds)))
    return [bad for bad, _ in done if bad], f"{3 * seeds * runs} disks edited, mended and damaged, {sum(n for _, n in done)} runs of part"


def main():
    import hosttest
    ap = argparse.ArgumentParser()
    ap.add_argument("--part", required=True)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--seeds", type=int, default=8, help="how many, from that one on, a few at a time")
    ap.add_argument("--runs", type=int, default=2, help="for each")
    a = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    bad, last = check(a.part, dict(os.environ, PATH=hosttest.runtimepath(hosttest.defaulthostcc())), a.seed, a.seeds, a.runs)
    print("\n".join(bad) if bad else last)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
