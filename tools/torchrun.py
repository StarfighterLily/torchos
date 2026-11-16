#!/usr/bin/env python3
"""torchrun.py: the transcript tests (docs/build.md, "Testing").

    python tools/torchrun.py                     every case in tests/cases, BIOS
    python tools/torchrun.py --fw all            BIOS and UEFI
    python tools/torchrun.py --only os_rc        one case, or every case with that prefix
    python tools/torchrun.py --update            record tests/expected/NAME.out (read the diff first)

A case is tests/cases/NAME: a header, a line of ---, then what to type.

    # comment
    qemu: -smp 2 -m 256M        more QEMU options (default: 1 CPU, 512M)
    cmdline: root=rom test=exit the kernel's command line (this is the default)
    fw: bios                    only this firmware (default: whichever is asked for)
    timeout: 60                 seconds for the whole case (default 60)
    exit: 35                    the status QEMU must end with (default 33; 35 is a panic)
    reboot: yes                 a reset restarts the machine instead of ending QEMU; the
                                transcript is then the last boot's
    expect: torch: cpus \\d+     a regular expression the raw log must match; may repeat
    ---
    echo hello                  typed after the next "% " prompt
    \\w500;                      wait 500 ms
    ^C  ^D                      control keys, typed without waiting for a prompt
    \\ecat                       typed without waiting for a prompt (at a program, not the shell)

The transcript is what the serial line carried from the kernel's banner on,
without the lines beginning "torch: " (boot diagnostics, which differ between
machines and firmware). It must equal tests/expected/NAME.out, and QEMU must
end through isa-debug-exit with the case's status.

Each run leaves build/ARCH/test/NAME-FW.log (the raw serial log) and .out
(the transcript).
"""
import argparse
import concurrent.futures
import difflib
import os
import re
import shlex
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkimage
import qemu

ROOT = qemu.ROOT
PROMPT = "% "
BANNER = "Torch "


class Case:
    def __init__(self, path):
        self.name = os.path.basename(path)
        self.qemu = []
        self.cmdline = "root=rom test=exit"
        self.fw = None
        self.timeout = 60.0
        self.exit = qemu.EXIT_OK
        self.reboot = False
        self.expect = []
        self.script = []
        with open(path, encoding="utf-8") as f:
            lines = f.read().split("\n")
        body = False
        for line in lines:
            if body:
                if line != "":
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
                if key == "qemu":
                    self.qemu += shlex.split(value)
                elif key == "cmdline":
                    self.cmdline = value
                elif key == "fw":
                    self.fw = value
                elif key == "timeout":
                    self.timeout = float(value)
                elif key == "exit":
                    self.exit = int(value)
                elif key == "reboot":
                    self.reboot = value == "yes"
                elif key == "expect":
                    self.expect.append(value)
                else:
                    sys.exit(f"{path}: unknown header {key}")


def transcript(raw, last=False):
    """The part of a serial log that's compared: from the banner on, without diagnostics."""
    text = raw.replace("\r", "")
    # firmware may leave escape codes on the banner's line, before it
    at = text.rfind(BANNER) if last else text.find(BANNER)
    if at < 0:
        return ""
    return "\n".join(line for line in text[at:].split("\n") if not line.startswith("torch: "))


def type_script(q, case, deadline):
    """Type the case's lines, each after the prompt that follows the one before."""
    seen = 0
    for line in case.script:
        m = re.fullmatch(r"\\w(\d+);", line)
        if m:
            time.sleep(int(m.group(1)) / 1000)
        elif line in ("^C", "^D"):
            q.send(b"\x03" if line == "^C" else b"\x04")
        elif line.startswith("\\e"):
            q.send(line[2:].encode() + b"\n")
        else:
            seen = q.wait_for(PROMPT, seen, deadline)
            if seen < 0:
                return f"no prompt before: {line}"
            q.send(line.encode() + b"\n")
    return None


