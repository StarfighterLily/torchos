#!/usr/bin/env python3
"""qemu.py: run Torch in QEMU.

    python tools/qemu.py                         a window, the serial line in this terminal
    python tools/qemu.py --fw uefi               the same through OVMF
    python tools/qemu.py --headless --timeout 20 --shot build/shot.png
                                                 no window: print the serial log, save the screen as a PNG
    python tools/qemu.py --headless --cmdline "root=rom test=exit"
                                                 with another kernel command line (makes build/ARCH/run.img)
    python tools/qemu.py --headless --type "echo hi" --type exit
                                                 type at rc, each line at a prompt
    python tools/qemu.py --accel whpx            with the host's acceleration, for measuring
    python tools/qemu.py --devhost               with build/share of this host's at /n/host
    python tools/qemu.py --debug                 wait for a debugger on port 1234 (gdb or lldb)
    python tools/qemu.py --arch arm64 --linux    the arm64 kernel as a Linux Image (QEMU's -kernel), no firmware
    python tools/qemu.py --log-int               log every interrupt and reset to build/qemu.log
    python tools/qemu.py -- -device qemu-xhci    anything after -- goes to QEMU as it is

Headless runs exit with QEMU's status: 33 means the kernel left through
isa-debug-exit saying all was well (kernel/x86_64/arch.c), 124 that it was
still running at the timeout and was killed.

Also a module: torchrun.py drives the Qemu class below.

QEMU is looked for in $QEMU_DIR, then on PATH, then in E:/qemu and
C:/Program Files/qemu.
"""
import argparse
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXIT_OK = 33            # isa-debug-exit: (0x10 << 1) | 1
EXIT_PANIC = 35         # (0x11 << 1) | 1
EXIT_TIMEOUT = 124

SYSTEM = {"x86_64": "qemu-system-x86_64", "arm64": "qemu-system-aarch64"}


def find_qemu(arch="x86_64"):
    """The QEMU binary for arch, and the directory holding its firmware files."""
    name = SYSTEM[arch]
    places = [os.environ.get("QEMU_DIR"), None, "E:/qemu", "C:/Program Files/qemu"]
    for place in places:
        exe = shutil.which(name) if place is None else shutil.which(name, path=place)
        if exe:
            exe = os.path.abspath(exe)
            home = os.path.dirname(exe)
            for share in (os.path.join(home, "share"), os.path.join(home, "..", "share", "qemu"), "/usr/share/qemu"):
                if os.path.exists(os.path.join(share, "edk2-x86_64-code.fd")):
                    return exe, os.path.abspath(share)
            return exe, None
    sys.exit(f"qemu.py: can't find {name}: set QEMU_DIR to QEMU's directory")


def ppm_to_png(ppm, png):
    """QEMU's screendump writes a binary PPM; turn it into a PNG."""
    with open(ppm, "rb") as f:
        data = f.read()
    fields = []
    at = 0
    while len(fields) < 4:                  # P6, width, height, maxval, each ended by whitespace
        end = at
        while data[end:end + 1] not in (b" ", b"\n", b"\t", b"\r"):
            end += 1
        fields.append(data[at:end])
        at = end + 1
    width, height = int(fields[1]), int(fields[2])
    stride = (len(data) - at) // height     # QEMU pads a row to a multiple of 4 bytes, which PPM has no word for
    raw = bytearray()
    for y in range(height):
        raw += b"\0" + data[at + y * stride:at + y * stride + width * 3]

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    with open(png, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(bytes(raw), 6)))
        f.write(chunk(b"IEND", b""))


