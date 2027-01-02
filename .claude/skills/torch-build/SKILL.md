---
name: torch-build
description: Build Torch and run its tests. Use when compiling the kernel, running or fixing the QEMU transcript tests, adding a test case or kernel self-test, or re-recording expected output.
---

# Building and testing Torch

Run from the repository root. `make` on this host is `mingw32-make`, LLVM-MinGW's (`E:\LLVM-MinGW-UCRT\bin`, on the
`PATH`). The Makefile finds both LLVMs itself
(`E:\LLVM` compiles Torch, `E:\LLVM-MinGW-UCRT` the host's programs; docs/build.md, "The host as it is").

## The loop

```
mingw32-make                        # kernel, root.tar, torch.img, disk.img; warnings are errors
                                    # (no rule depends on the Makefile: after changing what a recipe is given,
                                    # mkroot.py's arguments say, remove build/ARCH/root.tar or the old one stays)
mingw32-make test                   # every case in tests/cases, QEMU, BIOS, 4 at a time (about 10 s)
mingw32-make test ONLY=trap_        # one case, or every case with that prefix
mingw32-make test-all               # BIOS and UEFI: required before a change is called done
mingw32-make budget                 # line budget (docs/design.md §6)
mingw32-make test-smp               # on 4 CPUs (SMP=n), BIOS, 2 at a time: after any change to the kernel
mingw32-make test ARCH=arm64        # the same cases on QEMU's virt (UEFI only); a case's own arm64 transcript is
                                    # tests/expected/arm64/NAME.out, written by UPDATE=1 only where it isn't x86's;
                                    # arch: x86_64 or arm64 in a case's header keeps it to one
mingw32-make test-vbox              # the same cases in VirtualBox, BIOS and EFI, 2 at a time: before a milestone is done
mingw32-make vbox                   # boot in VirtualBox, BIOS and EFI (tools/vbox.py)
mingw32-make hosttest               # Hearth's shared code, libfat, libregexp, libflate, libip, libsec, ed, diff, the text tools, as, ld and ec on the host, ASan+UBSan (SEEDS=n, 8 by default; minutes)
python tools/hosttest.py --dir build/hearth --root build/x86_64/root.tar --only ec      ec on Torch's Ember programs, both machines, and on tests/host/ec's wrong ones (seconds)
python tools/hosttest.py --dir build/hearth --root build/x86_64/root.tar --only make   Torch's make -n against GNU make's, on tests/host/make and on the Makefile, both machines (a minute)
python tools/hosttest.py --dir build/hearth --root build/x86_64/root.tar --only fat     libfat's alone (a minute);
                                    or hearth, net, sec, regexp, flate, gfx, prog (ed, diff, and grep, sed, sort and the rest: textcheck.py), rc (its functions printed and read back: rctest.c), part (disk/part on images: partcheck.py), sd (disk/sd on disks' answers made up: sdcheck.py), as (against clang)
python tools/fatck.py image [--at BYTES] [--list]   check a FAT file system in an image
python tools/crashtest.py           # Hearth in Torch: QEMU killed mid-write, booted again, checked (200 runs, ~30 min)
python tools/crashtest.py --runs 1 --seed N --keep   # one run again: disk and logs left in build/x86_64/crash/
python tools/usbsoak.py --seed 2    # USB devices plugged in and out at random, in use (200 turns, 4 CPUs, ~3 min): after any change to USB
python tools/crashtest.py --power   # the power cut instead: what the disk was not told to flush is lost (QEMU blklogwrites)
```

Hearth's code (`kernel/port/hearth/`) is built twice: into the kernel and for the host (`build/hearth/`: `mkhearth`,
`hearthck`, `hearthtest`), each with its own `hearthsys.h`. A change to it is done when the kernel builds *and*
`hosttest` passes. One failing seed is rerun alone: `build/hearth/hearthtest.exe SEED STEPS` (with
`E:\LLVM-MinGW-UCRT\x86_64-w64-mingw32\bin` on the `PATH` for the ASan DLL); it prints the phase and step it failed at.
Names the kernel defines as macros (`m`, `up`) can't be variables there.

