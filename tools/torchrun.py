#!/usr/bin/env python3
"""torchrun.py: the transcript tests (docs/build.md, "Testing").

    python tools/torchrun.py                     every case in tests/cases, BIOS
    python tools/torchrun.py --fw all            BIOS and UEFI
    python tools/torchrun.py --only os_rc        one case, or every case with that prefix
    python tools/torchrun.py --update            record tests/expected/NAME.out (read the diff first)
    python tools/torchrun.py --vm vbox --fw all  in VirtualBox (vbox.py), against the same transcripts;
                                                 cases needing what only QEMU can do are skipped

A case is tests/cases/NAME: a header, a line of ---, then what to type.

    # comment
    qemu: -smp 2 -m 256M        more QEMU options (default: 1 CPU, 512M)
    cpus: 1 2 4 8               run it on each of these numbers of CPUs, to the same transcript
    cmdline: root=rom test=exit the kernel's command line (this is the default)
    fw: bios                    only this firmware (default: whichever is asked for)
    vm: qemu                    only this virtual machine: for a transcript that shows its hardware
    arch: x86_64                only this architecture: for a case about its machine (q35's AHCI, the PC's ports)
    expect@arm64: torch: gic    any header line with @ARCH after its name is for that architecture alone
    timeout: 60                 seconds for the whole case (default 60)
    exit: 35                    the status QEMU must end with (default 33; 35 is a panic)
    reboot: yes                 a reset restarts the machine instead of ending QEMU; the
                                transcript is then the last boot's
    expect: torch: cpus \\d+     a regular expression the raw log must match; may repeat
    clock: 60                   the kernel's "torch: time N" must be within 60 s of this host's clock
    disk: 1M [gpt|mbr] [readonly] [ahci|usb]  a disk of this size (K or M), made new for each run, QEMU's
                                drive disk0: the case's qemu: line puts it on a controller
                                (-device virtio-blk-pci,drive=disk0), or with ahci it is on the
                                AHCI controller's port 1 (sdC1), in VirtualBox too (not with
                                readonly, which QEMU's AHCI disks refuse), and with usb it's a USB one. Sector n (of 512 bytes) is
                                "sector n" and a newline, then dots, then a newline; then the
                                partition table, if one is named (mkpart.py), over that; a GPT
                                has 128 entries, or entries=N
    part: esp 34 99 EFI system  a partition in the table, in order: its type (mkpart.TYPES for a
                                GPT, a byte in hex for an MBR), first and last sector, and its
                                name (GPT), the rest of the line; "part: - 5" leaves 5 entries
                                empty (1 if no number is given)
    hearth: 1 -n main           a Hearth file system made by mkhearth (build/hearth) in partition 1
                                (or "disk": the whole disk), with these options; -r root.tar is the
                                build's. The UUID and time are fixed, so the bytes are the same each run.
                                After the run, hearthck checks it: the case must detach it, or leave
                                it to the kernel's shutdown when process 1 ends (a root); one left
                                with a journal to replay, which hearthck refuses, fails
    fat: 1                      partition 1 (or "disk", the whole disk) holds a FAT file system after the run, which
                                fatck.py checks; may repeat
    tar: 1 lib/ lib/motd        partition 1 (or "disk") begins with a tar archive after the run, compressed by
                                gzip or not, of just these names, in this order; Python's tarfile reads it,
                                and a file that root.tar has is the same there; may repeat
    mktar: 1 pax gz             partition 1 begins with an archive made by Python's tarfile (mktar()), with names
                                too long for ustar written as pax (or gnu) says, compressed if gz is said; may repeat
    hearthck: no                not checked after the run: a case that leaves it damaged on purpose
    net: virtio                 a network card, on QEMU's user networking: virtio (virtio-net), e1000
                                (VirtualBox's too, on its NAT) or rtl8139. Without it there's none that Torch drives
    usb: kbd tablet             a USB controller (xHCI), with these plugged in: kbd (the machine then has no PS/2 keyboard),
                                tablet, mouse, hub, net (an adapter; QEMU's only), disk (the disk: line has usb), or
                                nothing: each has its name as its id
    usbhc: ehci                 that controller's an EHCI, or an ohci, or both: an EHCI with an OHCI as its companion
    twin: virtio                a second machine, b, beside the first, a, each with this card and the two joined by a wire
                                of their own (QEMU's dgram netdev: UDP between the two QEMUs); no DHCP on it, so the
                                case gives addresses (ipconfig -s). \\to b in the script types what follows at b, \\to a
                                at a again; each waits for its own machine's prompts. Both must end with the case's
                                status; the transcript is a's, a line "--- b", then b's; an expect: is matched against
                                both logs, a's first, so a backreference can check that they agree
    serial: 2                   a second serial line (COM2; AArch64's virt has a second PL011), which the kernel's console
                                isn't on. \\to 2 in the script types what follows there, \\to 1 at the first again; each
                                is waited at for its own prompts. The transcript is the first's, a line "--- line 2",
                                then the second's
    audio: hda                  a sound card: QEMU's intel-hda with an hda-duplex codec, VirtualBox's HDA; ac97,
                                QEMU's and VirtualBox's AC97 (a PC's); virtio, QEMU's virtio-sound-pci. QEMU's
                                plays to nothing, or with sound: to a file (QEMU's wav backend: 44,100 Hz, 16-bit stereo)
    sound: lib/sound/bell.wav 2 what QEMU recorded, with the frames that are silent in both channels taken out, must be
                                this file of root.tar's played twice (and the next sound: line's after), the same
                                way: an underrun's silence doesn't count, a sample wrong does. QEMU's codec drops
                                its 8 KB buffer when its timer and the backend's disagree (its trace hda_audio_overrun,
                                which the case turns on): for each it reports, a gap of up to 2,048 frames is allowed.
                                VirtualBox records nothing, so there it isn't checked
    peer: http dns              the host's end of these services (netpeer.py), each on a port of its own:
                                {http} in the command line or a typed line is its number, and
                                in the transcript the number is {http} again
    share: build/hearth/ccshare  with peer: 9p, what this directory holds is in the share it serves (the case's
                                /n/host, by devhost=), beside its hello; may repeat, and may name one file
                                (src.tar) (share@x86_64: and share@arm64: for one each)
    kernel: build/x86_64/ccshare/cc/host/torch   the torch.img boots this kernel instead of the build's
                                (kernel@x86_64: and kernel@arm64: for one each)
    boot: disk                  (default img: a torch.img) boot a disk made as disk.img is (mkdisk.py: GPT, ESP, Hearth from
                                root.tar, UUID mkdisk.UUID) with the case's cmdline, instead of a
                                torch.img; its Hearth is checked after the run as hearth:'s is, and
                                its ESP as fat:'s is; or (arm64 only) linux: the kernel as a Linux
                                Image by QEMU's -kernel, with root.tar as its ramdisk and no firmware
    ---
    echo hello                  typed on the serial line after the next "% " prompt
    echo abd\\x08c               \\xHH anywhere in a typed line is that byte (here a backspace)
    \\w500;                      wait 500 ms
    ^C  ^D                      control keys, typed without waiting for a prompt
    \\ecat                       typed without waiting for a prompt (at a program, not the shell)
    \\k e c h o spc shift-a ret  keys pressed on the PS/2 keyboard after the next prompt, by QEMU's
                                names for them (qcodes); - joins keys held together
    \\K q                        the same without waiting for a prompt
    \\hold a 900                 a key held down for 900 ms
    \\m 30 20 left               the mouse moved by 30, 20 with these buttons down (left middle right)
    \\M 300 200 left             the tablet (the case's qemu: line has -device virtio-tablet-pci) at 300, 200 of a
                                screen \\S says the size of, with these buttons down (wheel-up and wheel-down too, for a moment)
    \\S 1024 768                 what \\M counts on (default 1024 768)
    \\p                          wait for the next prompt, and leave it for the next line typed
    \\shot NAME                  what the screen shows must become tests/expected/CASE.NAME.png, within 15 s
    \\plug usb-kbd,id=k2          a device plugged in (QEMU's device_add: driver, then properties)
    \\unplug kbd                 the one with that id unplugged; in VirtualBox only disk
    \\u waiting for ^C           wait until a program has printed this (after what was waited for before)
    \\to b                       what follows is typed at the twin: machine (\\to a: the first again)
    \\to 2                       what follows is typed at the serial: 2 line (\\to 1: the first again)
    --- boot disk               the rest is typed at a second machine, started when the first has ended, from the case's
                                disk alone (as inst leaves one); the transcript is both boots'. The disk's
                                GPT partitions called hearth and esp are checked after each, by hearthck and fatck
    unreadable: 1M              (a header) every read of the last 1M of the disk a machine boots from (boot: disk, or
                                after --- boot disk) fails, by QEMU's blkdebug, as a BIOS that can't reach a disk's end
                                fails (Limine's boot sector's error 5); writes there work. QEMU only:
                                VirtualBox runs the case without it
    losecx: yes                 every machine of the case has a BIOS whose INT 13h AH=48h loses CX, by an option ROM, as a
                                laptop's does (Limine's boot sector as released reads 65,536 sectors over itself there).
                                QEMU's BIOS only: UEFI, AArch64 and VirtualBox run the case without it

The transcript is what the serial line carried from the kernel's banner on,
without the lines beginning "torch: " (boot diagnostics, which differ between
machines and firmware; one printed in the middle of a line is cut out of it).
It must equal tests/expected/NAME.out, and QEMU must
end through isa-debug-exit with the case's status.

Each run leaves build/ARCH/test/NAME-FW.log (the raw serial log) and .out
(the transcript).

With --arch arm64 the cases run on QEMU's virt machine (qemu.py), by UEFI
alone, against the same transcripts: the banner says "Torch arm64" where
x86-64's says "Torch x86_64", and where AArch64 differs otherwise (it has no
divide trap) tests/expected/arm64/NAME.out is its own. A case needing what
only a PC has (its PS/2 keyboard and mouse, q35's AHCI, a CPU or machine of
QEMU's -cpu or -M) is skipped, saying so. A case's AHCI disk is on port 1 of a
controller of its own, and its virtio disk is found before the boot image
(qemu.py), so both are named as on q35.
"""
import argparse
import concurrent.futures
import copy
import difflib
import gzip
import io
import os
import re
import shlex
import shutil
import socket
import struct
import subprocess
import sys
import tarfile
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fatck
import gfxcheck
import mkdisk
import mkimage
import mkpart
import netpeer
import qemu
import vbox

