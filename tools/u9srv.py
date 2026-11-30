#!/usr/bin/env python3
"""u9srv.py: a directory of this host's, served over 9P2000 (docs/network.md, "Developing against the host").

    python tools/u9srv.py [--port 5640] [--bind 127.0.0.1] [--readonly] [dir]      (dir: build/share)

For Torch to mount: with devhost=10.0.2.2!5640 on its command line it does
so at /n/host. There's no authentication, so it listens on this machine's
own address only, unless told otherwise; a virtual machine's user
networking comes from there. Names that go outside dir, by .. or by a
link, are refused.
"""
import argparse
import errno
import os
import socket
import stat
import struct
import sys
import threading

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

NOFID = 0xFFFFFFFF
NOTAG = 0xFFFF
MSIZE = 64 * 1024 + 24
IOHDR = 24
QTDIR = 0x80
DMDIR = 0x80000000
OTRUNC, ORCLOSE, OEXEC = 0x10, 0x40, 3
(TVERSION, TAUTH, TATTACH, TERROR, TFLUSH, TWALK, TOPEN, TCREATE, TREAD, TWRITE, TCLUNK, TREMOVE, TSTAT,
 TWSTAT) = range(100, 128, 2)


class Bad(Exception):
    pass


class Fid:
    def __init__(self, path):
        self.path = path        # below the root, "" for it, with / between
        self.file = None
        self.mode = None
        self.dir = None         # an open directory: its entries' stat records
        self.rclose = False
        self.lock = threading.Lock()


class Reader:
    def __init__(self, data):
        self.data = data
        self.at = 0

    def take(self, n):
        if self.at + n > len(self.data):
            raise Bad("short message")
        b = self.data[self.at:self.at + n]
        self.at += n
        return b

    def int(self, n):
        return int.from_bytes(self.take(n), "little")

    def str(self):
        return self.take(self.int(2)).decode("utf-8", "replace")


def pstr(s):
    b = s.encode("utf-8")
    return struct.pack("<H", len(b)) + b


def why(e):
    """An OSError as Torch would say it."""
    if isinstance(e, FileNotFoundError):
        return "file does not exist"
    if isinstance(e, FileExistsError):
        return "file already exists"
    if isinstance(e, PermissionError):
        return "permission denied"
    if isinstance(e, IsADirectoryError):
        return "file is a directory"
    if isinstance(e, NotADirectoryError):
        return "not a directory"
    if e.errno == errno.ENOTEMPTY:
        return "directory not empty"
    return e.strerror or "i/o error"


