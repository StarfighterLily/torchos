# Torch: building, running and testing

How the source is laid out, what the host needs, how images are made, how Torch runs in QEMU and VirtualBox, how to
debug it, and how it's tested. The host is the owner's Windows 10 PC; everything also works on Linux.

## The host

| Tool | For | On Windows |
|-|-|-|
| clang, lld, llvm-objcopy, llvm-nm | Compiling and linking for x86-64 and AArch64 (one install targets both) | MSYS2 UCRT64: `pacman -S mingw-w64-ucrt-x86_64-clang mingw-w64-ucrt-x86_64-lld mingw-w64-ucrt-x86_64-llvm` |
| GNU make | The build | MSYS2: `pacman -S make` |
| QEMU | Running and testing (`qemu-system-x86_64`, `qemu-system-aarch64`, with EDK2 firmware) | MSYS2: `mingw-w64-ucrt-x86_64-qemu`, or the installer from qemu.org |
| xorriso, mtools | The ISO, and FAT images for the ESP | MSYS2: `xorriso`, `mtools` |
| Python 3 | The test harness, `u9srv.py`, `netlog.py`, generators of test data | python.org or MSYS2 |
| VirtualBox | The second VM (D16) | virtualbox.org; `VBoxManage` on the `PATH` |
| GDB (multiarch) | Debugging the kernel in QEMU | MSYS2: `mingw-w64-ucrt-x86_64-gdb-multiarch` |
| git | History | Already installed. The project directory isn't a repository yet: `git init` before the first code |
| Android platform tools, `mkbootimg` | The phone (N12) | Google's platform-tools (`fastboot`, `adb`); `mkbootimg.py` from AOSP |

Limine is kept in `third_party/limine/` as a binary release (the BIOS and UEFI loaders) plus its host utility built
from source by `make` on first use. Everything else third-party is source in `third_party/`, built by the same
`make`.

MSYS2's UCRT64 shell or Git Bash both work for running `make`; WSL2 works too (and gives ASan for host tests, below),
but VirtualBox and WSL2 then share the Hyper-V hypervisor, which slows VirtualBox down.

### The host as it is (2026-12-06)

The table above is the full set. What the owner's PC has today is less, and the build is arranged to need only that:

