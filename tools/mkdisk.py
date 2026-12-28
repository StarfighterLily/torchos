#!/usr/bin/env python3
"""mkdisk.py: the installed system's disk image, disk.img (docs/build.md).

    python tools/mkdisk.py --out build/x86_64/disk.img --kernel build/x86_64/torch \\
        --module build/x86_64/root.tar --mkhearth build/hearth/mkhearth.exe [--uuid U] [--size 128]

A GPT disk that boots by BIOS and by UEFI with its root on Hearth, as `inst`
would leave a disk (docs/storage.md, "Installing"):

    sector 0          protective MBR, with Limine's BIOS stage 1
    sectors 1..33     the GPT: its header and 128 entries, the first usable sector 1 MiB
    sectors 34..      Limine's BIOS stage 2, whole, before the first MiB
    1 MiB..           esp: FAT32, what torch.img's partition holds, limine.conf saying root=hearth:UUID
    41 MiB..          hearth: made by the host's mkhearth from root.tar, named main
    the last MiB      free but for its last 33 sectors: the backup GPT

The Hearth file system's UUID and time are fixed (the time is 2026-01-01, as
the ESP's files are dated), so the same input gives the same bytes.
"""
import argparse
import os
import struct
import subprocess
import sys
import time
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
    """Limine's BIOS stages as inst puts them on a GPT disk with nothing in its first MiB (cmd/inst.c, stages()):
    stage 1 in sector 0 around the protective MBR's table, stage 2 whole after the primary GPT's entries, its two
    halves one after the other, and both headers' first usable sector moved to the first MiB, past it, their CRCs
    made again. So a BIOS needn't reach the end of the disk."""
    boot, stage2, size_a, size_b = mkimage.limine_stages(limine_dir)
    hdr = bytearray(disk[SECTOR:2 * SECTOR])
    alt = struct.unpack_from("<Q", hdr, 32)[0]
    shdr = bytearray(disk[alt * SECTOR:(alt + 1) * SECTOR])
    if hdr[0:8] != b"EFI PART" or shdr[0:8] != b"EFI PART":
        sys.exit("mkdisk: no GPT to install Limine to")
    entlba, nent, esize = struct.unpack_from("<QII", hdr, 72)
    loc_a = entlba * SECTOR + nent * esize
    loc_b = loc_a + size_a
    if loc_a % SECTOR or loc_b + size_b > ESP_START * SECTOR:
        sys.exit("mkdisk: Limine's stage 2 doesn't fit before the first MiB")
    for h, lba in ((hdr, 1), (shdr, alt)):
        struct.pack_into("<Q", h, 40, ESP_START)
        struct.pack_into("<I", h, 16, 0)
        struct.pack_into("<I", h, 16, zlib.crc32(h[0:struct.unpack_from("<I", h, 12)[0]]))
        disk[lba * SECTOR:(lba + 1) * SECTOR] = h

    keep_time = bytes(disk[218:224])
    keep_table = bytes(disk[440:510])
    disk[0:SECTOR] = boot
    disk[loc_a:loc_a + len(stage2)] = stage2
    struct.pack_into("<HHQQ", disk, 0x1A4, size_a, size_b, loc_a, loc_b)
    disk[218:224] = keep_time
    disk[440:510] = keep_table


def hearthpart(size_mib):
    """The hearth partition's first and last sector on a disk of size_mib."""
    first = ESP_START + ESP_MIB * MIB // SECTOR
    last = size_mib * MIB // SECTOR - MIB // SECTOR - 1
    return first, last


def remove(path):
    """Windows won't remove a file another program has open, and a new one sometimes is for a moment (a scanner, perhaps)."""
    for _ in range(50):
        try:
            os.remove(path)
            return
        except PermissionError:
            time.sleep(0.1)
    os.remove(path)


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
    remove(fs)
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
