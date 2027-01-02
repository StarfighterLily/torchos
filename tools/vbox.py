#!/usr/bin/env python3
"""vbox.py: run Torch in VirtualBox, the second virtual machine (docs/design.md, D16).

    python tools/vbox.py                         BIOS, then EFI: boot, print the serial log, save the screen
    python tools/vbox.py --fw efi                one firmware
    python tools/vbox.py --cmdline "root=rom test=mem"
                                                 with another kernel command line
    python tools/vbox.py --timeout 60 --expect "mem: heap: ok"
    python tools/vbox.py --cmdline root=rom --type "echo hello" --type "{up}" --type exit
                                                 type each line at rc's next prompt, on the
                                                 PS/2 keyboard; {up} {down} {left} {right} {home} {end}
                                                 {bs} {del} are those keys
    python tools/vbox.py --image build/x86_64/disk.img
                                                 boot that image instead (its own command line)

Each run makes a VM, boots build/ARCH/torch.img (converted to a VDI) without
a window, waits for the kernel's last line ("torch: halted", which a panic
also ends with) or the timeout, saves the screen as build/vbox/FW.png and the
serial line as build/vbox/FW.log, then powers the VM off and removes it.
The exit status is 0 if every run reached its end and matched --expect.

Also a module: torchrun.py --vm vbox runs the transcript tests through the
Machine class below, which looks like qemu.Qemu to it.

VirtualBox has no isa-debug-exit, so the kernel doesn't end the machine as
it does in QEMU: the end is seen on the serial line, which is a TCP
connection VirtualBox makes to us (uartmode tcpclient), as QEMU's is.

Everything VirtualBox keeps (its settings, the VMs, the disks) is under
build/vbox, through VBOX_USER_HOME, so the host's own VirtualBox setup is
left alone -- unless VirtualBox is already running: its service then serves
this script too, and the VMs appear in (and are removed from) its list.

VBoxManage is looked for in $VBOX_DIR, then on PATH, then in E:/VirtualBox
and C:/Program Files/Oracle/VirtualBox.
"""
import argparse
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkimage  # noqa: E402
import qemu  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
END = "torch: halted"
PANICKED = "torch: halted: panic"
EXIT_OK = 33            # what QEMU's isa-debug-exit would have said (qemu.py)
EXIT_PANIC = 35
PROMPT = "% "

# PC scan codes, set 1 (what a PS/2 keyboard sends through the i8042's translation), by QEMU's names for
# the keys (qcodes), so that a case's \k lines mean the same here. A key's release is its code | 0x80;
# an extended key's codes follow e0 both times. From the IBM PC AT Technical Reference's scan code table.
SCAN = {
    "esc": "01", "1": "02", "2": "03", "3": "04", "4": "05", "5": "06", "6": "07", "7": "08", "8": "09",
    "9": "0a", "0": "0b", "minus": "0c", "equal": "0d", "backspace": "0e", "tab": "0f",
    "q": "10", "w": "11", "e": "12", "r": "13", "t": "14", "y": "15", "u": "16", "i": "17", "o": "18",
    "p": "19", "bracket_left": "1a", "bracket_right": "1b", "ret": "1c", "ctrl": "1d",
    "a": "1e", "s": "1f", "d": "20", "f": "21", "g": "22", "h": "23", "j": "24", "k": "25", "l": "26",
    "semicolon": "27", "apostrophe": "28", "grave_accent": "29", "shift": "2a", "backslash": "2b",
    "z": "2c", "x": "2d", "c": "2e", "v": "2f", "b": "30", "n": "31", "m": "32", "comma": "33",
    "dot": "34", "slash": "35", "shift_r": "36", "kp_multiply": "37", "alt": "38", "spc": "39",
    "caps_lock": "3a", "f1": "3b", "f2": "3c", "f3": "3d", "f4": "3e", "f5": "3f", "f6": "40",
    "f7": "41", "f8": "42", "f9": "43", "f10": "44", "num_lock": "45", "scroll_lock": "46",
    "kp_7": "47", "kp_8": "48", "kp_9": "49", "kp_subtract": "4a", "kp_4": "4b", "kp_5": "4c",
    "kp_6": "4d", "kp_add": "4e", "kp_1": "4f", "kp_2": "50", "kp_3": "51", "kp_0": "52",
    "kp_decimal": "53", "f11": "57", "f12": "58",
    "kp_enter": "e0 1c", "ctrl_r": "e0 1d", "kp_divide": "e0 35", "alt_r": "e0 38", "home": "e0 47",
    "meta_l": "e0 5b", "meta_r": "e0 5c",
    "up": "e0 48", "pgup": "e0 49", "left": "e0 4b", "right": "e0 4d", "end": "e0 4f", "down": "e0 50",
    "pgdn": "e0 51", "insert": "e0 52", "delete": "e0 53",
}