def run(case, fw, arch, update):
    """Run one case; returns (label, problem or None, detail)."""
    label = f"{case.name} ({fw})"
    build = os.path.join(ROOT, "build", arch)
    work = os.path.join(build, "test")
    os.makedirs(work, exist_ok=True)
    tag = f"{case.name}-{fw}"
    image = os.path.join(work, tag + ".img")
    mkimage.build(image, os.path.join(build, "torch"), [os.path.join(build, "root.tar")], case.cmdline,
                  limine_dir=os.path.join(ROOT, "third_party", "limine"))

    q = qemu.Qemu(image, arch, fw, smp=1, mem="512M", extra=case.qemu, workdir=work, reboot=case.reboot)
    deadline = time.time() + case.timeout
    try:
        q.start()
    except OSError:
        # QEMU died as it started: on this host, usually no memory for a large guest beside the other cases
        q.kill()
        os.remove(image)
        why = ""
        if os.path.exists(q.errlog):
            with open(q.errlog, errors="replace") as f:
                why = "".join("    " + line for line in f)
        return label, "QEMU didn't start", why
    try:
        problem = type_script(q, case, deadline)
        status = q.wait(max(deadline - time.time(), 0.1))
    finally:
        q.kill()
    raw = q.text()
    got = transcript(raw, case.reboot)
    with open(os.path.join(work, tag + ".log"), "w", encoding="utf-8", newline="\n") as f:
        f.write(raw.replace("\r", ""))
    with open(os.path.join(work, tag + ".out"), "w", encoding="utf-8", newline="\n") as f:
        f.write(got)
    os.remove(image)

    if problem is None and status is None:
        problem = f"still running after {case.timeout:g} s"
    if problem is None and status != case.exit:
        problem = f"QEMU ended with status {status}, not {case.exit}"
    if problem is None:
        for pattern in case.expect:
            if not re.search(pattern, raw):
                problem = f"the log has nothing matching: {pattern}"
                break
    if problem is not None:
        return label, problem, f"    the log is build/{arch}/test/{tag}.log\n"

    expected_path = os.path.join(ROOT, "tests", "expected", case.name + ".out")
    if update:
        with open(expected_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(got)
        return label, None, "recorded"
    if not os.path.exists(expected_path):
        return label, "no tests/expected file: look at the .out, then --update", ""
    with open(expected_path, encoding="utf-8") as f:
        expected = f.read()
    if got != expected:
        diff = difflib.unified_diff(expected.split("\n"), got.split("\n"), "expected", "got", lineterm="")
        return label, "the transcript differs", "\n".join("    " + d for d in diff) + "\n"
    return label, None, ""


def main():
    ap = argparse.ArgumentParser(description="run Torch's transcript tests in QEMU")
    ap.add_argument("--arch", default="x86_64")
    ap.add_argument("--fw", choices=["bios", "uefi", "all"], default="bios")
    ap.add_argument("--only", default="", help="a case's name, or a prefix of several")
    ap.add_argument("--update", action="store_true", help="record the expected transcripts")
    ap.add_argument("-j", type=int, default=min(4, os.cpu_count() or 1), help="cases at once")
    a = ap.parse_args()

    if not os.path.exists(os.path.join(ROOT, "build", a.arch, "torch")):
        sys.exit("torchrun.py: no kernel: build first")
    casedir = os.path.join(ROOT, "tests", "cases")
    cases = [Case(os.path.join(casedir, n)) for n in sorted(os.listdir(casedir)) if n.startswith(a.only)]
    if not cases:
        sys.exit(f"torchrun.py: no case named {a.only}*")
    fws = ["bios", "uefi"] if a.fw == "all" else [a.fw]
    jobs = [(c, fw) for c in cases for fw in fws if c.fw in (None, fw)]
    if a.update:
        # one recording per case: the transcript is the same on every firmware, or it's a bug
        jobs = [(c, fw) for c, fw in jobs if fw == fws[0]]

    failed = 0
    with concurrent.futures.ThreadPoolExecutor(a.j) as pool:
        for label, problem, detail in pool.map(lambda j: run(j[0], j[1], a.arch, a.update), jobs):
            if problem is None:
                print(f"ok    {label}" + (f"  {detail}" if detail else ""))
            else:
                failed += 1
                print(f"FAIL  {label}: {problem}")
                sys.stdout.write(detail)
    print(f"{len(jobs) - failed} passed, {failed} failed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
