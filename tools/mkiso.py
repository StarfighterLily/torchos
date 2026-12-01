#!/usr/bin/env python3
"""mkiso.py: the bootable ISO, torch.iso.

    python tools/mkiso.py --out build/x86_64/torch.iso --kernel build/x86_64/torch \\
        --module build/x86_64/root.tar --cmdline "root=rom" [--timeout 0]

A hybrid ISO: it boots by BIOS and by UEFI as a CD in a VM, and written whole
to a USB stick. It holds the same files as torch.img (mkimage.py):

    /boot/torch /boot/root.tar /boot/limine/limine.conf
    /boot/limine/limine-bios.sys        Limine for BIOS, stage 3
    /boot/limine/limine-bios-cd.bin     El Torito boot image for BIOS
    /boot/limine/limine-uefi-cd.bin     El Torito boot image for UEFI (a FAT image holding BOOTX64.EFI),
                                        also the ESP in the MBR partition table
    /EFI/BOOT/BOOTX64.EFI

The files are gathered in OUT.d and xorriso (built by mkxorriso.py) makes the
ISO of them; then what `limine bios-install` does to an ISO is done here: the
GPT xorriso wrote becomes an MBR partition table, and Limine's BIOS stages 1
and 2 go into the ISO's first 32 KiB, which ISO 9660 leaves free. That is what
a BIOS runs when the ISO is on a stick.

The same bytes come out for the same input: every date is DATE.
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import uuid

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkimage
import mkxorriso

DATE = 1767225600               # 2026-01-01 00:00 UTC, as in mkimage.py
SECTOR = 512
SYSTEM_AREA = 32768             # bytes before the ISO's volume descriptors


def stage(tree, files):
    """Make tree hold exactly files ({path: bytes}), every date DATE."""
    shutil.rmtree(tree, ignore_errors=True)
    for path, data in files.items():
        full = os.path.join(tree, *path.split("/"))
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "wb") as f:
            f.write(data)
    for d, _, names in os.walk(tree, topdown=False):
        for n in names:
            os.utime(os.path.join(d, n), (DATE, DATE))
        os.utime(d, (DATE, DATE))


# GPT partition types an ISO has, as the bytes on the disk, and their MBR types (limine.c's table)
GPT_TYPES = {
    uuid.UUID("c12a7328-f81f-11d2-ba4b-00a0c93ec93b").bytes_le: 0xEF,      # EFI system partition
    uuid.UUID("ebd0a0a2-b9e5-4433-87c0-68b6b72699c7").bytes_le: 0x07,      # Microsoft basic data
    uuid.UUID("48465300-0000-11aa-aa11-00306543ecac").bytes_le: 0xAF,      # HFS+
}


def chs(lba):
    """An MBR entry's cylinder, head and sector for lba, as limine.c's lba2chs has it."""
    cyl = lba // (255 * 63)
    if cyl >= 1024:
        return b"\xfe\xff\xff"
    return bytes([lba // 63 % 255, (cyl >> 2) & 0xC0 | (lba % 63 + 1), cyl & 0xFF])


def gpt_to_mbr(disk):
    """Replace the ISO's GPT with an MBR partition table of the same partitions.

    xorriso writes the EFI boot image's partition into a GPT. Limine's stage 2 has to go where the GPT
    is, and many BIOSes won't boot a GPT disk anyway, so `limine bios-install` converts it (limine.c,
    "ISOHYBRID with a GUID partition table") and so does this."""
    if disk[SECTOR:SECTOR + 8] != b"EFI PART":
        return
    alternate, = struct.unpack_from("<Q", disk, SECTOR + 32)
    table, count, size = struct.unpack_from("<QII", disk, SECTOR + 72)
    parts = []
    for i in range(count):
        e = disk[table * SECTOR + i * size:table * SECTOR + (i + 1) * size]
        if not any(e[16:32]):               # no partition here
            continue
        first, last = struct.unpack_from("<QQ", e, 32)
        if bytes(e[0:16]) not in GPT_TYPES or last >= 1 << 32:
            sys.exit(f"mkiso.py: GPT partition {i + 1} can't be an MBR partition")
        parts.append((GPT_TYPES[bytes(e[0:16])], first, last))
    if len(parts) > 4:
        sys.exit("mkiso.py: more than four GPT partitions")
    disk[0:34 * SECTOR] = bytes(34 * SECTOR)                # the protective MBR and the first GPT
    at = (alternate - 32) * SECTOR
    disk[at:at + 33 * SECTOR] = bytes(33 * SECTOR)          # the second GPT, at the end
    struct.pack_into("<I", disk, 440, 0x70C4_150D)          # the disk id
    for i, (kind, first, last) in enumerate(parts):
        struct.pack_into("<B3sB3sII", disk, 446 + 16 * i, 0, chs(first), kind, chs(last), first, last - first + 1)
    disk[510:512] = b"\x55\xaa"


def build(out, kernel, modules, cmdline, timeout=0, limine_dir="third_party/limine", xorriso=mkxorriso.OUT):
    def read(path):
        with open(path, "rb") as f:
            return f.read()

    files = {
        "EFI/BOOT/BOOTX64.EFI": read(os.path.join(limine_dir, "BOOTX64.EFI")),
        "boot/limine/limine-bios.sys": read(os.path.join(limine_dir, "limine-bios.sys")),
        "boot/limine/limine-bios-cd.bin": read(os.path.join(limine_dir, "limine-bios-cd.bin")),
        "boot/limine/limine-uefi-cd.bin": read(os.path.join(limine_dir, "limine-uefi-cd.bin")),
        "boot/limine/limine.conf": mkimage.limine_conf(cmdline, modules, timeout),
        "boot/torch": read(kernel),
        "boot/licences.txt": mkimage.licences.text().encode(),
    }
    for m in modules:
        files["boot/" + os.path.basename(m)] = read(m)

    if not os.path.exists(xorriso):
        sys.exit(f"mkiso.py: no {xorriso}: python tools/mkxorriso.py builds it")
    # xorriso (a Cygwin program on Windows) is given names relative to where the ISO goes: no drive letters
    work = os.path.dirname(os.path.abspath(out))
    tree = os.path.basename(out) + ".d"
    stage(os.path.join(work, tree), files)
    env = mkxorriso.environ()
    env["SOURCE_DATE_EPOCH"] = str(DATE)        # the dates xorriso would take from the clock
    args = [os.path.abspath(xorriso), "-as", "mkisofs", "-R", "-J", "-V", "TORCH",
            "-b", "boot/limine/limine-bios-cd.bin", "-no-emul-boot", "-boot-load-size", "4", "-boot-info-table",
            "--efi-boot", "boot/limine/limine-uefi-cd.bin", "-efi-boot-part", "--efi-boot-image",
            "--protective-msdos-label", tree, "-o", os.path.basename(out)]
    r = subprocess.run(args, cwd=work, env=env, capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"mkiso.py: xorriso failed:\n{r.stdout}{r.stderr}")

    with open(out, "r+b") as f:
        disk = bytearray(f.read())
        if disk[510:512] != b"\x55\xaa":
            sys.exit("mkiso.py: xorriso wrote no partition table")
        gpt_to_mbr(disk)
        mkimage.limine_bios_install(disk, limine_dir, SYSTEM_AREA)
        f.seek(0)
        f.write(disk)


def main():
    ap = argparse.ArgumentParser(description="make Torch's bootable ISO")
    ap.add_argument("--out", required=True)
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--module", action="append", default=[])
    ap.add_argument("--cmdline", default="root=rom")
    ap.add_argument("--timeout", type=int, default=0, help="seconds Limine's menu waits")
    ap.add_argument("--limine", default="third_party/limine")
    ap.add_argument("--xorriso", default=mkxorriso.OUT)
    a = ap.parse_args()
    build(a.out, a.kernel, a.module, a.cmdline, a.timeout, a.limine, a.xorriso)


if __name__ == "__main__":
    main()
