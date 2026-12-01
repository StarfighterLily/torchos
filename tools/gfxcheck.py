#!/usr/bin/env python3
"""gfxcheck.py: libgfx on the host (tests/host/gfxtest.c), for hosttest.py.

    python tools/gfxcheck.py build/hearth/gfxtest.exe

PNG: this module has a PNG writer of its own, for every colour type, depth, filter and interlacing, and a reader of
what libgfx writes, on Python's zlib: images made by each are read by the other, and damaged ones must be an error,
or (a chunk that doesn't matter) the same picture, and never a fault. Also used by torchrun.py: unpng reads any
screenshot it's given, and samepic compares two.
"""
import os
import random
import struct
import subprocess
import sys
import zlib

SIG = b"\x89PNG\r\n\x1a\n"
CHANS = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
DEPTHS = {0: (1, 2, 4, 8, 16), 2: (8, 16), 3: (1, 2, 4, 8), 4: (8, 16), 6: (8, 16)}
ADAM7 = [(0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4), (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2)]


def chunk(kind, body):
    return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))


def paeth(a, b, c):
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    return a if pa <= pb and pa <= pc else b if pb <= pc else c


def filtered(kind, row, prev, bpp):
    out = bytearray([kind])
    for i, v in enumerate(row):
        a = row[i - bpp] if i >= bpp else 0
        b = prev[i]
        c = prev[i - bpp] if i >= bpp else 0
        p = (0, a, b, (a + b) // 2, paeth(a, b, c))[kind]
        out.append((v - p) & 255)
    return bytes(out)


def unfiltered(kind, row, prev, bpp):
    out = bytearray(row)
    for i in range(len(out)):
        a = out[i - bpp] if i >= bpp else 0
        b = prev[i]
        c = prev[i - bpp] if i >= bpp else 0
        out[i] = (out[i] + (0, a, b, (a + b) // 2, paeth(a, b, c))[kind]) & 255
    return bytes(out)


def packrow(samples, depth):
    if depth == 16:
        return b"".join(struct.pack(">H", s) for s in samples)
    if depth == 8:
        return bytes(samples)
    out = bytearray((len(samples) * depth + 7) // 8)
    for i, s in enumerate(samples):
        out[i * depth // 8] |= s << (8 - depth - i * depth % 8)
    return bytes(out)


def make(rnd, w, h, ctype, depth, lace, filters=(0, 1, 2, 3, 4), extra=True):
    """A PNG of random samples, and the pixels (0xAARRGGBB) it should read as."""
    n = CHANS[ctype]
    top = (1 << depth) - 1
    few = [[rnd.randint(0, top) for _ in range(n)] for _ in range(6)]
    pal = [[rnd.randrange(256) for _ in range(3)] for _ in range(rnd.randint(1, 1 << depth))] if ctype == 3 else None
    if pal is not None:
        few = [[rnd.randrange(len(pal))] for _ in range(6)]
    pix = [[rnd.choice(few) if rnd.random() < 0.7 or pal is not None else [rnd.randint(0, top) for _ in range(n)]
            for _ in range(w)] for _ in range(h)]
    trns = b""
    if ctype == 3 and rnd.random() < 0.5:
        trns = rnd.randbytes(rnd.randint(1, len(pal)))
    elif ctype in (0, 2) and rnd.random() < 0.5:
        trns = b"".join(struct.pack(">H", s) for s in pix[0][0])

    def eight(v):
        return v >> 8 if depth == 16 else v * 255 // top

    def argb(p):
        if ctype == 3:
            r, g, b = pal[p[0]]
            a = trns[p[0]] if p[0] < len(trns) else 255
        elif ctype in (0, 4):
            r = g = b = eight(p[0])
            a = eight(p[1]) if ctype == 4 else 0 if trns and p == pix[0][0] else 255
        else:
            r, g, b = (eight(v) for v in p[:3])
            a = eight(p[3]) if ctype == 6 else 0 if trns and p == pix[0][0] else 255
        return a << 24 | r << 16 | g << 8 | b

    bpp = max(1, n * depth // 8)
    raw = b""
    for x0, y0, dx, dy in ADAM7 if lace else [(0, 0, 1, 1)]:
        pw, ph = (w - x0 + dx - 1) // dx, (h - y0 + dy - 1) // dy
        if pw <= 0 or ph <= 0:
            continue
        prev = bytes((pw * n * depth + 7) // 8)
        for y in range(ph):
            row = packrow([s for x in range(pw) for s in pix[y0 + y * dy][x0 + x * dx]], depth)
            raw += filtered(rnd.choice(filters), row, prev, bpp)
            prev = row
    z = zlib.compress(raw, rnd.choice((0, 1, 6, 9)))
    out = SIG + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, depth, ctype, 0, 0, lace))
    if extra and rnd.random() < 0.5:
        out += chunk(b"gAMA", struct.pack(">I", 45455))
    if pal is not None:
        out += chunk(b"PLTE", b"".join(bytes(p) for p in pal))
    if trns:
        out += chunk(b"tRNS", trns)
    while z:
        k = rnd.randint(1, max(1, len(z)))
        out += chunk(b"IDAT", z[:k])
        z = z[k:]
    if extra and rnd.random() < 0.3:
        out += chunk(b"tEXt", b"Comment\0after")
    return out + chunk(b"IEND", b""), [argb(p) for row in pix for p in row]


def unpng(data):
    """width, height and rows of (r, g, b) bytes of an eight-bit RGB or RGBA PNG, not interlaced (a screenshot)."""
    if data[:8] != SIG:
        raise ValueError("not a PNG")
    at, z, head = 8, b"", None
    while at + 8 <= len(data):
        n, kind = struct.unpack_from(">I4s", data, at)
        body = data[at + 8:at + 8 + n]
        if zlib.crc32(kind + body) != struct.unpack_from(">I", data, at + 8 + n)[0]:
            raise ValueError("bad checksum")
        if kind == b"IHDR":
            head = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            z += body
        at += n + 12
    w, h, depth, ctype, _, _, lace = head
    if depth != 8 or ctype not in (2, 6) or lace:
        raise ValueError("not a screenshot's kind of PNG")
    bpp = CHANS[ctype]
    raw = zlib.decompress(z)
    if len(raw) != h * (w * bpp + 1):
        raise ValueError("wrong length")
    rows, prev = [], bytes(w * bpp)
    for y in range(h):
        r = raw[y * (w * bpp + 1):(y + 1) * (w * bpp + 1)]
        prev = r[1:] if r[0] == 0 else unfiltered(r[0], r[1:], prev, bpp)
        rows.append(prev)
    return w, h, bpp, rows


def rgb(pic):
    """The rows of a picture as RGB, whatever it had."""
    w, h, bpp, rows = pic
    if bpp == 3:
        return rows
    return [b"".join((r[0::4][i:i + 1] + r[1::4][i:i + 1] + r[2::4][i:i + 1]) for i in range(w)) for r in rows]


def samepic(a, b):
    """None if two screenshots (as PNG's bytes) show the same, else what differs."""
    pa, pb = unpng(a), unpng(b)
    if pa[:2] != pb[:2]:
        return f"{pa[0]}x{pa[1]}, not {pb[0]}x{pb[1]}"
    ra, rb = rgb(pa), rgb(pb)
    bad = [y for y in range(pa[1]) if ra[y] != rb[y]]
    if not bad:
        return None
    xs = [x for y in bad for x in range(pa[0]) if ra[y][3 * x:3 * x + 3] != rb[y][3 * x:3 * x + 3]]
    return f"{len(xs)} pixels differ, in {min(xs)},{bad[0]} to {max(xs)},{bad[-1]}"


def check(exe, env, seed=1):
    rnd = random.Random(seed)
    bad, req, want = [], [], []

    def ask(op, data, then):
        req.append(op + struct.pack("<I", len(data)) + data)
        want.append(then)

    def expect(name, pixels, w, h):
        def then(rv, out):
            if rv != 0:
                bad.append(f"decode {name}: {out.decode()}")
            elif out != struct.pack("<II", w, h) + struct.pack(f"<{w * h}I", *pixels):
                bad.append(f"decode {name}: not the same")
        return then

    for ctype in CHANS:
        for depth in DEPTHS[ctype]:
            for lace in (0, 1):
                for w, h in ((1, 1), (2, 3), (5, 4), (8, 8), (17, 9), (33, 34), (1, 40), (40, 1)):
                    data, pixels = make(rnd, w, h, ctype, depth, lace)
                    name = f"type {ctype} depth {depth} lace {lace} {w}x{h}"
                    ask(b"d", data, expect(name, pixels, w, h))
                    for _ in range(4):
                        d = bytearray(data)
                        for _ in range(rnd.randint(1, 3)):
                            d[rnd.randrange(8, len(d))] ^= 1 << rnd.randrange(8)
                        if rnd.random() < 0.3:
                            del d[rnd.randrange(len(d)):]
                        ask(b"d", bytes(d), lambda rv, out, name=name, px=struct.pack(f"<{w * h}I", *pixels):
                            None if rv != 0 or out[8:] == px else bad.append(f"damaged {name}: read as something else"))
                    # the same damage with the checksums made good again: only that it doesn't fault
                    d, at = bytearray(data), 8
                    while at + 12 <= len(d):
                        n = struct.unpack_from(">I", d, at)[0]
                        for _ in range(rnd.randint(0, 2)):
                            if n:
                                d[at + 8 + rnd.randrange(n)] ^= 1 << rnd.randrange(8)
                        struct.pack_into(">I", d, at + 8 + n, zlib.crc32(d[at + 4:at + 8 + n]))
                        at += n + 12
                    ask(b"d", bytes(d), lambda rv, out: None)
    for w, h in ((0, 5), (5, 0), (1 << 31, 1), (32768, 1), (30000, 30000)):
        data = SIG + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(b"")) + chunk(b"IEND", b"")
        ask(b"d", data, lambda rv, out, w=w, h=h: None if rv != 0 else bad.append(f"decode {w}x{h}: not an error"))
    ask(b"d", SIG, lambda rv, out: None if rv != 0 else bad.append("decode nothing: not an error"))

    total = 0

    def encoded(w, h, alpha, px):
        def then(rv, out):
            nonlocal total
            total += len(out)
            if rv != 0:
                bad.append(f"encode {w}x{h}: {out.decode()}")
                return
            pic = unpng(out)
            order = [bytes([v >> 16 & 255, v >> 8 & 255, v & 255] + ([v >> 24] if alpha else [])) for v in px]
            rows = [b"".join(order[y * w:(y + 1) * w]) for y in range(h)]
            if pic != (w, h, 4 if alpha else 3, rows):
                bad.append(f"encode {w}x{h} alpha {alpha}: not the same")
        return then
    for w, h in ((1, 1), (3, 2), (64, 48), (200, 100), (1, 300), (300, 1)):
        for alpha in (0, 1):
            for kind in range(3):
                if kind == 0:
                    px = [rnd.getrandbits(32) for _ in range(w * h)]
                elif kind == 1:
                    px = [0xff000000 | (x * 3 & 255) << 16 | (y * 5 & 255) << 8 | (x + y) & 255 for y in range(h) for x in range(w)]
                else:
                    px = [0xff14110f] * (w * h)
                ask(b"e", struct.pack("<IIB", w, h, alpha) + struct.pack(f"<{w * h}I", *px), encoded(w, h, alpha, px))

    p = subprocess.run([os.path.abspath(exe), "png"], input=b"".join(req), env=env, capture_output=True, timeout=1800)
    at, o = 0, p.stdout
    for then in want:
        if at + 5 > len(o):
            break
        rv, n = struct.unpack_from("<BI", o, at)
        then(rv, o[at + 5:at + 5 + n])
        at += 5 + n
    if p.returncode != 0 or at != len(o):
        bad.append(f"gfxtest png: exit {p.returncode}")
        bad += p.stderr.decode("utf-8", "replace").splitlines()[-20:]
    return bad, f"{len(want)} requests; {total} bytes encoded"


if __name__ == "__main__":
    problems, line = check(sys.argv[1], None)
    print("\n".join(problems[:40]))
    print(line)
    sys.exit(1 if problems else 0)
