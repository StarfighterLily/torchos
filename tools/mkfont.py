#!/usr/bin/env python3
"""mkfont.py: BDF bitmap fonts to the kernel's Font tables (kernel/include/port.h).

    python tools/mkfont.py out.c name=font.bdf [name=font.bdf ...]

Each font becomes `Font name`: glyphs sorted by rune, each glyph `height` rows
of (width+7)/8 bytes, most significant bit leftmost. Every glyph must fill the
font's cell, which Spleen's do.
"""
import sys


def parse(path):
    width = height = None
    glyphs = {}
    rune = None
    rows = None
    with open(path, encoding="latin-1") as f:
        for line in f:
            word = line.split()
            if not word:
                continue
            if word[0] == "FONTBOUNDINGBOX":
                width, height = int(word[1]), int(word[2])
            elif word[0] == "ENCODING":
                rune = int(word[1])
            elif word[0] == "BBX":
                if (int(word[1]), int(word[2])) != (width, height):
                    sys.exit(f"{path}: glyph {rune} is not {width}x{height}")
            elif word[0] == "BITMAP":
                rows = []
            elif word[0] == "ENDCHAR":
                if rune is not None and rune >= 0:
                    if len(rows) != height:
                        sys.exit(f"{path}: glyph {rune} has {len(rows)} rows")
                    glyphs[rune] = b"".join(rows)
                rune = rows = None
            elif rows is not None:
                rows.append(bytes.fromhex(word[0]))
    return width, height, glyphs


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    out = ['/* made by tools/mkfont.py: do not edit */', '#include "u.h"', '#include "port.h"', ""]
    for arg in sys.argv[2:]:
        name, path = arg.split("=", 1)
        width, height, glyphs = parse(path)
        runes = sorted(glyphs)
        out.append(f"static const Rune {name}runes[] = {{")
        for i in range(0, len(runes), 12):
            out.append("\t" + " ".join(f"0x{r:04x}," for r in runes[i:i + 12]))
        out.append("};")
        out.append(f"static const uchar {name}bits[] = {{")
        for r in runes:
            out.append("\t" + "".join(f"0x{b:02x}," for b in glyphs[r]))
        out.append("};")
        out.append(f"Font {name} = {{ {width}, {height}, {len(runes)}, {name}runes, {name}bits }};")
        out.append("")
    with open(sys.argv[1], "w", newline="\n") as f:
        f.write("\n".join(out))


if __name__ == "__main__":
    main()