ROOT = qemu.ROOT
PROMPT = "% "
BANNER = "Torch "
NOSTART = "QEMU didn't start"
SKIP = "skip"
SMP = 1                         # --smp
ARCH = "x86_64"                 # --arch
TYPEMAX = 240                   # a line typed: the console drops what's typed ahead of its reader past 256 keys
VBOX = None             # vbox.Vbox, with --vm vbox
USB = {"kbd": "usb-kbd", "tablet": "usb-tablet", "mouse": "usb-mouse", "hub": "usb-hub,port=4", "disk": "usb-storage,drive=disk0",
       "net": "usb-net,netdev=usbnet"}
# usbhc:, and QEMU's devices for it; what the usb: devices are plugged into is called xhci whatever it is
HCS = {"xhci": ["qemu-xhci,id=xhci"], "ehci": ["usb-ehci,id=xhci"], "ohci": ["pci-ohci,id=xhci,num-ports=4"],
       "both": ["ich9-usb-ehci1,id=xhci", "pci-ohci,masterbus=xhci.0,firstport=0,num-ports=6"]}
CARDS = {"virtio": "virtio-net-pci", "e1000": "e1000", "rtl8139": "rtl8139"}     # net:, and QEMU's name for it
AUDIO = {"hda": ["intel-hda", "hda-duplex,audiodev=snd0"], "virtio": ["virtio-sound-pci,audiodev=snd0"],
         "ac97": ["AC97,audiodev=snd0"]}     # audio:, and QEMU's devices for it


