# Torch

A 64-bit operating system for real hardware: Sixth Edition Unix's plainness with Plan 9's interfaces, in C17, booted by
Limine. `docs/` is the specification; the code implements it milestone by milestone (`docs/roadmap.md`, N0–N14).
`docs/log.md` says what is actually built so far and what was learned. Read its last entry before starting work.

## Commands

The host is Windows; `make` is `mingw32-make`. Run everything from the repository root.

```
mingw32-make                    build: build/x86_64/torch (kernel), root.tar, torch.img (live), disk.img (GPT, root on Hearth)
mingw32-make iso                build/x86_64/torch.iso (builds xorriso with Cygwin the first time); run-iso boots it
mingw32-make run-disk           boot disk.img in QEMU (it keeps what's written: delete it and make for a fresh one)
mingw32-make test               transcript tests in QEMU, BIOS        ONLY=name-or-prefix   UPDATE=1 to record
mingw32-make test-all           the same on BIOS and UEFI: run before calling anything done
mingw32-make test-smp           the same cases on 4 CPUs (SMP=n): after any change to the kernel
mingw32-make ARCH=arm64         the same for AArch64 (build/arm64/: torch.img for UEFI, Image for Linux's boot protocol)
mingw32-make test ARCH=arm64    the cases on QEMU's virt by UEFI; tests/expected/arm64/NAME.out where AArch64 differs
mingw32-make budget             line counts against docs/design.md §6
mingw32-make guide              the user's guide's sessions against their transcripts (test and test-all end with it)
mingw32-make test-vbox          the same cases in VirtualBox, BIOS and EFI (ONLY= too): before a milestone is done
mingw32-make vbox               boot in VirtualBox (BIOS, EFI): serial logs and screens in build/vbox
mingw32-make hosttest           TCP's engine, Hearth's shared code, libfat, libregexp, libflate, libgfx, libip, libsec, USB's descriptors, ed, diff, `make` (`tools/makecheck.py`), the text tools, `disk/part` (`tools/partcheck.py`), `disk/sd` (`tools/sdcheck.py`), rc's functions as text (`rctest`), as, ld, ar, nm and ec on the host, ASan+UBSan, then the userland by cproc (ccbuild --check; minutes)
python tools/ascheck.py --as build/hearth/as.exe --qbe build/hearth/qbe.exe     as against clang's assembler, byte for byte, both machines (--machine arm64, --keep DIR; 7 minutes)
python tools/ldcheck.py --ld build/hearth/ld.exe     ld against ld.lld, byte for byte: every program the build links, both machines built (--only NAME|cases, --keep DIR, --ar build/hearth/ar.exe: ar against llvm-ar too; hosttest runs it)
mingw32-make build/x86_64/ccshare/cc/stamp      N14's proof, the host's half: the userland by cproc's passes (tools/ccbuild.py), and the rc build Torch runs in cc_rebuild (--check build/hearth: Torch's as, ar and ld on the host to make what LLVM's do; --keep: the assembly)
python tools/crashtest.py       Hearth in Torch, QEMU killed mid-write and booted again: 200 runs (--runs, --seed, --keep)
python tools/crashtest.py --power     the same, the power cut instead: what the disk wasn't told to flush is lost (10 runs)
python tools/qemu.py --headless --timeout 20 --shot build/shot.png      boot, print the serial log, save the screen
python tools/qemu.py --headless --type "echo hi" --type exit             type at rc (4 CPUs unless --smp says)
python tools/qemu.py --headless --cmdline "root=rom debug=step"   a key before each step of the boot (debug=early: bars); acpi=off: no AML
python tools/qemu.py --headless --smp 1 --cmdline "root=rom test=null"  boot with another kernel command line
python tools/usbsoak.py --seed 2 [--hc both|ohci]    USB devices plugged in and out at random while programs use them (4 CPUs, 200 turns; after any change to USB)
python tools/qemu.py --accel whpx        with the host's acceleration (Hyper-V here): for measuring speed; the tests are emulated
python tools/qemu.py --arch arm64 --headless --cmdline "root=rom test=exit"     QEMU's virt, EDK2, Limine
python tools/qemu.py --arch arm64 --linux --headless --type exit    the Image by QEMU's -kernel (root.tar the initrd), no firmware
python tools/qemu.py --serial2 2323      a window, and a second serial line (eia1) for a terminal program to call at 127.0.0.1:2323
python tools/qemu.py --devhost           with build/share of the host's at /n/host (qemu.py has a network card; tests only if the case says net:)
python tools/netpeer.py                 the host's end of the network tests, by hand: Torch reaches it at 10.0.2.2!PORT
python tools/mktlscerts.py              the TLS services' certificates in tests/tls/ made again (they're kept; its root is http's /ca.pem)
python tools/vbox.py --cmdline root=rom --type "echo hi" --type exit     type at rc in VirtualBox
python tools/vbox.py --image build/x86_64/disk.img --type exit          boot disk.img in VirtualBox (BIOS, EFI)
```