def losecx_rom():
    """An option ROM that gives SeaBIOS a laptop's BIOS's fault (HP dv6, Insyde F.1B: docs/log.md, 2026-12-26):
    INT 13h AH=48h, a drive's parameters, comes back with CX 0. It puts itself in front of INT 13h."""
    code = bytes.fromhex(
        "55 aa 01"                      # 00: the signature, and the size in 512s; the BIOS calls what follows
        "1e 66 50 31 c0 8e d8"          # 03: push ds; push eax; ds = 0
        "66 a1 4c 00 2e 66 a3 24 00"    # 0a: old = INT 13h's vector (the ROM can be written until it returns)
        "c7 06 4c 00 28 00"             # 13: the vector = cs:28
        "8c 0e 4e 00 66 58 1f cb"       # 19: pop eax; pop ds; retf
        "00 00 00 00 00 00 00"          # 21: 3 to align; 24: old
        "80 fc 48 74 05 2e ff 2e 24 00" # 28: another function: jmp far old
        "9c 2e ff 1e 24 00"             # 32: AH=48h: pushf; call far old
        "b9 00 00 fb ca 02 00")         # 38: cx = 0; sti; retf 2, with the flags old left
    rom = bytearray(code.ljust(512, b"\0"))
    rom[511] = -sum(rom) & 0xFF         # its bytes add up to 0
    return bytes(rom)


class Line2:
    """A machine's second serial line (COM2; on AArch64 virt's other PL011): its own socket, and its own place to
    be waited at. The machine it's of (Qemu, or vbox.Machine) starts it, and says whether it's still running."""

    def __init__(self, machine, log=None):
        self.machine = machine
        self.log = log              # what the line sent, in a file QEMU writes: see Qemu._rest
        self.output = bytearray()
        self.lock = threading.Lock()
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen(1)
        self.listener.settimeout(30)
        self.port = self.listener.getsockname()[1]
        self.sock = None
        self.nudged = None
        self.first = 0              # where in text() Torch's own begins

    def accept(self):
        try:
            self.sock, _ = self.listener.accept()
        finally:
            self.listener.close()
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.reader = threading.Thread(target=self._reader, daemon=True)
        self.reader.start()

    def _reader(self):
        while True:
            try:
                data = self.sock.recv(4096)
            except OSError:
                return
            if not data:
                return
            with self.lock:
                self.output += data

    def send(self, data):
        # QEMU's line waits for the guest, so all at once: a burst is what finds a driver's mistakes.
        # VirtualBox's doesn't: a few bytes at a time, as vbox.Machine.send has it
        step = len(data) if self.log is not None else 8
        for i in range(0, len(data), step):
            self.sock.sendall(data[i:i + step])
            if step == 8:
                time.sleep(0.01)
        self.nudged = time.time()

    def begin(self):
        """What has come so far is the firmware's: text() after it is Torch's."""
        self.first = len(self.text())

    def text(self):
        with self.lock:
            return self.output.decode("utf-8", errors="replace")

    def rest(self):
        """The machine has ended: whatever of the line the reader never got."""
        if self.log is None or self.sock is None:
            return
        self.reader.join(10)
        try:
            with open(self.log, "rb") as f:
                sent = f.read()
        except OSError:
            return
        if os.name == "nt":
            sent = sent.replace(b"\r\n", b"\n")
        with self.lock:
            if sent.startswith(self.output):
                self.output += sent[len(self.output):]

    def wait_for(self, needle, start, deadline):
        """As Qemu.wait_for, for this line."""
        needle = needle.encode() if isinstance(needle, str) else needle
        while True:
            over = self.machine.over() or time.time() > deadline
            if over:
                self.rest()
            with self.lock:
                at = self.output.find(needle, start)
            if at >= 0:
                return at + len(needle)
            if over:
                return -1
            if self.log is None and self.nudged is not None and time.time() - self.nudged > 1:
                self.send(bytes([0xff]))        # vbox.Machine.nudge: VirtualBox may be keeping the last bytes sent
            time.sleep(0.01)

    def close(self):
        for s in (self.listener, self.sock):
            if s:
                try:
                    s.close()
                except OSError:
                    pass


