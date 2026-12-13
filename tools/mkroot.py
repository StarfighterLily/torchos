#!/usr/bin/env python3
"""mkroot.py: a directory tree to root.tar, the boot image (#R).

    python tools/mkroot.py out.tar dir [dir ...]

Later directories overlay earlier ones. The archive is the same bytes for the
same input: entries sorted, times zero, owner "torch", so builds repeat and
tests don't change with the clock.

The standard directories (docs/files.md, "Standard directories") are always
there, so the namespace has somewhere to bind devices and servers even where
the source tree has nothing in them.
"""
import io
import os
import sys
import tarfile

STANDARD = ["adm", "bin", "dev", "env", "home", "lib", "mnt", "mnt/carry", "mnt/term", "n", "n/ash", "n/boot", "n/host", "n/keys", "n/lantern", "n/seg", "net", "proc", "srv", "sys", "tmp"]


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    entries = {}  # path in the archive -> host path, or None for a directory
    for d in STANDARD:
        entries[d] = None
    for top in sys.argv[2:]:
        for dirpath, dirnames, filenames in os.walk(top):
            rel = os.path.relpath(dirpath, top).replace("\\", "/")
            if rel != ".":
                entries.setdefault(rel, None)
            for name in filenames:
                entries[name if rel == "." else f"{rel}/{name}"] = os.path.join(dirpath, name)

    with tarfile.open(sys.argv[1], "w", format=tarfile.USTAR_FORMAT) as tar:
        for path in sorted(entries):
            host = entries[path]
            info = tarfile.TarInfo(path)
            info.uname = info.gname = "torch"
            info.mtime = 0
            if host is None:
                info.type = tarfile.DIRTYPE
                info.mode = 0o755
                tar.addfile(info)
                continue
            with open(host, "rb") as f:
                data = f.read()
            info.size = len(data)
            # programs are built into bin/; everything else is a plain file
            info.mode = 0o755 if path.startswith("bin/") else 0o644
            tar.addfile(info, io.BytesIO(data))


if __name__ == "__main__":
    main()
