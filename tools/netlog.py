#!/usr/bin/env python3
"""netlog.py: print what a Torch machine logs over the network (docs/bringup.md).

    python tools/netlog.py [--bind 0.0.0.0] [--port 6666]

Torch, with netlog=ADDRESS!6666 on its command line, sends each line of its
kernel's log to this host as a datagram.
"""
import argparse
import socket
import sys


def main():
    ap = argparse.ArgumentParser(description="print what a Torch machine logs over the network")
    ap.add_argument("--bind", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=6666)
    a = ap.parse_args()
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((a.bind, a.port))
    try:
        while True:
            data, (host, _) = s.recvfrom(65536)
            print(f"{host}: {data.decode('utf-8', 'replace')}", flush=True)
    except KeyboardInterrupt:
        sys.exit(0)


if __name__ == "__main__":
    main()
