#!/usr/bin/env python3
"""mkar.py: an archive made afresh from its objects, so one removed from the
list doesn't linger in it as `ar r` would leave it.

    python tools/mkar.py llvm-ar out.a a.o b.o ...
"""
import os
import subprocess
import sys


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    ar, out, objs = sys.argv[1], sys.argv[2], sys.argv[3:]
    if os.path.exists(out):
        os.remove(out)
    sys.exit(subprocess.call([ar, "rcs", out] + objs))


if __name__ == "__main__":
    main()