Build output is long because every compile line is echoed; pipe through `grep -v "^clang --target"` or `tail` to see
only errors.

## When a case fails

The runner prints why: a wrong exit status, a missing `expect:` match, a timeout, or a transcript diff.

- The raw serial log is `build/x86_64/test/NAME-FW.log`; the compared transcript is the `.out` beside it.
- Status 33 is a clean end, 35 a panic, 124/"still running" a hang, anything else QEMU itself (a triple fault with
  `-no-reboot` ends QEMU with status 0 and an empty or cut-off log). For the last two go to the `torch-debug` skill.
- If the case has nothing to do with your change, look for a real bug before touching the expected file.
- BIOS passes and UEFI fails (or the reverse): the memory map, the framebuffer address and what the firmware left
  behind differ. Something is depending on one of them.

## Re-recording

```
mingw32-make test ONLY=name UPDATE=1
git diff tests/expected/
```

Only after reading the diff and being able to say why each line changed. Say it in `docs/log.md` or the commit.

The user's guide quotes transcripts (every `guide_*` case, and a few others such as `audio_hda`). `make test` ends
with `tools/guidecheck.py`, which names each block of `docs/userguide/users guide.md` that no longer matches its
`.out`: copy the re-recorded lines into that block, and fix the prose around it if what Torch does has changed.
`mingw32-make guide` runs the check alone.

## Writing a case

A case is `tests/cases/NAME` (no extension); its expected transcript is `tests/expected/NAME.out`.

