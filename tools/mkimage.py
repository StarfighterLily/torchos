#!/usr/bin/env python3
"""mkimage.py: the bootable disk image, torch.img.

    python tools/mkimage.py --out build/x86_64/torch.img --kernel build/x86_64/torch \\
        --module build/x86_64/root.tar --cmdline "root=rom" [--timeout 0]

One raw image that boots by BIOS and by UEFI, in a VM or written whole to a
USB stick:

    sector 0        Limine's BIOS stage 1, and an MBR partition table
    sectors 1..     Limine's BIOS stage 2, in the gap before the partition
    1 MiB..         one FAT32 partition:
                        /EFI/BOOT/BOOTX64.EFI           Limine for UEFI (BOOTAA64.EFI with --arch arm64,
                                                        which has no BIOS stages)
                        /boot/limine/limine-bios.sys    Limine for BIOS, stage 3
                        /boot/limine/limine.conf
                        /boot/torch                     the kernel
                        /boot/root.tar                  the boot image (#R)
                        /boot/licences.txt              what others' licences want said (licences.py)

Everything is done here in Python (the FAT32 file system, and what
`limine bios-install` does to an MBR disk), so the build needs neither mtools
nor a host program run from third_party/. The same bytes come out for the
same input.
"""
import argparse
import os
import re
import struct
import sys

import licences

SECTOR = 512
MIB = 1024 * 1024
PART_START = 2048               # sectors: the partition begins at 1 MiB
RESERVED = 32                   # FAT32 reserved sectors
EOC = 0x0FFFFFFF                # end of a cluster chain
DATE = (2026 - 1980) << 9 | 1 << 5 | 1      # every file is dated 2026-01-01
ATTR_DIR, ATTR_ARCHIVE, ATTR_LFN = 0x10, 0x20, 0x0F


class Node:
    def __init__(self, name, data=None):
        self.name = name
        self.data = data        # bytes for a file, None for a directory
        self.children = []      # for a directory
        self.cluster = 0
        self.short = None       # the 11-byte 8.3 name
        self.size = 0           # bytes its directory entries or contents take

    def isdir(self):
        return self.data is None

    def child(self, name):
        for c in self.children:
            if c.name == name:
                return c
        c = Node(name)
        self.children.append(c)
        return c


def lfn_checksum(short):
    s = 0
    for b in short:
        s = ((s & 1) << 7 | s >> 1) + b & 0xFF
    return s


def short_name(name, used):
    """The 8.3 alias for a name, and whether long-name entries are needed to keep the name itself."""
    base, dot, ext = name.rpartition(".")
    if not dot:
        base, ext = name, ""
    ok = re.fullmatch(r"[A-Z0-9_~-]{1,8}", base) and re.fullmatch(r"[A-Z0-9_~-]{0,3}", ext)
    if ok:
        short = base.ljust(8).encode() + ext.ljust(3).encode()
        used.add(short)
        return short, False
    stem = re.sub(r"[^A-Z0-9_-]", "", base.upper())[:6] or "X"
    ext3 = re.sub(r"[^A-Z0-9_-]", "", ext.upper())[:3]
    for n in range(1, 1000):
        tail = f"~{n}"
        short = (stem[:8 - len(tail)] + tail).ljust(8).encode() + ext3.ljust(3).encode()
        if short not in used:
            used.add(short)
            return short, True
    sys.exit(f"mkimage: too many names like {name}")


def dir_entries(node, cluster_of_parent):
    """A directory's contents: 32-byte entries, long names before each short one."""
    out = bytearray()

    def entry(short, attr, cluster, size):
        return struct.pack("<11sBBBHHHHHHHI", short, attr, 0, 0, 0, DATE, DATE,
                           cluster >> 16, 0, DATE, cluster & 0xFFFF, size)

    if cluster_of_parent is not None:       # not the root: . and ..
        out += entry(b".".ljust(11), ATTR_DIR, node.cluster, 0)
        out += entry(b"..".ljust(11), ATTR_DIR, cluster_of_parent, 0)
    for c in node.children:
        if c.lfn:
            units = c.name.encode("utf-16-le")
            if len(units) % 26:             # a name that fills its entries exactly has no terminator
                units += b"\x00\x00"
            while len(units) % 26:
                units += b"\xff\xff"
            n = len(units) // 26
            sum_ = lfn_checksum(c.short)
            for i in range(n, 0, -1):
                u = units[(i - 1) * 26:i * 26]
                seq = i | (0x40 if i == n else 0)
                out += struct.pack("<B10sBBB12sH4s", seq, u[0:10], ATTR_LFN, 0, sum_, u[10:22], 0, u[22:26])
        if c.isdir():
            out += entry(c.short, ATTR_DIR, c.cluster, 0)
        else:
            out += entry(c.short, ATTR_ARCHIVE, c.cluster, len(c.data))
    return bytes(out)