# what vbox.py --type names in braces
BRACED = {"up": "up", "down": "down", "left": "left", "right": "right", "home": "home", "end": "end",
          "bs": "backspace", "del": "delete", "enter": "ret"}


def scancodes(chord):
    """The bytes for a chord (keys joined by -): each key pressed in order, released in reverse."""
    names = chord.split("-") if len(chord) > 1 else [chord]
    down, up = [], []
    for name in names:
        if name not in SCAN:
            return None
        codes = SCAN[name].split()
        down += codes
        up = codes[:-1] + [f"{int(codes[-1], 16) | 0x80:02x}"] + up
    return down + up


def find_vboxmanage():
    for place in (os.environ.get("VBOX_DIR"), None, "E:/VirtualBox", "C:/Program Files/Oracle/VirtualBox"):
        exe = shutil.which("VBoxManage") if place is None else shutil.which("VBoxManage", path=place)
        if exe:
            return os.path.abspath(exe)
    sys.exit("vbox.py: can't find VBoxManage: set VBOX_DIR to VirtualBox's directory")


class Vbox:
    """VBoxManage, with VirtualBox's state kept under work/home."""

    def __init__(self, work):
        self.exe = find_vboxmanage()
        self.work = work
        self.env = dict(os.environ, VBOX_USER_HOME=os.path.join(work, "home"))
        os.makedirs(self.env["VBOX_USER_HOME"], exist_ok=True)
        self.wedged = None      # why VirtualBox is past answering, once it is

    def manage(self, *args, check=True, timeout=600):
        # VirtualBox 7.2 on Hyper-V now and then never finishes a machine's
        # power off, and VBoxSVC answers nothing after: every later command
        # would hang too, so they fail at once and the run ends
        if self.wedged:
            r = subprocess.CompletedProcess(args, -1, "", self.wedged)
        else:
            try:
                r = subprocess.run([self.exe, "-q", *args], env=self.env, capture_output=True, text=True,
                                   errors="replace", timeout=timeout)
            except subprocess.TimeoutExpired:
                self.wedge(f"VBoxManage {' '.join(args)} had no answer in {timeout} s")
                r = subprocess.CompletedProcess(args, -1, "", self.wedged)
        if check and r.returncode != 0:
            raise RuntimeError(f"VBoxManage {' '.join(args)}:\n{r.stdout}{r.stderr}")
        return r

    def wedge(self, why):
        if not self.wedged:
            self.wedged = (f"VirtualBox has stopped answering ({why}): ending VBoxSVC "
                           "(Stop-Process -Name VBoxSVC) lets its machines go")