class Case:
    def __init__(self, path):
        self.name = os.path.basename(path)
        self.tag = self.name        # of this run of it: NAME-Ncpu on N CPUs
        self.cpus = []
        self.qemu = []
        self.cmdline = "root=rom test=exit"
        self.fw = None
        self.vm = None
        self.arch = None
        self.timeout = 60.0
        self.exit = qemu.EXIT_OK
        self.reboot = False
        self.expect = []
        self.clock = None
        self.disk = None
        self.diskro = False
        self.diskahci = False
        self.diskusb = False
        self.usb = None
        self.usbhc = "xhci"
        self.table = None
        self.parts = []
        self.nent = mkpart.NENT
        self.hearth = None
        self.hearthck = True
        self.fat = []
        self.tar = []
        self.mktar = []
        self.boot = "img"
        self.unreadable = 0
        self.losecx = False
        self.net = None
        self.audio = None
        self.sound = []         # (name in root.tar, times played)
        self.twin = None        # the second machine's card (twin:)
        self.lines = 1          # serial lines (serial:)
        self.peer = []
        self.share = []         # directories whose contents go in the 9P peer's share
        self.kernel = None      # the kernel the image boots, from the tree's top (kernel:); None is the build's
        self.script = []
        self.then = []          # the script after --- boot disk, the line itself first
        with open(path, encoding="utf-8") as f:
            lines = f.read().split("\n")
        body = False
        for line in lines:
            if body:
                if line != "":
                    if not line.startswith("\\") and len(line.encode()) > TYPEMAX:
                        sys.exit(f"{path}: a line of {len(line.encode())} bytes: Torch queues 256 keys till they're read, so no more than {TYPEMAX}: {line[:60]}...")
                    if line.strip() == "--- boot disk":
                        self.then = [line]
                    elif self.then:
                        self.then.append(line)
                    else:
                        self.script.append(line)
            elif line.strip() == "---":
                body = True
            elif line.strip() == "" or line.startswith("#"):
                continue
            else:
                key, sep, value = line.partition(":")
                key, value = key.strip(), value.strip()
                if not sep:
                    sys.exit(f"{path}: not a header line: {line}")
                key, at, arch = key.partition("@")
                if at and arch != ARCH:
                    continue            # another architecture's
                if key == "qemu":
                    self.qemu += shlex.split(value)
                elif key == "cpus":
                    self.cpus = [int(n) for n in value.split()]
                elif key == "cmdline":
                    self.cmdline = value
                elif key == "fw":
                    self.fw = value
                elif key == "vm":
                    self.vm = value
                elif key == "arch":
                    self.arch = value
                elif key == "timeout":
                    self.timeout = float(value)
                elif key == "exit":
                    self.exit = int(value)
                elif key == "reboot":
                    self.reboot = value == "yes"
                elif key == "expect":
                    self.expect.append(value)
                elif key == "disk":
                    size, *how = value.split()
                    n = int(size.rstrip("KMkm"))
                    self.disk = n * (1024 * 1024 if size[-1] in "Mm" else 1024 if size[-1] in "Kk" else 1)
                    self.diskro = "readonly" in how
                    self.diskahci = "ahci" in how
                    self.diskusb = "usb" in how
                    if self.diskro and self.diskahci:
                        sys.exit(f"{path}: disk: readonly and ahci: QEMU's AHCI disks can't be read-only")
                    self.table = "gpt" if "gpt" in how else "mbr" if "mbr" in how else None
                    self.nent = mkpart.NENT
                    for h in how:
                        if h.startswith("entries="):
                            self.nent = int(h[len("entries="):])
                elif key == "losecx":
                    self.losecx = True
                elif key == "unreadable":
                    n = int(value.rstrip("KMkm"))
                    self.unreadable = n * (1024 * 1024 if value[-1] in "Mm" else 1024 if value[-1] in "Kk" else 1) // 512
                elif key == "part":
                    if value.split()[0] == "-":
                        self.parts += [(None, 0, 0, "")] * int(value[1:] or "1")
                        continue
                    kind, first, last, *name = value.split(" ", 3)
                    self.parts.append((kind, int(first), int(last), name[0] if name else ""))
                elif key == "hearth":
                    self.hearth = shlex.split(value)
                elif key == "fat":
                    self.fat.append(value)
                elif key == "tar":
                    self.tar.append(value.split())
                elif key == "mktar":
                    self.mktar.append(value.split())
                elif key == "hearthck":
                    self.hearthck = value != "no"
                elif key == "boot":
                    if value not in ("img", "disk", "linux"):
                        sys.exit(f"{path}: boot: img, disk or linux")
                    self.boot = value
                elif key == "clock":
                    self.clock = float(value)
                elif key == "usb":
                    self.usb = value.split()
                    for u in self.usb:
                        if u not in USB:
                            sys.exit(f"{path}: usb: {' '.join(USB)}")
                elif key == "usbhc":
                    if value not in HCS:
                        sys.exit(f"{path}: usbhc: {' or '.join(HCS)}")
                    self.usbhc = value
                elif key == "net":
                    if value not in CARDS:
                        sys.exit(f"{path}: net: {' or '.join(CARDS)}")
                    self.net = value
                elif key == "audio":
                    if value not in AUDIO:
                        sys.exit(f"{path}: audio: {' or '.join(AUDIO)}")
                    self.audio = value
                elif key == "sound":
                    w = value.split()
                    if len(w) not in (1, 2) or (len(w) == 2 and not w[1].isdigit()):
                        sys.exit(f"{path}: sound: file [times]")
                    self.sound.append((w[0], int(w[1]) if len(w) == 2 else 1))
                elif key == "twin":
                    if value not in CARDS:
                        sys.exit(f"{path}: twin: {' or '.join(CARDS)}")
                    self.twin = value
                elif key == "serial":
                    if value != "2":
                        sys.exit(f"{path}: serial: 2, or leave it out")
                    self.lines = 2
                elif key == "peer":
                    self.peer = value.split()
                elif key == "share":
                    self.share.append(value)
                elif key == "kernel":
                    self.kernel = value
                else:
                    sys.exit(f"{path}: unknown header {key}")
        if self.kernel and self.boot != "img":
            sys.exit(f"{path}: kernel: is for a torch.img, not boot: {self.boot}")
        if self.share and "9p" not in self.peer:
            sys.exit(f"{path}: share: with no peer: 9p to serve it")
        if self.sound and not self.audio:
            sys.exit(f"{path}: sound: with no audio: to play it")
        if self.then and not self.disk:
            sys.exit(f"{path}: --- boot disk with no disk: line to boot")
        if self.twin and (self.disk or self.net or self.usb is not None or self.then or self.reboot):
            sys.exit(f"{path}: twin: with disk:, net:, usb:, reboot: or --- boot disk isn't done")
        if any(re.fullmatch(r"\\to [ab]", line) for line in self.script) and not self.twin:
            sys.exit(f"{path}: \\to with no twin: machine")
        if self.lines > 1 and (self.twin or self.then):
            sys.exit(f"{path}: serial: with twin: or --- boot disk isn't done")
        if any(re.fullmatch(r"\\to [12]", line) for line in self.script) and self.lines < 2:
            sys.exit(f"{path}: \\to 2 with no serial: 2")


def transcript(raw, last=False):
    """The part of a serial log that's compared: from the banner on, without diagnostics."""
    text = raw.replace("\r", "")
    # firmware may leave escape codes on the banner's line, before it
    at = text.rfind(BANNER) if last else text.find(BANNER)
    if at < 0:
        return ""
    # A diagnostic is one print, a whole line, but the kernel doesn't wait for a program's line to end before it:
    # one printed in the middle of another line (a late clock check in VirtualBox) is cut out, the halves joined.
    text = re.sub(r"(?<=[^\n])(?:torch: [^\n]*\n)+", "", text[at:])
    # QEMU ends a moment after it's told to, and on a busy host the kernel's next line has begun by then
    head, nl, tail = text.rpartition("\n")
    if nl and tail and vbox.END.startswith(tail):
        text = head + nl
    return "\n".join(shown(line) for line in text.split("\n") if not line.startswith("torch: "))


def shown(line):
    """A line as a terminal would show it: the console edits what's typed with backspaces.

    Lines without one are left exactly as they are, tabs included."""
    if "\b" not in line:
        return line
    cells = []
    at = 0
    for ch in line:
        if ch == "\b":
            at = max(at - 1, 0)
            continue
        for c in " " * (8 - at % 8) if ch == "\t" else ch:
            cells[at:at + 1] = [c]
            at += 1
    return "".join(cells).rstrip(" ")      # what was erased is blanks


def named(text, ports):
    """{http} as the port the service http has."""
    for name, port in ports.items():
        text = text.replace("{" + name + "}", str(port))
    return text


def unnamed(text, ports):
    """The other way: ports as their services' names, in what's compared."""
    for name, port in ports.items():
        text = re.sub(rf"(?<!\d){port}(?!\d)", "{" + name + "}", text)
    return text


def typed(line):
    """A script line as the bytes to send: \\xHH is one byte."""
    data = re.sub(rb"\\x([0-9a-fA-F]{2})", lambda m: bytes([int(m.group(1), 16)]), line.encode())
    return data + b"\n"