| Have | Where |
|-|-|
| LLVM 23.1.7, the official release for Windows: clang, lld, llvm-objcopy, llvm-nm, llvm-ar | `E:\LLVM` (the Makefile's `LLVM_DIR`): compiles and links Torch, both architectures |
| LLVM-MinGW 23.1.7 (UCRT): clang for Windows programs with ASan's and UBSan's runtimes, `mingw32-make`, llvm-symbolizer, llvm-objdump, lldb with its own Python | `E:\LLVM-MinGW-UCRT` (the Makefile's `LLVM_MINGW_DIR`): the host's programs (`mkhearth`, `hearthck`, the host tests), `make`, debugging |
| MinGW-Builds GCC 16.2 (UCRT), with `gdb` and another `mingw32-make` | `E:\mingw64-ucrt`: not used by the build; its gdb reads x86-64 ELF |
| QEMU 11.1 with EDK2 firmware | `E:\qemu` (`tools/qemu.py` finds it there, on the `PATH`, or in `QEMU_DIR`) |
| VirtualBox 7.2 | `E:\VirtualBox` (below) |
| Python 3.15 (the Python install manager: `python` and `py` on the `PATH`), Git for Windows 2.56 (`E:\Git`) | |
| Cygwin's runtime: `cygwin1.dll`, `cygz.dll`, `cygiconv-2.dll` (no gcc) | `E:\cygwin64` (`CYGWIN_DIR` overrides; `C:\cygwin64` is looked in too): only to run xorriso |

- **`E:\LLVM-MinGW-UCRT\bin` is on the `PATH`, `E:\LLVM\bin` isn't**, so `clang`, `lldb` and the `llvm-` tools by
  name are LLVM-MinGW's. The Makefile finds `E:\LLVM` and `E:\LLVM-MinGW-UCRT` itself (`LLVM_DIR` and
  `LLVM_MINGW_DIR` in the environment move them; empty means the `PATH`'s clang), and passes its tools to the
  `tools/*.py` that run one (`mksyms.py --nm`, `hosttest.py --hostcc`). Two are needed because the official release
  has the sanitizers' runtimes only for MSVC's ABI and there is no Visual Studio here, while LLVM-MinGW's clang alone
  would do everything: `make LLVM_DIR=E:/LLVM-MinGW-UCRT` builds Torch with it.
- **Python's zlib is zlib-ng** (Python 3.14 and later on Windows). `libflate`'s host test still uses it for what any
  zlib must agree on, but measures size against classic zlib, `third_party/zlib` built into `build/hearth/zsize`.
- **`make` is `mingw32-make`.** The Makefile's recipes are plain program invocations with no shell syntax, so they
  run the same from Git Bash, PowerShell and cmd; anything needing more is a `tools/*.py`.
- **No mtools**, so the everyday boot medium is **`torch.img`**, a raw disk image made by `tools/mkimage.py` (below).
  It boots by BIOS and UEFI, and it is what `make`, the tests and VirtualBox use.
- **xorriso is built from source**, `third_party/xorriso-1.5.8`, by `tools/mkxorriso.py` on the first `make iso`
  (about three minutes; `make clean` leaves `build/host` alone so it happens once). There is no xorriso for
  Windows itself: it is a POSIX program, so it is compiled with Cygwin's gcc into `build/host/xorriso.exe` and
  needs Cygwin's DLLs to run, which `mkxorriso.py` and `mkiso.py` see to by putting Cygwin's `bin` on the `PATH` of
  that one program. The source is configured outside itself, in `build/host/xorriso`. Nothing else in the build
  uses Cygwin, and `make` alone doesn't need it. Today's Cygwin has only the runtime, which is enough to run the
  `xorriso.exe` already built; building it again (after deleting `build/host`) needs `gcc-core`, `binutils`, `make`,
  `libiconv-devel` and `zlib-devel` added with Cygwin's `setup-x86_64.exe`.
- **Limine's host utility isn't built or run**: `mkimage.py` writes Limine's BIOS stages into the image itself, the
  boot sector mended for BIOSes that lose CX ([platforms.md](platforms.md), "Limine").
- **VirtualBox is in `E:\VirtualBox`** (7.2), not on the `PATH`: `tools/vbox.py` finds it there (`VBOX_DIR`
  overrides). It is a Python program like the other tools, not the `vbox.sh` first planned.
- **Debugging uses LLVM-MinGW's lldb** (`E:\LLVM-MinGW-UCRT\bin\lldb`), which reads both architectures' ELF and
  brings its own Python. The official release's `lldb` stops at once without `python3.dll`: it runs only with
  Python's own directory (`%LOCALAPPDATA%\Python\pythoncore-3.15-64`) on the `PATH`. `E:\mingw64-ucrt`'s gdb reads
  x86-64 ELF but not AArch64.

## The source

```
torchos/
  docs/            these documents; docs/hw/ per-machine bring-up logs
  original docs/   Flare's documents, for reference
  kernel/          port/ x86_64/ arm64/ drivers/ include/ ([kernel.md](kernel.md))
  lib/             libc libbio libregexp libthread lib9p libhearth libgfx libip libusb libsec libflate libdisk ape libm
  cmd/             one directory or file per program: rc/ init/ ls.c ... lantern/ ip/ usb/ ash/
  root/            files for the system image as they are: lib/namespace lib/startup lib/motd lib/ndb/ lib/font/ sys/man/
  tools/           host programs: hearth/ (mkhearth hearthck, and the host's side of Hearth's shared code) mkroot mklimine mksyms
                   hosttest.py (with fatck regexpgen flatecheck gfxcheck progcheck textcheck partcheck ldcheck makecheck) ascheck.py ccshare.py mksrc.py ccbuild.py patch.py hostlib/ u9srv.py netlog.py netpeer.py mktlscerts.py torchrun.py vbox.py
  tests/           cases/ expected/ host/ (unit tests built for the host) data/ tls/ (the TLS tests' certificates)
  third_party/     limine/ monocypher/ bearssl/ uacpi/ fonts/ cacert/ musl/ dtoa/ lua/ awk/ byacc/ (README: versions, sums, licences)
  Makefile         what the libraries, programs and kernel are made of, on the host and on Torch alike (design.md, D21)
  mk/              ARCH.mk per architecture; host.mk and torch.mk, the tools each machine builds with; hostrules.mk, what the
                   host alone makes (images, tests, its own programs, and what Torch's source needs made for it)
```

## Building

The userland so far: `lib/libc/` and `lib/libbio/`, and a program per `cmd/*.c` or per directory `cmd/NAME/`
(every `.c` in it, as rc's), linked static at `0x400000` by `lib/libc/$(ARCH)/user.ld` into
`build/ARCH/root/bin/`, which `root.tar` adds to `root/`. The programs go into `root.tar` without their debug
information (`tools/mkroot.py --objcopy`: `llvm-objcopy --strip-debug`, their symbols kept); the ones in
`build/ARCH/root/bin/` keep it, for `llvm-symbolizer` and `lldb`. It's two thirds of them, and without it two
`root.tar`s fit in a small disk's 40 MB ESP, as replacing one there needs (`disk_boot`). `tools/mkar.py` makes `libc.a` and `libbio.a` afresh
each time. Manual pages are plain files in `root/sys/man/N/`.

The ports (`lua`, `awk`; [userland.md](userland.md), "ape") are built from `third_party/` unchanged and with its
warnings off (`-w`), against `lib/ape/include` rather than libc's headers, into `build/ARCH/ports/NAME/`, and linked
with `--wrap=main` and `libape.a`, `libm.a` (musl's mathematics, built with `lib/libm/`'s headers in place of musl's
internal ones) and `libc.a`. awk's parser is made on the host: `tools/mkawk.py` runs byacc (built from
`third_party/byacc` by the host's clang into `build/hearth/byacc`) on `awkgram.y`, and builds and runs awk's own
`maketab` for `proctab.c`, into `build/ARCH/gen/awk/`.

```
make                       # ARCH=x86_64 by default: kernel, libraries, programs, root.tar, torch.iso, disk.img
make ARCH=arm64            # the same for AArch64: torch.img (UEFI disk), torch-phone.img (Android boot image)
make kernel                # just the kernel
make cmd/ls                # one program
make budget                # line counts against design.md §6
make clean
make build/x86_64/src.tar  # Torch's source for Torch's own make (make does it too)
```

The host's `make` runs with `-r` (`mk/host.mk`): GNU make's own rules are no use to this Makefile, and trying them on
every source and header took most of a minute before anything was built.

Everything goes under `build/ARCH/`:

| | |
|-|-|
| `torch` | The kernel (ELF), with its symbol table appended by `mksyms` for panic backtraces |
| `root/` | The system's tree, assembled from `root/` and the built programs |
| `root.tar` | That tree as the boot image (`#R`) |
| `torch.img` | What's built today in place of the ISO: a raw disk, MBR with one FAT32 partition holding Limine (BIOS and UEFI), the kernel, `root.tar` and `limine.conf` with `root=rom`. Made by `tools/mkimage.py` alone |
| `torch.iso` | `make iso`. Hybrid BIOS/UEFI ISO: Limine, the kernel, `root.tar`, `limine.conf` with `root=rom`. Made by `tools/mkiso.py` with xorriso; `torch.iso.d/` beside it is the tree it was made from |
| `disk.img` | A disk as `inst` would leave one, 128 MB: a GPT with an ESP (FAT32, 40 MB: what `torch.img`'s partition holds, `limine.conf` with `root=hearth:UUID`) and a `hearth` partition made by the host's `mkhearth` from `root.tar`, named `main`; Limine's BIOS stage 2 whole after the primary GPT's entries, before the first MiB, where `inst` puts it. Made by `tools/mkdisk.py`; the UUID (`746f7263-6864-6973-6b00-000000000001`) and the file system's time (2026-01-01) are fixed, so the same input gives the same bytes |
| `src.tar` | Torch's source, 10 MB, for Torch's own `make` (D21): what the libraries, programs and kernel are made of, and made already what only the host can (the changed cproc, QBE and cpp, the font, awk's grammar). Made by `tools/mksrc.py`. On Torch: `tar xf src.tar; cd torch; make -j` |
| `torch-phone.img` | (arm64) The kernel with its Linux Image header, `root.tar` as the ramdisk, through `mkbootimg` with the settings in `docs/hw/phone.md` |

**Compiler flags**: `-std=c17 -ffreestanding -fno-builtin -nostdlib -fno-stack-protector -fno-pic -O2 -g`, plus for the
kernel `-mcmodel=kernel -mno-red-zone -mgeneral-regs-only` (x86-64; the kernel saves the FPU only around marked
sections) or `-mgeneral-regs-only` (AArch64). Warnings: `-Wall -Wextra -Werror` with a short list of exceptions. Debug
builds add `-fsanitize=undefined` with Torch's own handlers, and `-O1`.

The ISO, for the record (`tools/mkiso.py` does it, run in `build/x86_64` so xorriso sees no drive letters):

```
xorriso -as mkisofs -R -J -V TORCH -b boot/limine/limine-bios-cd.bin -no-emul-boot -boot-load-size 4 \
    -boot-info-table --efi-boot boot/limine/limine-uefi-cd.bin -efi-boot-part --efi-boot-image \
    --protective-msdos-label torch.iso.d -o torch.iso
limine bios-install torch.iso
```

The second line isn't run: as with `torch.img` and `disk.img`, `mkiso.py` does what it does. For an ISO that is two things.
xorriso puts the EFI boot image's partition in a GPT, and the GPT is replaced by an MBR partition table with the same
partitions (Limine's stage 2 goes where the GPT was, and many BIOSes won't boot a GPT disk); then stages 1 and 2 are
written into the first 32 KiB, which ISO 9660 leaves free. That is what makes the ISO boot from a USB stick by BIOS;
as a CD it boots through El Torito without it. Every date in the ISO is 2026-01-01 (`SOURCE_DATE_EPOCH` and the
files' own times), so the same input gives the same bytes.

`disk.img` (`tools/mkdisk.py`) keeps its GPT, and gets what `inst` does to one with nothing in its first MiB, not what
`bios-install` does (which puts half of stage 2 in the backup GPT's entries, at the end of the disk:
[storage.md](storage.md), "Installing", step 5): stage 1 in sector 0 around the protective MBR's table,
stage 2 whole from sector 34, after the primary GPT's 128 entries, and both headers' first usable sector moved to
the first MiB, past it, their CRCs made again.

### Licences

What other people's licences want said goes wherever their work does. `third_party/README` says what each thing is, where it came from, its checksum
and its licence; `tools/licences.py` gathers the texts, unchanged, into `/boot/licences.txt` on every boot medium (`torch.img`, `disk.img`'s ESP, the ISO) and
`/sys/licence/third-party` in `root.tar`, and each font's into `/lib/font/NAME/LICENCE`. So far: Spleen (BSD 2-Clause), GNU Unifont (taken under the SIL Open Font
License 1.1), X.Org's font-adobe-75dpi (its own permission notice), Limine (BSD 2-Clause) with the third-party code in its binaries, uACPI, Monocypher, BearSSL,
Mozilla's roots, musl, dtoa.c, Lua and awk. Anything put in
`third_party/` that ends up in an image is added there in the same change. Tools the build only runs (xorriso, under the GPL; byacc, whose output is in the public domain) are in no image. The licence of Torch's own code is
the owner's to choose ([design.md](design.md), §7).

## Running

```
make run                   # QEMU, x86-64, BIOS, the ISO, a window and the serial line in the terminal
make run-uefi              # the same with OVMF
make run-disk              # disk.img instead of the ISO (root=hearth)
make run ARCH=arm64        # QEMU virt, AArch64, EDK2
make vbox                  # VirtualBox (below)
```

Today `run`, `run-uefi` and `debug` exist, booting `torch.img` as a disk (`-drive format=raw,file=...`) with the
machine below (the network's card without the `hostfwd`, and only from `qemu.py` run by hand: a test has one if its case asks), and `run-iso`, booting `torch.iso` as a CD (`qemu.py --image` puts any
name ending `.iso` in a CD drive; add `--fw uefi` for OVMF), and `run-disk`, booting `disk.img` itself on q35's AHCI
(`sdC0`): what's written to it stays, as on a real disk, until `make` makes it again (delete it to start over). They go through `tools/qemu.py`, which is also how to run without a window:
`python tools/qemu.py --headless --timeout 20 --shot build/shot.png` prints the serial log and saves the screen as a
PNG; `--cmdline "..."` boots with another kernel command line; `--log-int` logs every interrupt and reset to
`build/qemu.log`; `--help` lists the rest.

What `make run` is to run (QEMU's options are in `tools/qemu.py`):

```
qemu-system-x86_64 -M q35 -m 1G -smp 4 -cdrom build/x86_64/torch.iso \
    -serial stdio -vga std \
    -netdev user,id=n0,hostfwd=tcp::17019-:17019 -device virtio-net-pci,netdev=n0 \
    -device isa-debug-exit,iobase=0xf4,iosize=0x04 -no-reboot
```

- UEFI adds `-drive if=pflash,format=raw,readonly=on,file=$(QEMU_SHARE)/edk2-x86_64-code.fd`.
- AArch64 (`qemu.py --arch arm64`, `make run ARCH=arm64`): `qemu-system-aarch64 -M virt,gic-version=3,acpi=off
  -cpu cortex-a72 -m 1G -smp 4 -bios $(QEMU_SHARE)/edk2-aarch64-code.fd -device ramfb
  -drive if=none,id=boot,file=build/arm64/torch.img,format=raw -device virtio-blk-pci,drive=boot
  -semihosting-config enable=on,target=native -serial stdio`. `acpi=off`, or EDK2 hands on ACPI's tables and not
  the device tree. `virt` has no `isa-debug-exit`: the kernel ends QEMU by semihosting's `SYS_EXIT`, with the
  status the PC's device would give (33, or 35 for a panic), and only on `virt` (its device tree's root says
  `linux,dummy-virt`): elsewhere the instruction is undefined.
- Acceleration on Windows: `-accel whpx` uses the Windows Hypervisor Platform where enabled; tests use the default
  (TCG), which is slower but the same everywhere.
- **Host files**: `make run DEVHOST=1` (`qemu.py --devhost`) adds `devhost=10.0.2.2!5640` to the command line and serves
  `build/share` as `tools/u9srv.py` does, so Torch mounts `build/share/` at `/n/host` ([network.md](network.md)). Build a program,
  `cp build/x86_64/root/bin/foo build/share/`, and run `/n/host/foo` on Torch without rebuilding the image.

### VirtualBox

`make vbox` (`tools/vbox.py`) boots `torch.img` under VirtualBox's BIOS and then its EFI with no window, prints
each serial log, and saves the screens as `build/vbox/bios.png` and `efi.png`. `--image build/x86_64/disk.img` boots
that image instead (converted to a VDI, so the image itself is left as it was). `python tools/vbox.py --cmdline
"root=rom test=mem" --expect "heap: ok"` runs a kernel self-test there. VirtualBox has no `isa-debug-exit`, so the
script watches the serial line for the kernel's last line instead of waiting for the machine to end: `torch: halted`,
which a panic ends with too (`torch: halted: panic`, printed where QEMU would have ended with status 35). The serial
line is a TCP connection VirtualBox makes to the script (`--uartmode1 tcpclient`), as QEMU's is to `torchrun.py`.
Its settings, the VMs and the converted disks all live under `build/vbox` (`VBOX_USER_HOME`), and each VM is removed
after its run.

**A spare CPU in VirtualBox**: on this host (VirtualBox on Hyper-V) the machine's timers are run by the thread of its last CPU, and all of them stop
while that CPU runs a loop that never leaves the guest: no tick, on any CPU. One CPU alone isn't affected. So a case with `cpus:` more than
1 is given one CPU more than it's to use, and `cpus=N` on its command line, which parks the last; on this host of four CPUs that's
two at most (the runs on 4 and 8 are skipped), and by hand three: `vbox.py --cpus 4 --cmdline "root=rom cpus=3"`.

**Typing at VirtualBox**: its end of the serial line now and then keeps the last bytes sent until more come (the guest's UART says there
are none; keys and timers go on as they should). So while something sent is waited for, `vbox.py` sends a byte a second that is
never in UTF-8, 0xFF, which the line discipline drops.

`make test-vbox` (`torchrun.py --vm vbox --fw all`) runs the transcript cases in VirtualBox, BIOS and EFI, two at a
time, against the same expected transcripts as QEMU (they are recorded only in QEMU). Typing goes over the serial
line, and `\k` keys become set-1 scan codes for VirtualBox's PS/2 keyboard. A case VirtualBox can't run is skipped
with the reason: a warm reset that keeps memory (`reboot:`), the mouse (`\m`, `\M`: `VBoxManage` can't move it; `os_wm2` and `wm_flood` move it through `/n/lantern/mouse`), a
`disk:` without `ahci` (a `disk: 1M ahci` is attached on VirtualBox's SATA port 1, as in QEMU), or a `qemu:` option other than `-smp` and `-m`. Each case gets twice its `timeout:`. The logs are
`build/ARCH/test/NAME-vbox-FW.log`, and VirtualBox's own `build/vbox/NAME-vbox-FW-vbox.log`.

`--type "echo hello" --type "{up}" --type exit` types each line at rc's next prompt on the PS/2 keyboard
(`{up} {down} {left} {right} {home} {end} {bs} {del}` are those keys). The VM's clock is set to UTC, and
VirtualBox's own log of each run is kept as `build/vbox/bios-vbox.log` and `efi-vbox.log`.

On this PC VirtualBox has no VT-x to itself: it runs on the Windows Hypervisor Platform (its log says "Attempting
fall back to NEM"), where time is unsteady ([log.md](log.md), N2).

VirtualBox clears memory when a machine is reset, so `lastlog` never has anything to show there.

What it does with `VBoxManage` (today with the raw image converted to a VDI in place of the ISO):

```
VBoxManage createvm --name torch --ostype Other_64 --register
VBoxManage modifyvm torch --memory 1024 --cpus 2 --chipset ich9 --ioapic on --firmware efi \
    --graphicscontroller vmsvga --nic1 nat --nictype1 82540EM \
    --uart1 0x3F8 4 --uartmode1 tcpclient 127.0.0.1:PORT
VBoxManage storagectl torch --name SATA --add sata --controller IntelAhci
VBoxManage storageattach torch --storagectl SATA --port 0 --device 0 --type dvddrive \
    --medium build/x86_64/torch.iso
VBoxManage startvm torch --type headless
VBoxManage controlvm torch keyboardputstring "ls /dev"      # typing, for tests
VBoxManage controlvm torch screenshotpng build/vbox.png
VBoxManage controlvm torch poweroff
```

`--firmware bios` for the BIOS run; for a disk boot, `VBoxManage convertfromraw build/x86_64/disk.img build/disk.vdi
--format VDI` and that VDI on port 0 as a `hdd` in place of the DVD drive (`vbox.py --image`; a second disk is port 1,
and `clonemedium ... --format RAW` after the run is how what was written gets back to a raw image). VirtualBox locks the medium while the VM exists: `vbox.py` removes the VM after
each run.

## Debugging

| | |
|-|-|
| Source-level, the kernel | `make debug` starts QEMU with `-s -S` (a GDB server on port 1234, stopped at reset); `gdb-multiarch build/x86_64/torch -ex 'target remote :1234'`, or with lldb (on this PC LLVM-MinGW's: above): `lldb build/x86_64/torch -o 'gdb-remote 1234'`. Breakpoints on kernel functions work from the first instruction |
| An address from a panic | `llvm-symbolizer -e build/x86_64/torch -f -p 0xffffffff80001bfb` gives the function, file and line |
| QEMU's view | `-d int,cpu_reset -D build/qemu.log` logs every interrupt and reset (triple faults show here); the monitor's `info registers`, `info mem`, `info tlb`, `info pic` |
| Torch's view | `kmesg`, `lastlog`, the panic screen, `#k/prof`, `#k/trace`, `/dev/sysstat`, `/proc/n/` ([kernel.md](kernel.md), "Debugging the kernel") |
| A user program | `/proc/n/ctl` `stop`, then `/proc/n/regs` and `/proc/n/mem`; a small `db` debugger (later) |

## Testing

### Transcript tests

Torch on Flare was tested by typing sessions at it and comparing everything it printed with a recorded transcript.
Native Torch keeps the method, because it caught the bugs that mattered (timing changes exposing races, limits, notes)
and because a transcript is also documentation of what Torch does.

A case is a file in `tests/cases/`:

```
# os_rc: rc's syntax, as typed at the console
qemu: -smp 2 -m 512M
cmdline: root=rom
---
x=(a b c); echo $#x $x(2)
for(i in `{seq 3}) echo $i
fn f { echo $1 $* }
f one two
ls /bin | grep '^r' | sort
^D
```

`tools/torchrun.py` boots it with the serial line on a socket (which QEMU copies to `build/ARCH/test/CASE-serial.txt`:
Windows throws away what wasn't read from a socket when the program at its other end ends, so `qemu.py` takes the end of
the log from there), waits for the first `% ` prompt, sends each line, and
**waits for the next prompt before sending the next** (where Flare had to count frames, a prompt is a better clock on
machines that aren't deterministic). `\w500;` waits 500 ms (for `^C` while a command runs), `^C` and `^D` are the
control keys, `\e` sends a line without waiting for a prompt (for typing at a program). `\xHH` anywhere in a typed
line is that byte, which is how editing keys are typed as a terminal sends them (`\x08`, `\x1b[A`). Three more
reach the machine's own devices through QEMU's monitor instead of the serial line: `\k e c h o spc shift-a ret`
presses keys on the PS/2 keyboard after the next prompt (QEMU's key names; `-` joins keys held together), `\K` does
the same without waiting, and `\m 30 20 left` moves the mouse with those buttons down. `\M 300 200 left` puts virtio's
tablet (the case's `qemu:` line has `-device virtio-tablet-pci`) at a pixel of the screen, whose size `\S 1024 768` says, with those
buttons down (`wheel-up` and `wheel-down` for a moment). None of these three waits for anything; `\p` waits for the prompt that follows the line
before, and leaves it for the next line typed. `\shot two` is a check like the transcript: the screen must come to show, within 15 seconds,
what `tests/expected/os_wm.two.png` does, pixel for pixel (`--update` records what it settles at). So a case with one sets the screen's mode itself, and
keeps times and sizes off it, Lantern's windows or the console's text alike. At the end, the transcript from
the serial line is compared with `tests/expected/os_rc.out`; a difference fails the case and prints the diff. A line
in which the console edited what was typed (it does so with backspaces) is compared as a terminal would show it;
every other line byte for byte.

A line typed is at most 240 bytes, since the console drops what's typed ahead past 256 keys; the harness refuses a longer one.

The header's keys: `qemu:` (more QEMU options; the default machine is 1 CPU and 512 MB), `cpus: 1 2 4 8` (run the case on each of
these numbers of CPUs, to the same transcript), `cmdline:` (the kernel's
command line; default `root=rom test=exit`), `exit:` (the status QEMU must end with: 33, the default, is the kernel
leaving through `isa-debug-exit` content with how things went; 35 is a panic), `fw:` (`bios` or `uefi` only), `vm:` (`qemu` only: a transcript that shows QEMU's hardware), `timeout:` (seconds), and
`expect:` (a regular expression the raw log must match; may repeat), `clock:` (the kernel's `torch: time N` must be
within that many seconds of the host's clock), `reboot: yes` (a reset restarts the machine
instead of ending QEMU, and the transcript is the last boot's: `boot_lastlog` resets on purpose), and `disk: 1M` (a
raw disk of that size made new for each run, QEMU's drive `disk0`, which the case's `qemu:` line puts on a controller:
`-device virtio-blk-pci,drive=disk0`; or `disk: 1M ahci`, which puts it on port 1 of q35's AHCI controller, `sdC1`,
and runs in VirtualBox too, where it is on the SATA controller's port 1; its sector n is `sector n`, a newline, dots and a newline, so what's read can
be checked and what's written seen). `disk: 1M gpt` (or `mbr`) writes a partition table over that pattern, one
`part:` line a partition in order: its type (`esp`, `data`, `linux`, `hearth` for a GPT; a byte in hex for an MBR), its first
and last sector, and for a GPT its name, the rest of the line; `part: -` leaves an entry empty (`part: - 600`, that
many). A GPT has 128 entries, or `disk: 2M gpt entries=1024`. `tools/mkpart.py`
writes the table, with Python's own CRC32, so the kernel's reading of it is checked against code it shares nothing
with. `hearth: 1 -n main` makes a Hearth file system in partition 1 (or `hearth: disk`, the whole disk) with
`build/hearth/mkhearth` and those options (`-r root.tar` is the build's), at a fixed UUID and time so its bytes are
the same each run; after the run `hearthck` checks it, and the case fails on any problem, so a case must detach it (a
journal left to replay is refused) unless it says `hearthck: no` (`hearth_attach`, `hearth_files`). `boot: disk`
boots the case from a disk made as `disk.img` is (`mkdisk.py`, with the case's command line in its `limine.conf`, so
`cmdline: root=hearth:746f7263-6864-6973-6b00-000000000001`) instead of a `torch.img`, and checks its Hearth with
`hearthck` after the run the same way; VirtualBox runs such a case, and gives back what it wrote to the boot disk
for the check (`disk_boot`). A script line `--- boot disk` types the rest at a second machine booted from the case's
disk alone once the first has ended, as `inst` leaves one, and checks its GPT's `hearth` with `hearthck` and its ESP with
`fatck` after each boot (`inst_disk`, `inst_free`). `unreadable: 1M` makes every read of the last 1M of a disk booted
so (by `boot: disk` or after `--- boot disk`) fail, by QEMU's `blkdebug`, a rule a sector: a BIOS that can't reach the
end of a disk, where Limine's boot sector would stop with its error 5 (`inst_disk`, `disk_boot`). Writes there work.
`losecx: yes` gives the case's machines a BIOS that comes back from INT 13h AH=48h with CX 0, as a laptop's does, by
an option ROM of 512 bytes in front of SeaBIOS's INT 13h (`losecx_rom()` in `tools/qemu.py`): Limine's boot sector as
released never gets past itself there (the same cases, and `inst_embed`). VirtualBox runs cases without either.

`usb: kbd tablet` gives the machine an xHCI controller with these plugged in (`kbd`, in place of the PS/2 keyboard, `tablet`, `mouse`, `hub`, `net`, which is QEMU's only, and `disk`,
whose `disk:` line has `usb`); `\plug usb-mouse,id=m2` and `\unplug m2` in the script plug in and unplug (in VirtualBox only `\unplug disk`), and `\hold a 900`
holds a key down.

`usbhc: ehci` makes the controller an EHCI, `ohci` an OHCI, and `both` an EHCI whose companion is an OHCI (QEMU's only).

`net: virtio` (or `e1000`, which VirtualBox has too, or `rtl8139`) gives the machine a network card, on QEMU's user networking or VirtualBox's NAT; a case
without it has none that Torch drives. `peer: http dns` starts those services on the host for the run (`tools/netpeer.py`), each on a
port of its own, which the machine reaches at 10.0.2.2: `{http}` in the command line or a typed line is its number, and in the transcript the
number is `{http}` again. The TLS services (`https`, `httpsrsa`, `httpsold`, `httpsself`, `https13`, `tlschat`) show the
certificates in `tests/tls/`, made once by `tools/mktlscerts.py` (Python's `cryptography`) and kept: their root is
`http`'s page `/ca.pem`, which a case binds over `/lib/tls/roots` (`net_https`). Under QEMU on Windows a call from the machine to a port nothing listens on isn't refused but times out; what's refused is tested through the loopback.

`twin: virtio` (or another of `net:`'s cards) runs two machines, a and b, each with that card, the two cards joined by a
wire of their own: QEMU's `dgram` netdev, each QEMU sending the other its frames as UDP on the host's loopback. There
is no DHCP on the wire, so the case gives the addresses (`ipconfig -s`). A script line `\to b` types what follows at
b, and `\to a` at a again; each machine's prompts are waited for apart, so `\p` before a `\to` waits for the last
command to end where it was typed. Both machines must end with the case's status. The transcript is a's, a line
`--- b`, then b's; `expect:` is matched against both raw logs in that order, so `torch: digits (\d{6})\b[\s\S]*---
b[\s\S]*torch: digits \1\b` checks that something which varies is the same on both (`pair_two`). VirtualBox skips such a case.

`serial: 2` gives the machine a second serial line, `eia1` in Torch (COM2; on AArch64 the second PL011 virt has when it's
asked for two), in QEMU and VirtualBox. `\to 2` types what follows there and `\to 1` at the first again, each waited at
for its own prompts, and the transcript is the first line's, a line `--- line 2`, then the second's. EDK2 for AArch64 has
its debugging output on that line, which is left out: what had come when the kernel's banner did (`login_two`,
`login_boot`, `uart_raw`).

A QEMU that dies as it starts for want of host memory (a large guest beside three others) has its case run again,
alone, once the rest are done; only if that fails too does the case fail, with QEMU's own message. Keep `-m` in a
case small all the same (`mem_gbpages` uses 3 GB). Each QEMU is given 128 MB for translated code (`tb-size`): by
default it commits 1 GB, and four of those were more than this PC had.

**Debug builds.** `make` builds the kernel with UBSan (`DEBUG=1`, the default; [kernel.md](kernel.md), "Debugging
the kernel"). `make DEBUG=0` leaves it out; `make clean` first, since objects of both kinds share `build/`.
`trap_ubsan` passes only on a debug build.

**Diagnostics are not transcript.** Lines the kernel prints beginning `torch: ` (the boot stages, the memory map, a
panic's registers and backtrace) differ between firmwares, machines and builds, so the harness leaves them out of the
transcript. A case checks the ones it cares about with `expect:`. The transcript starts at the banner (`Torch
x86_64`), wherever the firmware left the cursor.

What can only be tested inside the kernel is a self-test in `kernel/port/test.c`, chosen with `test=NAME` on the
command line (`test=null` writes through a nil pointer and must panic). `init=/bin/NAME` makes a program process 1
instead, which is how user-mode cases run (`os_calls`, `os_notes`): the machine ends when it does. With neither,
process 1 is `/bin/init`, which gives rc's `% ` prompt on the console, and a case's script is typed at it (`os_boot`,
`os_rc`, `os_proc`, and the console's `cons_*` and `kbd_*`); `exit` or Ctrl+D ends the shell and so the machine.
Every line typed ends with a newline, `\e` lines too: one typed at a program that stops before reading it is an empty
line for rc, and so an extra prompt, which puts the lines after it one prompt early (`\u` puts them back in step,
`cons_ctl`). The default command line
has `test=exit`, so such a case sets `cmdline: root=rom`. A line that continues a command at rc's second prompt
(two spaces, not `% `) is typed with `\e`. `\u text` in a script waits until a program has printed `text`, for typing at a program once
it's ready (`os_notes` presses ^C so).

```
make test                  # every case on x86-64 in QEMU (BIOS), in parallel
make test ONLY=os_rc       # one, or a prefix
make test UPDATE=1         # re-record expected output for cases that already have it, after looking at the diff
make test-all              # x86-64 BIOS and UEFI (arm64 from N11): before calling any change done
make test-smp              # the same cases on 4 CPUs (SMP=n), BIOS: before calling any change to the kernel done
make test-vbox             # the same cases in VirtualBox, BIOS and EFI: with test-all, the full matrix, before a milestone is done
make test ARCH=arm64       # the same cases on QEMU's virt machine, by UEFI (test-all and test-smp too)
```

On AArch64 the cases are compared with the same transcripts, whose banner says `Torch arm64` for the occasion. Where the
architecture makes a real difference (it has no divide trap, no `NT` flag) the case has `tests/expected/arm64/NAME.out` of its
own, which `UPDATE=1` writes only when the transcript isn't x86-64's (and removes when it is again): so far, what counts
processes (the PC has `acpi`'s kernel process), lists disks (AArch64's boot disk is virtio's `sdV0`, q35's AHCI's `sdC0`)
or faults on purpose. A case that needs what only a PC has (its PS/2 keyboard and mouse, a BIOS, a `-cpu` or `-M` of QEMU's)
is skipped, saying why, as is one whose header says `arch: x86_64` (about the PC's machine: its TSC, PCI's ports, the Bochs VGA)
or `arch: arm64`; and a header line named `KEY@ARCH:` (`expect@x86_64: torch: acpi`) is that architecture's alone. On `virt`
a case's AHCI disk is port 1 of an `ich9-ahci` of its own, its virtio disk is found before the boot image (which `qemu.py`
puts in PCI's last slot), the screen is ramfb (EDK2's framebuffer for Limine; a case that changes the mode asks for
`qemu@arm64: -device virtio-gpu-pci`, which Torch drives and EDK2 doesn't), and
there's no network card unless the case asks for one (`virt`'s default is a virtio-net). Cases have twice their timeout:
AArch64 is emulated more slowly here than x86-64.

Cases that write a disk get a fresh copy of `disk.img`, and `hearthck` of it is appended to their output, as Flare's
`--disk-tool check` was. (As built: a case's own disk, made each run, with `hearth:` for a file system on it, or `boot: disk`, which
`hearthck` checks after the run, failing the case rather than appending to its output; and `fat:` partitions, and a
booted disk's ESP, by `tools/fatck.py`; and `tar:` partitions, Flare's tapes, by Python's `tarfile`.)

**Rules from Flare's tests**, which held there and will again:

- Output that varies run to run (times, sizes, addresses, pids of background jobs, the order of two background jobs'
  lines) doesn't go in a transcript. The banner prints no build sizes.
- Test well inside a limit, not on its edge: a case that fits 712 lines into a 720-line room breaks when something
  unrelated grows.
- When a case that has nothing to do with a change starts failing, look for a real bug before re-recording: on Flare, a
  timing shift exposed a lost serial echo, and CPU 2's counter landing on a pipe's open count showed up as a server
  that never ended.
- A test that interrupts a command must wait until the command has started.
- Re-record only after reading the diff, and say in the commit what changed and why.

### Other tests

| | |
|-|-|
| **Host unit tests** (`make hosttest`) | Libraries and Hearth built for the host: `libregexp` against Python's `re` (`retest`'s generator, from Flare), 9P message packing and unpacking, the ctl parsers, `print`'s verbs, Hearth under random operations with `hearthck` after each batch and after simulated crashes (writes dropped at a random point, then replay). With ASan and UBSan, which LLVM-MinGW has on Windows too (`tools/hosttest.py` puts its DLL on the `PATH`). Built so far: `tests/host/hearthtest.c` (random operations against a model, I/O errors injected, a damaged block, a fragmented disk, large directories against a table of what's in them, files removed while open when the machine stops at each write, every write of the superblock torn, damage of every kind mended by `hearthck -f` (and what it didn't hit unchanged), then crashes: each round's writes logged, the disk rebuilt from the first K of them for crash points K (often with the next torn: some of its sectors, if it's metadata), replayed (sometimes with the replay itself crashed), `hearthck`, and compared with the model as of the last commit to reach the disk, each file block old or that file's newer data; `SEEDS=n` seeds, 8 by default) and `mkhearth -r root.tar` checked by `hearthck` and made twice to the same bytes. `tests/host/fattest.c`, the same for `libfat` (built with Torch's `libc` replaced by `tools/hostlib/`), on FAT12, FAT16 and FAT32 in memory: random operations against a model, then the volume checked and its files compared by `tools/fatck.py` (a checker written apart from `libfat`); the writes of 300 operations logged and the volume checked as a machine stopped at about 250 points among them would leave it (40 for FAT32), and as a power cut would (all before the last flush, any sectors since); random damage to the boot sector, FAT and directories, everything then read and changed; transfers that fail. `python tools/hosttest.py --dir build/hearth --root build/x86_64/root.tar --only fat` is these alone. `retest` and `flatetest`, the same for `libregexp` and `libflate`: thousands of random patterns and strings with the answers Python's `re` gives (`tools/regexpgen.py`), and what libflate makes given to `zlib`, what `zlib` makes given to libflate, whole, damaged and cut short, the two to agree, and libflate's deflate no more than 6% (and 64 bytes) bigger than classic zlib's at each level (`tools/flatecheck.py`; `tests/host/zsize.c` is classic zlib, from `third_party/zlib`, since Python's may be zlib-ng). `sectest`, for `libsec`: Monocypher's primitives against their RFCs' examples and Torch's Noise handshakes (XX and KK) against cacophony's test vectors, byte for byte (`lib/libsec/check.c`, which `/bin/sectest` runs on Torch too, case `sec_noise`); then handshakes between random keys, a message damaged, cut short or sent to the wrong key now and then, which must fail before both ends are done, and sealed messages changed or sent twice, which must be refused. **Programs** are built for the host as well, behind `tools/hostlib/prog.h` (what they use of libc, on the host's): `diff`, whose output is applied and must make the second file, and on small files be as short as can be; and `ed`, typed at random against a model of it written from its manual page (`tools/progcheck.py`); and the text tools, from `grep` to `join`, with random options on random text, each against a model of it, `sed` with random scripts (`tools/textcheck.py`); and rc's functions, random ones of all its grammar has, printed as the text a child of a shell is given and read back, which must be the same tree (`tests/host/rctest.c`); and `ld`, which must link every program the build links, on both machines, into the same bytes as `ld.lld` does from the same inputs, and small cases of what no program has (`tools/ldcheck.py`, which `--share` also makes `build/ARCH/ldshare` with, for `ld_link` to do the same on Torch); and `ar`, which must make every library the build makes into the same bytes as `llvm-ar rcs` (ldcheck too) |
| **Replay test** | Boots, reads every control file in the namespace, writes each back, reads again: the reads must match ([files.md](files.md), principle 4) |
| **torture** | On Torch: every table and limit filled and checked to fail cleanly and recover, as on Flare (fds, channels, pipes, processes, mount entries, memory, commit and copy-on-write, stacks, zombies and orphans, posts, mounts, exec with bad files, notes); `torture fuzz` makes random system calls with hostile arguments in sandboxed children |
| **Parser fuzzing** | `fatfs` (`fattest`'s damage, above), `#R`'s tar reader, the ELF loader, the 9P server library, PNG, the DHCP and DNS clients, fed mutated inputs on the host (libFuzzer where available, a simple mutator otherwise). Built so far: `fattest`'s, and `tests/host/netmsgtest.c` for DNS and DHCP (`libip`), and `tests/host/usbtest.c` for USB's descriptors (the kernel's `desc.c`), HID report descriptors and NCM blocks (`libusb`) |
| **Network tests** | `tcptest` against a host peer (`netpeer.py`): transfers with checksums, with `#l`'s drop, reorder and duplicate faults turned on (`net_tcp`, `net_e1000`; `python tools/netpeer.py --test 20001` and `tcptest -v -n 100m 10.0.2.2!20001` by hand for the long one). `nettest`: what the files of `#I` do and refuse, through the loopback. **TCP's engine on the host** (`tests/host/tcptest.c`, in `make hosttest`): two ends, a wire, and counted time; `tcptest SEED -ROUND` shows every segment of a round |
| **Crash tests** | A disk case that kills QEMU at a random moment during writes, then boots again: `hearthck` must be clean and every file either old or new, never mixed. As built: `tools/crashtest.py` (200 runs, 4 at a time): `/bin/crashfs` (process 1, `crash=write crashseed=N`) makes a sequence of creates, appends, removes, renames and fsyncs from the seed, printing `synced K` after each fsync; QEMU is killed at a random moment; a second boot (`crash=check`) attaches the file system, so replaying its journal, and lists every file's length and FNV-1a hash; the listing must be the state the script's model of the same sequence has after some K ops, K at least the last synced, and then `hearthck` must be clean. A file's bytes are a pattern of the op that made it, so another file's block or garbage shows. Odd seeds use a 5 MB file system (a 79-block journal: commits at a quarter of it, checkpoints), even ones 18 MB. A killed QEMU loses nothing the disk was given, so that tests the journal and not the flushes: **`crashtest.py --power`** logs the disk's writes and flushes (QEMU's `blklogwrites`), and for 70 moments of the log makes the disk as a power cut would leave it, everything before the last flush and any sectors, in any order, of what came since. Each must mount (`tests/host/hearthls.c`), pass `hearthck`, and be the model's state after some K ops, K no less than with none of those sectors; and at the last flush, no less than the last `synced` |
| **USB soak** | `tools/usbsoak.py [--seed N] [--turns N] [--smp N]`: hubs, keyboards, mice, network adapters and disks plugged in and out of QEMU's xHCI at random, some before they've been looked at, while a shell reads, writes and pings by them and kills processes in the middle of transfers. At the end: no panic, no UBSan report, no driver left, nothing in `/dev/usb`, the memory back |
| **The user's guide** (`make guide`) | `tools/guidecheck.py`: each session in [the user's guide](userguide/users%20guide.md) is quoted from a transcript (`tests/cases/guide_*` and a few others), marked by an HTML comment before it, and must still be found in that case's `.out`; a session it can't be is marked `unchecked` with why. Its pictures, links and anchors must exist, and every `guide_*` case be quoted. `make test` and `make test-all` end with it, so a transcript re-recorded leads to the guide's block (the guide's section 19) |
| **Hardware runs** | Before a hardware milestone is done, the cases marked `hw` run on VirtualBox and then by hand on the laptop, from the stick, with the transcript saved to `docs/hw/` |

A milestone is done when its cases pass on the whole matrix, `torture all` passes, the replay test passes, and `make
budget` is within budget.
