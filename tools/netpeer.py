#!/usr/bin/env python3
"""netpeer.py: the host's end of the network tests (docs/build.md, "Network tests").

    python tools/netpeer.py              serve everything, on ports it prints, until interrupted
    python tools/netpeer.py --http 8080  that one on this port

A virtual machine's user networking makes 10.0.2.2 the host, so Torch
reaches these at tcp!10.0.2.2!PORT. The services, by the names a case
uses (torchrun.py's peer:):

    test    tcptest's other end: "get N" and "put N", with CRCs
    echo    what's sent, sent back
    chat    a line of greeting, then each line back in upper case, until "bye"
    http    a few pages (PAGES, below)
    https   the same over TLS, with tests/tls/host.pem (mktlscerts.py), whose root is the page /ca.pem;
            httpsrsa with rsa.pem, httpsold with old.pem (expired), httpsself with self.pem (signed
            by itself), https13 speaking only TLS 1.3; tlschat is chat over TLS
    udp     datagrams sent back
    sntp    the time
    dns     a name server for the test domain (NAMES, below)
    9p      build/share, by u9srv.py (made if it isn't there)

It's a module too: torchrun.py makes a Peer for a case that asks for one.
"""
import argparse
import os
import random
import socket
import ssl
import struct
import sys
import threading
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import u9srv

TLSDIR = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tests", "tls")
BIG = b"".join(b"line %d of a page that takes more than one segment\n" % i for i in range(2000))
PAGES = {
    "/": b"<html>Torch's test page</html>\n",
    "/motd": b"Light it and see.\n",
    "/big": BIG,
    "/empty": b"",
    "/ca.pem": open(os.path.join(TLSDIR, "ca.pem"), "rb").read(),
}
# name: (type, value); a name that isn't here doesn't exist
NAMES = {
    "torch.test": ("A", ["192.0.2.1"]),
    "two.torch.test": ("A", ["192.0.2.2", "192.0.2.3"]),
    "alias.torch.test": ("CNAME", "torch.test"),
    "host.torch.test": ("A", ["10.0.2.2"]),
    "loop.torch.test": ("CNAME", "loop.torch.test"),
    "big.torch.test": ("A", [f"192.0.2.{i}" for i in range(1, 61)]),       # more than a datagram holds: by TCP
    "1.2.0.192.in-addr.arpa": ("PTR", "torch.test"),
}


def recvline(c):
    line = b""
    while not line.endswith(b"\n"):
        b = c.recv(1)
        if not b:
            return None
        line += b
        if len(line) > 1000:
            return None
    return line[:-1].decode("ascii", "replace")


def recvall(c, n):
    data = b""
    while len(data) < n:
        b = c.recv(n - len(data))
        if not b:
            return None
        data += b
    return data


def test(c):
    block = os.urandom(256 * 1024)
    while True:
        line = recvline(c)
        if not line:
            return
        verb, n = line.split()
        n = int(n)
        crc = 0
        if verb == "get":
            while n > 0:
                piece = block[:n] if n < len(block) else block
                crc = zlib.crc32(piece, crc)
                c.sendall(piece)
                n -= len(piece)
            c.sendall(struct.pack(">I", crc))
        else:
            while n > 0:
                piece = c.recv(min(n, 256 * 1024))
                if not piece:
                    return
                crc = zlib.crc32(piece, crc)
                n -= len(piece)
            theirs = recvall(c, 4)
            if theirs is None:
                return
            c.sendall(b"ok\n" if struct.unpack(">I", theirs)[0] == crc else b"bad\n")


def echo(c):
    while True:
        data = c.recv(65536)
        if not data:
            return
        c.sendall(data)


def chat(c):
    c.sendall(b"hello\n")
    while True:
        line = recvline(c)
        if line is None:
            return
        if line == "bye":
            c.sendall(b"so long\n")
            return
        c.sendall(line.upper().encode() + b"\n")


