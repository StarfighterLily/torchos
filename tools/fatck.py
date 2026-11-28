#!/usr/bin/env python3
"""fatck.py: check a FAT12, FAT16 or FAT32 file system in an image.

    python tools/fatck.py image [--at BYTES] [--size BYTES] [--crash] [--list]

Written apart from lib/libfat, from the same specification (fatgen103), so
that each finds the other's mistakes: hosttest.py checks what fattest wrote
with it, and torchrun.py what fatfs wrote in a case (fat:). Says each
problem and exits 1 if there were any: the boot sector, the FAT's copies
alike, every chain ending, no cluster in two files, every file as long as
its chain, directories' . and .., long names' checksums, no two files of a
name, no cluster in use that no file has, FSInfo's free count, and the clean
bit. --crash is for a machine stopped mid-change: the last two and the FAT's copies aren't
checked, a chain may be longer than its file, a piece of a long name may be without its
file, and one file may have two names (a rename). --list prints each file:
its path, length and CRC-32, or / for a directory.
"""
import argparse
import struct
import sys
import zlib

EOC = -1
BAD = -2


class Damaged(Exception):
    pass


class Fat:
    def __init__(self, vol, crash=False):
        self.vol = vol
        self.crash = crash
        self.problems = []
        self.files = {}         # path: (entry's first cluster, bytes), or None for a directory
        self.owner = {}         # cluster: path
        try:
            self.boot()
            self.readfat()
            self.walk()
            self.rest()
        except Damaged as e:
            self.say(str(e))

    def say(self, what):
        self.problems.append(what)

    def boot(self):
        b = self.vol[:512]
        if len(b) < 512 or b[510:512] != b"\x55\xaa":
            raise Damaged("no boot sector")
        (self.sec, self.spc, self.rsvd, self.nfat, self.rootent, tot16, _, fat16, _, _, _, tot32) = \
            struct.unpack_from("<HBHBHHBHHHII", b, 11)
        self.fatlen = fat16 or struct.unpack_from("<I", b, 36)[0]
        self.tot = tot16 or tot32
        if self.sec not in (512, 1024, 2048, 4096) or self.spc not in (1, 2, 4, 8, 16, 32, 64, 128):
            raise Damaged(f"sectors of {self.sec}, clusters of {self.spc}")
        rootsecs = -(-self.rootent * 32 // self.sec)
        self.root = self.rsvd + self.nfat * self.fatlen
        self.data = self.root + rootsecs
        self.nclus = (self.tot - self.data) // self.spc
        self.type = 12 if self.nclus < 4085 else 16 if self.nclus < 65525 else 32
        if self.tot * self.sec > len(self.vol):
            raise Damaged("longer than its partition")
        if self.fatlen * self.sec * 8 // self.type < self.nclus + 2:
            self.say("the FAT is too short for its clusters")
        self.rootclus = 0
        self.info = 0
        if self.type == 32:
            self.rootclus = struct.unpack_from("<I", b, 44)[0]
            self.info = struct.unpack_from("<H", b, 48)[0]
            if self.rootent or fat16 or tot16:
                self.say("FAT32 with FAT16's fields")
        elif not self.rootent:
            self.say("no root directory")

    def sectors(self, first, n):
        return self.vol[first * self.sec:(first + n) * self.sec]

    def readfat(self):
        raw = self.sectors(self.rsvd, self.fatlen)
        for i in range(1, self.nfat):
            if not self.crash and self.sectors(self.rsvd + i * self.fatlen, self.fatlen) != raw:
                self.say(f"FAT {i} isn't FAT 0")
        n = min(self.nclus + 2, len(raw) * 8 // self.type)
        if self.type == 12:
            ents = []
            for i in range(n):
                v = raw[i + i // 2] | raw[i + i // 2 + 1] << 8
                ents.append(v >> 4 if i & 1 else v & 0xFFF)
            top = 0xFF7
        elif self.type == 16:
            ents = list(struct.unpack_from(f"<{n}H", raw))
            top = 0xFFF7
        else:
            ents = [v & 0x0FFFFFFF for v in struct.unpack_from(f"<{n}I", raw)]
            top = 0x0FFFFFF7
        self.first = ents[:2]
        self.fat = [EOC if v > top else BAD if v == top else v for v in ents]
        if ents[0] & 0xFF != self.vol[21]:
            self.say("the FAT's first entry isn't the media byte")
        if not self.crash and self.type != 12 and not self.first[1] & (0x8000 if self.type == 16 else 0x08000000):
            self.say("not clean")

    def chain(self, c, path):
        got = []
        while c != EOC:
            if c < 2 or c >= self.nclus + 2 or c >= len(self.fat):
                self.say(f"{path}: cluster {c}: no such cluster, or a chain into free ones")
                break
            if c in self.owner:
                # stopped in a rename: both names have all of it, from the first cluster
                if not (self.crash and not got and self.files.get(self.owner[c], (0,)) != (0,)):
                    self.say(f"{path}: cluster {c} is {self.owner[c]}'s too")
                    break
                while c != EOC and c >= 2 and c < len(self.fat):
                    got.append(c)
                    c = self.fat[c]
                break
            self.owner[c] = path
            got.append(c)
            c = self.fat[c]
        return got

    def clusters(self, got):
        n = self.spc * self.sec
        base = self.data * self.sec
        return b"".join(self.vol[base + (c - 2) * n:base + (c - 1) * n] for c in got)

    def walk(self):
        todo = []
        if self.type == 32:
            data = self.clusters(self.chain(self.rootclus, "/"))
        else:
            data = self.sectors(self.root, self.data - self.root)
        todo.append(("", data, self.rootclus, None))
        while todo:
            path, data, me, parent = todo.pop()
            todo += self.directory(path, data, me, parent)

    def directory(self, path, data, me, parent):
        subs = []
        seen = {}               # name: first cluster
        pieces = []
        where = path or "/"
        for at in range(0, len(data), 32):
            e = data[at:at + 32]
            if e[0] == 0:
                break
            if e[0] == 0xE5:
                if pieces and not self.crash:
                    self.say(f"{where}: part of a long name, then nothing")
                pieces = []
                continue
            if e[11] & 0x3F == 0x0F:
                if e[0] & 0x40:
                    if pieces and not self.crash:
                        self.say(f"{where}: part of a long name, then another")
                    pieces = []
                pieces.append(e)
                continue
            short = self.short(e)
            name = short
            if pieces:
                long = self.long(pieces, e)
                if long is None:
                    if not self.crash:
                        self.say(f"{where}: {short}: the long name before it isn't its")
                else:
                    name = long
                pieces = []
            if e[11] & 0x08:
                continue
            c, size = struct.unpack_from("<H", e, 26)[0], struct.unpack_from("<I", e, 28)[0]
            if self.type == 32:
                c |= struct.unpack_from("<H", e, 20)[0] << 16
            if bytes(e[0:1]) == b".":
                want = {b".          ": me, b"..         ": 0 if parent == self.rootclus else parent}.get(bytes(e[:11]))
                if path == "" or want is None or c != want or at > 32:
                    self.say(f"{where}: a wrong . or ..")
                continue
            full = f"{path}/{name}"
            for n in {name.upper(), short.upper()}:
                # stopped in a rename to the same name in other letters: both are the one file
                if n in seen and not (self.crash and seen[n] == c):
                    self.say(f"{full}: two of them")
                seen[n] = c
            if c == 0:
                got = []
            else:
                got = self.chain(c, full)
            if e[11] & 0x10:
                if size:
                    self.say(f"{full}: a directory with a length")
                if not got:
                    self.say(f"{full}: a directory with no clusters")
                    continue
                self.files[full] = None
                subs.append((full, self.clusters(got), c, me))
                continue
            need = -(-size // (self.spc * self.sec))
            if len(got) < need or (len(got) > need and not self.crash):
                self.say(f"{full}: {size} bytes in {len(got)} clusters")
            self.files[full] = (c, self.clusters(got)[:size])
        if pieces and not self.crash:
            self.say(f"{where}: part of a long name at the end")
        if path and bytes(data[0:11] + data[32:43]) != b".          ..         ":
            self.say(f"{where}: no . and ..")
        return subs

    def short(self, e):
        base = bytes(e[0:8])
        if base[0] == 0x05:
            base = b"\xe5" + base[1:]
        base, ext = base.decode("cp437").rstrip(" "), bytes(e[8:11]).decode("cp437").rstrip(" ")
        if e[12] & 0x08:
            base = base.lower()
        if e[12] & 0x10:
            ext = ext.lower()
        return base + ("." + ext if ext else "")

    def long(self, pieces, e):
        sum_ = 0
        for b in e[0:11]:
            sum_ = ((sum_ & 1) << 7 | sum_ >> 1) + b & 0xFF
        n = pieces[0][0] & 0x3F
        if not pieces[0][0] & 0x40 or [p[0] & 0x3F for p in pieces] != list(range(n, 0, -1)):
            return None
        if any(p[13] != sum_ or p[12] or struct.unpack_from("<H", p, 26)[0] for p in pieces):
            return None
        units = b"".join(bytes(p[1:11] + p[14:26] + p[28:32]) for p in reversed(pieces))
        for i in range(0, len(units), 2):
            if units[i:i + 2] == b"\0\0":
                if units[i + 2:].strip(b"\xff"):
                    return None
                units = units[:i]
                break
        return units.decode("utf-16-le", errors="replace")

    def rest(self):
        lost = [c for c in range(2, len(self.fat)) if self.fat[c] not in (0, BAD) and c not in self.owner]
        if lost and not self.crash:
            self.say(f"{len(lost)} clusters in use that no file has (the first is {lost[0]})")
        if self.info and not self.crash:
            s = self.sectors(self.info, 1)
            if s[0:4] != b"RRaA" or s[484:488] != b"rrAa":
                self.say("FSInfo isn't")
            else:
                count = struct.unpack_from("<I", s, 488)[0]
                free = self.fat.count(0)
                if count != 0xFFFFFFFF and count != free:
                    self.say(f"FSInfo says {count} clusters are free, and {free} are")

    def listing(self):
        """Each file: its path, and its length and CRC-32 (or / for a directory)."""
        out = []
        for path, f in sorted(self.files.items()):
            out.append(f"{path} /" if f is None else f"{path} {len(f[1])} {zlib.crc32(f[1]):08x}")
        return out


def main():
    ap = argparse.ArgumentParser(description="check a FAT file system in an image")
    ap.add_argument("image")
    ap.add_argument("--at", type=int, default=0, help="where it starts in the image, in bytes")
    ap.add_argument("--size", type=int, default=0, help="and its size (default: the rest)")
    ap.add_argument("--crash", action="store_true", help="it's as a machine stopped mid-change left it")
    ap.add_argument("--list", action="store_true")
    a = ap.parse_args()
    with open(a.image, "rb") as f:
        f.seek(a.at)
        vol = f.read(a.size) if a.size else f.read()
    fat = Fat(vol, a.crash)
    sys.stdout.reconfigure(encoding="utf-8")
    if a.list:
        print("\n".join(fat.listing()))
    for p in fat.problems:
        print(f"fatck: {p}", file=sys.stderr)
    sys.exit(1 if fat.problems else 0)


if __name__ == "__main__":
    main()
