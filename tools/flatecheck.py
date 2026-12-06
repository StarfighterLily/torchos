#!/usr/bin/env python3
"""flatecheck.py: libflate (tests/host/flatetest.c) against Python's zlib, for tools/hosttest.py.

    python tools/flatecheck.py build/hearth/flatetest.exe build/hearth/zsize.exe build/x86_64/root.tar

What libflate deflates zlib inflates to the same, and is about as small
as classic zlib makes it; what zlib deflates, in every way it can,
libflate inflates to the same, reading no further than the end; data
that's damaged, cut short or random is refused or inflated as zlib does
either, and never a crash. "As small" is measured by zsize
(tests/host/zsize.c, third_party/zlib), not by Python's zlib, which may be
zlib-ng (it is on Windows since Python 3.14): zlib-ng's levels 4 to 6 find
other matches, and the yardstick shouldn't move with the host's Python.
"""
import os
import random
import struct
import subprocess
import sys
import zlib


def inputs(rnd, root):
    """(a name, bytes): what there is to deflate"""
    yield "nothing", b""
    yield "a byte", b"x"
    yield "two", b"ab"
    yield "zeros", bytes(200000)
    yield "noise", rnd.randbytes(150000)
    for n in (59999, 60000, 60001, 65535, 65536, 120000):
        yield f"noise {n}", rnd.randbytes(n)
        yield f"a's {n}", b"a" * n
    with open(root, "rb") as f:
        tar = f.read()
    yield "root.tar", tar[:3 << 20]
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    for name in ("docs/log.md", "kernel/port/devhearth.c"):
        with open(os.path.join(here, name), "rb") as f:
            yield name, f.read()
    # a string again at each distance a code begins at or ends at, and each length
    base = rnd.randbytes(300)
    for dist in (300, 512, 513, 1024, 1025, 4096, 4097, 16384, 16385, 32767, 32768, 32769):
        yield f"distance {dist}", base + rnd.randbytes(dist - 300) + base
    yield "lengths", b"".join(rnd.randbytes(6) + base[:n] for n in range(3, 270))
    # Fibonacci frequencies: the longest codes there can be
    fib, a, b = bytearray(), 1, 1
    for s in range(22):
        fib += bytes([s]) * a
        a, b = b, a + b
    fib = list(fib)
    rnd.shuffle(fib)
    yield "fibonacci", bytes(fib)
    for i in range(60):
        n = rnd.choice([1, 10, 100, 1000, 10000, 100000])
        alphabet = rnd.randbytes(rnd.choice([1, 2, 3, 16, 256]))
        out = bytearray()
        while len(out) < n:
            if out and rnd.random() < 0.3:
                at = rnd.randrange(len(out))
                out += out[at:at + rnd.randrange(400)]
            else:
                out += bytes(rnd.choice(alphabet) for _ in range(rnd.randrange(1, 60)))
        yield f"random {i}", bytes(out)


def zinflate(data):
    """(zlib's answer: None or the bytes, how much it read)"""
    d = zlib.decompressobj(-15)
    try:
        out = d.decompress(data, 64 << 20)
    except zlib.error:
        return None, 0
    if not d.eof:
        return None, 0
    return out, len(data) - len(d.unused_data)


def levels(data):
    return (1, 4, 6, 9) if len(data) < 300000 else (1, 6)


def zsizes(zsize, items, env):
    """{(name, level): the bytes classic zlib deflates it to}, from one run of zsize"""
    keys = [(name, level, data) for name, data in items for level in levels(data)]
    req = b"".join(struct.pack("<BI", level, len(data)) + data for _, level, data in keys)
    p = subprocess.run([os.path.abspath(zsize)], input=req, env=env, capture_output=True, timeout=1800)
    if p.returncode != 0 or len(p.stdout) != 4 * len(keys):
        raise RuntimeError(f"zsize: exit {p.returncode}: " + p.stderr.decode("utf-8", "replace").strip())
    return {(name, level): n for (name, level, _), n in zip(keys, struct.unpack(f"<{len(keys)}I", p.stdout))}