```
# NAME: one line saying what this proves, and the milestone (N1).
cmdline: root=rom test=null         kernel command line (default: root=rom test=exit)
qemu: -smp 2 -m 256M                extra QEMU options (default 1 CPU, 512M)
exit: 35                            status QEMU must end with (default 33)
reboot: yes                         a reset restarts the machine; the transcript is the last boot's
fw: bios                            only on this firmware (default: both)
vm: qemu                            only in QEMU: the transcript shows QEMU's hardware (a PCI list); test-vbox skips it
timeout: 60
expect: torch:   [0-9a-f]{16} nullwrite\+0x      regex the raw log must match; may repeat
clock: 60                           the kernel's "torch: time N" must be within 60 s of the host's clock
disk: 1M                            a fresh raw disk, QEMU's drive disk0 (qemu: -device virtio-blk-pci,drive=disk0);
                                    sector n reads "sector n\n", dots, "\n" (tests/cases/sd_rw checks against it)
disk: 1M gpt                        the same with a GPT over it (or mbr; entries=N for a GPT), by tools/mkpart.py
disk: 1M ahci                       on AHCI port 1 instead (sdC1; no qemu: line needed); runs in VirtualBox too.
                                    test=sd disk=sdC1 runs sd_rw's checks on it. q35's boot disk is always sdC0
disk: 1M usb                        on USB (sdU0; usb: disk wanted); runs in VirtualBox too
usbhc: ehci                         the usb: controller is an EHCI, an ohci, or both (an EHCI with an OHCI companion); QEMU only
twin: virtio                        a second machine, b, its card and a's joined by a wire of their own (QEMU's dgram);
                                    no DHCP there: ipconfig -s. Transcript: a's, "--- b", b's; expect: sees both logs
serial: 2                           a second serial line (COM2; virt's second PL011), eia1 in Torch: \to 2 types what follows there,
                                    \to 1 at the first again. Transcript: the first's, "--- line 2", the second's; VirtualBox too,
                                    where a byte 0xff a second goes to a line waited at, so no eia1 as bytes there (login_two, uart_raw)
usb: kbd tablet                     an xHCI controller with these: kbd (no PS/2 one then) tablet mouse hub net disk
audio: hda                          QEMU's intel-hda + hda-duplex (a line out), VirtualBox's HDA (played to nothing);
                                    ac97: QEMU's and VirtualBox's AC97 (skipped on AArch64); virtio: virtio-sound-pci
                                    (skipped in VirtualBox)
sound: lib/sound/bell.wav 4         QEMU records it (wav backend): silence dropped, it must be that file of root.tar
                                    played 4 times, sample for sample, at volume 100 (QEMU's mixer is exact only
                                    there); QEMU's own 8 KB drops (trace hda_audio_overrun) are allowed. audio_hda
part: linux 100 599 hearth          one partition: type (esp data linux; hex byte for mbr), first, last, name;
                                    part: - [N] leaves entries empty (tests/cases/sd_gptnames)
hearth: 1 -n main                   mkhearth (build/hearth, host) into partition 1 (or "disk"), these options
                                    (-r root.tar is the build's); hearthck checks it after the run, so the case
                                    must `echo detach main > '#H/ctl'` before exit, or say:
fat: 1                              partition 1 (or "disk") holds a FAT file system after the run: fatck.py checks it;
                                    may repeat (fat_files)
tar: 1 lib/ lib/motd                partition 1 begins with a tar archive (gzipped or not) of just these after the run:
                                    Python's tarfile reads it, and what root.tar has too must be the same (os_tar)
mktar: 2 gnu gz                     partition 2 begins with an archive made by Python's tarfile: long names (pax or gnu),
                                    links, names with .. (torchrun.py's mktar(); os_tar)
hearthck: no                        left attached on purpose (a journal to replay: hearthck refuses it)
peer: 9p                            the host's end of a service (tools/netpeer.py): 9p serves a fresh share directory,
                                    which cmdline: devhost=10.0.2.2!{9p} mounts at /n/host (net_host; wants net: virtio)
share: build/hearth/ccshare         that directory's contents go in the 9P share too, made by a Makefile target in
                                    TESTHOST (cc_suites: inputs and the host's answers, compared on Torch with cmp -s);
                                    share@arm64: for one machine's own (ld_link: build/x86_64/ldshare, build/arm64/ldshare;
                                    cc_rebuild: build/ARCH/ccshare, tools/ccbuild.py's sources, rc script and host build)
kernel@x86_64: build/x86_64/ccshare/cc/host/torch   boot that kernel instead of the build's (cc_kernel: the cproc one
                                    ccbuild.py links); a missing one is the case's problem, not a skip; not with boot:
boot: disk                          boot from a disk made as disk.img is (tools/mkdisk.py: GPT, esp, hearth from
                                    root.tar) instead of torch.img; with cmdline: root=hearth:746f7263-6864-6973-6b00-
                                    000000000001 the root is on it (sdC0); hearthck checks it after, and fatck.py
                                    the ESP (disk_boot)
---
echo hello                          typed on the serial line at rc's next "% " prompt (cmdline: root=rom). An apostrophe
                                    (QBE's) starts an rc quote: rc waits for the line that ends it, and the case
                                    times out with "no prompt before" the next line
echo abd\x08c                       \xHH is that byte: \x08 backspace, \x1b[A up, \x15 ^U, \x12 ^R
\w500;                              wait 500 ms
\eq                                 typed without waiting for a prompt (at a command that is reading)
\k e c h o spc shift-a ret          keys on the PS/2 keyboard, after the next prompt (QEMU's key names)
\K q                                the same without waiting
\m 30 20 left                       move the mouse, with these buttons down
\plug usb-mouse,id=m2                a USB device plugged in (QEMU's device_add); \unplug m2. QEMU only, but \unplug disk
\hold a 900                          a key held down for 900 ms
\M 300 200 left                     the tablet there (qemu: -device virtio-tablet-pci), with these buttons down (wheel-up too)
\S 1024 768                         the screen's size, for \M
\p                                  wait for the next prompt and leave it: before \K, \M or \shot, after a typed line
\shot two                           the screen must become tests/expected/CASE.two.png (set the mode first: echo mode 1024 768 32 >/dev/fbctl)
\u waiting for ^C                   wait until a program has printed this (then ^C, \e... can be typed at it)
exit                                ends rc, and so the machine
\to b                               what follows is typed at the twin: (\to a: back); each waits for its own prompts,
                                    so \p before \to waits for the last command to end there (pair_two). After a ^C rc prompts twice:
                                    \u something only the next command prints, or later lines are typed a prompt early
\to 2                               the same for serial: 2's second line (\to 1: back)
--- boot disk                       the rest is typed at a second machine booted from the case's disk alone, once the
                                    first has ended (inst_disk, inst_free); its GPT's hearth and ESP are checked by
                                    hearthck and fatck after each boot
unreadable: 1M                      (a header) every read of the last 1M of the disk a machine boots from (boot: disk,
                                    or after --- boot disk) fails, by QEMU's blkdebug: a BIOS that can't reach a disk's
                                    end (Limine's boot sector's red 5). Writes work; VirtualBox ignores it (inst_disk)
losecx: yes                         (a header) a BIOS that loses CX in INT 13h AH=48h, as a laptop's does, by an option ROM:
                                    keep it on cases that boot what the image tools or inst wrote; UEFI, VirtualBox ignore it
```