class Qemu:
    """One headless QEMU with its serial line and monitor on sockets.

    The serial line is a TCP connection QEMU makes to us (pipes to a Windows
    QEMU lose data; sockets don't), so everything the kernel prints from its
    first byte is in self.output, and send() types at it.
    """

    def __init__(self, image, arch="x86_64", fw="bios", smp=1, mem="512M", extra=(), workdir=None,
                 log_int=False, debug=False, reboot=False, accel="tcg,tb-size=128", linux=None, unreadable=0,
                 losecx=False, lines=1):
        self.image = image
        self.lines = lines              # serial lines: 2 for the second's too (self.line2)
        self.line2 = None
        self.unreadable = unreadable    # sectors at the image's end that every read of fails (drive())
        self.losecx = losecx            # a BIOS whose INT 13h AH=48h loses CX (losecx_rom())
        self.linux = linux          # arm64: (initrd, command line) to boot image, an Image, as Linux, with no firmware
        self.accel = accel
        self.arch = arch
        self.fw = fw
        self.smp = smp
        self.mem = mem
        self.extra = list(extra)
        self.workdir = workdir or os.path.dirname(os.path.abspath(image))
        self.log_int = log_int
        self.debug = debug
        self.reboot = reboot        # let a reset restart the machine instead of ending QEMU
        self.output = bytearray()
        self.lock = threading.Lock()
        self.proc = None
        self.serial = None
        self.seriallog = None       # the serial line again, in a file QEMU writes (_rest)
        self.reader = None
        self.qmp = None
        self.qmpfile = None

    def machine_args(self, tag):
        """The machine, as docs/build.md has it."""
        exe, share = find_qemu(self.arch)
        if self.arch == "arm64":
            return self.arm64_args(exe, share, tag)
        # tb-size: QEMU otherwise commits 1 GB per machine for translated code, and four at once
        # then need more than this host has to give (seen as "allocate ... for jit buffer")
        args = [exe, "-M", "q35", "-accel", self.accel, "-m", self.mem, "-smp", str(self.smp),
                *(["-cdrom", self.image] if self.image.lower().endswith(".iso")      # an ISO is a CD
                  else self.drive(tag, ["-drive", f"format=raw,file={self.image}"], "ide-hd,drive=boot,bus=ide.0")),
                *([] if "-vga" in self.extra else ["-vga", "std"]),
                "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04"]
        if self.losecx and self.fw == "bios":
            rom = os.path.join(self.workdir, f"{tag}-losecx.rom")
            with open(rom, "wb") as f:
                f.write(losecx_rom())
            args += ["-option-rom", rom]
        if not self.reboot:
            args += ["-no-reboot"]
        if self.fw == "uefi":
            if share is None:
                sys.exit("qemu.py: can't find QEMU's edk2-x86_64-code.fd for --fw uefi")
            # OVMF keeps its settings in a second flash: each run gets a fresh copy
            nvram = os.path.join(self.workdir, f"{tag}-vars.fd")
            shutil.copyfile(os.path.join(share, "edk2-i386-vars.fd"), nvram)
            args += ["-drive", f"if=pflash,format=raw,readonly=on,file={os.path.join(share, 'edk2-x86_64-code.fd')}",
                     "-drive", f"if=pflash,format=raw,file={nvram}"]
        if self.log_int:
            args += ["-d", "int,cpu_reset", "-D", os.path.join(ROOT, "build", "qemu.log")]
        if self.debug:
            args += ["-s", "-S"]
        return args + self.extra

    def drive(self, tag, plain, device):
        """The image as the boot disk: QEMU's options plain, or with unreadable, the same disk on device (node boot)
        with every read of its last sectors failing, by QEMU's blkdebug: a rule a sector, since a rule is for the
        reads that touch its sector, each firing at the raw format's read event; writes there work. That is a BIOS
        that can't reach a disk's end."""
        if not self.unreadable:
            return plain
        n = os.path.getsize(self.image) // 512
        rules = os.path.join(self.workdir, f"{tag}-unreadable.cfg")
        with open(rules, "w", newline="\n") as f:
            for i in range(max(n - self.unreadable, 0), n):
                f.write(f'[inject-error]\nevent = "read_aio"\nerrno = "5"\nsector = "{i}"\n\n')
        return ["-blockdev", f"driver=raw,node-name=boot,file.driver=blkdebug,file.config={rules},"
                             f"file.image.driver=file,file.image.filename={self.image}", "-device", device]

    def arm64_args(self, exe, share, tag):
        """QEMU's virt machine with EDK2, which is UEFI alone: the image on virtio-blk, ramfb for a screen,
        semihosting for the kernel's exit (kernel/arm64/arch.c). No ACPI, so EDK2 hands on the device tree."""
        if share is None:
            sys.exit("qemu.py: can't find QEMU's edk2-aarch64-code.fd")
        args = [exe, "-M", "virt,gic-version=3,acpi=off", "-cpu", "cortex-a72", "-accel", self.accel,
                "-m", self.mem, "-smp", str(self.smp), "-semihosting-config", "enable=on,target=native",
                "-nic", "none"]         # virt's default card is a virtio-net Torch drives, where q35's isn't: a network only if asked for
        device = "virtio-blk-pci,drive=boot,addr=0x1f"
        if self.linux:
            # the Linux arm64 boot protocol (kernel/arm64/head.S): QEMU loads the Image, the ramdisk and a device tree
            args += ["-kernel", self.image, "-initrd", self.linux[0], "-append", self.linux[1]]
        else:
            # the image in PCI's last slot, so a case's own virtio disk is found first and named sdV0, as on q35,
            # where the image is on AHCI (EDK2 for AArch64 won't boot from AHCI)
            args += ["-bios", os.path.join(share, "edk2-aarch64-code.fd"),
                     *self.drive(tag, ["-drive", f"if=none,id=boot,format=raw,file={self.image}", "-device", device], device),
                     # ramfb, which EDK2 gives Limine as its framebuffer; or, if asked for, virtio-gpu, which EDK2
                     # doesn't but Torch drives, and whose mode can be changed as q35's -vga std's can
                     *([] if "virtio-gpu-pci" in " ".join(self.extra) else ["-device", "ramfb"])]
        if not self.reboot:
            args += ["-no-reboot"]
        if self.log_int:
            args += ["-d", "int,cpu_reset", "-D", os.path.join(ROOT, "build", "qemu.log")]
        if self.debug:
            args += ["-s", "-S"]
        return args + self.extra

    def start(self):
        listeners = []
        for _ in range(2):
            s = socket.socket()
            s.bind(("127.0.0.1", 0))
            s.listen(1)
            s.settimeout(30)
            listeners.append(s)
        ports = [s.getsockname()[1] for s in listeners]
        tag = os.path.splitext(os.path.basename(self.image))[0]
        self.seriallog = os.path.join(self.workdir, f"{tag}-serial.txt")
        args = self.machine_args(tag) + [
            "-display", "none",
            "-chardev", f"socket,id=com1,host=127.0.0.1,port={ports[0]},nodelay=on,"
                        f"logfile={self.seriallog.replace(',', ',,')}",
            "-serial", "chardev:com1",
            "-qmp", f"tcp:127.0.0.1:{ports[1]}"]
        if self.lines > 1:
            self.line2 = Line2(self, os.path.join(self.workdir, f"{tag}-serial2.txt"))
            args += ["-chardev", f"socket,id=com2,host=127.0.0.1,port={self.line2.port},nodelay=on,"
                                 f"logfile={self.line2.log.replace(',', ',,')}",
                     "-serial", "chardev:com2"]
        self.errlog = os.path.join(self.workdir, f"{tag}-qemu.err")
        with open(self.errlog, "wb") as err:
            self.proc = subprocess.Popen(args, stdin=subprocess.DEVNULL, stdout=err, stderr=err)
        try:
            self.serial, _ = listeners[0].accept()
            self.qmp, _ = listeners[1].accept()
            if self.line2:
                self.line2.accept()
        except socket.timeout:
            self.kill()
            with open(self.errlog, errors="replace") as f:
                sys.exit(f"qemu.py: QEMU didn't start:\n{f.read()}")
        finally:
            for s in listeners:
                s.close()
        self.qmp.settimeout(30)
        self.qmpfile = self.qmp.makefile("rw", encoding="utf-8", newline="\n")
        self.qmpfile.readline()                         # the greeting
        self.command("qmp_capabilities")
        self.reader = threading.Thread(target=self._reader, daemon=True)
        self.reader.start()

    def _reader(self):
        while True:
            try:
                data = self.serial.recv(4096)
            except OSError:
                return
            if not data:
                return
            with self.lock:
                self.output += data

    def _rest(self):
        """QEMU has ended: what it sent and the reader never got. Windows resets a program's connections when it
        ends, and a reset throws away what hasn't been read yet, which on a busy host is the end of the log."""
        self.reader.join(10)
        try:
            with open(self.seriallog, "rb") as f:
                sent = f.read()
        except OSError:
            return
        if os.name == "nt":
            sent = sent.replace(b"\r\n", b"\n")         # QEMU opened it as text: every newline gained a return
        with self.lock:
            if sent.startswith(self.output):
                self.output += sent[len(self.output):]
            else:
                print(f"qemu.py: {self.seriallog} isn't what the serial line sent", file=sys.stderr)

    def command(self, execute, **arguments):
        """One monitor (QMP) command; returns its reply."""
        msg = {"execute": execute}
        if arguments:
            msg["arguments"] = arguments
        self.qmpfile.write(json.dumps(msg) + "\n")
        self.qmpfile.flush()
        while True:
            line = self.qmpfile.readline()
            if not line:
                return None
            reply = json.loads(line)
            if "return" in reply or "error" in reply:   # anything else is an event
                return reply

    def send(self, data):
        self.serial.sendall(data)

    def press(self, chords):
        """Press each chord (keys joined by -, by QEMU's names) on the keyboard; a problem, or None."""
        for chord in chords.split():
            names = chord.split("-") if len(chord) > 1 else [chord]
            keys = [{"type": "qcode", "data": k} for k in names]
            reply = self.command("send-key", keys=keys, **{"hold-time": 40})
            if reply is None or "error" in reply:
                return f"QEMU wouldn't press {chord}: {reply}"
            time.sleep(0.1)     # QEMU holds a chord for hold-time, and the next mustn't overlap it
        return None

    def hold(self, key, ms):
        """One key held down so long; a problem, or None."""
        for down in (True, False):
            reply = self.command("input-send-event", events=[{"type": "key", "data": {"down": down, "key": {"type": "qcode", "data": key}}}])
            if reply is None or "error" in reply:
                return f"QEMU wouldn't hold {key}: {reply}"
            time.sleep(ms / 1000 if down else 0.1)
        return None

    def mouse(self, words):
        """Move the mouse by dx, dy with the named buttons down (and the others up); a problem, or None."""
        dx, dy, down = int(words[0]), int(words[1]), words[2:]
        events = [{"type": "btn", "data": {"down": b in down, "button": b}} for b in ("left", "middle", "right")]
        events += [{"type": "rel", "data": {"axis": "x", "value": dx}},
                   {"type": "rel", "data": {"axis": "y", "value": dy}}]
        reply = self.command("input-send-event", events=events)
        if reply is None or "error" in reply:
            return f"QEMU wouldn't move the mouse: {reply}"
        return None

    def tablet(self, words, size):
        """Put the tablet at x, y of a screen of this size, with the named buttons down; a problem, or None."""
        x, y, down = int(words[0]), int(words[1]), words[2:]
        events = [{"type": "abs", "data": {"axis": axis, "value": (v * 32768 + n - 1) // n}}
                  for axis, v, n in (("x", x, size[0]), ("y", y, size[1]))]
        events += [{"type": "btn", "data": {"down": b in down, "button": b}} for b in ("left", "middle", "right")]
        reply = self.command("input-send-event", events=events)
        for b in down:
            if b.startswith("wheel") and reply is not None and "error" not in reply:
                for press in (True, False):
                    reply = self.command("input-send-event", events=[{"type": "btn", "data": {"down": press, "button": b}}])
        if reply is None or "error" in reply:
            return f"QEMU wouldn't move the tablet: {reply}"
        time.sleep(0.05)
        return None

    def plug(self, spec):
        """Plug in a device: driver,property=value,...; a problem, or None."""
        driver, *props = spec.split(",")
        args = {"driver": driver}
        for p in props:
            k, _, v = p.partition("=")
            args[k] = v
        reply = self.command("device_add", **args)
        if reply is None or "error" in reply:
            return f"QEMU wouldn't plug in {spec}: {reply}"
        return None

    def unplug(self, name):
        """Unplug the device with that id; a problem, or None."""
        reply = self.command("device_del", id=name)
        if reply is None or "error" in reply:
            return f"QEMU wouldn't unplug {name}: {reply}"
        return None

    def text(self):
        with self.lock:
            return self.output.decode("utf-8", errors="replace")

    def running(self):
        return self.proc.poll() is None

    def over(self):
        return not self.running()

    def wait(self, timeout):
        """Wait for QEMU to end; its exit status, or None if it's still running."""
        try:
            status = self.proc.wait(timeout)
        except subprocess.TimeoutExpired:
            return None
        self._rest()
        if self.line2:
            self.line2.rest()
        return status

    def wait_for(self, needle, start, deadline):
        """Wait until needle appears in the output at or after start; the index past it, or -1."""
        if isinstance(needle, str):
            needle = needle.encode()
        while True:
            with self.lock:
                at = self.output.find(needle, start)
            if at >= 0:
                return at + len(needle)
            if not self.running() or time.time() > deadline:
                if not self.running():
                    self._rest()
                with self.lock:
                    at = self.output.find(needle, start)
                return at + len(needle) if at >= 0 else -1
            time.sleep(0.01)

    def screenshot(self, png):
        """The screen as a PNG. Only while QEMU is running."""
        ppm = os.path.abspath(png) + ".ppm"
        try:
            reply = self.command("screendump", filename=ppm.replace("\\", "/"))
        except OSError:
            return False        # it ended as it was asked: a case that ran out of time just then
        if reply is None or "error" in reply or not os.path.exists(ppm):
            return False
        ppm_to_png(ppm, png)
        os.remove(ppm)
        return True

    def kill(self):
        if self.proc and self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait()
        if self.line2:
            self.line2.close()
        for s in (self.serial, self.qmp):
            if s:
                try:
                    s.close()
                except OSError:
                    pass


def main():
    argv = sys.argv[1:]
    extra = []
    if "--" in argv:
        extra = argv[argv.index("--") + 1:]
        argv = argv[:argv.index("--")]
    ap = argparse.ArgumentParser(description="run Torch in QEMU", epilog="anything after -- goes to QEMU")
    ap.add_argument("--arch", default="x86_64")
    ap.add_argument("--fw", choices=["bios", "uefi"], default="bios")
    ap.add_argument("--image", help="default: build/ARCH/torch.img; a name ending .iso is put in a CD drive")
    ap.add_argument("--cmdline", help="boot with this kernel command line instead of the image's")
    ap.add_argument("--smp", type=int, default=4)
    ap.add_argument("--mem", default="1G")
    ap.add_argument("--headless", action="store_true", help="no window; print the serial log when it ends")
    ap.add_argument("--timeout", type=float, default=30, help="headless: seconds before giving up")
    ap.add_argument("--type", action="append", default=[], metavar="LINE",
                    help="headless: type this line at the next prompt (again for more)")
    ap.add_argument("--shot", metavar="PNG", help="headless: save the screen at the end (or at the timeout)")
    ap.add_argument("--debug", action="store_true", help="stop at reset and wait for a debugger on port 1234")
    ap.add_argument("--nic", choices=["virtio-net-pci", "e1000", "none"], default="virtio-net-pci", help="the network card")
    ap.add_argument("--devhost", action="store_true", help="serve build/share to it (u9srv.py), for /n/host")
    ap.add_argument("--serial2", type=int, metavar="PORT",
                    help="a second serial line (eia1, for login), for a terminal program to call at 127.0.0.1:PORT")
    ap.add_argument("--accel", default="tcg,tb-size=128", help="whpx on Windows (Hyper-V), kvm on Linux: for measuring; the tests are emulated")
    ap.add_argument("--log-int", action="store_true", help="log interrupts and resets to build/qemu.log")
    ap.add_argument("--linux", action="store_true", help="arm64: boot build/arm64/Image as Linux would be, with root.tar as its ramdisk and no firmware")
    a = ap.parse_args(argv)

    build = os.path.join(ROOT, "build", a.arch)
    image = a.image or os.path.join(build, "torch.img")
    if a.cmdline is not None and a.image:
        sys.exit("qemu.py: --cmdline makes its own image (run.img): not with --image, whose command line is its own")
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    if a.nic != "none":
        extra = ["-netdev", "user,id=net0", "-device", f"{a.nic},netdev=net0"] + extra
    if a.devhost:
        if a.image:
            sys.exit("qemu.py: --devhost goes on the command line of an image made for the run: not with --image")
        import netpeer
        host = netpeer.Peer(["9p"])
        a.cmdline = f"{a.cmdline or 'root=rom'} devhost=10.0.2.2!{host.ports['9p']}"
    linux = None
    if a.linux:
        image = os.path.join(build, "Image")
        linux = (os.path.join(build, "root.tar"), a.cmdline or "root=rom")
    elif a.cmdline is not None:
        import mkimage
        image = os.path.join(build, "run.img")
        mkimage.build(image, os.path.join(build, "torch"), [os.path.join(build, "root.tar")], a.cmdline,
                      limine_dir=os.path.join(ROOT, "third_party", "limine"), arch=a.arch)
    if not os.path.exists(image):
        sys.exit(f"qemu.py: no {image}: build first")

    second = ["-serial", f"tcp:127.0.0.1:{a.serial2},server,nowait"] if a.serial2 else []
    if second and a.headless:
        sys.exit("qemu.py: --serial2 is for a window; a test case has serial: 2")
    q = Qemu(image, a.arch, a.fw, a.smp, a.mem, extra, log_int=a.log_int, debug=a.debug, accel=a.accel, linux=linux)
    if not a.headless:
        args = q.machine_args("run") + ["-serial", "stdio"] + second
        sys.exit(subprocess.call(args))

    q.start()
    deadline = time.time() + a.timeout
    seen = 0
    for line in a.type:
        seen = q.wait_for("% ", seen, deadline)
        if seen < 0:
            break
        q.send(line.encode() + bytes([13]))
    status = q.wait(max(0, deadline - time.time()))
    if a.shot and q.running():
        os.makedirs(os.path.dirname(os.path.abspath(a.shot)), exist_ok=True)
        if not q.screenshot(a.shot):
            print("[qemu.py: screenshot failed]", file=sys.stderr)
    elif a.shot:
        print("[qemu.py: no screenshot: QEMU had already ended; run without test=exit]", file=sys.stderr)
    q.kill()
    sys.stdout.write(q.text().replace("\r", ""))
    if status is None:
        print(f"[qemu.py: still running after {a.timeout:g} s, killed]", file=sys.stderr)
        sys.exit(EXIT_TIMEOUT)
    print(f"[qemu.py: QEMU ended with status {status}]", file=sys.stderr)
    sys.exit(status)


if __name__ == "__main__":
    main()