def fat32(files, nsect, hidden, label):
    """A FAT32 volume of nsect sectors holding files ({path: bytes}); returns its used prefix."""
    spc = 1                                 # sectors per cluster
    fatsz = ((nsect - RESERVED) // spc + 2) * 4 // SECTOR + 1
    data_start = RESERVED + 2 * fatsz
    nclust = (nsect - data_start) // spc
    if nclust < 65525:
        sys.exit("mkimage: the partition is too small to be FAT32")

    root = Node("")
    for path, data in sorted(files.items()):
        node = root
        parts = path.strip("/").split("/")
        for part in parts[:-1]:
            node = node.child(part)
        node.children.append(Node(parts[-1], data))

    # Names first, so each directory's size is known; then clusters, directories before their contents.
    def name(node):
        used = set()
        for c in node.children:
            c.short, c.lfn = short_name(c.name, used)
            if c.isdir():
                name(c)
        node.size = len(dir_entries(node, None if node is root else 0))
    name(root)

    fat = [0x0FFFFFF8, EOC]

    def alloc(nbytes):
        if nbytes == 0:
            return 0
        n = -(-nbytes // (spc * SECTOR))
        first = len(fat)
        fat.extend(range(first + 1, first + n))
        fat.append(EOC)
        if len(fat) > nclust + 2:
            sys.exit("mkimage: the files don't fit in the image")
        return first

    def place(node):
        node.cluster = alloc(max(node.size, 1))
        for c in node.children:
            if c.isdir():
                place(c)
        for c in node.children:
            if not c.isdir():
                c.cluster = alloc(len(c.data))
    place(root)

    vol = bytearray((data_start + (len(fat) - 2) * spc) * SECTOR)

    def store(cluster, data):
        at = (data_start + (cluster - 2) * spc) * SECTOR
        vol[at:at + len(data)] = data

    def write(node, parent_cluster):
        store(node.cluster, dir_entries(node, parent_cluster))
        for c in node.children:
            if c.isdir():
                write(c, 0 if node is root else node.cluster)   # .. of a child of the root is 0
            elif c.data:
                store(c.cluster, c.data)
    write(root, None)

    bpb = struct.pack("<3s8sHBHBHHBHHHIIIHHIHH12sBBBI11s8s",
                      b"\xeb\x58\x90", b"TORCH   ", SECTOR, spc, RESERVED, 2, 0, 0, 0xF8, 0, 63, 255,
                      hidden, nsect, fatsz, 0, 0, root.cluster, 1, 6, b"", 0x80, 0, 0x29,
                      0x70C4_0001, label.ljust(11).encode(), b"FAT32   ")
    boot = bpb.ljust(510, b"\0") + b"\x55\xaa"
    fsinfo = bytearray(SECTOR)
    struct.pack_into("<I", fsinfo, 0, 0x41615252)
    struct.pack_into("<III", fsinfo, 484, 0x61417272, nclust + 2 - len(fat), len(fat))
    struct.pack_into("<I", fsinfo, 508, 0xAA550000)
    for at in (0, 6):                       # the boot sector and FSInfo, and their backup
        vol[at * SECTOR:(at + 1) * SECTOR] = boot
        vol[(at + 1) * SECTOR:(at + 2) * SECTOR] = fsinfo
    table = struct.pack(f"<{len(fat)}I", *fat)
    for i in range(2):
        at = (RESERVED + i * fatsz) * SECTOR
        vol[at:at + len(table)] = table
    return bytes(vol)


def limine_mend(boot):
    """Limine's BIOS boot sector with every register kept across INT 13h AH=48h.

    Its read_sectors (stage1/hdd/disk.asm) asks for the drive's sector size with the byte count it's to read in CX,
    and some BIOSes give CX back as 0 (HP dv6, Insyde F.1B, for SATA disks): it then reads 65,536 sectors, round and
    round over stage 2, and jumps into what's left (docs/log.md, 2026-12-26). Limine 12.12.0's is the same. So the
    call goes to the zeros before the disk's timestamp (218), between pushad and popad, and a call to it goes in its
    place. Neither changes the flags. A boot sector that isn't as expected stops the build: look at it again."""
    ask = bytes.fromhex("b4 48 be 10 80 c7 04 1e 00")       # mov ah, 0x48; mov si, .drive_params; mov word [si], 30
    int13 = b"\xcd\x13"
    kept = ask + b"\x66\x60" + int13 + b"\x66\x61\xc3"       # pushad; int 0x13; popad; ret
    at, to = boot.find(ask + int13), 218 - len(kept)
    if at < 0 or boot.count(ask + int13) != 1 or any(boot[to:218]):
        sys.exit("mkimage: Limine's BIOS boot sector isn't the one limine_mend() knows")
    out = bytearray(boot)
    out[to:218] = kept
    out[at:at + len(ask + int13)] = (b"\xe8" + struct.pack("<h", to - (at + 3))).ljust(len(ask + int13), b"\x90")
    return bytes(out)


def limine_stages(limine_dir):
    """Limine's BIOS boot sector, mended, and stage 2, and the sizes of stage 2's two halves as bios-install splits it."""
    with open(os.path.join(limine_dir, "limine-bios-hdd.h")) as f:
        blob = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", f.read()))
    stage2 = blob[SECTOR:]
    sects = -(-len(stage2) // SECTOR)
    size_a = (sects // 2) * SECTOR + (SECTOR if sects % 2 else 0)
    size_b = (sects // 2) * SECTOR
    return limine_mend(blob[0:SECTOR]), stage2, size_a, size_b


def limine_bios_install(disk, limine_dir, room=PART_START * SECTOR):
    """What `limine bios-install` does to an MBR disk (third_party/limine/limine.c, bios_install).

    disk is the start of the disk, at least room bytes: stage 2 must end before room."""
    boot, stage2, size_a, size_b = limine_stages(limine_dir)
    loc_a = SECTOR
    loc_b = loc_a + size_a
    if loc_b + size_b > room:
        sys.exit("mkimage: Limine's stage 2 doesn't fit before the partition")
    keep_time = bytes(disk[218:224])
    keep_table = bytes(disk[440:510])       # the disk id and the partition table
    disk[0:SECTOR] = boot
    disk[loc_a:loc_a + len(stage2)] = stage2
    struct.pack_into("<HHQQ", disk, 0x1A4, size_a, size_b, loc_a, loc_b)
    disk[218:224] = keep_time
    disk[440:510] = keep_table
    if not any(disk[446 + 16 * i] & 0x80 for i in range(4)):
        disk[446] = 0x80                    # some BIOSes boot nothing without an active partition


def limine_conf(cmdline, modules, timeout):
    lines = [f"timeout: {timeout}", "", "/Torch", "    protocol: limine", "    path: boot():/boot/torch"]
    lines += [f"    module_path: boot():/boot/{os.path.basename(m)}" for m in modules]
    lines += [f"    cmdline: {cmdline}", ""]
    return "\n".join(lines).encode()


def bootfiles(kernel, modules, cmdline, timeout, limine_dir, arch="x86_64"):
    """What the boot partition holds, {path: bytes}: Limine for the arch's firmwares, its configuration, Torch."""
    def read(path):
        with open(path, "rb") as f:
            return f.read()

    if arch == "arm64":
        files = {"EFI/BOOT/BOOTAA64.EFI": read(os.path.join(limine_dir, "BOOTAA64.EFI"))}
    else:
        files = {"EFI/BOOT/BOOTX64.EFI": read(os.path.join(limine_dir, "BOOTX64.EFI")),
                 "boot/limine/limine-bios.sys": read(os.path.join(limine_dir, "limine-bios.sys"))}
    files.update({
        "boot/limine/limine.conf": limine_conf(cmdline, modules, timeout),
        "boot/torch": read(kernel),
        "boot/licences.txt": licences.text().encode(),
    })
    for m in modules:
        files["boot/" + os.path.basename(m)] = read(m)
    return files


def build(out, kernel, modules, cmdline, timeout=0, limine_dir="third_party/limine", size_mib=64, arch="x86_64"):
    files = bootfiles(kernel, modules, cmdline, timeout, limine_dir, arch)
    nsect = size_mib * MIB // SECTOR
    vol = fat32(files, nsect - PART_START, PART_START, "TORCH")

    disk = bytearray(PART_START * SECTOR)
    struct.pack_into("<I", disk, 440, 0x70C4_05D1)                 # the disk id
    # one partition: active, FAT32 (LBA), from 1 MiB to the end
    struct.pack_into("<B3sB3sII", disk, 446, 0x80, b"\xfe\xff\xff", 0x0C, b"\xfe\xff\xff",
                     PART_START, nsect - PART_START)
    disk[510:512] = b"\x55\xaa"
    limine_bios_install(disk, limine_dir)

    with open(out, "wb") as f:
        f.write(disk)
        f.write(vol)
        f.truncate(nsect * SECTOR)          # the rest is free space: zeros


def main():
    ap = argparse.ArgumentParser(description="make Torch's bootable disk image")
    ap.add_argument("--out", required=True)
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--module", action="append", default=[])
    ap.add_argument("--cmdline", default="root=rom")
    ap.add_argument("--timeout", type=int, default=0, help="seconds Limine's menu waits")
    ap.add_argument("--limine", default="third_party/limine")
    ap.add_argument("--size", type=int, default=64, help="image size in MiB")
    ap.add_argument("--arch", default="x86_64", help="x86_64 (BIOS and UEFI) or arm64 (UEFI)")
    a = ap.parse_args()
    build(a.out, a.kernel, a.module, a.cmdline, a.timeout, a.limine, a.size, a.arch)


if __name__ == "__main__":
    main()