A case typed at rc needs `cmdline: root=rom` (the default has `test=exit`) and ends with `exit`; process 1 is then
`/bin/init`, which prints the motd (`/lib/startup`) and runs `rc -i`. Every line typed ends with a newline: one
typed with `\e` at a program that ends before reading the newline (`\eq` at `keys`) leaves rc an empty line and an
extra prompt, after which the lines are typed one prompt early; a `\u` puts them back in step (`cons_ctl`). A line
that continues a command (rc's second prompt is two spaces) is typed with `\e`. Lines the console edited are compared as a terminal shows them (backspaces applied).
What moves with the build (a pid in `$apid`, `ps`'s memory column, a fault's `pc=`) stays out of the transcript:
test it with `~ $status 'pattern'*` or count lines (`ps | wc -l`).

A case that runs a user program has `cmdline: root=rom init=/bin/NAME`: that program is process 1, with `/dev/cons`
as fds 0, 1 and 2, and the machine ends when it does (`expect: torch: init ended: ok` checks it ended well). The test
programs (`cmd/calls.c`, `cmd/notes.c`) print only what's the same on every run: a fault's note loses its `pc=`
(and its `addr=` where the address is in the program), an await message its pid and times.

`/bin/torture` (`cmd/torture.c`, case `os_torture`) fills every table and reaches every limit, a section per area
(`torture procs fds pipes notes`, or `all`); a line starting `BAD` is a bug, and its status is `N bad`. A new
limit or table gets a test there: lower the limit in a child (limits only go down), reach it, check the error's
words, then check nothing leaked (`leak()` runs a test twice and compares `/dev/sysstat`'s free pages).
`python tools/vbox.py --cmdline root=rom --type 'torture all' --type exit` runs it in VirtualBox.

Rules (from docs/build.md, learned on Flare):

- The transcript is everything from the banner on, **minus lines starting `torch: `** (one
  printed in the middle of a program's line is cut out and the halves joined). Anything that varies between
  runs, machines or builds (addresses, sizes, times, counts of ranges) must be on a `torch: ` line, and is checked with
  `expect:` if it matters.
- Test well inside a limit, never on its edge.
- A program that prints many lines one write at a time is slow at rc in QEMU once the screen has scrolled (about a
  second a line: docs/log.md, 2026-11-22): run it as `prog | cat` in a case (`os_mount` does), or as `init=`.
- Wait for something to happen (a server ending) by polling, not with a fixed `\w`:
  ``for(i in 1 2 ... 20) if(! ~ `{ps | wc -l} 6) sleep 0.1`` (`os_srv`).
- A case that interrupts something must first wait until it has started (`read -m -n 6 /dev/kbd`, then `\w500;`,
  then the keys;
  or `\u` a line the program prints when it's ready).
- A key pressed on the PS/2 keyboard is released 40 ms later, which a busy host can make later still: wait (`\w300;`)
  before something that would see the release.
- Counts of ticks, or anything else a busy host can stretch, get a wide margin or a `torch: ` line: four QEMUs
  share this PC and an emulator delivers late ticks as one.
- A line the harness types is at most 240 bytes (Torch queues 256 keys at the console): put a long awk program in a
  file, a line at a time with `echo` (`ec_life`), and indent with spaces, not tabs.
- Typing into a Lantern window: write `/dev/kbd`'s lines (`d NAME CHAR`, `u NAME`; `space`, `tab`, `enter` by name)
  to `/n/lantern/kbd`, each write whole lines: Lantern takes each write's lines alone, so a line cut between two
  writes is refused (`awk` with `fflush()` per key: `ec_life`). A click is `m X Y 1` then `m X Y 0` to
  `/n/lantern/mouse`, in the screen's pixels: a window's inside starts at its ctl's `move` plus the frame's border
  across and border plus title down (`/n/lantern/ctl`'s `# frame`).

## User programs

`lib/libc/` is the C library (`include/u.h`, `include/libc.h`, `x86_64/start.S` and `syscall.S`, a stub per call);
each `cmd/NAME.c` becomes `/bin/NAME` in `root.tar`, linked static at 0x400000 by `lib/libc/x86_64/user.ld`. A new
system call needs its stub in `syscall.S` and its prototype in `libc.h`. Files in `root/` go into `root.tar` as they
are (`root/bin/script` is a `#!` test). User code is built with the kernel's warnings, plus `%r` allowed in print
formats; it may use SSE (the kernel saves the registers). After changing compiler flags, delete `build/x86_64/cmd`
and `build/x86_64/lib`: make doesn't notice flags.

A port (`lua`, `awk`, `qbe`, `cproc-qbe`) is third-party C built unchanged with `-w` against `lib/ape/include` (`APECFLAGS`), never libc's
headers, into `build/ARCH/ports/NAME/`, and linked `$(ULINK) --wrap=main ... $(APELIBS)` (libape, libm, libc, in that
order) into `PORTBIN`. A POSIX name that means something else in libc gets an asm label in ape's header
(`read` is `_ape_read`) and its body in `lib/ape/`, which reaches libc's own through `lib/ape/sys9.h` (`_READ`); a
failure there returns `_syserr()`, which sets `errno` from the error string. ape's own code is built with our warnings.
To check a port's answers against the host's: Git Bash has gawk, Python has C's formats and `math`. `/n/host`
(`qemu.py --devhost`) is read-only to Torch, so a script run there prints its answers on the serial line, between
markers, for a host script to compare; or, for many files, a case's `share:` puts the inputs and the host's answers
in its 9P peer's share and Torch `cmp -s`es its own (`cc_suites`). A port's own glue (a config.h, a missing header)
goes in `ports/NAME/`, never in `third_party/`. A host build of a port compared byte for byte with Torch's must use
what Torch's uses where the answer depends on it: QBE's depends on `qsort`'s ties, so the host's QBE links
`lib/libc/qsort.c`. Plan 9's `cpp` (`ports/cpp`) is a Plan 9 program on libc: its glue `libc.h` includes libc's own
as `<include/libc.h>` (`-Ilib/libc`).

## Kernel self-tests

What can only be tested inside the kernel is a branch in `kerneltest()` in `kernel/port/test.c`, chosen by
`test=NAME` on the command line; it runs in a kernel process (`ktest`), so it may sleep and use files. It either returns (status 33) or brings the kernel
down on purpose (status 35). Add the branch, add a case whose `cmdline:` selects it, record, read the result.
Use `volatile` and `__attribute__((noinline))` so the compiler can't optimise the deliberate mistake away, and
`no_sanitize("undefined")` when the mistake is for the CPU to catch: the kernel is built with UBSan (`DEBUG=1`, the
default; `mingw32-make clean` before building with `DEBUG=0`), which otherwise reports it first.

A memory test that compares "free pages before and after" must first reach a steady state: page tables for the vmap
region are made on demand and never freed (see `memtest()`).

To run one self-test in VirtualBox: `python tools/vbox.py --cmdline "root=rom test=mem" --expect "heap: ok"`.

## Adding source files

`kernel/port/*.c`, `kernel/x86_64/*.c` and `*.S` are picked up by wildcard. A driver in `kernel/drivers/` must be added
to `DRIVERS` in `mk/x86_64.mk`. Declare new portable functions in `kernel/include/port.h` under a comment naming their
file; anything an architecture must supply goes in `archfns.h`.
