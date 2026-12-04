#!/usr/bin/env python3
"""mkdisk.py: the installed system's disk image, disk.img (docs/build.md).

    python tools/mkdisk.py --out build/x86_64/disk.img --kernel build/x86_64/torch \\
        --module build/x86_64/root.tar --mkhearth build/hearth/mkhearth.exe [--uuid U] [--size 128]

A GPT disk that boots by BIOS and by UEFI with its root on Hearth, as `inst`
would leave a disk (docs/storage.md, "Installing"):

    sector 0          protective MBR, with Limine's BIOS stage 1
    sectors 1..33     the GPT, its entries shrunk to make room for the first half of stage 2
    1 MiB..           esp: FAT32, what torch.img's partition holds, limine.conf saying root=hearth:UUID
    41 MiB..          hearth: made by the host's mkhearth from root.tar, named main
    the last MiB      free but for its last 33 sectors: the backup GPT, its entries shrunk the same way
                      for stage 2's second half

The Hearth file system's UUID and time are fixed (the time is 2026-01-01, as
the ESP's files are dated), so the same input gives the same bytes.
"""
import argparse
import os
import struct
import subprocess
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkimage  # noqa: E402
import mkpart  # noqa: E402

SECTOR = mkimage.SECTOR
MIB = mkimage.MIB
ESP_START = 2048                # sectors: 1 MiB
SIZE_MIB = 128                  # the disk's size by default
ESP_MIB = 40                    # FAT32 with a cluster a sector needs 33 MiB at least
UUID = "746f7263-6864-6973-6b00-000000000001"      # "torchdisk"
TIME = 1767225600               # 2026-01-01 00:00:00 UTC


def limine_gpt_install(disk, limine_dir):
    """What `limine bios-install` does to a GPT disk given no partition (third_party/limine/limine.c,
    "Attempting GPT embedding"): stage 2's first half goes at the end of the 32 sectors the primary GPT's
    entries had, its second half at the end of the backup's, and both arrays are cut to the entries that
    still fit before it, their CRCs and the headers' made again. Stage 1 keeps the protective MBR's table."""
    boot, stage2, size_a, size_b = mkimage.limine_stages(limine_dir)
    hdr = bytearray(disk[SECTOR:2 * SECTOR])
    alt = struct.unpack_from("<Q", hdr, 32)[0]
    shdr = bytearray(disk[alt * SECTOR:(alt + 1) * SECTOR])
    if hdr[0:8] != b"EFI PART" or shdr[0:8] != b"EFI PART":
        sys.exit("mkdisk: no GPT to install Limine to")
    entlba, nent, esize = struct.unpack_from("<QII", hdr, 72)
    sentlba = struct.unpack_from("<Q", shdr, 72)[0]

    def entry(lba, i):
        at = lba * SECTOR + i * esize
        return disk[at:at + esize]

    used = max((i for i in range(nent) if any(entry(entlba, i)[16:32])), default=-1)
    loc_a = ((entlba + 32) * SECTOR - size_a) & ~(SECTOR - 1)
    loc_b = ((sentlba + 32) * SECTOR - size_b) & ~(SECTOR - 1)
    count = (loc_a // SECTOR - entlba) * (SECTOR // esize)
    if count <= used:
        sys.exit("mkdisk: too many partitions to embed Limine's stage 2")
    for lba in (entlba, sentlba):
        for i in range(used + 1, count):
            at = lba * SECTOR + i * esize
            disk[at:at + esize] = bytes(esize)
    crc = zlib.crc32(disk[entlba * SECTOR:entlba * SECTOR + count * esize])
    for h, lba in ((hdr, 1), (shdr, alt)):
        struct.pack_into("<I", h, 80, count)
        struct.pack_into("<I", h, 88, crc)
        struct.pack_into("<I", h, 16, 0)
        struct.pack_into("<I", h, 16, zlib.crc32(h[0:struct.unpack_from("<I", h, 12)[0]]))
        disk[lba * SECTOR:(lba + 1) * SECTOR] = h

    keep_time = bytes(disk[218:224])
    keep_table = bytes(disk[440:510])
    disk[0:SECTOR] = boot
    disk[loc_a:loc_a + size_a] = stage2[:size_a]
    disk[loc_b:loc_b + len(stage2) - size_a] = stage2[size_a:]
    struct.pack_into("<HHQQ", disk, 0x1A4, size_a, size_b, loc_a, loc_b)
    disk[218:224] = keep_time
    disk[440:510] = keep_table


def hearthpart(size_mib):
    """The hearth partition's first and last sector on a disk of size_mib."""
    first = ESP_START + ESP_MIB * MIB // SECTOR
    last = size_mib * MIB // SECTOR - MIB // SECTOR - 1
    return first, last


def build(out, kernel, modules, mkhearth, uuid=UUID, cmdline=None, timeout=0, limine_dir="third_party/limine",
          size_mib=SIZE_MIB, fstime=TIME, arch="x86_64"):
    if cmdline is None:
        cmdline = f"root=hearth:{uuid}"
    nsect = size_mib * MIB // SECTOR
    espend = ESP_START + ESP_MIB * MIB // SECTOR - 1
    first, last = hearthpart(size_mib)
    if last <= first:
        sys.exit("mkdisk: the disk is too small")
    disk = bytearray(nsect * SECTOR)
    mkpart.gpt(disk, [("esp", ESP_START, espend, "esp"), ("hearth", first, last, "hearth")])

    files = mkimage.bootfiles(kernel, modules, cmdline, timeout, limine_dir, arch)
    vol = mkimage.fat32(files, espend - ESP_START + 1, ESP_START, "TORCH")
    disk[ESP_START * SECTOR:ESP_START * SECTOR + len(vol)] = vol

    fs = out + ".hearth"
    tar = next((m for m in modules if m.endswith(".tar")), None)
    # CreateProcess finds no program by a relative path written with /
    r = subprocess.run([os.path.abspath(mkhearth), "-s", str((last - first + 1) * SECTOR), "-t", str(fstime), "-u", uuid,
                        "-n", "main"] + (["-r", tar] if tar else []) + [fs], capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"mkdisk: mkhearth: {r.stderr.strip()}")
    with open(fs, "rb") as f:
        data = f.read()
    os.remove(fs)
    disk[first * SECTOR:first * SECTOR + len(data)] = data

    if arch != "arm64":                     # UEFI alone there: no BIOS stages
        limine_gpt_install(disk, limine_dir)
    with open(out, "wb") as f:
        f.write(disk)


def main():
    ap = argparse.ArgumentParser(description="make Torch's installed disk image: GPT, ESP and Hearth")
    ap.add_argument("--out", required=True)
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--module", action="append", default=[])
    ap.add_argument("--mkhearth", required=True, help="the host's mkhearth")
    ap.add_argument("--uuid", default=UUID, help="the Hearth file system's")
    ap.add_argument("--cmdline", help="default: root=hearth:UUID")
    ap.add_argument("--timeout", type=int, default=0, help="seconds Limine's menu waits")
    ap.add_argument("--limine", default="third_party/limine")
    ap.add_argument("--size", type=int, default=SIZE_MIB, help="image size in MiB")
    ap.add_argument("--arch", default="x86_64", help="x86_64 (BIOS and UEFI) or arm64 (UEFI)")
    a = ap.parse_args()
    build(a.out, a.kernel, a.module, a.mkhearth, a.uuid, a.cmdline, a.timeout, a.limine, a.size, arch=a.arch)


if __name__ == "__main__":
    main()