def check(exe, zsize, root, env, seed=1):
    """What's wrong: [] if nothing; and a line to say."""
    rnd = random.Random(seed)
    bad = []
    req, want = [], []

    def ask(op, level, data, then):
        req.append(struct.pack("<cBI", op, level, len(data)) + data)
        want.append((op, then))

    items = list(inputs(rnd, root))
    try:
        classic = zsizes(zsize, items, env)
    except RuntimeError as e:
        return [str(e)], "no yardstick"
    total = [0, 0]
    for name, data in items:
        for level in levels(data):
            def deflated(rv, out, read, name=name, data=data, level=level):
                got, used = zinflate(out) if rv == 0 else (None, 0)
                if got != data or used != len(out):
                    bad.append(f"deflate -{level} {name}: " + (out.decode() if rv else "zlib gets something else"))
                    return
                zlen = classic[name, level]
                if level == 6:
                    total[0] += len(out)
                    total[1] += zlen
                if len(out) > zlen * 1.06 + 64:
                    bad.append(f"deflate -{level} {name}: {len(out)} bytes, zlib {zlen}")
            ask(b"d", level, data, deflated)

        def crc(rv, out, read, name=name, data=data):
            if struct.unpack("<I", out)[0] != zlib.crc32(data):
                bad.append(f"crc32 {name}")
        ask(b"c", 0, data, crc)
        kinds = [(1, 0), (6, 0), (9, 0), (0, 0), (6, zlib.Z_FIXED), (6, zlib.Z_HUFFMAN_ONLY), (6, zlib.Z_RLE)]
        for level, strategy in kinds:
            z = zlib.compressobj(level, zlib.DEFLATED, -15, 8, strategy)
            comp = z.compress(data[:len(data) // 2]) + z.flush(zlib.Z_FULL_FLUSH)
            comp += z.compress(data[len(data) // 2:]) + z.flush()

            def inflated(rv, out, read, name=name, data=data, n=len(comp)):
                if rv != 0 or out != data:
                    bad.append(f"inflate {name}: " + (out.decode() if rv else "not the same"))
                elif read != n:
                    bad.append(f"inflate {name}: read {read} of {n}")
            ask(b"i", 0, comp + b"after", inflated)
            # damaged, cut short
            for _ in range(3):
                if len(comp) > 20000:
                    break
                d = bytearray(comp)
                for _ in range(rnd.randint(1, 3)):
                    d[rnd.randrange(len(d))] ^= 1 << rnd.randrange(8)
                if rnd.random() < 0.3:
                    del d[rnd.randrange(len(d)):]
                d = bytes(d)

                def damaged(rv, out, read, name=name, d=d):
                    got, used = zinflate(d)
                    if (got is None) != (rv != 0) or (rv == 0 and (out != got or read != used)):
                        bad.append(f"inflate damaged {name}: " + (out.decode() if rv else f"{len(out)} bytes") +
                                   ", zlib: " + ("an error" if got is None else f"{len(got)} bytes"))
                ask(b"i", 0, d, damaged)
    for _ in range(3000):
        d = rnd.randbytes(rnd.randint(0, 200))

        def noise(rv, out, read, d=d):
            got, used = zinflate(d)
            if (got is None) != (rv != 0) or (rv == 0 and (out != got or read != used)):
                bad.append(f"inflate noise {d.hex()}: " + (out.decode() if rv else f"{len(out)} bytes"))
        ask(b"i", 0, d, noise)

    p = subprocess.run([os.path.abspath(exe)], input=b"".join(req), env=env, capture_output=True, timeout=1800)
    at, o = 0, p.stdout
    for op, then in want:
        if at + 5 > len(o):
            break
        rv, n = struct.unpack_from("<BI", o, at)
        out = o[at + 5:at + 5 + n]
        at += 5 + n
        read = 0
        if op == b"i":
            read = struct.unpack_from("<I", o, at)[0]
            at += 4
        then(rv, out, read)
    if p.returncode != 0 or at != len(o):
        bad.append(f"flatetest: exit {p.returncode}")
        bad += p.stderr.decode("utf-8", "replace").splitlines()[-20:]
    return bad, f"{len(want)} requests; -6 makes {total[0]} bytes, classic zlib {total[1]}"


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    problems, line = check(sys.argv[1], sys.argv[2], sys.argv[3], None)
    print("\n".join(problems[:40]))
    print(line)