def unrunnable(case, vm):
    """Why case can't run in vm, or None. QEMU runs everything; VirtualBox lacks a few of its tools."""
    if case.vm not in (None, vm):
        return f"{case.vm}'s hardware (vm: {case.vm})"
    if case.arch not in (None, ARCH):
        return f"{case.arch}'s machine (arch: {case.arch})"
    if ARCH != "x86_64":
        return unrunnable_arm(case)
    if vm == "qemu":
        return None
    if case.audio == "virtio":
        return "virtio-sound (VirtualBox has none)"
    if case.twin:
        return "two machines joined by a wire of their own"
    if case.reboot:
        return "a warm reset that keeps memory (VirtualBox clears it)"
    if case.usbhc != "xhci":
        return f"a USB controller that's {case.usbhc}"
    if case.usb and "net" in case.usb:
        return "a USB network adapter (VirtualBox has none)"
    if any(line.startswith("\\plug ") or (line.startswith("\\unplug ") and line != "\\unplug disk") for line in case.script + case.then):
        return "USB devices plugged in and out"
    if case.disk and not case.diskahci and not case.diskusb:
        return "a disk (QEMU's drive, on a controller VirtualBox hasn't got)"
    if case.net in ("virtio", "rtl8139"):
        return CARDS[case.net]
    if any(line.startswith(("\\m ", "\\M ")) for line in case.script + case.then):
        return "the mouse (VBoxManage can't move it)"
    if case.cpus and case.cpus[0] > 1 and case.cpus[0] + 1 > (os.cpu_count() or 1):
        return f"{case.cpus[0]} CPUs and one to spare, more than the host has"
    opts = list(case.qemu)
    while opts:
        o = opts.pop(0)
        if o in ("-smp", "-m") and opts:
            opts.pop(0)
        else:
            return f"QEMU's {o}"
    return None


def unrunnable_arm(case):
    """Why case can't run on QEMU's virt machine, or None: what it lacks of a PC's."""
    lines = case.script + case.then
    if case.fw == "bios":
        return "a BIOS (fw: bios)"
    if case.audio == "ac97":
        return "a PC's AC'97 (its registers are I/O ports)"
    if any(line.startswith(("\\k ", "\\K ", "\\hold ")) for line in lines) and "kbd" not in (case.usb or []):
        return "a PC's PS/2 keyboard"
    if any(line.startswith("\\m ") for line in lines):
        return "a PC's PS/2 mouse"
    for o in ("-cpu", "-M", "-vga"):
        if o in case.qemu:
            return f"QEMU's {o} {case.qemu[case.qemu.index(o) + 1]}"
    return None


def vmsize(case):
    """The case's CPUs and memory (MB), from its qemu: line."""
    cpus, mem = case.cpus[0] if case.cpus else SMP, 512
    opts = list(case.qemu)
    for o, v in zip(opts, opts[1:]):
        if o == "-smp":
            cpus = int(v)
        elif o == "-m":
            n = int(v.rstrip("MGmg"))
            mem = n * 1024 if v[-1] in "Gg" else n
    return cpus, mem


def shot(q, case, name, update, work, tag):
    """The screen must come to show what tests/expected/CASE.NAME.png does (or, with update, is what that becomes)."""
    want = os.path.join(ROOT, "tests", "expected", f"{case.name}.{name}.png")
    png = os.path.join(work, f"{tag}.{name}.png")
    last, problem = None, "no screenshot"
    end = time.time() + 15
    while time.time() < end:
        if not q.screenshot(png):
            time.sleep(0.3)
            continue
        with open(png, "rb") as f:
            got = f.read()
        if update:
            if got == last:         # it has stopped changing
                shutil.copyfile(png, want)
                return None
            last = got
            time.sleep(0.7)
            continue
        if not os.path.exists(want):
            return f"no {os.path.relpath(want, ROOT)}: look at {os.path.relpath(png, ROOT)}, then --update"
        with open(want, "rb") as f:
            problem = gfxcheck.samepic(got, f.read())
        if problem is None:
            discard(png)
            return None
        time.sleep(0.3)
    return f"the screen isn't {case.name}.{name}.png: {problem} ({os.path.relpath(png, ROOT)})"


def type_script(q, case, deadline, ports, update, work, tag, twin=None):
    """Type the case's lines, each after the prompt that follows the one before, at the machine \\to last chose:
    a is q, b is twin; or at the line: 1 is q's first, 2 its second. Each one's place in what it has printed is its own."""
    machines = {"a": q, "b": twin, "1": q, "2": getattr(q, "line2", None)}
    places = dict.fromkeys(machines, 0)
    at = "a" if twin else "1"
    size = (1024, 768)
    if case.lines > 1 and q.wait_for(BANNER, 0, deadline) >= 0:
        time.sleep(0.2)
        q.line2.begin()         # AArch64's EDK2 has its debugging output there
    for line in case.script:
        problem = None
        line = named(line, ports)
        m = re.fullmatch(r"\\to ([ab12])", line)
        if m:
            at = m.group(1)
            if at == "2" and case.reboot and places["2"] == 0:
                q.line2.begin()     # the boot before, and the firmware's since
            continue
        q, seen = machines[at], places[at]
        m = re.fullmatch(r"\\w(\d+);", line)
        if m:
            time.sleep(int(m.group(1)) / 1000)
        elif line in ("^C", "^D"):
            q.send(b"\x03" if line == "^C" else b"\x04")
        elif line.startswith("\\e"):
            q.send(typed(line[2:]))
        elif line.startswith("\\K "):
            problem = q.press(line[3:])
        elif line.startswith("\\hold "):
            problem = q.hold(line.split()[1], int(line.split()[2]))
        elif line.startswith("\\m "):
            problem = q.mouse(line[3:].split())
        elif line.startswith("\\plug "):
            problem = q.plug(line[6:].strip())
        elif line.startswith("\\unplug "):
            problem = q.unplug(line[8:].strip())
        elif line == "\\p":
            if q.wait_for(PROMPT, seen, deadline) < 0:
                problem = "no prompt"
        elif line.startswith("\\M "):
            problem = q.tablet(line[3:].split(), size)
        elif line.startswith("\\S "):
            size = tuple(int(n) for n in line[3:].split())
        elif line.startswith("\\shot "):
            problem = shot(q, case, line[6:].strip(), update, work, tag)
        elif line.startswith("\\u "):
            # until a program says something: for typing at it once it's ready
            seen = q.wait_for(line[3:], seen, deadline)
            if seen < 0:
                problem = f"never saw: {line[3:]}"
        else:
            seen = q.wait_for(PROMPT, seen, deadline)
            if seen < 0:
                problem = f"no prompt before: {line}"
            elif line.startswith("\\k "):
                problem = q.press(line[3:])
            else:
                q.send(typed(line))
        places[at] = seen
        if problem:
            return problem + (f" (at {at})" if twin or case.lines > 1 else "")
    return None


def discard(path):
    """Remove a file a virtual machine just let go of: on Windows a killed process's handles close a moment later."""
    for _ in range(50):
        try:
            os.remove(path)
            return
        except FileNotFoundError:
            return
        except PermissionError:
            time.sleep(0.1)
    os.remove(path)


