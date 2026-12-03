#!/usr/bin/env python3
"""usbsoak.py: USB devices plugged in and out of Torch at random, in QEMU, while programs use them.

    python tools/usbsoak.py [--turns 200] [--seed 1] [--smp 4] [--hc xhci|ohci|both] [--keep]

A hub, and behind it or beside it keyboards, mice, network adapters and a
disk, come and go every few hundredths of a second to a second, some before
they have been looked at. Meanwhile a shell reads what there is: every
device's ctl and descriptors, the disk's data and pings by whichever
adapter, processes being killed in the middle of a transfer. At the end
all of it is unplugged, and what there was at the beginning must be all
there is: no driver still running, no device in /dev/usb, the memory back.
A panic, a report of UBSan's, or silence, fails.
"""
import argparse
import os
import random
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkimage
import qemu

ROOT = qemu.ROOT

# the controller, called xhci whatever it is: both is an EHCI with an OHCI for its companion
HCS = {"xhci": ["qemu-xhci,id=xhci"], "ohci": ["pci-ohci,id=xhci,num-ports=4"],
       "both": ["ich9-usb-ehci1,id=xhci", "pci-ohci,masterbus=xhci.0,firstport=0,num-ports=6"]}

# what the shell runs while things come and go: each is started, and again when it has ended
WORK = [
    "fn w0 { for(d in /dev/usb/[0-9]*){ cat $d/ctl $d/desc | wc >/dev/null } }",
    "fn w1 { wc /dev/sdU*/data }",
    "fn w2 { ping -q -n 5 -i 20 10.0.2.2 }",
    "fn w3 { usb/probe -v | wc >/dev/null }",
    "fn w4 { read -m -n 2 /dev/usb/new >/dev/null & sleep 0.2; kill read }",
    "fn w5 { cat /dev/usb/*/ep1in >/dev/null & sleep 0.3; kill cat }",
    "fn w6 { for(d in /dev/sdU*/ctl) echo writable >$d; for(d in /dev/sdU*/data) cp /bin/rc $d }",
    "fn w7 { ipconfig -s 10.0.2.15/24 -g 10.0.2.2 /net/etherU0 }",
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--turns", type=int, default=200)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--smp", type=int, default=4)
    ap.add_argument("--hc", choices=list(HCS), default="xhci", help="the controller")
    ap.add_argument("--keep", action="store_true", help="print the whole serial log")
    a = ap.parse_args()
    rnd = random.Random(a.seed)
    build = os.path.join(ROOT, "build", "x86_64")
    work = os.path.join(build, "test")
    os.makedirs(work, exist_ok=True)
    tag = f"usbsoak-{a.hc}-{a.seed}"
    image = os.path.join(work, tag + ".img")
    disk = os.path.join(work, tag + "-disk.img")
    mkimage.build(image, os.path.join(build, "torch"), [os.path.join(build, "root.tar")], "root=rom nonet",
                  limine_dir=os.path.join(ROOT, "third_party", "limine"))
    with open(disk, "wb") as f:
        f.truncate(8 << 20)
    extra = []
    for d in HCS[a.hc]:
        extra += ["-device", d]
    for i in range(3):
        extra += ["-netdev", f"user,id=n{i}"]
    for i in range(3):
        extra += ["-blockdev", f"driver=file,filename={disk},node-name=f{i},locking=off"]
    q = qemu.Qemu(image, smp=a.smp, mem="512M", extra=extra, workdir=work)
    q.start()
    problem = None
    seen = 0

    def prompt(timeout=60):
        nonlocal seen
        seen = q.wait_for("% ", seen, time.time() + timeout)
        return seen >= 0

    def ask(line, timeout=60):
        """What a line printed, if a prompt comes after it."""
        nonlocal seen
        start = seen
        q.send(line.encode() + b"\r")
        if not prompt(timeout):
            return None
        return q.text().encode()[start:seen].decode(errors="replace")

    def state():
        """Pages free, processes, and what's plugged in, once things are quiet."""
        out = ask("sleep 3; cat /dev/sysstat; ps | wc; ls /dev/usb; ls /dev | wc")
        if out is None:
            return None
        pages = re.search(r"memory pages \d+ free (\d+)", out)
        return int(pages.group(1)), out

    try:
        if not prompt():
            sys.exit("usbsoak.py: no prompt:\n" + q.text())
        for w in WORK:
            ask(w)
        # a first device, so that what's only ever made once has been
        q.plug("usb-hub,id=h,bus=xhci.0,port=4")
        q.plug("usb-mouse,id=m0,bus=xhci.0,port=4.1")
        q.plug("usb-net,id=e0,netdev=n0,bus=xhci.0,port=4.2")
        q.plug("usb-storage,id=d0,drive=f0,bus=xhci.0,port=1")
        ask("sleep 2; w0; w1; w2; w3; w7; w2")
        for d in ("h", "d0"):
            q.unplug(d)
        before = state()
        ask("fn bg { for(i in `{walk /bin | read -n 40}){ $1 >/dev/null >[2]/dev/null; sleep 0.05 } }")
        for w in range(len(WORK)):
            ask(f"bg w{w} &")
        there = {}                  # port: id
        n = 0
        for turn in range(a.turns):
            n += 1
            ports = ["1", "2", "3", "4", "4.1", "4.2", "4.3", "4.1.1"]
            p = rnd.choice(ports)
            if p in there:
                q.unplug(there[p])
                for k in [k for k in there if k == p or k.startswith(p + ".")]:
                    del there[k]
            elif "." in p and there.get(p.rsplit(".", 1)[0], "")[:1] != "h":
                continue
            else:
                kind = "h" if p == "4" else rnd.choice("kmmehd" if p != "4.1.1" else "kme")
                spec = {"k": "usb-kbd", "m": "usb-mouse", "h": "usb-hub", "e": f"usb-net,netdev=n{rnd.randrange(3)}",
                        "d": f"usb-storage,drive=f{rnd.randrange(3)}"}[kind]
                if q.plug(f"{spec},id={kind}{n},bus=xhci.0,port={p}") is None:
                    there[p] = f"{kind}{n}"
            time.sleep(rnd.choice([0.02, 0.05, 0.1, 0.3, 0.6, 1.0]))
            if not q.running():
                problem = f"it ended at turn {turn}"
                break
        for p in [p for p in there if "." not in p]:
            q.unplug(there[p])
        if problem is None:
            if ask("sleep 1; wait", 240) is None:
                problem = "it doesn't answer"
            else:
                ask("sleep 2; kill cat read wc; wait")
                after = state()
                if before is None or after is None:
                    problem = "it doesn't answer"
                else:
                    print(f"pages free: {before[0]} before, {after[0]} after")
                    if before[0] - after[0] > 300:
                        problem = "memory has gone"
                    if re.search(r"^\d+/", after[1], re.M):
                        problem = "there's a device that isn't there"
                    ps = ask("ps") or ""
                    if re.search(r" (kb|mouse|hub|disk|ether)\s*$", ps.replace("\r", ""), re.M):
                        problem = "a driver of something that's gone:\n" + ps
                ask("cat /dev/usb/ctl /dev/sdctl")
    finally:
        log = q.text().replace("\r", "")
        q.kill()
        for f in (image, disk):
            try:
                os.remove(f)
            except OSError:
                pass
    for bad in ("panic:", "ubsan:"):
        if bad in log:
            problem = bad
    with open(os.path.join(work, tag + ".log"), "w", encoding="utf-8", newline="\n") as f:
        f.write(log)
    if a.keep:
        print(log)
    if problem:
        sys.exit(f"usbsoak.py: seed {a.seed}: {problem} (build/x86_64/test/{tag}.log)")
    print(f"seed {a.seed}: {a.turns} turns, {len(re.findall(r'torch: usb [0-9]+: gone', log))} devices came and went")


if __name__ == "__main__":
    main()