class Machine:
    """One headless VirtualBox VM, driven as torchrun.py drives a qemu.Qemu.

    tag names the VM and its files under work: work/tag.vdi (the image), and
    after it ends work/tag-vbox.log (VirtualBox's own log of the run). disk, a
    raw disk image, is attached on the SATA controller's port 1 (sdC1), as
    work/tag-disk.vdi, and what the machine wrote to it is put back in disk
    when the machine is removed; with keep, so is what it wrote to its boot
    disk, in image. With net it has an Intel 82540EM on NAT, from where the host's
    own address is 10.0.2.2; without, no network card. usb, a list, is an xHCI
    controller, with those of kbd, tablet and mouse on it in place of the PS/2
    ones; with diskusb the disk is a USB one.
    """

    def __init__(self, vbox, image, tag, fw="bios", cpus=1, mem=512, disk=None, keep=False, net=False, usb=None, diskusb=False, audio=None, lines=1):
        self.vbox = vbox
        self.lines = lines          # serial lines: 2 for COM2 too (self.line2)
        self.line2 = None
        self.image = image
        self.name = f"torch-{tag}"
        self.tag = tag
        self.fw = {"uefi": "efi"}.get(fw, fw)
        self.cpus = cpus
        self.mem = mem
        self.vdi = os.path.join(vbox.work, f"{tag}.vdi")
        self.disk = disk
        self.diskvdi = os.path.join(vbox.work, f"{tag}-disk.vdi") if disk else None
        self.keep = keep
        self.net = net
        self.audio = audio          # a sound card, "hda" or "ac97", played to nothing; or None
        self.usb = usb
        self.diskusb = diskusb
        self.lost = None        # why what the machine wrote couldn't be had back, if it couldn't
        self.hung = None        # why VirtualBox couldn't be done with the machine, if it couldn't
        self.ran = False        # the machine got as far as its serial line: what it wrote is worth having back
        self.errlog = os.path.join(vbox.work, f"{tag}-vbox.err")
        self.output = bytearray()
        self.lock = threading.Lock()
        self.serial = None
        self.started = False
        self.nudged = None      # when the serial line was last sent anything

    def manage(self, *args, check=True, timeout=600):
        return self.vbox.manage(*args, check=check, timeout=timeout)

    def state(self):
        """VirtualBox's VMState for the machine; "gone" if it has none registered, None if it couldn't be asked."""
        r = self.manage("showvminfo", self.name, "--machinereadable", check=False, timeout=60)
        if "Could not find a registered machine" in r.stderr:
            return "gone"
        for line in r.stdout.splitlines():
            if line.startswith("VMState="):
                return line.split("=", 1)[1].strip('"')
        return None

    def start(self):
        self.remove()
        for f in (self.vdi, self.diskvdi):
            if f and os.path.exists(f):
                os.remove(f)
        listener = socket.socket()
        listener.bind(("127.0.0.1", 0))
        listener.listen(1)
        listener.settimeout(60)
        port = listener.getsockname()[1]
        if self.lines > 1:
            self.line2 = qemu.Line2(self)
        try:
            self.manage("convertfromraw", self.image, self.vdi, "--format", "VDI")
            if self.disk:
                self.manage("convertfromraw", self.disk, self.diskvdi, "--format", "VDI")
            self.manage("createvm", "--name", self.name, "--ostype", "Other_64", "--basefolder", self.vbox.work,
                        "--register")
            self.manage("modifyvm", self.name, "--memory", str(self.mem), "--cpus", str(self.cpus),
                        "--chipset", "ich9", "--ioapic", "on", "--firmware", self.fw,
                        "--graphicscontroller", "vmsvga", "--vram", "32",
                        *(["--nic1", "nat", "--nictype1", "82540EM", "--nat-localhostreachable1", "on"] if self.net else ["--nic1", "none"]),
                        *(["--usbxhci", "on"] if self.usb is not None else []),
                        *(["--keyboard", "usb"] if self.usb and "kbd" in self.usb else []),
                        *(["--mouse", "usbtablet" if "tablet" in self.usb else "usb"] if self.usb and ("tablet" in self.usb or "mouse" in self.usb) else []),
                        *(["--audio-enabled", "on", "--audio-controller", self.audio, "--audio-driver", "null", "--audio-out", "on"] if self.audio
                          else ["--audio-enabled", "off"]),
                        "--rtcuseutc", "on",
                        "--uart1", "0x3F8", "4", "--uartmode1", "tcpclient", f"127.0.0.1:{port}",
                        *(["--uart2", "0x2F8", "3", "--uartmode2", "tcpclient", f"127.0.0.1:{self.line2.port}"] if self.line2 else []))
            self.manage("storagectl", self.name, "--name", "SATA", "--add", "sata", "--controller", "IntelAhci")
            self.manage("storageattach", self.name, "--storagectl", "SATA", "--port", "0", "--device", "0",
                        "--type", "hdd", "--medium", self.vdi)
            if self.disk and self.diskusb:
                self.manage("storagectl", self.name, "--name", "USB", "--add", "usb")
                self.manage("storageattach", self.name, "--storagectl", "USB", "--port", "0", "--device", "0",
                            "--type", "hdd", "--medium", self.diskvdi)
            elif self.disk:
                self.manage("storageattach", self.name, "--storagectl", "SATA", "--port", "1", "--device", "0",
                            "--type", "hdd", "--medium", self.diskvdi)
            self.manage("startvm", self.name, "--type", "headless")
            self.started = True
            self.serial, _ = listener.accept()
            if self.line2:
                self.line2.accept()
            self.ran = True
        except (RuntimeError, socket.timeout) as e:
            with open(self.errlog, "w", encoding="utf-8") as f:
                f.write(str(e) if isinstance(e, RuntimeError) else "VirtualBox never opened the serial line\n")
            self.kill()
            raise OSError(str(e)) from e
        finally:
            listener.close()
        self.serial.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        threading.Thread(target=self._reader, daemon=True).start()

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

    def send(self, data):
        # VirtualBox's 16550 has a 16-byte FIFO and drops what overruns it, where QEMU's waits for the
        # guest: a line goes a few bytes at a time
        for i in range(0, len(data), 8):
            self.serial.sendall(data[i:i + 8])
            time.sleep(0.01)
        self.nudged = time.time()

    def nudge(self):
        """VirtualBox's end of the serial line now and then keeps the last bytes sent from the UART (whose Lsr says
        there are none) until more come, so while something typed is waited for it's sent a byte a second that is
        never in UTF-8, which Torch's line discipline drops (ttyserial)."""
        if self.nudged is not None and time.time() - self.nudged > 1:
            self.nudged = time.time()
            try:
                self.serial.sendall(bytes([0xff]))
            except OSError:
                pass                                    # the machine has gone

    def text(self):
        with self.lock:
            return self.output.decode("utf-8", errors="replace")

    def ended(self):
        with self.lock:
            return self.output.find(END.encode()) >= 0

    over = ended

    def status(self):
        """What QEMU would have ended with: the kernel halted after a panic, or not."""
        with self.lock:
            return EXIT_PANIC if self.output.find(PANICKED.encode()) >= 0 else EXIT_OK

    def wait(self, timeout):
        """Wait for the kernel's last line; QEMU's exit status for it, or None if it's still running."""
        deadline = time.time() + timeout
        while not self.ended():
            if time.time() > deadline:
                return None
            self.nudge()
            time.sleep(0.05)
        time.sleep(0.2)                                 # the rest of the line, and anything after
        return self.status()

    def wait_for(self, needle, start, deadline):
        """Wait until needle appears in the output at or after start; the index past it, or -1."""
        if isinstance(needle, str):
            needle = needle.encode()
        while True:
            with self.lock:
                at = self.output.find(needle, start)
            if at >= 0:
                return at + len(needle)
            if self.ended() or time.time() > deadline:
                return -1
            self.nudge()
            time.sleep(0.02)

    def press(self, chords):
        """Press each chord (keys joined by -, QEMU's names) on the PS/2 keyboard; a problem, or None."""
        for chord in chords.split():
            codes = scancodes(chord)
            if codes is None:
                return f"no scan code for {chord}"
            r = self.manage("controlvm", self.name, "keyboardputscancode", *codes, check=False)
            if r.returncode != 0:
                return f"VirtualBox wouldn't press {chord}: {r.stderr.strip()}"
        return None

    def hold(self, key, ms):
        """One key held down so long; a problem, or None."""
        for codes in (SCAN[key].split(), SCAN[key].split()[:-1] + [f"{int(SCAN[key].split()[-1], 16) | 0x80:02x}"]):
            r = self.manage("controlvm", self.name, "keyboardputscancode", *codes, check=False)
            if r.returncode != 0:
                return f"VirtualBox wouldn't hold {key}: {r.stderr.strip()}"
            time.sleep(ms / 1000)
        return None

    def type(self, line):
        """Type a line and Enter on the keyboard: text as it is, {name} as that key."""
        for part in re.split(r"(\{[a-z]+\})", line + "{enter}"):
            if part.startswith("{") and part[1:-1] in BRACED:
                self.press(BRACED[part[1:-1]])
            elif part:
                self.manage("controlvm", self.name, "keyboardputstring", part, check=False)

    def unplug(self, name):
        """Unplug the disk, the only thing VirtualBox's own USB devices let be; a problem, or None."""
        r = self.manage("storageattach", self.name, "--storagectl", "USB", "--port", "0", "--device", "0",
                        "--medium", "none", check=False)
        return None if r.returncode == 0 else f"VirtualBox wouldn't unplug {name}: {r.stderr.strip()}"

    def screenshot(self, png):
        return self.manage("controlvm", self.name, "screenshotpng", png, check=False).returncode == 0

    def remove(self):
        # Torch turns the machine off itself (ACPI's S5) when it ends, and it's
        # given a moment to: a poweroff sent meanwhile was refused, and hung.
        # Still running after that, it's turned off; stopping (its power off
        # begun and never finished) it's VirtualBox that has hung
        off = ("poweroff", "aborted", "gone")
        state = self.state()
        with self.lock:
            # what Torch says as it ends: but a panic halts, and never powers the machine off
            ending = self.output.find(END.encode()) >= 0 and self.output.find(PANICKED.encode()) < 0
        if self.ran and ending:
            for _ in range(20):
                if state in off or self.vbox.wedged:
                    break
                time.sleep(0.5)
                state = self.state()
        if state == "stopping":
            for _ in range(40):
                time.sleep(0.5)
                state = self.state()
                if state != "stopping":
                    break
            else:
                self.vbox.wedge(f"{self.name} began to power off and never finished")
        if state not in off:
            self.manage("controlvm", self.name, "poweroff", check=False, timeout=60)
        if self.vbox.wedged:
            self.hung = self.vbox.wedged
            return
        # VirtualBox's own log of the run says how it ran the machine
        vmlog = os.path.join(self.vbox.work, self.name, "Logs", "VBox.log")
        if os.path.exists(vmlog):
            shutil.copyfile(vmlog, os.path.join(self.vbox.work, f"{self.tag}-vbox.log"))
        # before unregistervm --delete takes the VDIs with it
        # (not after a start that failed: torchrun tries again, and that must boot the disks as they were made)
        if self.ran and self.disk and os.path.exists(self.diskvdi):
            self.save_disk(self.diskvdi, self.disk)
        if self.ran and self.keep and os.path.exists(self.vdi):
            self.save_disk(self.vdi, self.image)
        self.ran = False
        for _ in range(20):        # the VM's session takes a moment to let go of it
            if self.manage("unregistervm", self.name, "--delete", check=False, timeout=60).returncode == 0:
                break
            if self.vbox.wedged:
                self.hung = self.vbox.wedged
                return
            if "Could not find a registered machine" in self.manage("showvminfo", self.name, check=False, timeout=60).stderr:
                break
            time.sleep(0.5)
        shutil.rmtree(os.path.join(self.vbox.work, self.name), ignore_errors=True)    # its logs

    def save_disk(self, vdi, image):
        """What the machine wrote to a disk, back in the raw image it was made from, for hearthck to check."""
        raw = image + ".back"
        for _ in range(20):        # the powered-off VM's session takes a moment to let go of the VDI
            if os.path.exists(raw):
                os.remove(raw)
            if self.manage("clonemedium", "disk", vdi, raw, "--format", "RAW", check=False).returncode == 0:
                self.manage("closemedium", "disk", raw, check=False)
                os.replace(raw, image)
                return
            time.sleep(0.5)
        # torchrun fails the case: hearthck would otherwise check the image as it was made and pass
        self.lost = f"VirtualBox wouldn't give back {os.path.basename(image)} for hearthck to check"

    def kill(self):
        # the serial line is closed after the machine is off: closed as the
        # guest powered itself off, VirtualBox's power off of it hung (3 in 60)
        if self.started:
            self.remove()
            self.started = False
        if self.serial:
            try:
                self.serial.close()
            except OSError:
                pass
        if self.line2:
            self.line2.close()
        for f in (self.vdi, self.diskvdi):
            if f:
                self.manage("closemedium", "disk", f, "--delete", check=False)
                try:
                    os.remove(f)
                except FileNotFoundError:
                    pass
                except PermissionError:
                    if not self.vbox.wedged:    # a hung machine keeps it, and the next run's start removes it
                        raise