def testdisk(path, size, table=None, parts=(), nent=mkpart.NENT):
    """A disk of size bytes whose sector n is "sector n", a newline, dots, and a newline; then the table."""
    disk = bytearray()
    for n in range(size // 512):
        head = f"sector {n}\n".encode()
        disk += head + b"." * (511 - len(head)) + b"\n"
    if table == "gpt":
        mkpart.gpt(disk, parts, nent)
    elif table == "mbr":
        mkpart.mbr(disk, [(int(k, 16) if k is not None else None, f, l, n) for k, f, l, n in parts])
    with open(path, "wb") as f:
        f.write(disk)


def fsplace(case, where):
    """Where a file system is on the case's disk ("disk", or a partition's number): the byte it starts at, and its size."""
    if where == "disk":
        return 0, case.disk
    _, first, last, _ = case.parts[int(where) - 1]
    return first * 512, (last - first + 1) * 512


def hearthtool(name):
    return os.path.join(ROOT, "build", "hearth", name + (".exe" if os.name == "nt" else ""))


def mkfs(path, case, build):
    """mkhearth over the partition (or the whole disk) the case's hearth: line names."""
    start, size = fsplace(case, case.hearth[0])
    opts = case.hearth[1:]
    opts = [os.path.join(build, "root.tar") if o == "root.tar" else o for o in opts]
    fs = path + ".hearth"
    if os.path.exists(fs):
        discard(fs)
    r = subprocess.run([hearthtool("mkhearth"), "-s", str(size), "-t", "0", "-u", "746f7263-6874-6573-7400-000000000001"] + opts + [fs],
                       capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"{case.name}: mkhearth: {r.stderr.strip()}")
    with open(fs, "rb") as f:
        data = f.read()
    discard(fs)
    with open(path, "r+b") as f:
        f.seek(start)
        f.write(data)


def fsck(path, start, size):
    """hearthck of the file system at start in the disk image path, after the run: None, or what it said."""
    fs = path + ".hearth"
    with open(path, "rb") as f:
        f.seek(start)
        data = f.read(size)
    with open(fs, "wb") as f:
        f.write(data)
    r = subprocess.run([hearthtool("hearthck"), fs], capture_output=True, text=True)
    discard(fs)
    if r.returncode != 0:
        return "hearthck: " + (r.stdout + r.stderr).strip().replace("\n", "\n    ")
    return None


def fatfsck(path, start, size):
    """fatck of the FAT file system at start in the disk image path, after the run: None, or what it said."""
    with open(path, "rb") as f:
        f.seek(start)
        problems = fatck.Fat(f.read(size)).problems
    return "fatck: " + "\n    ".join(problems) if problems else None


def gptparts(path):
    """The partitions of the GPT in the disk image path, {name: (start, size)} in bytes, by its primary table."""
    out = {}
    with open(path, "rb") as f:
        f.seek(512)
        hdr = f.read(512)
        if hdr[0:8] != b"EFI PART":
            return out
        entlba, nent, esize = struct.unpack_from("<QII", hdr, 72)
        f.seek(entlba * 512)
        array = f.read(nent * esize)
    for i in range(nent):
        e = array[i * esize:(i + 1) * esize]
        if not any(e[0:16]):
            continue
        first, last = struct.unpack_from("<QQ", e, 32)
        name = e[56:128].decode("utf-16-le", errors="replace").split("\0")[0]
        if e[0:16] == mkpart.TYPES["esp"].bytes_le and "esp" not in out:
            name = "esp"            # by its type, as Torch finds it, whatever it's called
        out[name] = (first * 512, (last - first + 1) * 512)
    return out


def gptck(path):
    """hearthck of the partition called hearth in the GPT of the disk image path, and fatck of the ESP: None, or what's
    wrong."""
    bad = gptwhole(path)
    if bad:
        return bad
    parts = gptparts(path)
    for name in ("hearth", "esp"):
        if name not in parts:
            return f"the disk's GPT has no {name} partition"
    return fsck(path, *parts["hearth"]) or fatfsck(path, *parts["esp"])


def gptwhole(path):
    """Both of the GPT's copies whole (each header's CRC and its entries'), the backup where the primary says and with
    the same entries: None, or what isn't (the UEFI specification, 2.10, 5.3.2)."""
    with open(path, "rb") as f:
        data = f.read()
    nsect = len(data) // 512
    arrays = []
    for what, lba in (("primary", 1), ("backup", nsect - 1)):
        h = bytearray(data[lba * 512:(lba + 1) * 512])
        if h[0:8] != b"EFI PART":
            return f"the {what} GPT header isn't there"
        size, crc = struct.unpack_from("<II", h, 12)
        struct.pack_into("<I", h, 16, 0)
        if zlib.crc32(h[0:size]) != crc:
            return f"the {what} GPT header's CRC is wrong"
        my, alt = struct.unpack_from("<QQ", h, 24)
        entlba, nent, esize, ecrc = struct.unpack_from("<QIII", h, 72)
        if my != lba or alt != (nsect - 1 if lba == 1 else 1):
            return f"the {what} GPT header is at {lba} and says {my}, its other at {alt}"
        array = data[entlba * 512:entlba * 512 + nent * esize]
        if zlib.crc32(array) != ecrc:
            return f"the {what} GPT's entries' CRC is wrong"
        arrays.append(array)
    if arrays[0] != arrays[1]:
        return "the GPT's two copies of its entries differ"
    return None


def boot_disk(case, disk, arch, fw, vm, work, tag, ports, update):
    """The script after --- boot disk, typed at a machine booted from the case's disk alone: (problem, status, raw
    log, the machine)."""
    c = copy.copy(case)
    c.script = case.then[1:]
    c.disk, c.usb, c.net, c.boot, c.qemu = 0, None, None, "disk", []
    tag += "-disk"
    q, timeout = boot(c, disk, arch, fw, vm, work, tag, [], None)
    if q is None:
        return "the machine booted from the disk didn't start", None, "", None
    deadline = time.time() + timeout
    try:
        problem = type_script(q, c, deadline, ports, update, work, tag)
        status = q.wait(max(deadline - time.time(), 0.1))
        if status is None:
            q.screenshot(os.path.join(work, tag + ".png"))
    finally:
        q.kill()
    return problem, status, q.text(), q


def mktar(path, case, where, kind, *how):
    """An archive made by Python's tarfile at the start of the place where: names, sizes and times as another system's
    tar writes them, and what Torch's must refuse."""
    out = io.BytesIO()
    fmt = {"pax": tarfile.PAX_FORMAT, "gnu": tarfile.GNU_FORMAT}[kind]
    with tarfile.open(fileobj=out, mode="w", format=fmt) as tar:
        def add(name, data=b"", type=tarfile.REGTYPE, mode=0o644, link="", mtime=86400):
            t = tarfile.TarInfo(name)
            t.size, t.type, t.mode, t.linkname, t.mtime = len(data), type, mode, link, mtime
            tar.addfile(t, io.BytesIO(data))
        long = "x" * 40
        add("d", type=tarfile.DIRTYPE, mode=0o500, mtime=2 * 86400)
        add("d/plain", b"plain\n")
        add("d/run", b"#!/bin/rc\necho ran\n", mode=0o755)
        add("d/big", b"0123456789abcdef" * 3000)
        add("d/empty")
        add(f"d/{long}/{long}/{long}/split", b"split\n")
        add(f"d/{long * 4}", b"long\n")
        add("d/" + "/".join([long] * 7) + "/deep", b"deep\n", mtime=86400.5 if kind == "pax" else 86400)
        add("d/é日本", b"utf-8\n")
        add("d/symlink", type=tarfile.SYMTYPE, link="plain")
        add("d/hardlink", type=tarfile.LNKTYPE, link="d/plain")
        add("../outside", b"no\n")
        add("d/../../outside", b"no\n")
        add("/d/absolute", b"absolute\n")
        add("d/..not", b"not dots\n")
    data = out.getvalue()
    if "gz" in how:
        data = gzip.compress(data, mtime=0)
    start, size = fsplace(case, where)
    with open(path, "r+b") as f:
        f.seek(start)
        f.write(data)


def frames(data):
    """16-bit stereo samples as (left, right) pairs, those silent in both left out."""
    n = len(data) // 4
    return [f for f in struct.iter_unpack("<hh", data[:4*n]) if f != (0, 0)]


def wavdata(path):
    """The samples of a WAV file of 16-bit stereo; what follows its header if QEMU never finished it."""
    with open(path, "rb") as f:
        b = f.read()
    if b[:4] != b"RIFF" or b[8:12] != b"WAVE":
        raise ValueError(f"{path}: not a WAV file")
    i = 12
    while i + 8 <= len(b):
        n = struct.unpack("<I", b[i+4:i+8])[0]
        if b[i:i+4] == b"fmt ":
            tag, chans, rate, _, _, bits = struct.unpack("<HHIIHH", b[i+8:i+24])
            if (tag, chans, bits) != (1, 2, 16):
                raise ValueError(f"{path}: not 16-bit stereo PCM")
        if b[i:i+4] == b"data":
            return b[i+8:i+8+n] if 0 < n <= len(b) - i - 8 else b[i+8:]
        i += 8 + n + (n & 1)
    raise ValueError(f"{path}: no data")


QEMUDROP = 2048         # frames: hda-codec's buffer, 8 KB, all dropped at an overrun
MATCH = 32              # frames that must agree after a gap for it to be one


def soundck(recording, sounds, build, errlog):
    """None if what QEMU recorded is the sound: lines' files played, silence aside, or what's wrong.
    QEMU may have dropped its buffer, saying so in errlog: a gap for each time it did is allowed."""
    try:
        got = frames(wavdata(recording))
        want = []
        for name, times in sounds:
            want += frames(wavdata(os.path.join(build, "root", name))) * times
        with open(errlog, errors="replace") as f:
            drops = sum(1 for line in f if "hda_audio_overrun" in line)
    except (OSError, ValueError, struct.error) as e:
        return f"sound: {e}"
    i = j = gaps = 0
    while i < len(got) and j < len(want):
        if got[i] == want[j]:
            i += 1
            j += 1
            continue
        k = next((k for k in range(1, QEMUDROP + 1) if want[j+k:j+k+MATCH] == got[i:i+MATCH]), None)
        if k is None or gaps == drops:
            return (f"sound: frame {i} of what was heard is {got[i]}, not {want[j]}, and QEMU dropped its buffer "
                    f"{drops} times, {gaps} of them seen already (the recording is {recording})")
        gaps += 1
        j += k
    if i < len(got) or (j < len(want) and (len(want) - j > QEMUDROP or gaps == drops)):
        return f"sound: {len(got)} frames heard, not {len(want)} (the recording is {recording})"
    discard(recording)
    return None


def tarck(path, start, size, names, build):
    """The archive at start in the disk image path, after the run: None, or what's wrong with it."""
    with open(path, "rb") as f:
        f.seek(start)
        data = f.read(size)
    try:
        if data[:2] == b"\x1f\x8b":
            d = zlib.decompressobj(31)
            data = d.decompress(data)
            if not d.eof:
                return "tar: the compressed archive has no end"
        with tarfile.open(fileobj=io.BytesIO(data)) as tar, tarfile.open(os.path.join(build, "root.tar")) as root:
            theirs = {t.name: t for t in root.getmembers()}
            got = []
            for t in tar.getmembers():
                got.append(t.name + ("/" if t.isdir() else ""))
                if t.isfile() and t.name in theirs:
                    if tar.extractfile(t).read() != root.extractfile(theirs[t.name]).read():
                        return f"tar: {t.name} isn't as it was"
            if got != names:
                return f"tar: has {' '.join(got)}"
    except (tarfile.TarError, zlib.error, EOFError) as e:
        return f"tar: {e}"
    return None


def machine(case, image, arch, fw, vm, work, tag, extra, disk):
    """The virtual machine to run case in, and the seconds it is given."""
    if vm == "vbox":
        cpus, mem = vmsize(case)
        if cpus > 1 and case.cpus:
            # VirtualBox on Hyper-V runs the machine's timers on its last CPU's thread, and stops them all while
            # that CPU is busy: so there's one more than Torch is told to use (its cmdline has cpus=N)
            cpus += 1
        # VirtualBox here runs on Hyper-V: slower to start and steadily slower to run than QEMU
        return vbox.Machine(VBOX, image, tag, fw, cpus, mem, disk, keep=case.boot == "disk", net=case.net is not None, usb=case.usb, audio=case.audio,
                            diskusb=case.diskusb, lines=case.lines), case.timeout * 2
    # QEMU's CPUs are host threads, which several cases at once must share
    cpus = case.cpus[0] if case.cpus else SMP
    linux = (os.path.join(ROOT, "build", arch, "root.tar"), case.cmdline) if case.boot == "linux" else None
    # another architecture is emulated more slowly here than the host's own: twice the time
    return qemu.Qemu(image, arch, fw, smp=cpus, mem="512M", extra=case.qemu + extra, workdir=work,
                     reboot=case.reboot, linux=linux, unreadable=case.unreadable if case.boot == "disk" else 0,
                     losecx=case.losecx, lines=case.lines), \
        case.timeout * (2 if cpus > 1 else 1) * (1 if arch == "x86_64" else 2)


def boot(case, image, arch, fw, vm, work, tag, extra, disk):
    """The machine to run case in, started, and its seconds; (None, None) if it wouldn't start.

    QEMU can die as it starts: on this host, when there's no memory for a large guest beside the other cases
    running. Those end within seconds, so it's tried again before it's called a failure."""
    for attempt in range(2):
        q, timeout = machine(case, image, arch, fw, vm, work, tag, extra, disk)
        try:
            q.start()
            return q, timeout
        except (OSError, SystemExit):         # qemu.py exits if QEMU never connects
            q.kill()
            time.sleep(5)
    return None, None


def udpports(n):
    """n UDP ports on the loopback that nothing has now. Another program could take one before QEMU does: then the
    case fails to start, and is run again (NOSTART)."""
    socks = [socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in range(n)]
    try:
        for s in socks:
            s.bind(("127.0.0.1", 0))
        return [s.getsockname()[1] for s in socks]
    finally:
        for s in socks:
            s.close()


def wire(card, here, there, mac):
    """QEMU's options for a card whose frames go as UDP from port here to port there on the loopback, and come back
    the same way: half of twin:'s wire."""
    return ["-netdev", f"dgram,id=net0,local.type=inet,local.host=127.0.0.1,local.port={here},"
                       f"remote.type=inet,remote.host=127.0.0.1,remote.port={there}",
            "-device", f"{CARDS[card]},netdev=net0,mac={mac}"]


def run(case, fw, arch, update, vm="qemu"):
    """Run one case; returns (label, problem or None, detail)."""
    label = f"{case.tag} ({fw})" if vm == "qemu" else f"{case.tag} ({vm} {fw})"
    build = os.path.join(ROOT, "build", arch)
    work = os.path.join(build, "test")
    os.makedirs(work, exist_ok=True)
    tag = f"{case.tag}-{fw}" if vm == "qemu" else f"{case.tag}-{vm}-{fw}"
    why = unrunnable(case, vm)
    if why:
        return label, SKIP, why
    share = os.path.join(work, tag + "-share")
    shutil.rmtree(share, True)
    try:
        peer = netpeer.Peer(case.peer, share=share) if case.peer else None
        if os.path.isdir(share):
            with open(os.path.join(share, "hello"), "w", newline="\n") as f:
                f.write("from the host\n")
            for d in case.share:
                if os.path.isfile(os.path.join(ROOT, d)):
                    shutil.copy2(os.path.join(ROOT, d), share)
                else:
                    shutil.copytree(os.path.join(ROOT, d), share, dirs_exist_ok=True)
    except (OSError, ValueError) as e:
        return label, f"no peer: {e}", ""
    try:
        return run1(case, fw, arch, update, vm, label, tag, peer.ports if peer else {})
    finally:
        if peer:
            peer.close()
        shutil.rmtree(share, True)


def run1(case, fw, arch, update, vm, label, tag, ports):
    build = os.path.join(ROOT, "build", arch)
    work = os.path.join(build, "test")
    cmdline = named(case.cmdline, ports)
    if vm == "vbox" and case.cpus and case.cpus[0] > 1:
        cmdline += f" cpus={case.cpus[0]}"      # machine() gives it one more
    image = os.path.join(work, tag + ".img")
    limine = os.path.join(ROOT, "third_party", "limine")
    if case.boot == "linux":
        shutil.copyfile(os.path.join(build, "Image"), image)
    elif case.boot == "disk":
        mkdisk.build(image, os.path.join(build, "torch"), [os.path.join(build, "root.tar")], hearthtool("mkhearth"),
                     cmdline=cmdline, limine_dir=limine, arch=arch)
    else:
        kernel = os.path.join(ROOT, case.kernel) if case.kernel else os.path.join(build, "torch")
        if not os.path.exists(kernel):
            return label, f"no kernel {case.kernel}: build it first", ""
        mkimage.build(image, kernel, [os.path.join(build, "root.tar")], cmdline, limine_dir=limine, arch=arch)
    extra = []
    if case.net:
        extra += ["-netdev", "user,id=net0", "-device", CARDS[case.net] + ",netdev=net0"]
    recording = None
    if case.audio:
        if case.sound:
            recording = os.path.join(work, tag + ".wav")
            if os.path.exists(recording):
                os.remove(recording)
            extra += ["-audiodev", f"wav,id=snd0,path={recording},out.frequency=44100,out.channels=2,out.format=s16",
                      "-trace", "hda_audio_overrun"]
        else:
            extra += ["-audiodev", "none,id=snd0"]
        for d in AUDIO[case.audio]:
            extra += ["-device", d]
    twin = None
    if case.twin:
        # b boots a copy (QEMU locks the image it has open), and its card has an address of its own: QEMU gives
        # every card 52:54:00:12:34:56 unless told
        twinimage = os.path.join(work, tag + "-b.img")
        shutil.copyfile(image, twinimage)
        pa, pb = udpports(2)
        extra += wire(case.twin, pa, pb, "52:54:00:12:34:56")
        twinextra = wire(case.twin, pb, pa, "52:54:00:12:34:57")
    disk = None
    if case.disk:
        disk = os.path.join(work, tag + "-disk.img")
        testdisk(disk, case.disk, case.table, case.parts, case.nent)
        if case.hearth:
            mkfs(disk, case, build)
        for how in case.mktar:
            mktar(disk, case, *how)
        extra += ["-drive", f"file={disk},if=none,id=disk0,format=raw" + (",readonly=on" if case.diskro else "")]
        if case.diskusb and "disk" not in (case.usb or []):
            sys.exit(f"{case.name}: a disk of USB's wants usb: disk")
        if case.diskahci and arch != "x86_64":
            extra += ["-device", "ich9-ahci,id=ahci", "-device", "ide-hd,drive=disk0,bus=ahci.1"]   # port 1, as on q35
        elif case.diskahci:
            extra += ["-device", "ide-hd,drive=disk0,bus=ide.1"]     # q35's AHCI, port 1

    if case.usb is not None:
        for d in HCS[case.usbhc]:
            extra += ["-device", d]
        for u in case.usb:
            if u == "kbd" and arch == "x86_64":
                extra += ["-machine", "i8042=off"]
            if u == "net":
                extra += ["-netdev", "user,id=usbnet"]
            extra += ["-device", f"{USB[u]},bus=xhci.0,id={u}"]

    q, timeout = boot(case, image, arch, fw, vm, work, tag, extra, disk)
    if q is not None and case.twin:
        twin, _ = boot(case, twinimage, arch, fw, vm, work, tag + "-b", twinextra, None)
        if twin is None:
            q.kill()
            q = None
    if q is None:
        discard(image)
        if case.twin:
            discard(twinimage)
        if disk:
            discard(disk)
        why = ""
        errlog = os.path.join(work, (tag + "-b" if case.twin and timeout is not None else tag) + "-qemu.err")
        if os.path.exists(errlog):
            with open(errlog, errors="replace") as f:
                why = "".join("    " + line for line in f)
        return label, NOSTART, why
    deadline = time.time() + timeout
    twinstatus = None
    try:
        problem = type_script(q, case, deadline, ports, update, work, tag, twin)
        status = q.wait(max(deadline - time.time(), 0.1))
        if status is None:
            # what it shows, beside what it sent
            q.screenshot(os.path.join(work, tag + ".png"))
        if twin:
            twinstatus = twin.wait(max(deadline - time.time(), 0.1))
            if twinstatus is None:
                twin.screenshot(os.path.join(work, tag + "-b.png"))
    finally:
        q.kill()
        if twin:
            twin.kill()
    raw = q.text()
    got = unnamed(transcript(raw, case.reboot), ports)
    if twin:
        raw2 = twin.text()
        discard(twinimage)
        if got and not got.endswith("\n"):
            got += "\n"
        got += "--- b\n" + unnamed(transcript(raw2), ports)
        raw += "\n--- b\n" + raw2
        if problem is None and twinstatus is None:
            problem = f"b still running after {timeout:g} s"
        elif problem is None and twinstatus != case.exit:
            problem = f"b's QEMU ended with status {twinstatus}, not {case.exit}"
    if case.lines > 1:
        # nothing of the kernel's goes there, so all of it is compared
        raw2 = q.line2.text()[q.line2.first:]
        if got and not got.endswith("\n"):
            got += "\n"
        got += "--- line 2\n" + unnamed("\n".join(shown(line) for line in raw2.replace("\xff", "").replace("\r", "").split("\n")), ports)
        raw += "\n--- line 2\n" + raw2
    checked = getattr(q, "lost", None) if case.hearthck else None     # VirtualBox kept a disk to itself
    if case.then and disk and problem is None and status == case.exit and checked is None:
        if case.hearthck and not getattr(q, "hung", None):
            checked = gptck(disk)
        if checked is None and not getattr(q, "hung", None):
            problem, status, raw2, q = boot_disk(case, disk, arch, fw, vm, work, tag, ports, update)
            raw += raw2
            got += unnamed(transcript(raw2), ports)
            checked = getattr(q, "lost", None) if case.hearthck else None
            if case.hearthck and checked is None and problem is None and status == case.exit:
                checked = gptck(disk)
    if vm == "vbox":
        got = got.replace("VBOX HARDDISK", "QEMU HARDDISK")     # a disk's model is the VM's, as QEMU's transcript has it
    ended = time.time()
    with open(os.path.join(work, tag + ".log"), "w", encoding="utf-8", newline="\n") as f:
        f.write(raw.replace("\r", ""))
    with open(os.path.join(work, tag + ".out"), "w", encoding="utf-8", newline="\n") as f:
        f.write(got)
    ran = problem is None and status == case.exit and checked is None
    if case.boot == "disk" and case.hearthck and ran:
        first, last = mkdisk.hearthpart(mkdisk.SIZE_MIB)
        checked = fsck(image, first * 512, (last - first + 1) * 512)
        if checked is None:
            checked = fatfsck(image, mkdisk.ESP_START * 512, mkdisk.ESP_MIB * mkdisk.MIB)
    discard(image)
    if disk and case.hearth and case.hearthck and ran and checked is None:
        checked = fsck(disk, *fsplace(case, case.hearth[0]))
    for where in case.fat:
        if ran and checked is None:
            checked = fatfsck(disk, *fsplace(case, where))
    for where, *names in case.tar:
        if ran and checked is None:
            checked = tarck(disk, *fsplace(case, where), names, build)
    if disk:
        discard(disk)
    if recording and ran and checked is None and vm == "qemu":
        checked = soundck(recording, case.sound, build, os.path.join(work, tag + "-qemu.err"))

    if problem is None and getattr(q, "hung", None):
        problem = q.hung
    if problem is None and status is None:
        problem = f"still running after {timeout:g} s"
    if problem is None and status != case.exit:
        problem = f"{'QEMU' if vm == 'qemu' else 'the kernel'} ended with status {status}, not {case.exit}"
    if problem is None:
        for pattern in case.expect:
            if not re.search(pattern, raw):
                problem = f"the log has nothing matching: {pattern}"
                break
    if problem is None and case.clock is not None:
        m = re.findall(r"torch: time (\d+)", raw)
        if not m:
            problem = "the log has no torch: time line"
        elif abs(int(m[-1]) - ended) > case.clock:
            problem = f"the kernel's clock said {m[-1]}, this host's {ended:.0f}: more than {case.clock:g} s apart"
    if problem is None and checked is not None:
        problem = checked
    elif checked is not None:
        problem += "; " + checked
    if problem is not None:
        return label, problem, f"    the log is build/{arch}/test/{tag}.log\n"

    expected_path, expected = expected_for(case, arch)
    if update:
        if arch != "x86_64":
            # only where it differs from x86-64's
            common = os.path.join(ROOT, "tests", "expected", case.name + ".out")
            if os.path.exists(common) and bannered(open(common, encoding="utf-8").read(), arch) == got:
                if os.path.exists(expected_path) and expected_path != common:
                    os.remove(expected_path)
                return label, None, "the same as x86_64's"
            expected_path = os.path.join(ROOT, "tests", "expected", arch, case.name + ".out")
            os.makedirs(os.path.dirname(expected_path), exist_ok=True)
        with open(expected_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(got)
        return label, None, "recorded"
    if expected is None:
        return label, "no tests/expected file: look at the .out, then --update", ""
    if got != expected:
        diff = difflib.unified_diff(expected.split("\n"), got.split("\n"), "expected", "got", lineterm="")
        return label, "the transcript differs", "\n".join("    " + d for d in diff) + "\n"
    return label, None, ""


def bannered(text, arch):
    """x86-64's transcript with the banner another architecture's would have."""
    return re.sub(r"^Torch x86_64$", f"Torch {arch}", text, flags=re.M)


def expected_for(case, arch):
    """Where case's transcript for arch is, and what it is (None if there's none)."""
    common = os.path.join(ROOT, "tests", "expected", case.name + ".out")
    own = os.path.join(ROOT, "tests", "expected", arch, case.name + ".out")
    if arch != "x86_64" and os.path.exists(own):
        with open(own, encoding="utf-8") as f:
            return own, f.read()
    if not os.path.exists(common):
        return common, None
    with open(common, encoding="utf-8") as f:
        return common, bannered(f.read(), arch)


def runs(case):
    """The case, once for each number of CPUs it's to be run on."""
    if not case.cpus:
        return [case]
    out = []
    for n in case.cpus:
        c = copy.copy(case)
        c.allcpus = case.cpus
        c.cpus = [n]
        c.tag = f"{case.name}-{n}cpu"
        out.append(c)
    return out


def main():
    ap = argparse.ArgumentParser(description="run Torch's transcript tests in QEMU or VirtualBox")
    ap.add_argument("--arch", default="x86_64")
    ap.add_argument("--fw", choices=["bios", "uefi", "all"], default="bios")
    ap.add_argument("--only", default="", help="a case's name, or a prefix of several")
    ap.add_argument("--update", action="store_true", help="record the expected transcripts")
    ap.add_argument("--vm", choices=["qemu", "vbox"], default="qemu", help="the virtual machine")
    ap.add_argument("--smp", type=int, default=1, help="CPUs for a case that doesn't say how many")
    ap.add_argument("-j", type=int, default=None, help="cases at once (default 4 in QEMU, 2 in VirtualBox)")
    a = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    global SMP, ARCH
    SMP = a.smp
    ARCH = a.arch
    if a.j is None:
        a.j = min(4 if a.vm == "qemu" else 2, os.cpu_count() or 1)
    if a.update and a.vm != "qemu":
        sys.exit("torchrun.py: transcripts are recorded in QEMU; VirtualBox is checked against them")
    if a.vm == "vbox":
        global VBOX
        VBOX = vbox.Vbox(os.path.join(ROOT, "build", "vbox"))

    if not os.path.exists(os.path.join(ROOT, "build", a.arch, "torch")):
        sys.exit("torchrun.py: no kernel: build first")
    casedir = os.path.join(ROOT, "tests", "cases")
    cases = [Case(os.path.join(casedir, n)) for n in sorted(os.listdir(casedir)) if n.startswith(a.only)]
    if not cases:
        sys.exit(f"torchrun.py: no case named {a.only}*")
    cases = [r for c in cases for r in runs(c)]
    fws = ["bios", "uefi"] if a.fw == "all" else [a.fw]
    if a.arch != "x86_64":
        fws = ["uefi"]          # its machine has no BIOS: unrunnable_arm skips a case that says fw: bios
    jobs = [(c, fw) for c in cases for fw in fws if c.fw in (None, fw) or a.arch != "x86_64"]
    if a.update:
        # one recording per case: the transcript is the same on every firmware, or it's a bug
        jobs = [(c, fw) for c, fw in jobs if fw == fws[0] and (not c.cpus or c.tag == f"{c.name}-{max(c.allcpus)}cpu")]

    failed = 0
    with concurrent.futures.ThreadPoolExecutor(a.j) as pool:
        results = list(zip(jobs, pool.map(lambda j: run(j[0], j[1], a.arch, a.update, a.vm), jobs)))
    skipped = 0
    for job, (label, problem, detail) in results:
        if problem == NOSTART:
            # no memory for it beside the others: it has the host to itself now
            label, problem, detail = run(job[0], job[1], a.arch, a.update, a.vm)
        if problem == SKIP:
            skipped += 1
            print(f"skip  {label}: needs {detail}")
        elif problem is None:
            print(f"ok    {label}" + (f"  {detail}" if detail else ""))
        else:
            failed += 1
            print(f"FAIL  {label}: {problem}")
            sys.stdout.write(detail)
    print(f"{len(jobs) - failed - skipped} passed, {failed} failed" + (f", {skipped} skipped" if skipped else ""))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
