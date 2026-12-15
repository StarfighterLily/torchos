#!/usr/bin/env python3
"""licences.py: what the licences of the third-party things in Torch's images want said with them (third_party/README).

    python tools/licences.py build/x86_64/root

writes sys/licence/third-party, all of it, and lib/font/NAME/LICENCE for each font, under that directory, which goes
into root.tar. As a module, text() is all of it, which the boot media carry as /boot/licences.txt.

Each text is the project's own, from third_party/, unchanged; a line or two before it says what it is for. Something
new in third_party/ that ends up in an image is added here.
"""
import gzip
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RULE = "=" * 78 + "\n"


def read(*path):
    with open(os.path.join(ROOT, "third_party", *path), encoding="utf-8") as f:
        return f.read().replace("\r\n", "\n").strip("\n") + "\n"


def unifont_copyright():
    """The copyright as the font file itself has it."""
    with gzip.open(os.path.join(ROOT, "third_party", "fonts", "unifont", "unifont-18.0.01.bdf.gz"), "rt", encoding="utf-8") as f:
        for line in f:
            if line.startswith("COPYRIGHT "):
                return line[len("COPYRIGHT "):].strip().strip('"') + "\n"
    sys.exit("licences.py: the font has no COPYRIGHT")


def spleen():
    return ("Spleen 2.2.0, by Frederic Cambus: https://github.com/fcambus/spleen\n"
            "In the kernel, and in /lib/font/spleen (made from the BDF files by tools/mksubfont.py).\n\n"
            + read("fonts", "LICENSE"))


def unifont():
    return ("GNU Unifont 18.0.01: https://unifoundry.com/unifont/\n"
            "In /lib/font/unifont: its characters in the Basic Multilingual Plane, made from unifont-18.0.01.bdf by\n"
            "tools/mksubfont.py (another format; control characters left out), and so a modified version. It is\n"
            "dual licensed, and Torch has it, and gives it to you, under the SIL Open Font License, Version 1.1.\n\n"
            + unifont_copyright() + "\n" + read("fonts", "unifont", "OFL-1.1.txt"))


def sans():
    return ("X.Org's font-adobe-75dpi 1.0.4, two of it: https://www.x.org/releases/individual/font/\n"
            "In /lib/font/sans (made from helvR14.bdf and helvB14.bdf by tools/mksubfont.py; what is taller than the\n"
            "line is cut). ISO10646-1 extension by Markus Kuhn <mkuhn@acm.org>, 2001-03-20.\n"
            "Helvetica is a trademark of Linotype-Hell AG and/or its subsidiaries.\n\n"
            + read("fonts", "adobe-75dpi", "COPYING"))


def limine():
    return ("Limine 9.6.7, the boot loader: https://github.com/limine-bootloader/limine\n"
            "On the boot medium, not in the kernel but for its boot protocol's header (0BSD).\n\n"
            + read("limine", "LICENSE") + "\n" + read("limine", "3RDPARTY.md") + "\n" + read("limine", "NOTICES"))


def uacpi():
    return ("uACPI 7.0.0, by Daniil Tatianin: https://github.com/uACPI/uACPI\n"
            "In the kernel: it runs the firmware's ACPI programs.\n\n" + read("uacpi", "LICENSE"))


def monocypher():
    return ("Monocypher 4.0.3, by Loup Vaillant and others: https://monocypher.org/\n"
            "In libsec, and so in the programs that seal, pair and hash (X25519, ChaCha20-Poly1305, BLAKE2b, Argon2).\n"
            "It is dual licensed, and Torch has it, and gives it to you, under the 2-clause BSD licence.\n\n"
            + read("monocypher", "LICENCE.md") + "\n" + read("monocypher", "AUTHORS.md"))


def bearssl():
    return ("BearSSL, by Thomas Pornin: https://bearssl.org/ (its Git repository at commit 7bea48e5, 2026-04-06)\n"
            "In libsec, and so in the programs that speak TLS (hget, tlsclient).\n\n"
            + read("bearssl", "LICENSE.txt"))


def comment(path, first, last):
    """A licence a source file keeps in a comment: the lines from the one holding first to the one holding last."""
    lines = read(*path).splitlines()
    a = next(i for i, l in enumerate(lines) if first in l)
    b = next(i for i in range(a, len(lines)) if last in lines[i])
    return "\n".join(lines[a:b + 1]) + "\n"


def musl():
    return ("musl 1.2.6, its mathematics: https://musl.libc.org/\n"
            "In libm, and so in the ports (lua, awk): the functions of math.h and fenv.h.\n\n"
            + read("musl", "COPYRIGHT"))


def dtoa():
    return ("dtoa.c, by David M. Gay: https://www.netlib.org/fp/\n"
            "In ape, and so in the ports (lua, awk): their numbers turned into text and back (printf's %e %f %g, strtod).\n\n"
            + comment(("dtoa", "dtoa.c"), "The author of this software", "OF THIS SOFTWARE OR ITS FITNESS"))


def lua():
    return ("Lua 5.4.9, by R. Ierusalimschy, L. H. de Figueiredo and W. Celes: https://www.lua.org/\n"
            "In /bin/lua.\n\n"
            + comment(("lua", "src", "lua.h"), "* Copyright (C) 1994", "SOFTWARE OR THE USE OR OTHER DEALINGS"))


def awk():
    return ("The one true awk, by Aho, Weinberger and Kernighan: https://github.com/onetrueawk/awk (20261106)\n"
            "In /bin/awk. Its parser is made by Berkeley Yacc, which is in the public domain, as what it makes is.\n\n"
            + read("awk", "LICENSE"))


def qbe():
    return ("QBE 1.3, by Quentin Carbonneaux: https://c9x.me/compile/\n"
            "In /bin/qbe, the C compiler's back end.\n\n"
            + read("qbe", "LICENSE"))


def cproc():
    return ("cproc, by Michael Forney: https://sr.ht/~mcf/cproc/\n"
            "In /bin/cproc-qbe, the C compiler proper.\n\n"
            + read("cproc", "LICENSE"))


def cpp():
    return ("Plan 9's cpp, by Dennis Ritchie: https://github.com/plan9foundation/plan9\n"
            "In /bin/cpp, the C preprocessor.\n\n"
            + read("cpp", "LICENSE"))


def cacert():
    return ("Mozilla's root certificates (certdata.txt), as curl publishes them in PEM: https://curl.se/docs/caextract.html\n"
            "In /lib/tls/roots, as they are, under the Mozilla Public License 2.0; the file is its own source.\n\n"
            + read("cacert", "MPL-2.0.txt"))


FONTS = {"spleen": spleen, "unifont": unifont, "sans": sans}


def text():
    parts = ["Torch's images have these in them that others wrote, under the licences given here. Nothing here\n"
             "is the licence of Torch's own code.\n"]
    for f in (spleen, unifont, sans, uacpi, monocypher, bearssl, cacert, musl, dtoa, lua, awk, qbe, cproc, cpp, limine):
        parts.append(RULE + f())
    return "\n".join(parts)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    out = {"sys/licence/third-party": text()}
    for name, f in FONTS.items():
        out[f"lib/font/{name}/LICENCE"] = f()
    for path, s in out.items():
        path = os.path.join(sys.argv[1], path)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(s)


if __name__ == "__main__":
    main()