class Server:
    def __init__(self, root, readonly=False):
        self.root = os.path.realpath(root)
        self.readonly = readonly
        self.fids = {}
        self.msize = MSIZE
        self.wlock = threading.Lock()
        self.conn = None

    def real(self, path):
        """path on this host: refused if it, or what it's a link to, is outside the root."""
        p = os.path.join(self.root, *path.split("/")) if path else self.root
        r = os.path.realpath(p)
        if r != self.root and not r.startswith(self.root + os.sep):
            raise Bad("permission denied")
        return p

    def qid(self, st, path):
        # the host's own inode number, where it has one
        ino = st.st_ino if st.st_ino else hash(path) & 0x7FFFFFFFFFFFFFFF
        t = QTDIR if stat.S_ISDIR(st.st_mode) else 0
        vers = (st.st_mtime_ns // 1000000 ^ st.st_size) & 0xFFFFFFFF
        return struct.pack("<BIQ", t, vers, ino & 0xFFFFFFFFFFFFFFFF)

    def stat(self, path):
        st = os.stat(self.real(path))
        isdir = stat.S_ISDIR(st.st_mode)
        mode = (DMDIR if isdir else 0) | (stat.S_IMODE(st.st_mode) & 0o777)
        if os.name == "nt":
            mode |= 0o111           # Windows has no such bit, and programs are put here to be run
        name = path.split("/")[-1] if path else "/"
        body = (struct.pack("<HI", 0, 0) + self.qid(st, path) +
                struct.pack("<IIIQ", mode, int(st.st_atime) & 0xFFFFFFFF, int(st.st_mtime) & 0xFFFFFFFF,
                            0 if isdir else st.st_size) +
                pstr(name) + pstr("host") + pstr("host") + pstr("host"))
        return struct.pack("<H", len(body)) + body

    def fid(self, n):
        if n not in self.fids:
            raise Bad("unknown fid")
        return self.fids[n]

    def name(self, s):
        if s in ("", ".", "..") or "/" in s or "\\" in s or "\0" in s or ":" in s:
            raise Bad("bad file name")
        return s

    def writable(self):
        if self.readonly:
            raise Bad("file system read-only")

    # each answers with the body of its reply

    def version(self, r):
        self.msize = min(r.int(4), MSIZE)
        v = r.str()
        for f in list(self.fids.values()):
            self.clunkfid(f)
        self.fids = {}
        return struct.pack("<I", self.msize) + pstr("9P2000" if v.startswith("9P2000") else "unknown")

    def auth(self, r):
        raise Bad("no authentication wanted")

    def attach(self, r):
        n, _, _, aname = r.int(4), r.int(4), r.str(), r.str()
        if n in self.fids:
            raise Bad("fid in use")
        path = "/".join(self.name(s) for s in aname.split("/") if s)
        st = os.stat(self.real(path))
        if not stat.S_ISDIR(st.st_mode):
            raise Bad("not a directory")
        self.fids[n] = Fid(path)
        return self.qid(st, path)

    def flush(self, r):
        return b""              # each request is answered before the next is looked at

    def walk(self, r):
        f, newn, k = self.fid(r.int(4)), r.int(4), r.int(2)
        names = [r.str() for _ in range(k)]
        if newn in self.fids and self.fids[newn] is not f:
            raise Bad("fid in use")
        if f.mode is not None:
            raise Bad("fid is open")
        path, qids = f.path, []
        for s in names:
            try:
                if s == "..":
                    to = path.rpartition("/")[0]
                else:
                    to = (path + "/" if path else "") + self.name(s)
                    # Windows would find it whatever its case: Torch's names have one
                    if os.name == "nt" and s not in os.listdir(self.real(path)):
                        raise FileNotFoundError
                q = self.qid(os.stat(self.real(to)), to)
            except (OSError, Bad) as e:
                if not qids:
                    raise Bad(why(e) if isinstance(e, OSError) else str(e))
                break
            path = to
            qids.append(q)
        if len(qids) == len(names):
            self.fids[newn] = Fid(path)
        return struct.pack("<H", len(qids)) + b"".join(qids)

    def begin(self, f, mode):
        """Open f's file as mode says."""
        p = self.real(f.path)
        st = os.stat(p)
        want = mode & 3
        if stat.S_ISDIR(st.st_mode):
            if want not in (0, OEXEC) or mode & (OTRUNC | ORCLOSE):
                raise Bad("file is a directory")
            names = sorted(os.listdir(p))
            f.dir = []
            for s in names:
                try:
                    f.dir.append(self.stat((f.path + "/" if f.path else "") + s))
                except (OSError, Bad):
                    pass            # gone, or a link out of here
        else:
            if want in (1, 2) or mode & (OTRUNC | ORCLOSE):
                self.writable()
            if mode & OTRUNC:
                f.file = open(p, "w+b" if want == 2 else "wb", buffering=0)
            else:
                f.file = open(p, {0: "rb", 1: "r+b", 2: "r+b", 3: "rb"}[want], buffering=0)
        f.mode = want
        f.rclose = bool(mode & ORCLOSE)
        return self.qid(os.stat(p), f.path) + struct.pack("<I", 0)

    def open(self, r):
        f, mode = self.fid(r.int(4)), r.int(1)
        if f.mode is not None:
            raise Bad("fid is open")
        return self.begin(f, mode)

    def create(self, r):
        f, s, perm, mode = self.fid(r.int(4)), r.str(), r.int(4), r.int(1)
        self.writable()
        if f.mode is not None:
            raise Bad("fid is open")
        path = (f.path + "/" if f.path else "") + self.name(s)
        p = self.real(path)
        if os.path.lexists(p):
            raise Bad("file already exists")
        if perm & DMDIR:
            os.mkdir(p)
        else:
            open(p, "xb").close()
        if os.name != "nt":
            os.chmod(p, perm & 0o777)
        f.path = path
        return self.begin(f, mode & ~OTRUNC)

    def read(self, r):
        f, off, n = self.fid(r.int(4)), r.int(8), r.int(4)
        if f.mode is None or f.mode == 1:
            raise Bad("not open for reading")
        n = min(n, self.msize - IOHDR)
        if f.dir is not None:
            at, out = 0, b""
            for rec in f.dir:
                if at >= off:
                    if len(out) + len(rec) > n:
                        break
                    out += rec
                at += len(rec)
            return struct.pack("<I", len(out)) + out
        f.file.seek(off)
        data = f.file.read(n)
        return struct.pack("<I", len(data)) + data

    def write(self, r):
        f, off, n = self.fid(r.int(4)), r.int(8), r.int(4)
        data = r.take(n)
        if f.file is None or f.mode not in (1, 2):
            raise Bad("not open for writing")
        f.file.seek(off)
        done = f.file.write(data)
        return struct.pack("<I", done)

    def clunkfid(self, f):
        if f.file is not None:
            f.file.close()
        if f.rclose:
            try:
                os.remove(self.real(f.path))
            except (OSError, Bad):
                pass

    def clunk(self, r):
        n = r.int(4)
        self.clunkfid(self.fid(n))
        del self.fids[n]
        return b""

    def remove(self, r):
        n = r.int(4)
        f = self.fid(n)
        f.rclose = False
        self.clunkfid(f)
        del self.fids[n]
        self.writable()
        if not f.path:
            raise Bad("permission denied")
        p = self.real(f.path)
        if os.path.isdir(p) and not os.path.islink(p):
            os.rmdir(p)
        else:
            os.remove(p)
        return b""

    def statmsg(self, r):
        s = self.stat(self.fid(r.int(4)).path)
        return struct.pack("<H", len(s)) + s

    def wstat(self, r):
        f = self.fid(r.int(4))
        r.int(2)                    # the record's length, twice
        r.int(2)
        r.take(2 + 4 + 13)
        mode, _, mtime, length = r.int(4), r.int(4), r.int(4), r.int(8)
        name = r.str()
        if mode == 0xFFFFFFFF and mtime == 0xFFFFFFFF and length == 0xFFFFFFFFFFFFFFFF and not name:
            if f.file is not None and f.mode in (1, 2):
                os.fsync(f.file.fileno())
            return b""
        self.writable()
        p = self.real(f.path)
        if length != 0xFFFFFFFFFFFFFFFF:
            os.truncate(p, length)
        if mode != 0xFFFFFFFF and os.name != "nt":
            os.chmod(p, mode & 0o777)
        if mtime != 0xFFFFFFFF:
            os.utime(p, (mtime, mtime))
        if name and name != f.path.split("/")[-1]:
            to = "/".join(f.path.split("/")[:-1] + [self.name(name)])
            if os.path.lexists(self.real(to)):
                raise Bad("file already exists")
            os.rename(p, self.real(to))
            f.path = to
        return b""

    OPS = {TVERSION: version, TAUTH: auth, TATTACH: attach, TFLUSH: flush, TWALK: walk, TOPEN: open, TCREATE: create,
           TREAD: read, TWRITE: write, TCLUNK: clunk, TREMOVE: remove, TSTAT: statmsg, TWSTAT: wstat}

    def message(self, data):
        r = Reader(data)
        t, tag = r.int(1), r.int(2)
        try:
            if t not in self.OPS:
                raise Bad("unknown message")
            body, rt = self.OPS[t](self, r), t + 1
        except Bad as e:
            body, rt = pstr(str(e)), TERROR + 1
        except OSError as e:
            body, rt = pstr(why(e)), TERROR + 1
        return struct.pack("<IBH", 7 + len(body), rt, tag) + body

    def serve(self, c):
        def recvn(n):
            data = bytearray()
            while len(data) < n:
                b = c.recv(n - len(data))
                if not b:
                    return None
                data += b
            return bytes(data)
        try:
            while True:
                head = recvn(4)
                if head is None:
                    return
                n = struct.unpack("<I", head)[0]
                if n < 7 or n > MSIZE:
                    return
                data = recvn(n - 4)
                if data is None:
                    return
                c.sendall(self.message(data))
        finally:
            for f in self.fids.values():
                self.clunkfid(f)
            self.fids = {}


def main():
    ap = argparse.ArgumentParser(description="serve a directory over 9P2000")
    ap.add_argument("dir", nargs="?", default=os.path.join(ROOT, "build", "share"))
    ap.add_argument("--port", type=int, default=5640)
    ap.add_argument("--bind", default="127.0.0.1")
    ap.add_argument("--readonly", action="store_true")
    a = ap.parse_args()
    os.makedirs(a.dir, exist_ok=True)
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind((a.bind, a.port))
    s.listen(16)
    print(f"u9srv: {a.dir} at {a.bind}!{a.port}", flush=True)

    def one(c):
        try:
            c.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            Server(a.dir, a.readonly).serve(c)
        except OSError:
            pass
        finally:
            c.close()

    try:
        while True:
            c, _ = s.accept()
            threading.Thread(target=one, args=(c,), daemon=True).start()
    except KeyboardInterrupt:
        sys.exit(0)


if __name__ == "__main__":
    main()