With no `test=` on its command line the kernel runs `/bin/init`, which runs `/lib/startup` and then `rc -i` on the
console (a `% ` prompt on the screen and the serial line); `exit` or Ctrl+D at rc ends the machine.
`init=/bin/calls` makes that program process 1 (the machine ends when it does):
`python tools/qemu.py --headless --cmdline "root=rom init=/bin/calls"` runs the user-mode tests by hand.

The userland: `lib/libc` (with `fcall.h`, 9P messages), `lib/libbio`, `lib/lib9p` (file servers), `lib/libthread`
(procs, threads, channels: a program using it defines `threadmain`), `lib/libhearth` (Hearth's shared code built for
programs: `mkhearth`, `hearthck`), `lib/libfat` (FAT: `fatfs`, `mkfat`), `lib/libregexp` (`ed`), `lib/libflate` (`gzip`, PNG), `lib/libip` (addresses, ndb, DNS's and DHCP's messages), `lib/libgfx` (images, fonts, PNG, a graphical program's window), `lib/libdisk` (disks and their GPTs: `disk/part`, `inst`), `lib/libusb` (USB devices through `#u`, HID, NCM; `kernel/port/usb/desc.c` is its too), `lib/libsec` (Monocypher's crypto, from `third_party/monocypher`, and the Noise handshakes; `seccheck()` the published answers; `tlsclient`, TLS 1.2 by BearSSL from `third_party/bearssl`, for `hget https://` and the `tlsclient` program); a program is `cmd/NAME.c`, or every `.c` in `cmd/NAME/` (rc), but `cmd/usb/` and `cmd/disk/` are a program a file (`usb/start`, `disk/part`).
Ports (`lua`, `awk`) are built unchanged from `third_party/` against `lib/ape` (POSIX over libc: its own headers in
`lib/ape/include`, the calls whose meaning differs under `_ape_` asm labels, `errno` from the error string; ape(2),
design.md D17) and `lib/libm` (musl's mathematics), linked `--wrap=main`; awk's parser is made by byacc on the host
(`tools/mkawk.py`). The C compiler's passes (N14, D18) are `cpp` (Plan 9's, `third_party/cpp`, on libc with
`ports/cpp`'s glue), `cproc-qbe` and `qbe` (on ape), run by `cproc`, cproc's driver (`ports/cproc/config.h`), then `as` (`cmd/as/`, Torch's own, for x86-64 and AArch64 (`-t`), its objects the same bytes as `clang -c` makes, which `tools/ascheck.py` checks), then `ld` (`cmd/ld/`, Torch's own, its programs the same bytes as `ld.lld` with `user.ld` makes, which `tools/ldcheck.py` checks; `ld_link` on Torch from `build/ARCH/ldshare`, `share@ARCH:`), and `ar` (`cmd/ar.c`, `llvm-ar rcs`'s bytes), and `nm` (`cmd/nm.c`, `llvm-nm`'s lines); cproc, QBE and cpp are built from `build/src/cproc`, `build/src/qbe` and `build/src/cpp`, `third_party/`'s with `ports/NAME/torch.diff` applied by `tools/patch.py` (edit a copy, make the diff again: never `third_party/`), and cproc's driver gives cproc-qbe `-s` (no GOT); `cc_rebuild` is N14's proof (the userland and the kernel rebuilt on Torch, each library, program and kernel link compared with the host's cproc build, `tools/ccbuild.py`; the kernel's symbol table there by `nm -n` and `tools/mksyms.awk`; `cc_kernel` boots the host's cproc kernel, a case's `kernel:` header), the kernel's inline assembly being calls to `cpu.S` and its atomics calls to `atomic.S`, linking `cproc -o`'s programs as ape's (`--wrap=main -l ape -l m -l c`) from `/$objtype/lib` (`start.o` and every library, which `mkroot.py` strips as it does `/bin`), with the headers in `/sys/include` and ape's (its own `stddef.h`, `stdint.h`, `limits.h`...) in
`/sys/include/ape` (`mkroot.py`'s `dest=path`); `cc_suites` runs QBE's and cproc's own tests on Torch from the
host's `build/hearth/ccshare` (`tools/ccshare.py`; a case's `share:` puts a directory in its 9P peer's share), the
host's QBE built with Torch's `qsort`, since how ties are ordered changes QBE's output, and reading floats as ape does (`tools/hostlib/qbefloat.c`: MinGW's `nan` is other bits).
`make` (`cmd/make/`, make(1), D21) reads the part of GNU make's language our own Makefile uses and refuses the rest with the
line; on Torch the Makefile takes `mk/torch.mk` (cproc, `as`, `ld`) where the host takes `mk/host.mk` and `mk/hostrules.mk`
(images, tests, generated source: the host's alone). `make_torch` unpacks `build/ARCH/src.tar` (`tools/mksrc.py`) and builds
Torch with it, each file compared with the host's cproc build. **The Makefile must stay in that language**:
`tools/makecheck.py` (hosttest's `make`) compares our `make -n` with GNU make's, on it and on `tests/host/make/`.
`ec` (`cmd/ec/`, ec(1), D19) is Ember's compiler ([docs/ember.md](docs/ember.md)): Torch's own front end in C, run as
cproc is (`cpp`, its own pass writing QBE's language, `qbe`, then `naked` functions and file-scope `asm` appended to
QBE's assembly by `asm.c`, `as`, `ld`); the host's `build/hearth/ec.exe` (ASan+UBSan, `PROG_HOSTJMP`: the host's
`setjmp`) runs `-emit-qbe` on a `.i` from the host's cpp (hosttest's `ec`: `root/sys/src/ember/test/*.em`, which
`ec_lang` runs on Torch, and `tests/host/ec/`, which it must refuse); `ec_life` types `/sys/src/ember/life.em` into
Lantern by `/n/lantern/kbd`. `/tmp` is a `ramfs`
that `/lib/startup` mounts; with a network card it starts `dns`, `cs`, `ipconfig` and `timesync` too (the word `nonet` on the command line stops it).
Ash (`cmd/ash/`, ash(8)) keeps snapshots: `ash -a FILE format`, `ash -a FILE snap -t TREE`, `ash -a FILE serve` (`/n/ash/YYYY/MMDD/` then the
tree's own path), `ash -a FILE prune -k 'daily 30, weekly 52'` (`-x N` stops where a crash would), `ash snap -r MACHINE` (a
paired machine's arena: `seal` runs `ash store`), and `yesterday`; cases step the clock with `echo SECONDS >/dev/time`
(`ash_month`). `cron` (`/lib/cron`, `/adm/cron`, UTC) is started by `/lib/startup` in every boot: a case that runs its
own kills it first (`cron_run`). `export -n` and newns(1) read their namespace file before the namespace is new (`root_newns`). rc gives children its functions as text in `/env/fn#NAME`, printed from the tree by `cmd/rc/text.c`: a change to rc's grammar changes that and `tests/host/rctest.c` (hosttest's `rc`) too. `<{cmd}` is `/fd/N`, `#d` (`devdup.c`); `$home/lib/profile` is every interactive rc's start-up file (D20). The text tools (`grep sed sort uniq head tail tee tr cut seq xd fmt join`, `cmd/NAME.c`; `grep` and `sed` on libregexp) and `cal` are checked on the host against Python's models (`tools/textcheck.py`, hosttest's `prog`) and on Torch by `text_tools` (`cal`, `mtime`, `slay`, `time`, `newns`, `cpuinfo` and `sysinfo`, an rc script, by `more_tools`).
`play /lib/sound/bell.wav` plays through `#A` (`kernel/drivers/hda.c`, `virtio-sound.c`, `ac97.c` (x86 only); a case says `audio: hda`,
`ac97` or `virtio`, and `sound:` to have QEMU record it and compare it sample for sample).
`login eia1 &` is a shell on a second serial line (login(8), `/adm/serial` at boot): `#t` (`devuart.c`) has each line's bytes (`eia1`) and its
terminal (`eia1cons`, a `Tty` of `tty.c`'s); a case's `serial: 2` and `\to 2` type there.
`lantern &` at rc starts the window system (`cmd/lantern/`): the shell on the serial line goes on, and drives it through `/n/lantern`
(`echo new ls >/n/lantern/new`, `cat /n/lantern/1/text`, `echo m 100 50 4 >/n/lantern/mouse`). `wintest` checks and times it.

Skills in `.claude/skills/` have the detail: `torch-build` (build, test, writing cases), `torch-run` (booting and
looking), `torch-debug` (faults, hangs, lldb), `torch-milestone` (how a milestone is done). Use the `kernel-reviewer`
agent to review kernel changes against the design.

## Layout

```
docs/            the specification. design.md first (decisions D1–D16), then kernel.md, files.md, abi.md...
                 userguide/users guide.md: the user's guide to Torch as built, its sessions quoted from tests/cases/guide_*
kernel/port/     portable kernel. Never includes an architecture's headers. ip/ is the network (#I): tcb.c, TCP's engine, knows no
                 kernel and is built for the host's test too. usb/ is USB (#u); desc.c, its descriptors, is shared with libusb
kernel/x86_64/   one architecture: boot path, traps, MMU; uacpi.c (what uACPI asks for) and aml.c (what's asked of it)
kernel/arm64/    the other (N11): head.S (the Linux Image's entry) entry.S boot-limine.c boot-linux.c, dtb.c (the device tree), gic.c
kernel/drivers/  one file per driver; listed per architecture in mk/ARCH.mk
kernel/include/  u.h (types) lib.h (print, mem*, str*) port.h (portable data and functions) archfns.h (what an
                 architecture must provide)
lib/libc/        the C library for programs; cmd/ a program per file, built into root.tar's /bin
lib/ape/         POSIX for ports (include/ its headers; sys9.h how its code reaches libc's own calls); lib/libm/ musl's math's glue
mk/              ARCH.mk (what an architecture adds), host.mk and hostrules.mk (the build on the host), torch.mk (on Torch)
tools/           host tools in Python: mksrc (src.tar) mkimage (torch.img) mkdisk (disk.img) mkpart (GPT, MBR) mkiso mkxorriso mkroot mklimine (Limine's files for /lib/limine) mkawk (awk's parser, by byacc) mkar mkfont mksyms qemu torchrun budget guidecheck (the user's guide against its transcripts)
                 hosttest (fatck regexpgen flatecheck gfxcheck progcheck textcheck partcheck) mksubfont netpeer u9srv netlog; in C tools/hearth/ (mkhearth, hearthck, the host's hearthsys.h: Hearth's code is shared) and
                 tools/hostlib/ (u.h, libc.h: Torch's libraries built for the host's tests; prog.h: its programs)
tests/cases/     transcript tests; tests/expected/ their recorded output; tests/host/ tests built for the host
root/            files that go into root.tar as they are
ports/           what a port in third_party/ needs besides its own code: QBE's config.h, cpp's libc.h and stdio.h glue
third_party/     uacpi/ (in the kernel, without UBSan or our warnings) monocypher/ and bearssl/ (in libsec, the same way) cacert/ (Mozilla's roots, curl's PEM: /lib/tls/roots) limine/ (binary release) fonts/ (Spleen, unifont/, adobe-75dpi/)
                 musl/ (its math: libm) dtoa/ (ape's printf and strtod) lua/ awk/ qbe/ cproc/ cpp/ (the ports) byacc/ (a host tool, for awk). Not ours: don't edit. README has versions and licences
build/           everything generated
```

## Rules that aren't obvious from the code

- **The docs lead.** Changing a decision means editing `docs/design.md` first, then the code. If the code must differ
  from a doc, fix the doc in the same change and say so in `docs/log.md`.
- **`port/` is portable.** Anything that touches a register, a port or a page-table bit goes in `kernel/x86_64/`
  behind a function declared in `archfns.h`.
- **Transcripts compare behaviour, not addresses.** Lines beginning `torch: ` are boot diagnostics (they vary by
  machine, firmware and build) and the harness drops them; everything else printed is compared exactly. Put anything
  with an address, size or time on a `torch: ` line, and check it in a case with `expect:` (a regex) instead.
- **The user's guide says what is true today.** A change a user can see (a program, a file, an output, a limit, a
  *not yet* that's now built) updates `docs/userguide/users guide.md` in the same change, its sessions quoted from
  recorded transcripts; the `torch-milestone` skill ("Done means") has how.
- **Never re-record a transcript without reading the diff.** A case that fails after an unrelated change usually means
  a real bug (docs/build.md, "Rules from Flare's tests").
- **A kernel fault is a panic with a backtrace**; if QEMU just resets or hangs with no output, see `torch-debug`.
- **Types**: `u8 u16 u32 u64`, `uintptr` (addresses), `usize` (sizes), `vlong`/`uvlong`; there is no `ulong`.
  `print` takes C's printf verbs and the compiler checks them: `%llu`/`%llx` for `u64`, `%lx`/`%p` for `uintptr`.
- **Style** is Plan 9's: tabs, `if(x)` with no space, the return type on its own line above the function name, short
  functions, `nil`, enums for constants, no clever macros. Comments say why, and what hardware expects; each file
  starts with a comment saying what it is.
- **The kernel is built with UBSan** by default (`DEBUG=1`): a report is `ubsan: what` and a `torch:` line with the
  place, and it is a bug to fix, not noise. A self-test that makes a mistake on purpose for the CPU to catch
  marks its function `no_sanitize("undefined")`.
- **Third-party things that end up in an image** bring their licence: `third_party/README` and `tools/licences.py` (docs/build.md, "Licences").
- **Warnings are errors** (`-Wall -Wextra -Werror`). Don't silence one with a cast you can't explain.
- **Makefile recipes are plain program invocations** (no shell syntax), so the build works from Git Bash, PowerShell
  and cmd alike. Anything more goes in a `tools/*.py`.
- **The budget is real**: `kernel/port/` 30,000 lines, each architecture 8,000 (`mingw32-make budget`).

## Host quirks (Windows)

- Tools (docs/build.md, "The host as it is"): two LLVM 23.1.7s. `E:\LLVM` (the official release, not on the
  `PATH`) compiles Torch; `E:\LLVM-MinGW-UCRT` (on the `PATH`) builds the host's programs (its ASan and UBSan
  runtimes are the only ones for MinGW here) and has `mingw32-make`, `llvm-symbolizer`, `llvm-objdump` and the
  `lldb` to use, so `clang` by name is LLVM-MinGW's. The Makefile finds both itself (`LLVM_DIR`, `LLVM_MINGW_DIR`
  override) and hands their tools to the `tools/*.py` that need one: a tool script never runs `clang` or `llvm-*`
  from the `PATH`. If `mingw32-make` isn't found, the shell predates the `PATH` (2026-12-06): restart the editor. Neither `E:\LLVM\bin\lldb` (it needs Python's own
  directory on the `PATH` for `python3.dll`) nor `E:\mingw64-ucrt`'s gdb (no AArch64) is the one to use.
  QEMU is in `E:\qemu` (`tools/qemu.py` finds it;
  `QEMU_DIR` overrides). VirtualBox is in `E:\VirtualBox` (`tools/vbox.py` finds it; `VBOX_DIR`
  overrides). Python is 3.15, from the Python install manager. There is no `mtools`, which is why the image is a raw
  disk made by `tools/mkimage.py`.
- xorriso (for `make iso`) is built from `third_party/xorriso-1.5.8` by `tools/mkxorriso.py` with Cygwin's gcc
  into `build/host/`, which `make clean` keeps. Cygwin is in `E:\cygwin64` (`CYGWIN_DIR` overrides) with only its
  runtime now, enough to run that `xorriso.exe` but not to build it again: **don't delete `build/host`**. It is a
  Cygwin program: run it through `mkxorriso.run()` or with Cygwin's `bin` on the `PATH`, and give it relative paths,
  not `E:\...`. From Git Bash a lone `/` argument is rewritten to Git's directory before xorriso sees it.
- **A 0-byte `.exe` "runs" in Git Bash**: bash takes it for an empty script and exits 0 with no output. When a tool
  prints nothing at all, check its size before believing it (an earlier LLVM in `E:\LLVM` had lost `clang.exe` so).- In the Bash tool, `\\` inside a command (heredocs included) arrives as a single `\`, and a heredoc holding an
  apostrophe can fail to parse. A Python script given in a heredoc loses its backslashes too (`'\\''` became `''`). Don't patch source that contains backslashes (every C string with `\n`) with a
  shell heredoc or `sed`: use the Edit tool, or Write a script file and run that.
- Python on Windows writes `\r\n` unless told not to, and in cp1252: a script that rewrites a source file opens it
  with `newline='', encoding='utf-8'` (the docs hold UTF-8; one `×` written without it made `docs/log.md` invalid). The Edit and Write tools are safer than a script for anything small.
- At most about 6 GB of host memory is free, sometimes 3: four QEMUs with large `-m` at once don't all start
  (`torchrun.py` runs such a case again alone).
- VirtualBox here runs on Hyper-V (no VT-x of its own): time in it is unsteady, and it is the machine that finds
  what QEMU forgives. With several CPUs all its timers stop while its **last** CPU is busy: give it one more than
  Torch uses (`--cpus 4 --cmdline "root=rom cpus=3"`; `torchrun.py` does it for `cpus:` cases). `build/vbox/FW-vbox.log` is VirtualBox's own log of a run.
- QEMU's `screendump` pads a PPM's rows to 4 bytes (`ppm_to_png` allows for it): a picture skewed at an odd width was that, not the kernel.
- **No file may be called `con`, `aux`, `nul`, `prn`, `com1`...**: Windows opens the device instead, and a build that reads `cmd/con.c` hangs
  on the console. So `call` is Torch's `con`.
- QEMU's user networking on Windows doesn't refuse a call to a host port nothing listens on: it times out after a minute.
- Don't run binaries from `third_party/` on the host (`limine.exe` is unused: `mkimage.py` and `mkiso.py` do its
  job).
- **Never `git stash` here**: `core.autocrlf` is true, and the files stash puts back come back with CRLF endings.
  To compare with the last commit, `git worktree add` a copy elsewhere and build there.
- A QEMU left running holds its image open. `tasklist | grep qemu` and `taskkill //F //IM qemu-system-x86_64.exe`.