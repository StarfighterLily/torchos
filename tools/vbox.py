#!/usr/bin/env python3
"""vbox.py: run Torch in VirtualBox, the second virtual machine (docs/design.md, D16).

    python tools/vbox.py                         BIOS, then EFI: boot, print the serial log, save the screen
    python tools/vbox.py --fw efi                one firmware
    python tools/vbox.py --cmdline "root=rom test=mem"
                                                 with another kernel command line
    python tools/vbox.py --timeout 60 --expect "mem: heap: ok"
    python tools/vbox.py --cmdline root=rom --type "echo hello" --type "{up}" --type exit
                                                 type each line at the monitor's next prompt, on the
                                                 PS/2 keyboard; {up} {down} {left} {right} {home} {end}
                                                 {bs} {del} are those keys

Each run makes a VM, boots build/ARCH/torch.img (converted to a VDI) without
a window, waits for the kernel's last line ("torch: halted", or a panic's
backtrace) or the timeout, saves the screen as build/vbox/FW.png and the
serial line as build/vbox/FW.log, then powers the VM off and removes it.
The exit status is 0 if every run reached its end and matched --expect.

VirtualBox has no isa-debug-exit, so the kernel doesn't end the machine as
it does in QEMU: this script watches the serial log instead.

Everything VirtualBox keeps (its settings, the VM, the disk) is under
build/vbox, through VBOX_USER_HOME, so the host's own VirtualBox setup is
left alone -- unless VirtualBox is already running: its service then serves
this script too, and the VM appears in (and is removed from) its list.

VBoxManage is looked for in $VBOX_DIR, then on PATH, then in E:/VirtualBox
and C:/Program Files/Oracle/VirtualBox.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkimage  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
END = ("torch: halted", "torch: backtrace:")
PROMPT = "% "

# scan codes (set 1, press then release) for the keys --type names in braces
KEYS = {"up": "e0 48 e0 c8", "down": "e0 50 e0 d0", "left": "e0 4b e0 cb", "right": "e0 4d e0 cd",
        "home": "e0 47 e0 c7", "end": "e0 4f e0 cf", "bs": "0e 8e", "del": "e0 53 e0 d3", "enter": "1c 9c"}


def find_vboxmanage():
    for place in (os.environ.get("VBOX_DIR"), None, "E:/VirtualBox", "C:/Program Files/Oracle/VirtualBox"):
        exe = shutil.which("VBoxManage") if place is None else shutil.which("VBoxManage", path=place)
        if exe:
            return os.path.abspath(exe)
    sys.exit("vbox.py: can't find VBoxManage: set VBOX_DIR to VirtualBox's directory")


class Vbox:
    def __init__(self, work):
        self.exe = find_vboxmanage()
        self.work = work
        self.env = dict(os.environ, VBOX_USER_HOME=os.path.join(work, "home"))
        os.makedirs(self.env["VBOX_USER_HOME"], exist_ok=True)

    def manage(self, *args, check=True):
        r = subprocess.run([self.exe, "-q", *args], env=self.env, capture_output=True, text=True, errors="replace")
        if check and r.returncode != 0:
            raise RuntimeError(f"VBoxManage {' '.join(args)}:\n{r.stdout}{r.stderr}")
        return r

    def remove(self, name):
        self.manage("controlvm", name, "poweroff", check=False)
        # VirtualBox's own log of the run says how it ran the machine: kept beside the serial log
        vmlog = os.path.join(self.work, name, "Logs", "VBox.log")
        if os.path.exists(vmlog):
            shutil.copyfile(vmlog, os.path.join(self.work, name.replace("torch-", "") + "-vbox.log"))
        for _ in range(20):        # the VM's session takes a moment to let go of it
            if self.manage("unregistervm", name, "--delete", check=False).returncode == 0:
                break
            if "Could not find a registered machine" in self.manage("showvminfo", name, check=False).stderr:
                break
            time.sleep(0.5)
        shutil.rmtree(os.path.join(self.work, name), ignore_errors=True)    # its logs

    def type(self, name, line):
        """Type a line and Enter: text as it is, {name} as that key."""
        for part in re.split(r"(\{[a-z]+\})", line + "{enter}"):
            if part.startswith("{") and part[1:-1] in KEYS:
                self.manage("controlvm", name, "keyboardputscancode", *KEYS[part[1:-1]].split())
            elif part:
                self.manage("controlvm", name, "keyboardputstring", part)

    def run(self, image, fw, cpus, mem, timeout, lines=()):
        """Boot image; returns (serial log, whether the kernel reached its end)."""
        name = f"torch-{fw}"
        serial = os.path.join(self.work, f"{fw}.log")
        shot = os.path.join(self.work, f"{fw}.png")
        vdi = os.path.join(self.work, f"{fw}.vdi")
        self.remove(name)
        for f in (serial, shot, vdi):
            if os.path.exists(f):
                os.remove(f)
        self.manage("convertfromraw", image, vdi, "--format", "VDI")
        try:
            self.manage("createvm", "--name", name, "--ostype", "Other_64", "--basefolder", self.work, "--register")
            self.manage("modifyvm", name, "--memory", str(mem), "--cpus", str(cpus), "--chipset", "ich9",
                        "--ioapic", "on", "--firmware", fw, "--graphicscontroller", "vmsvga", "--vram", "32",
                        "--nic1", "nat", "--nictype1", "82540EM", "--audio-enabled", "off",
                        "--rtcuseutc", "on",
                        "--uart1", "0x3F8", "4", "--uartmode1", "file", serial)
            self.manage("storagectl", name, "--name", "SATA", "--add", "sata", "--controller", "IntelAhci")
            self.manage("storageattach", name, "--storagectl", "SATA", "--port", "0", "--device", "0",
                        "--type", "hdd", "--medium", vdi)
            self.manage("startvm", name, "--type", "headless")
            deadline = time.time() + timeout
            log, done = "", False
            lines, seen = list(lines), 0
            while time.time() < deadline and not done:
                time.sleep(0.5)
                if os.path.exists(serial):
                    with open(serial, errors="replace") as f:
                        log = f.read()
                    done = any(e in log for e in END)
                    at = log.find(PROMPT, seen)
                    if lines and not done and at >= 0:
                        seen = at + len(PROMPT)
                        self.type(name, lines.pop(0))
            time.sleep(1)           # let the last lines reach the file and the screen
            self.manage("controlvm", name, "screenshotpng", shot, check=False)
            if os.path.exists(serial):
                with open(serial, errors="replace") as f:
                    log = f.read()
            return log.replace("\r", ""), done
        finally:
            self.remove(name)
            self.manage("closemedium", "disk", vdi, "--delete", check=False)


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
    a = ap.parse_args()

    build = os.path.join(ROOT, "build", a.arch)
    work = os.path.join(ROOT, "build", "vbox")
    os.makedirs(work, exist_ok=True)
    image = os.path.join(work, "torch.img")
    mkimage.build(image, os.path.join(build, "torch"), [os.path.join(build, "root.tar")], a.cmdline,
                  limine_dir=os.path.join(ROOT, "third_party", "limine"))
    vbox = Vbox(work)
    failed = 0
    for fw in (["bios", "efi"] if a.fw == "all" else [a.fw]):
        try:
            log, done = vbox.run(image, fw, a.cpus, a.mem, a.timeout, a.type)
        except RuntimeError as e:
            print(f"FAIL  vbox {fw}: {e}")
            failed += 1
            continue
        sys.stdout.write(log if log.endswith("\n") or log == "" else log + "\n")
        problem = None
        if "Torch " not in log:
            problem = "no banner on the serial line"
        elif not done:
            problem = f"still running after {a.timeout:g} s"
        for pattern in a.expect:
            if problem is None and not re.search(pattern, log):
                problem = f"the log has nothing matching: {pattern}"
        print(f"{'FAIL' if problem else 'ok  '}  vbox {fw}{': ' + problem if problem else ''}"
              f"  (build/vbox/{fw}.log, {fw}.png)")
        failed += problem is not None
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
