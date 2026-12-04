#!/usr/bin/env python3
"""mklimine.py: Limine's files for the root, for inst (docs/storage.md, "Installing").

    python tools/mklimine.py [--arch arm64] build/x86_64/root/lib/limine [third_party/limine]

Writes limine-bios-hdd.bin (the BIOS boot sector and stage 2, which Limine's
release has only as a C header, limine-bios-hdd.h), limine-bios.sys (stage 3)
and BOOTX64.EFI: what inst puts on a disk, and what an installed system has
to install from in turn. For arm64, which boots by UEFI alone, BOOTAA64.EFI
and nothing else.
"""
import os
import re
import shutil
import sys


def main():
    args = sys.argv[1:]
    arch = "x86_64"
    if args[:1] == ["--arch"] and len(args) >= 2:
        arch, args = args[1], args[2:]
    if len(args) not in (1, 2):
        sys.exit(__doc__)
    out = args[0]
    src = args[1] if len(args) == 2 else "third_party/limine"
    os.makedirs(out, exist_ok=True)
    if arch == "arm64":
        shutil.copyfile(os.path.join(src, "BOOTAA64.EFI"), os.path.join(out, "BOOTAA64.EFI"))
        return
    with open(os.path.join(src, "limine-bios-hdd.h")) as f:
        blob = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", f.read()))
    with open(os.path.join(out, "limine-bios-hdd.bin"), "wb") as f:
        f.write(blob)
    for name in ("limine-bios.sys", "BOOTX64.EFI"):
        shutil.copyfile(os.path.join(src, name), os.path.join(out, name))


if __name__ == "__main__":
    main()
