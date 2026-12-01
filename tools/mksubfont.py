#!/usr/bin/env python3
"""mksubfont.py: BDF bitmap fonts to Plan 9's font and subfont files, which libgfx reads (font(6)).

    python tools/mksubfont.py build/x86_64/root/lib/font

makes Torch's fonts (FONTS, below) in directories there: each font DIR/NAME.font, and its subfonts DIR/NAME.XXXX,
a run of so many runes each, named by the first. A subfont is an image one bit deep with its characters side by side,
then their places. A rune the font hasn't got has no width. After its own subfonts a font names those of its fallback,
which libgfx looks in for what isn't in them.

The licences that go with them are licences.py's.
"""
import gzip
import os
import sys

THIRD = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "third_party", "fonts")

# directory, name, the BDF file, runes to a subfont, the fallback
FONTS = [
    ("unifont", "16", "unifont/unifont-18.0.01.bdf.gz", 2048, None),
    ("spleen", "8x16", "spleen-8x16.bdf", 256, "unifont/16"),
    ("spleen", "16x32", "spleen-16x32.bdf", 256, "unifont/16"),
    ("sans", "14", "adobe-75dpi/helvR14.bdf", 256, "unifont/16"),
    ("sans", "14b", "adobe-75dpi/helvB14.bdf", 256, "unifont/16"),
]


class Glyph:
    def __init__(self, width, box, rows):
        self.width = width                      # how far to move
        self.w, self.h, self.x, self.y = box    # its ink: the size, and where it is from the pen and the base line
        self.rows = rows                        # bytes, the top row first


class Bdf:
    def __init__(self, path):
        self.ascent = self.descent = None
        self.box = None
        self.glyphs = {}
        opener = gzip.open if path.endswith(".gz") else open
        rune = width = box = rows = None
        with opener(path, "rt", encoding="utf-8", errors="replace") as f:
            for line in f:
                word = line.split()
                if not word:
                    continue
                if word[0] == "ENDCHAR":
                    if rune is not None and rune >= 0x20 and not 0x7f <= rune < 0xa0 and rune <= 0xffff and width > 0:
                        if len(rows) != box[1]:
                            sys.exit(f"{path}: glyph {rune} has {len(rows)} rows")
                        self.glyphs[rune] = Glyph(width, box, rows)
                    rune = rows = None
                elif rows is not None:
                    rows.append(bytes.fromhex(word[0]))
                elif word[0] == "BITMAP":
                    rows = []
                elif word[0] == "ENCODING":
                    rune = int(word[1])
                elif word[0] == "DWIDTH":
                    width = int(word[1])
                elif word[0] == "BBX":
                    box = tuple(int(n) for n in word[1:5])
                elif word[0] == "FONTBOUNDINGBOX":
                    self.box = tuple(int(n) for n in word[1:5])
                elif word[0] == "FONT_ASCENT":
                    self.ascent = int(word[1])
                elif word[0] == "FONT_DESCENT":
                    self.descent = int(word[1])
        if self.ascent is None or self.descent is None:
            self.descent = -self.box[3]
            self.ascent = self.box[1] - self.descent
        self.height = self.ascent + self.descent


def field(v):
    return f"{v:>11} ".encode()


def subfont(font, lo, hi):
    """Runes lo to hi as a subfont."""
    chars = [font.glyphs.get(r) for r in range(lo, hi + 1)]
    total = sum(g.w for g in chars if g is not None)
    rows = [0] * font.height                    # each a number of total bits
    info = b""
    x = 0
    for g in chars:
        top = bottom = left = width = 0
        w = 0
        if g is not None:
            w, width, left = g.w, g.width, g.x
            first = font.ascent - (g.h + g.y)   # the row of the cell its first row is in
            ink = []
            for i, bits in enumerate(g.rows):
                v = int.from_bytes(bits, "big") >> (8 * len(bits) - g.w) if g.w else 0
                if 0 <= first + i < font.height and v:
                    rows[first + i] |= v << (total - x - g.w)
                    ink.append(first + i)
            if ink:
                top, bottom = min(ink), max(ink) + 1
        assert x < 65536 and -128 <= left < 128 and 0 <= width < 256
        info += x.to_bytes(2, "little") + bytes([top, bottom, left & 255, width])
        x += w
    info += x.to_bytes(2, "little") + bytes(4)
    n = (total + 7) // 8
    out = field("k1") + field(0) + field(0) + field(total) + field(font.height)
    for r in rows:
        out += (r << (8 * n - total)).to_bytes(n, "big")
    return out + field(len(chars)) + field(font.height) + field(font.ascent) + info


def ranges(font, size):
    """The runs of size runes with any in the font: first and last rune each."""
    for start in sorted({r // size * size for r in font.glyphs}):
        have = [r for r in range(start, start + size) if r in font.glyphs]
        yield have[0], have[-1]


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    top = sys.argv[1]
    lines = {}                                  # of each font's own, for those it's a fallback of
    for where, name, path, size, fallback in FONTS:
        font = Bdf(os.path.join(THIRD, path))
        os.makedirs(os.path.join(top, where), exist_ok=True)
        own = []
        for lo, hi in ranges(font, size):
            with open(os.path.join(top, where, f"{name}.{lo:04x}"), "wb") as f:
                f.write(subfont(font, lo, hi))
            own.append((lo, hi, f"{name}.{lo:04x}"))
        lines[f"{where}/{name}"] = own
        text = [f"{font.height} {font.ascent}"] + [f"0x{lo:04x} 0x{hi:04x} {f}" for lo, hi, f in own]
        if fallback:
            text += [f"0x{lo:04x} 0x{hi:04x} ../{fallback.split('/')[0]}/{f}" for lo, hi, f in lines[fallback]]
        with open(os.path.join(top, where, f"{name}.font"), "w", newline="\n") as f:
            f.write("\n".join(text) + "\n")


if __name__ == "__main__":
    main()
