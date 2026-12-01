#!/usr/bin/env python3
"""mksubfont.py: BDF bitmap fonts to Plan 9's font and subfont files, which libgfx reads (font(6)).

    python tools/mksubfont.py dir name=font.bdf [name=font.bdf ...]

Each font becomes dir/name.font and the subfonts it names, dir/name.XXXX, one for each 256 runes that have any: an
image one bit deep with the characters side by side, then their places. A rune the font hasn't got has no width.
"""
import os
import sys

from mkfont import parse


def field(v):
    return f"{v:>11} ".encode()


def subfont(width, height, glyphs):
    """glyphs, a list of (rune's bytes or None), as a subfont."""
    n = len(glyphs)
    have = [g for g in glyphs if g is not None]
    rowbytes = (width + 7) // 8
    out = field("k1") + field(0) + field(0) + field(len(have) * width) + field(height)
    assert width % 8 == 0
    for y in range(height):
        for g in have:
            out += g[y * rowbytes:(y + 1) * rowbytes]
    out += field(n) + field(height) + field(height * 3 // 4)
    x = 0
    for g in glyphs:
        out += x.to_bytes(2, "little") + bytes([0, height, 0, width if g is not None else 0])
        if g is not None:
            x += width
    out += x.to_bytes(2, "little") + bytes([0, height, 0, 0])
    return out


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    top = sys.argv[1]
    os.makedirs(top, exist_ok=True)
    for arg in sys.argv[2:]:
        name, path = arg.split("=", 1)
        width, height, glyphs = parse(path)
        lines = [f"{height} {height * 3 // 4}"]
        for page in sorted({r >> 8 for r in glyphs}):
            runes = [r for r in glyphs if r >> 8 == page]
            lo, hi = min(runes), max(runes)
            data = subfont(width, height, [glyphs.get(r) for r in range(lo, hi + 1)])
            with open(os.path.join(top, f"{name}.{lo:04x}"), "wb") as f:
                f.write(data)
            lines.append(f"0x{lo:04x} 0x{hi:04x} {name}.{lo:04x}")
        with open(os.path.join(top, f"{name}.font"), "w", newline="\n") as f:
            f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