def http(c):
    req = recvline(c)
    if not req:
        return
    while True:
        h = recvline(c)
        if not h or h == "\r":
            break
    parts = req.strip().split()
    path = parts[1] if len(parts) > 1 else "/"
    if path == "/moved":
        c.sendall(b"HTTP/1.1 302 Found\r\nLocation: /motd\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
        return
    if path == "/round":
        c.sendall(b"HTTP/1.1 302 Found\r\nLocation: /round\r\nContent-Length: 0\r\n\r\n")
        return
    if path == "/chunked":
        c.sendall(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                  b"6\r\nfirst \r\n7;x=y\r\nsecond\n\r\n0\r\nTrailer: x\r\n\r\n")
        return
    if path == "/nolength":
        c.sendall(b"HTTP/1.0 200 OK\r\n\r\nuntil the end\n")
        return
    if path == "/short":
        c.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nonly this\n")
        return
    if path == "/junk":
        c.sendall(b"not http at all\n")
        return
    if path not in PAGES:
        body = b"no such page\n"
        c.sendall(b"HTTP/1.1 404 Not Found\r\nContent-Length: %d\r\n\r\n" % len(body) + body)
        return
    body = PAGES[path]
    c.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: %d\r\n\r\n" % len(body) + body)


def dnsname(name):
    return b"".join(bytes([len(p)]) + p.encode() for p in name.split(".") if p) + b"\0"


def dnsanswer(q, udp):
    """The answer to a DNS question, or None for what isn't one."""
    if len(q) < 17:
        return None
    qid, flags, nq = struct.unpack(">HHH", q[:6])
    at, labels = 12, []
    while q[at] != 0:
        labels.append(q[at + 1:at + 1 + q[at]].decode("latin-1"))
        at += 1 + q[at]
    at += 1
    qtype = struct.unpack(">H", q[at:at + 2])[0]
    question = q[12:at + 4]
    name = ".".join(labels).lower()
    if name == "silent.torch.test":
        return None
    rrs, rcode = [], 0
    seen = set()
    owner = name
    while True:
        rec = NAMES.get(owner)
        if rec is None:
            rcode = 3 if not rrs else 0
            break
        kind, val = rec
        if kind == "CNAME":
            rrs.append(dnsname(owner) + struct.pack(">HHIH", 5, 1, 60, len(dnsname(val))) + dnsname(val))
            if owner in seen:
                break
            seen.add(owner)
            owner = val
            continue
        if kind == "A" and qtype == 1:
            for a in val:
                rrs.append(dnsname(owner) + struct.pack(">HHIH", 1, 1, 60, 4) + socket.inet_aton(a))
        if kind == "PTR" and qtype == 12:
            rrs.append(dnsname(owner) + struct.pack(">HHIH", 12, 1, 60, len(dnsname(val))) + dnsname(val))
        break
    flags = 0x8180 | rcode
    body = b"".join(rrs)
    if udp and 12 + len(question) + len(body) > 512:
        flags |= 0x0200         # truncated: ask by TCP
        rrs, body = [], b""
    return struct.pack(">HHHHHH", qid, flags, 1, len(rrs), 0, 0) + question + body


def dnstcp(c):
    n = recvall(c, 2)
    if n is None:
        return
    q = recvall(c, struct.unpack(">H", n)[0])
    a = dnsanswer(q, False) if q else None
    if a:
        c.sendall(struct.pack(">H", len(a)) + a)


def sntp(q):
    if len(q) < 48:
        return None
    now = time.time() + 2208988800
    t = struct.pack(">II", int(now), int((now % 1) * 2**32))
    return bytes([0x24, 1, 4, 0xEC]) + b"\0" * 12 + t + q[40:48] + t + t


TCP = {"test": test, "echo": echo, "chat": chat, "http": http, "dns": dnstcp}
# name: (the certificate and key, in TLSDIR, what's served over it, whether only TLS 1.3)
TLS = {
    "https": ("host", http, False),
    "httpsrsa": ("rsa", http, False),
    "httpsold": ("old", http, False),
    "httpsself": ("self", http, False),
    "https13": ("host", http, True),
    "tlschat": ("host", chat, False),
}
UDP = {"udp": lambda q: q, "sntp": sntp, "dns": lambda q: dnsanswer(q, True)}


def tlscontext(name):
    cert, _, only13 = TLS[name]
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(os.path.join(TLSDIR, cert + ".pem"), os.path.join(TLSDIR, cert + ".key"))
    if only13:
        ctx.minimum_version = ssl.TLSVersion.TLSv1_3
    return ctx


class Peer:
    """The services named, each on a port of its own: self.ports."""

    def __init__(self, names, ports=None, share=None):
        self.ports = {}
        self.socks = []
        self.share = share or os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "build", "share")
        for name in names:
            want = (ports or {}).get(name, 0)
            if name == "9p":
                os.makedirs(self.share, exist_ok=True)
            if name not in TCP and name not in UDP and name not in TLS and name != "9p":
                raise ValueError(f"netpeer: no service {name}")
            self.serve(name, want)

    def serve(self, name, port):
        # a service with both has the same number for each
        for _ in range(100):
            socks = []
            try:
                # five digits, so that a transcript's columns don't depend on it. Not the system's choice: Windows
                # gives ports in turn from 1024 up, so for a while a hundred in a row can be too short
                at = port or random.randrange(10000, 65536)
                if name in TCP or name in TLS or name == "9p":
                    s = socket.socket()
                    s.bind(("127.0.0.1", at))
                    s.listen(64)
                    at = s.getsockname()[1]
                    socks.append((s, "tcp"))
                if name in UDP:
                    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                    s.bind(("127.0.0.1", at))
                    at = s.getsockname()[1]
                    socks.append((s, "udp"))
                break
            except OSError:
                for s, _ in socks:
                    s.close()
                if port:
                    raise
        else:
            raise OSError(f"netpeer: no port for {name}")
        self.ports[name] = at
        for s, kind in socks:
            self.socks.append(s)
            if kind == "udp":
                threading.Thread(target=self.datagrams, args=(s, UDP[name]), daemon=True).start()
            else:
                threading.Thread(target=self.calls, args=(s, name), daemon=True).start()

    def calls(self, s, name):
        while True:
            try:
                c, _ = s.accept()
            except OSError:
                return
            threading.Thread(target=self.call, args=(c, name), daemon=True).start()

    def call(self, c, name):
        try:
            c.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            if name == "9p":
                u9srv.Server(self.share).serve(c)
            elif name in TLS:
                c = tlscontext(name).wrap_socket(c, server_side=True)
                TLS[name][1](c)
                c.settimeout(5)
                c.unwrap()              # a close_notify
            else:
                TCP[name](c)
        except (OSError, ValueError):
            pass
        finally:
            try:
                c.shutdown(socket.SHUT_WR)
            except OSError:
                pass
            c.close()

    def datagrams(self, s, fn):
        while True:
            try:
                data, who = s.recvfrom(65536)
            except ConnectionResetError:
                continue                # Windows: an earlier answer met a closed port
            except OSError:
                return
            try:
                answer = fn(data)
                if answer is not None:
                    s.sendto(answer, who)
            except (OSError, IndexError, struct.error):
                pass

    def close(self):
        for s in self.socks:
            try:
                s.close()
            except OSError:
                pass


def main():
    names = sorted(set(TCP) | set(UDP) | set(TLS) | {"9p"})
    ap = argparse.ArgumentParser(description="the host's end of Torch's network tests")
    for n in names:
        ap.add_argument(f"--{n}", type=int, metavar="PORT")
    ap.add_argument("--share", help="what 9p serves (default build/share)")
    a = vars(ap.parse_args())
    ports = {n: a[n] for n in names if a[n]}
    p = Peer(list(ports) or names, ports, a["share"])
    for n, port in sorted(p.ports.items()):
        print(f"{n:6} {port}", flush=True)
    try:
        while True:
            time.sleep(3600)
    except KeyboardInterrupt:
        p.close()


if __name__ == "__main__":
    main()
