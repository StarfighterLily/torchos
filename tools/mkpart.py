#!/usr/bin/env python3
"""mkpart.py: partition tables written into a raw disk image (a bytearray).

    gpt(disk, parts, nent=128)
                         a protective MBR, the primary GPT (header at LBA 1,
                         nent entries from LBA 2) and the backup (entries and
                         header in the last sectors: 33 of them for 128)
    mbr(disk, parts)     an MBR with up to four primary partitions

A part is (type, first, last, name): sectors, last included (the GPT's way);
type is a name in TYPES for a GPT, a byte for an MBR. The layouts are the
UEFI specification's, 2.10, section 5; the CRCs are zlib's crc32, which is
the CRC the specification means. Used by torchrun.py's disk: and part: lines,
so the kernel's reading of a table is checked against a writer it shares no
code with.
"""
import struct
import uuid
import zlib

SECTOR = 512
NENT = 128
ENTSIZE = 128

TYPES = {
    "esp": uuid.UUID("C12A7328-F81F-11D2-BA4B-00A0C93EC93B"),
    "data": uuid.UUID("EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"),       # Microsoft basic data
    "linux": uuid.UUID("0FC63DAF-8483-4772-8E79-3D69D8477DE4"),
    "hearth": uuid.UUID("F31A4727-2183-4AEA-81F7-09AA8D8E73DC"),     # Torch's own (docs/storage.md)
}

# fixed, so the same case makes the same disk
DISKGUID = uuid.UUID("7c4f2b1e-5d3a-4e8f-9b6c-1a2b3c4d5e6f")


def partguid(i):
    return uuid.UUID(int=DISKGUID.int ^ (i + 1))


def entries(parts, nent):
    if len(parts) > nent:
        raise ValueError(f"a GPT of {nent} entries has no room for {len(parts)}")
    a = bytearray(nent * ENTSIZE)
    for i, (kind, first, last, name) in enumerate(parts):
        if kind is None:
            continue                # a slot left unused
        e = struct.pack("<16s16sQQQ72s", TYPES[kind].bytes_le, partguid(i).bytes_le, first, last, 0,
                        name.encode("utf-16-le")[:72])
        a[i * ENTSIZE:i * ENTSIZE + len(e)] = e
    return bytes(a)


def header(nsect, mylba, altlba, entlba, array):
    narray = len(array) // SECTOR
    h = bytearray(struct.pack("<8sIIIIQQQQ16sQIII", b"EFI PART", 0x00010000, 92, 0, 0, mylba, altlba,
                              2 + narray, nsect - 2 - narray, DISKGUID.bytes_le, entlba, len(array) // ENTSIZE,
                              ENTSIZE,
                              zlib.crc32(array)))
    struct.pack_into("<I", h, 16, zlib.crc32(h))
    return bytes(h) + bytes(SECTOR - len(h))


def gpt(disk, parts, nent=NENT):
    nsect = len(disk) // SECTOR
    array = entries(parts, nent)
    narray = len(array) // SECTOR
    pmbr = bytearray(SECTOR)
    struct.pack_into("<B3sB3sII", pmbr, 446, 0, b"\x00\x02\x00", 0xEE, b"\xff\xff\xff", 1,
                     min(nsect - 1, 0xFFFFFFFF))
    pmbr[510:512] = b"\x55\xaa"
    disk[0:SECTOR] = pmbr
    disk[SECTOR:2 * SECTOR] = header(nsect, 1, nsect - 1, 2, array)
    disk[2 * SECTOR:(2 + narray) * SECTOR] = array
    back = nsect - 1 - narray
    disk[back * SECTOR:(nsect - 1) * SECTOR] = array
    disk[(nsect - 1) * SECTOR:] = header(nsect, nsect - 1, 1, back, array)


def mbr(disk, parts):
    if len(parts) > 4:
        raise ValueError("an MBR has room for four partitions")
    s = bytearray(disk[0:SECTOR])
    s[446:510] = bytes(64)
    for i, (kind, first, last, name) in enumerate(parts):
        if kind is None:
            continue
        struct.pack_into("<B3sB3sII", s, 446 + 16 * i, 0, b"\xfe\xff\xff", kind, b"\xfe\xff\xff",
                         first, last - first + 1)
    s[510:512] = b"\x55\xaa"
    disk[0:SECTOR] = s