def main():
    ap = argparse.ArgumentParser(description="Run Torch in VirtualBox.")
    ap.add_argument("--arch", default="x86_64")
    ap.add_argument("--fw", choices=["bios", "efi", "all"], default="all")
    ap.add_argument("--cmdline", default="root=rom test=exit")
    ap.add_argument("--cpus", type=int, default=2)
    ap.add_argument("--mem", type=int, default=1024, help="MB")
    ap.add_argument("--timeout", type=float, default=90)
    ap.add_argument("--expect", action="append", default=[], help="a regular expression the log must match")
    ap.add_argument("--type", action="append", default=[], help="a line to type at the next prompt; may repeat")
    ap.add_argument("--image", help="a raw disk image to boot (left as it was) instead of torch.img with --cmdline")
    a = ap.parse_args()

    build = os.path.join(ROOT, "build", a.arch)
    work = os.path.join(ROOT, "build", "vbox")
    os.makedirs(work, exist_ok=True)
    if a.image:
        image = os.path.abspath(a.image)       # converted to a VDI, so what the machine writes stays there
    else:
        image = os.path.join(work, "torch.img")
        mkimage.build(image, os.path.join(build, "torch"), [os.path.join(build, "root.tar")], a.cmdline,
                      limine_dir=os.path.join(ROOT, "third_party", "limine"))
    vbox = Vbox(work)
    failed = 0
    for fw in (["bios", "efi"] if a.fw == "all" else [a.fw]):
        serial = os.path.join(work, f"{fw}.log")
        shot = os.path.join(work, f"{fw}.png")
        for f in (serial, shot):
            if os.path.exists(f):
                os.remove(f)
        m = Machine(vbox, image, fw, fw, a.cpus, a.mem)
        try:
            m.start()
        except OSError as e:
            print(f"FAIL  vbox {fw}: {e}")
            failed += 1
            continue
        try:
            deadline = time.time() + a.timeout
            seen = 0
            for line in a.type:
                seen = m.wait_for(PROMPT, seen, deadline)
                if seen < 0:
                    break
                m.type(line)
            done = m.wait(max(deadline - time.time(), 0.1)) is not None
            time.sleep(1)           # let the last lines reach the screen
            m.screenshot(shot)
        finally:
            m.kill()
        log = m.text().replace("\r", "")
        with open(serial, "w", encoding="utf-8", newline="\n") as f:
            f.write(log)
        sys.stdout.write(log if log.endswith("\n") or log == "" else log + "\n")
        problem = None
        if "Torch " not in log:
            problem = "no banner on the serial line"
        elif m.hung:
            problem = m.hung
        elif not done:
            problem = f"still running after {a.timeout:g} s"
        for pattern in a.expect:
            if problem is None and not re.search(pattern, log):
                problem = f"the log has nothing matching: {pattern}"
        print(f"{'FAIL' if problem else 'ok  '}  vbox {fw}{': ' + problem if problem else ''}"
              f"  (build/vbox/{fw}.log, {fw}.png, {fw}-vbox.log)")
        failed += problem is not None
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
