#!/usr/bin/env python3
"""mkroot.py: a directory tree to root.tar, the boot image (#R).

    python tools/mkroot.py [--objcopy llvm-objcopy] out.tar dir|dest=path ...

Later directories overlay earlier ones. dest=path puts a file, or a directory's
tree, at dest in the archive instead (sys/include=lib/libbio/bio.h: the
headers kept beside their libraries' sources). With --objcopy, the programs in bin/,
and the libraries and objects in a machine's lib (x86_64/lib/libc.a, which ld
links), go in without their debug information (llvm-objcopy --strip-debug;
their symbols stay): the copies the build keeps have it, for llvm-symbolizer and
lldb, and the image is a third of the size, so that two root.tars fit in a
small disk's ESP as an upgrade needs (docs/storage.md, "Installing"). The archive is the same bytes for the
same input: entries sorted, times zero, owner "torch", so builds repeat and
tests don't change with the clock.

The standard directories (docs/files.md, "Standard directories") are always
there, so the namespace has somewhere to bind devices and servers even where
the source tree has nothing in them.
"""
import io
import os
import subprocess
import sys
import tarfile
import tempfile

STANDARD = ["adm", "bin", "dev", "env", "fd", "home", "lib", "mnt", "mnt/carry", "mnt/term", "n", "n/ash", "n/boot", "n/host", "n/keys", "n/lantern", "n/seg", "net", "proc", "srv", "sys", "tmp"]


def stripped(objcopy, host, data):
    """A program, object or library without its debug information."""
    fd, tmp = tempfile.mkstemp(suffix=os.path.splitext(host)[1] or ".elf")
    os.close(fd)
    try:
        subprocess.run([objcopy, "--strip-debug", host, tmp], check=True)
        with open(tmp, "rb") as f:
            return f.read()
    finally:
        os.remove(tmp)


def main():
    args = sys.argv[1:]
    objcopy = None
    if args[:1] == ["--objcopy"] and len(args) > 1:
        objcopy, args = args[1], args[2:]
    if len(args) < 2:
        sys.exit(__doc__)
    entries = {}  # path in the archive -> host path, or None for a directory
    for d in STANDARD:
        entries[d] = None
    for top in args[1:]:
        prefix = ""
        dest, eq, src = top.partition("=")
        if eq:
            parts = dest.split("/")
            for i in range(1, len(parts) + 1):
                entries.setdefault("/".join(parts[:i]), None)
            if os.path.isfile(src):
                entries[f"{dest}/{os.path.basename(src)}"] = src
                continue
            top, prefix = src, dest + "/"
        for dirpath, dirnames, filenames in os.walk(top):
            rel = os.path.relpath(dirpath, top).replace("\\", "/")
            if rel != ".":
                entries.setdefault(prefix + rel, None)
            for name in filenames:
                entries[prefix + (name if rel == "." else f"{rel}/{name}")] = os.path.join(dirpath, name)

    with tarfile.open(args[0], "w", format=tarfile.USTAR_FORMAT) as tar:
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
            elf = data[:4] == b"\x7fELF"
            machlib = path.split("/")[1:2] == ["lib"] and (elf or data[:8] == b"!<arch>\n")
            if objcopy and (path.startswith("bin/") and elf or machlib):
                data = stripped(objcopy, host, data)
            info.size = len(data)
            # programs are built into bin/; everything else is a plain file
            info.mode = 0o755 if path.startswith("bin/") else 0o644
            tar.addfile(info, io.BytesIO(data))


if __name__ == "__main__":
    main()
