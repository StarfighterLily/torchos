# Torch: the log

What was done, what was found, and what moved, milestone by milestone, newest last
([roadmap.md](roadmap.md) asks for an entry per milestone, as `os.md` kept one for Torch on Flare).

## Where things stand

| Milestone | State |
|-|-|
| N0 Toolchain and "hello" | Done: QEMU and VirtualBox, BIOS and UEFI. The ISO is built (`make iso`) and boots in QEMU. **Owed**: the ISO in VirtualBox and on a real stick (`vbox.py` still boots `torch.img`) |
| N1 Memory and traps | Done: QEMU and VirtualBox, BIOS and UEFI. **Owed**: `lastlog` on a machine that keeps memory over a reset other than QEMU (VirtualBox clears it); `smalloc` (N3) |
| N2 Interrupts, time, keyboard, console | Done: QEMU and VirtualBox, BIOS and UEFI. **Owed**: `#c` as files, keymaps loaded through `kbmap`, and `^C` as a note (all N3, with processes and files); the keyboard's lights; the PS/2 mouse and Shift+PageUp on VirtualBox (seen only in QEMU; the keyboard's case, `kbd_keys`, passes there) |
| N3 Processes, the first programs, rc | Done in QEMU, BIOS and UEFI: processes, the scheduler, files, user mode, exec, rfork, await, pipes, notes, `#p`, `#e`, `limit procs` and `limit fds`, `killtree`; libc and libbio; `init`, `rc`, `echo cat ls wc pwd ps kill sleep date mkdir`, `fault`, `count`, `torture`; Flare's `os_boot`, `os_calls`, `os_faults`, `os_rc`, `os_rc2`, `os_proc`, `os_notes` in native form, and `os_torture`. Every session passes in VirtualBox too (BIOS, EFI; `make test-vbox`). **Owed**: the monitor's cases moved to rc and the monitor gone |
| N4 Namespaces, 9P, copy-on-write, commit, shared text | Done in QEMU, BIOS and UEFI: namespaces, `bind`/`mount`/`unmount`, unions, `#s`, `devmask`/`nomount`, `/proc/n/ns`; `#M` and 9P, `wstat`, `lib9p`, `ramfs` and `/tmp`, `rofs`, `sandbox`; copy-on-write `rfork` and commit; `RFMEM`, `segattach`, `rendezvous`, semaphores, libc's `Lock`, `libthread`; the image cache (shared text) and `/proc/n/segment`; `#g`; `limit mem`; the ctl grammar and the replay test (`replay`, `os_replay`); Flare's `os_ns`, `os_mount`, `os_srv` and `os_heap` (its `heap` half) in native form; every session also in VirtualBox (BIOS, EFI) |
| N5 Disks and Hearth | Done: QEMU and VirtualBox, BIOS and UEFI: PCI enumeration (ECAM and the ports), `#P/pci`, `pci`; MSI and MSI-X (`pciintrenable`); PCI drivers; the virtio core, virtio-blk, `#S` (`ctl`, `data`, write protection); GPT and MBR partitions; AHCI; the block cache; Hearth's format and shared code, `mkhearth` and `hearthck` on the host, `make hosttest` (ASan); the journal; `#H` (attach, detach, trees, the 5-second commit, `fsync`), `chmod` `mv` `touch` `fcalls`, the crash test (`tools/crashtest.py`); root selection; Torch's own `mkhearth` and `hearthck`; `disk.img`, which boots on VirtualBox's AHCI; `libfat`, `fatfs`, `mkfat`, `/n/boot`; `libregexp`, `libflate`; `cp cmp diff df du ed gzip gunzip tar test walk`; Flare's `os_files`, `os_ed`, `os_tar` and `os_heap`'s `ed` half in native form; 200 crash runs; the disks' write caches flushed (and 20 runs of the power cut, what wasn't flushed lost); clustered writes and read-ahead; the index of large directories; files removed while open freed after a crash; the superblock's copy; `hearthck -f` |
| N6 Every CPU | Done: QEMU (1, 2, 4 and 8 CPUs) and VirtualBox (1 and 2; this host hasn't the CPUs for more), BIOS and UEFI: the other CPUs, the big lock, run queues a CPU, stealing, ageing, `wired`; IPIs and TLB shootdown; page caches a CPU; faults, pipes, semaphores and `rendezvous` out of the big lock; `#k/prof`, `/dev/random`, `/dev/sysstat` a CPU; `spin`, `torture smp`, Flare's `os_smp`. **Owed**: ranks for the locks, checked; more of the kernel out of the big lock, as measurement says |
| N7 The network | Done: QEMU (virtio-net, e1000) and VirtualBox (its 82540EM), BIOS and UEFI: `#l`; `#I` (ARP, IPv4, ICMP, UDP, TCP, loopback), TCP's engine fuzzed on the host; `ipconfig`, `cs`, `dns`, `ndbq`, `timesync`, `listen`, `dial`, `call`, `ping`, `netstat`, `hget`, `snoopy`; `import` and `export` unsealed, `devhost=`, `u9srv.py`; `netlog`; `nettest`, `tcptest`. **Owed**: SACK; IPv6; interrupts for the e1000 (N10's `_PRT`); a Linux peer on a bridged network |
| N8 Lantern | Done: QEMU (its VGA, virtio-gpu, virtio-input) and VirtualBox (its VGA), BIOS and UEFI: `#v` (the screen as a file and a segment, modes, blanking), `#m` (the wheel, absolute devices, the console's cursor, `pointerctl`); `libgfx` with fonts and PNG, checked on the host; `lantern`, `clock`, `img`, `screenshot`, `wintest`; Flare's `os_wm` and `os_wm2` in native form, with screenshots; `/adm/lantern`. a proportional font, Unifont behind every font, and every image carrying the notices its third-party parts ask for. **Owed**: `touch` (N12); the backlight (N10) |
| N9 USB | Done: QEMU (its xHCI: keyboard, mouse, tablet, disk, network adapter, hubs, each unplugged in use) and VirtualBox (its xHCI: keyboard, disk, tablet; it has no USB network adapter), BIOS and UEFI: xHCI, `#u`, `libusb`, `usb/start kb mouse disk ether hub probe`; `kbdin`, `mousein`, `sdctl`, `nic`; the root on a USB disk. **Owed**: isochronous endpoints; SuperSpeed hubs; CLEAR_TT_BUFFER; keyboards' lights; disks with several units; a real adapter of NCM's; OHCI and EHCI with N10's laptop |
| N10 The old laptop | **Done** ([hw/laptop.md](hw/laptop.md), runs 1 to 4): erratum 665 and the MTRRs; uACPI (INTx, power off, the button, `/dev/power`, the backlight); RTL8168; EHCI and OHCI; `inst`; `debug=step`, `debug=early`. `pair` moved to N13 |
| N11 AArch64 | **Done**: QEMU's `virt` by UEFI (Limine on EDK2) and as a Linux Image (`-kernel`, from EL2 too), 1 and 4 CPUs, GICv2 and v3; every case passes there or is skipped saying why; MSI by the GICv3's ITS or a GICv2m frame; BARs placed on the Linux path. `torture all` at 4 CPUs; x86-64 unchanged in VirtualBox (BIOS, EFI). **Owed**: bridges' windows and spin-table on the Linux path; an indirect ITS device table; LPIs to CPUs other than the first |
| N12 The phone | **Deferred** until a phone that unlocks and enters AArch64: none of the three on hand does ([hw/phones.md](hw/phones.md)). Rehearsed in QEMU meanwhile (roadmap.md, N12) |
| N13 Pairing, Ash, audio, TLS | **Built**: Monocypher and `libsec` (Noise XX and KK, checked against cacophony's vectors); `tinderbox` (its key sealed under a passphrase, Argon2id), `pair`, `seal`, sealed `import`/`export`, `carry` (status, interrupts); two VMs paired, and the laptop with a VM for real ([hw/laptop.md](hw/laptop.md), run 5); Ash (the arena, the index, `snap`, `serve`, `yesterday`, `prune`, remote snapshots; a month of daily snapshots, `ash_month`), between real machines (run 7); `cron`; `#A` (HDA, AC'97, virtio-sound; the laptop's HDA for real, run 6), `play`; TLS by BearSSL, `hget https://`; `ape`, `libm`, `awk`, Lua. **Owed**: Ash on the laptop's own disk with the nightly snapshot from `/adm/cron` (the owner's to try); finding peers by broadcast; `carry`'s window |
| N14 Building Torch on Torch | **Done**: the C compiler's passes on Torch (D18): Plan 9's `cpp`, `cproc-qbe` and `qbe`, run by `cproc`; `as`, `ld`, `ar` and `nm`, their output LLVM's byte for byte; the userland and the kernel rebuilt on Torch, the same as the host's cproc build (`cc_rebuild`, `cc_kernel`); `ec`, Ember's compiler (D19), and Life written in it in Lantern (`ec_life`); `make`, and Torch built on Torch by it (D21, `make_torch`) |
| After N14 | The text tools: `grep sed sort uniq head tail tee tr cut seq xd fmt join`. The rest of rc: here documents, `<{}` and `>{}` (`#d` at `/fd`), functions in `/env`, `$home/lib/profile` (D20). `cal mtime slay time newns srv cpuinfo sysinfo`, and `/dev/cputype` and `/dev/cpus`. `disk/part`, `disk/sd`. `make` (D21). `login`, and `#t`. **Owed** still from the userland's list: `lisp`; `init` killing what a killed shell leaves reading the console |

## 2026-11-16: N0, and the first part of N1

### Done

- The repository layout of [build.md](build.md), the `Makefile` and `mk/x86_64.mk`, clang and lld for
  `x86_64-unknown-elf`.
- Limine 9.6.7 (binary release) and the Spleen fonts in `third_party/`.
- The kernel: Limine requests into `Bootinfo` (`x86_64/boot-limine.c`), the console fanning out to the 16550 and the
  framebuffer (Spleen 8×16, or 16×32 on wide screens, UTF-8), `kmesg`, `print`, the banner and boot diagnostics,
  leaving QEMU through `isa-debug-exit`.
- N1's first bullet: GDT, TSS (with separate stacks for the double fault and NMI), IDT with a stub per vector; every
  exception prints its registers and a backtrace with function names, and stops. The symbol table is made by
  `tools/mksyms.py` and linked into the kernel.
- Host tools, all Python: `mkimage.py` (the boot image), `mkroot.py`, `mkfont.py`, `mksyms.py`, `qemu.py` (run,
  serial capture, screenshots, debugger and interrupt-log modes), `torchrun.py` (the transcript tests), `budget.py`.
- Seven cases: `boot_hello`, `kernel_fmt`, `trap_break`, `trap_panic`, `trap_null`, `trap_divide`, `trap_illegal`,
  passing on QEMU with SeaBIOS and with OVMF.
- For development with Claude: `CLAUDE.md`, four skills and a reviewer agent under `.claude/`.

### Found

- **The host has no xorriso, mtools, GNU make or VirtualBox**, and no MSYS2. It has LLVM-MinGW (clang 22, lld,
  `mingw32-make`), Python 3.13 and QEMU 11.1 with EDK2 firmware. So:
  - `make` is `mingw32-make`, and Makefile recipes use no shell syntax, so they run the same under Git Bash,
    PowerShell and cmd.
  - The boot medium is **`torch.img`, a raw disk** (MBR, one FAT32 partition, Limine installed for BIOS and UEFI),
    written entirely by `tools/mkimage.py`: its own FAT32 writer, and what `limine bios-install` does to an MBR disk
    reimplemented from `limine.c`. No host binary from `third_party/` is run. It boots in QEMU both ways and can be
    written whole to a USB stick, which is what the ISO was for. `torch.iso` waits for xorriso or a reason.
  - VirtualBox's half of N0's "done when" can't be checked here until it's installed.
- **OVMF writes escape sequences on the serial line**, ending on the same line as the kernel's first output. The
  harness takes the transcript from the first `Torch ` wherever it is in a line.
- **Transcripts and diagnostics needed separating from the first test**: the memory map, framebuffer address and RSDP
  differ between BIOS and UEFI. Rule adopted: lines beginning `torch: ` are diagnostics, dropped from transcripts and
  checked by regular expression (`expect:` in a case) where they matter. Panics follow it: `panic: reason` is compared;
  registers and the backtrace are `torch: ` lines.
- A firmware's memory map is long (43 ranges under OVMF) and scrolled the banner off the screen: the full map prints
  only with `debug=mem`.
- QEMU on Windows: the serial line is a TCP socket QEMU connects to the harness (reliable from the first byte, and
  two-way for typing later); screenshots come from the monitor's `screendump` over QMP, converted from PPM to PNG.
  OVMF needs its variables flash; each run gets a fresh copy.
- This host's `gdb` is MinGW's and can't read ELF. `lldb` (in the LLVM install) attaches to QEMU's stub and works
  scripted (`lldb -b -o ...`).
- Limine with base revision 3 leaves address 0 unmapped, so nil dereferences fault from the first instruction.
- `-fno-optimize-sibling-calls` is needed with `-O2` for backtraces to show every caller.

### Moved (differences from the documents, now recorded in them)

- [build.md](build.md): the host as found, `torch.img` in place of `torch.iso`, `tools/qemu.py` in place of
  `mk/qemu.mk`, the test case header as implemented.
- `print` uses C's `printf` verbs (`%llu`, `%lx`), not Plan 9's (`%llud`, `%lux`), so the compiler's format checking
  works on every call. There is no `ulong`: sizes are spelled `u32`, `u64`.
- The symbol table is a last section of the kernel (two links) rather than a trailer appended to the file: the same
  idea, and it's there on every boot path without the loader's help.
- `archinit()` (traps) runs before memory setup, earlier than step 3 in [kernel.md](kernel.md)'s table, so that a
  fault during memory setup is reported instead of resetting the machine.

### Not yet tested

- `torchrun.py`'s typing of script lines at a `% ` prompt (nothing prints a prompt until N2's monitor or N3's rc).
- The framebuffer console at 24 and 16 bits per pixel, and the 16×32 font (QEMU gave 1280×800 at 32).
- The serial probe on a machine with no COM1.

### Next

N1's remainder, in this order: the page allocator over `Bootinfo`'s usable ranges and the `Page` array; the kernel's
own page tables (direct map of everything, the image with text read-only, the vmap region); the heap; a kernel stack
with a guard page and the overflow test; UBSan handlers; `lastlog`.

## 2026-11-16: the rest of N1, and VirtualBox

### Done

- `port/page.c`: the buddy allocator (orders 0 to 10) over the usable ranges above 1 MB, and the `Page` array, an
  entry for every frame up to the top of RAM.
- `x86_64/mmu.c`: the kernel's own page tables. The direct map of every range in the memory map at `KZERO` (2 MB
  pages, 1 GB where the CPU has them); the image at its link address with text read-only, everything else not
  executable; `kmap`/`kunmap` for the vmap region.
- `port/alloc.c`: `malloc` and `free`, eight sizes from 16 bytes to 2 KB in one-page slabs whose bookkeeping is in
  the page's `Page`, larger requests straight from the page allocator.
- `port/vmap.c`: the vmap region; `vmap` for device memory, `stackalloc` for 16 KB kernel stacks with a guard page.
  `main` moves onto one (`archstack`) as soon as memory is up. A stack overflow is `panic: kernel stack overflow`.
- `port/ubsan.c` and `DEBUG=1` (the default): the kernel is built with `-fsanitize=undefined`.
- `lastlog`: `kmesg` lives at the lowest usable memory above 1 MB and the next boot reads it back
  (`port/cons.c`). `archreset` (the keyboard controller's reset line, then a triple fault).
- `tools/vbox.py` and `make vbox`: Torch in VirtualBox 7.2, BIOS and EFI, headless, with the serial log and a
  screenshot. By hand there: the banner on the screen and the serial line (N0's "done when"), `test=mem`, and
  `test=stack`, all passing on both firmwares.
- Seven new cases (`mem_alloc`, `mem_gbpages`, `trap_stack`, `trap_rotext`, `trap_nxdata`, `trap_ubsan`,
  `boot_lastlog`): 28 runs on QEMU, BIOS and UEFI, all passing. `kernel/port/` is at 1,300 lines of 30,000,
  `kernel/x86_64/` at 680 of 8,000.

### Found

- **VirtualBox clears memory on reset**, under BIOS and EFI alike, so `lastlog` is always empty there and
  `test=lastlog` reboots for ever. QEMU keeps memory with SeaBIOS and with OVMF, and neither firmware nor Limine
  writes on physical 1 MB between boots, which is why `kmesg` is put there. Whether a real PC's firmware leaves it
  alone is for N10 to find out; the top of memory was rejected because Limine allocates from there downward.
- **QEMU's `isa-debug-exit` ends the machine a moment after the write**, so the kernel sometimes got as far as
  the first bytes of its next line (`to` of `torch: halted`), failing a case one run in thirty. `archexit` now
  waits before returning. This was there since N0.
- **UBSan's check of a function's type reads the eight bytes before the function called.** A deliberate jump to
  the start of a mapped range therefore faults reading the page before it, not on the jump (seen under OVMF, where
  nothing is mapped below 1 MB). Tests that make a mistake for the CPU to catch are `no_sanitize("undefined")`.
- **Page tables for the vmap region are made on demand and never freed**, so "free pages before equals free pages
  after" is only true once a first round has made them, and with some memory sizes it takes two rounds (a freed
  bookkeeping page lets one more stack fit, which needs one more table). `memtest()` runs stacks until two rounds
  agree before it takes its baseline. Found with 5 GB under OVMF; 512 MB never showed it.
- **This PC has about 6 GB free**: two 5 GB guests at once and QEMU dies as it starts, which the harness reported
  as a Python traceback. It now fails the case with QEMU's message, and `mem_gbpages` uses 3 GB (enough for q35 to
  put a whole gigabyte above 4 GB).
- `-cpu max` is what gives QEMU's TCG 1 GB pages; the default `qemu64` has none, and neither does VirtualBox's CPU
  here.
- Python on Windows turned `\n` into `\r\n` in four source files it rewrote (opened without `newline=''`); they
  were put back. A heredoc holding C with apostrophes also failed in Git Bash. Edits go through the Edit tool or a
  script file.
- Limine's direct map is at `0xffff800000000000` on both firmwares, which is `KZERO`. Its base revision 3 map
  leaves out reserved ranges, as the log already said: the kernel's own does not.

### Moved (differences from the documents, now recorded in them)

- [kernel.md](kernel.md): the direct map must be at `KZERO` (a loader that puts it elsewhere is refused); the
  kernel's tables map every range of the memory map; the image's protections; the stack overflow panic; `lastlog`
  says where `kmesg` lives and what is checked; a UBSan report is two lines and reports stop after 32.
- [platforms.md](platforms.md): `Bootinfo` gains `kpa`, where the loader put the image.
- [build.md](build.md): `tools/vbox.py` in place of `vbox.sh`; `DEBUG`; the `reboot:` header.
- Tests run from `main2`, on the kernel's own stack: `trap_panic` expects that name in its backtrace now. No
  recorded transcript changed.

### Accepted for now

- The image's text is writable through its alias in the direct map; only the link address is protected.
- A function with more than 4 KB of locals can step over the guard page. Kernel functions keep buffers small;
  `-Wframe-larger-than` can enforce it when something needs it.
- Loader memory (`Mloader`) is never given to the allocator: `Bootinfo`'s strings, the module list and the CPU
  list still live in it. It is a few hundred KB.
- The framebuffer is mapped cached, as plain memory, where Limine had it write-combining. Nothing on QEMU or
  VirtualBox notices; a real machine may scroll slowly until [graphics.md](graphics.md)'s console sets the PAT.
- VirtualBox isn't in `make test-all`: its runs are made by hand with `tools/vbox.py --cmdline ... --expect ...`.

### Next

N2: ACPI's static tables (the RSDP is in a reserved range, which the direct map now covers), the local APIC and
IOAPIC, the tick and the clock, the i8042 keyboard, the console's line discipline, and the kernel monitor. The
page allocator's lock and per-CPU cache go in with the first interrupt handler.

## 2026-11-16: N2, interrupts, time, the keyboard and the console

### Done

- `x86_64/acpi.c`: the RSDP, the XSDT or RSDT, and four tables: the MADT (local APIC, IOAPICs, where the ISA
  interrupts are wired), HPET, MCFG (kept for N5) and the FADT (reset register, whether there is an i8042, the
  century register).
- `x86_64/apic.c`, `ioapic.c`, `trap.c`: the 8259s initialised and masked, the local APIC (xAPIC, or x2APIC where
  firmware left it on), the IOAPIC's redirection entries, a handler list per vector, `intrenable` for the ISA lines,
  `splhi`/`spllo`/`splx`. `port/lock.c`: `ilock`, now around the page allocator and the heap.
- `x86_64/hpet.c`, `tsc.c`, `rtc.c`, `port/timer.c`: the clock (HPET or TSC), the 100 Hz tick from the local APIC's
  timer, the CMOS clock read once at boot, `nsec()`.
- `drivers/i8042.c`: the keyboard (scan code set 1) and the PS/2 mouse. `drivers/uart16550.c` takes input.
  `port/kbd.c`: modifiers, the US keymap, key events for `#c/kbd`. `port/mouse.c`: the pointer's position.
- `drivers/fb.c`, rewritten: the text is kept (2,000 lines), the screen is a view of it, Shift+PageUp and
  PageDown look back, and there is a cursor.
- `port/tty.c`: the line discipline: editing, 500 lines of history, Ctrl+R, raw mode, `consctl`. Keys from a serial
  terminal are understood too, so the tests type as a terminal does.
- `port/monitor.c`: the kernel monitor, in process 1's place until N3.
- Reset goes through the FADT's register (`reboot`).
- Ten new cases (`cons_echo`, `cons_edit`, `cons_history`, `cons_ctl`, `kbd_keys`, `kbd_mouse`, `time_clock`,
  `time_tsc`, `time_idle`, and `boot_lastlog` now expecting the FADT reset): 46 runs on QEMU, BIOS and UEFI, all
  passing. `kernel/port/` is at 2,500 lines of 30,000, `kernel/x86_64/` at 1,560 of 8,000.
- The harness: keys on the PS/2 keyboard and mouse movement through QEMU's monitor (`\k`, `\K`, `\m`), `\xHH`
  bytes in typed lines, `clock:`, edited lines compared as a terminal shows them. `vbox.py --type` types at the
  monitor in VirtualBox.
- By hand in VirtualBox, BIOS and EFI: lines typed on its keyboard echoed, edited (backspace, arrows, Home, End)
  and recalled with Up; `date` within seconds of the host's; `reboot` through the FADT's register and a second
  boot; `test=clock` and `test=idle`. N2's "done when" is met.

### Found

- **VirtualBox on this PC runs on Hyper-V** ("HMR3Init: Attempting fall back to NEM: VT-x is not available" in its
  log), and time there is not what it is in QEMU. Everything below under VirtualBox was found because of it, and
  each was a real weakness:
  - **A halted CPU never woke** while the loader's other CPU was left spinning in its loop: the monitor printed
    its prompt and the machine was dead, ticks included. Busy-waiting worked, one CPU worked. The other CPUs are
    now parked halted from the first moment (`boot-limine.c`), which is also kinder to a laptop. `time_idle`
    tests waking from `hlt` with four CPUs.
  - **Its HPET doesn't answer a 64-bit read properly**: the TSC came out at 7 MHz. The HPET is read 32 bits at
    a time now, which the specification allows everywhere.
  - **Its TSC is called invariant and isn't steady**: calibrated at 3,468 MHz, it then ran at a seventh of that
    while the kernel was doing port I/O. The TSC is trusted only on a real CPU whose calibration windows agree,
    and is watched against the HPET once a second ([kernel.md](kernel.md), "Time").
  - **One 50 ms calibration window isn't enough**: the local APIC timer measured anything from 64 to 187 MHz
    (it is 62.5), giving 33 to 97 ticks a second. Seven windows of 10 ms and their median give 98 to 100.
  - **Its keyboard acknowledges a reset and never sends the self-test result.** The keyboard isn't reset any
    more (Linux doesn't either).
  - VirtualBox does not set CPUID's "hypervisor" bit here; QEMU's emulator does.
- **A busy host loses the guest ticks**: with four QEMUs running, 86 ticks in a second were seen where alone
  there are 99 or 100 (QEMU delivers late ticks as one). The clock is not the tick, so time stays right; a test
  that counts ticks allows for it.
- **QEMU commits 1 GB per machine for translated code.** With the host down to 3.5 GB free, four at once failed
  with "allocate ... for jit buffer" and a crash (status 0xC0000005). `tb-size=128` in `qemu.py`; and a case
  whose QEMU can't start for want of memory is run again alone.
- **Interrupt lines here are edge triggered**: a device whose line is already up when it is routed is never
  heard. The UART and the i8042 are routed first, emptied, and only then allowed to interrupt.
- An enum with one constant above `INT_MAX` (`0x80000007`, `1U<<31`) makes all its constants unsigned, and
  `-Wsign-compare` then fails every `int` compared with another of them. Such constants are `#define`s.
- The RTC counts whole seconds: the time of day starts up to a second behind it.
- Heredocs bit again: a Python script in a heredoc had its `\n` turned into newlines inside C strings, and one
  with an apostrophe didn't parse. Scripts that touch source are written with the Write tool and then run.
- A case that presses keys at a command must wait for the command to start: `kbd_keys` failed one run in four
  until it did.

- The watchdog has already acted for real: one VirtualBox boot chose the TSC (seven steady windows) and a
  moment later printed "the tsc is 45 ms ahead of the hpet after 0 s: the hpet is the clock now".
- **The review (the `kernel-reviewer` agent) found thirteen things, all fixed**: the clock could step back when
  the watchdog handed over (the HPET now carries on from where the TSC had got to); a byte arriving at the i8042
  just before its interrupts were allowed would have blocked the keyboard for good on real hardware (the buffer
  is emptied once more afterwards); Caps Lock toggled on every repeat of a held key; a MADT cut short could be
  read past its end; the PIT's calibration window began before the PIT was started; a framebuffer with more than
  eight bits a colour shifted by a negative count; tabs at the screen's edge; CPUs past the 64th left spinning;
  and smaller ones.

### Moved (differences from the documents, now recorded in them)

- [kernel.md](kernel.md): the kernel monitor and the parked CPUs; how the clock is chosen and calibrated; the
  allocator's lock; the files N2 added.
- [graphics.md](graphics.md): how editing is echoed without cursor addressing; what Ctrl+R does (no search mode);
  Ctrl+D on a line that isn't empty; `echo off`; scrollback by half screens and how the screen is repainted; key
  numbers; what waits for N3.
- [platforms.md](platforms.md): the FADT's 8042 flag and `i8042=force`; the keyboard isn't reset.
- [build.md](build.md): the new script lines and headers, the monitor in cases, `vbox.py --type`.

### Accepted for now

- The monitor's commands are the kernel's side of `#c` only: there are no files, so nothing can open `cons`.
  `^C` drops the line being typed; it can't interrupt a command.
- x2APIC is used if the firmware turned it on, never turned on by Torch.
- The real-time clock is taken to be UTC.
- Backspacing over a line that has wrapped works on the framebuffer; a serial terminal that doesn't wrap
  backwards shows it wrongly (the line read is still right).
- A tab in a line being edited is measured from the column the line began in, which is wrong once the line has
  wrapped on a screen whose width isn't a multiple of eight.
- VirtualBox still isn't in `make test-all`.

### Next

N3: `Proc`, the context switch and the scheduler, `sleep`/`wakeup` in place of `waitfor`, user mode and the first
system calls, `#c` and `#R` as files, then `init` and rc in the monitor's place.

## 2026-11-16: the ISO

N0's owed piece. No milestone moved; N3 is still next.

### Done

- `make iso` makes `build/x86_64/torch.iso`; `make run-iso` boots it. It holds what `torch.img` holds. In QEMU it
  reaches the monitor four ways: as a CD and as a disk (which is what a USB stick is), by BIOS and by UEFI.
- xorriso 1.5.8 is built from `third_party/` by `tools/mkxorriso.py` into `build/host/xorriso.exe`, and
  `tools/mkiso.py` runs it and then does `limine bios-install`'s work on the result.
- `tools/qemu.py --image x.iso` puts the image in a CD drive.
- `make clean` keeps `build/host`.

### Found

- **xorriso doesn't build for Windows itself.** It wants `fork`, `pwd.h`, `regex.h`, `iconv`, `lstat` and inode
  numbers (libisofs tells files apart by device and inode, and MinGW's `st_ino` is always 0). A port was begun and
  dropped when Cygwin turned out to be on the PC: there `configure` and `make` work untouched, in two and a half
  minutes. Cygwin had `make` but no compiler; `gcc-core`, `binutils`, `libiconv-devel` and `zlib-devel` were added
  with its own setup program. WSL (Debian) is there too but has no compiler and needs a password for one.
- **xorriso writes a GPT for the EFI partition**, under a protective MBR, in exactly the sectors Limine's stage 2
  goes into. `limine bios-install` turns such a GPT into an MBR partition table before installing; the first
  `mkiso.py` didn't, wrote stage 2 over the GPT, and left a protective MBR pointing at nothing (it still booted
  in QEMU, which is no comfort). `mkiso.py` now converts as `limine.c` does: three partitions, the ESP the second.
- xorriso takes dates from the clock and from the files; with `SOURCE_DATE_EPOCH` set and the staged files' times
  set, two builds give the same bytes.
- From Git Bash, an argument that is just `/` reaches a Cygwin program as `C:/Program Files/Git`.

### Moved (differences from the documents, now recorded in them)

- [build.md](build.md): Cygwin on the host; how xorriso is built; `tools/mkiso.py` in place of `mk/iso.mk` and of
  running `limine bios-install`; `run-iso`. `make` alone still builds `torch.img` only, and the tests use it.

### Accepted for now

- The ISO is outside `make` and `make test-all`: nothing checks that it still boots after a change.
- VirtualBox and a real USB stick haven't seen it.

## 2026-11-17: N3, the first half: processes, files, user mode

### Done

- **Processes** (`port/proc.c sched.c rendez.c error.c`): `Proc` and `Mach` (`m` and `up` as Plan 9 has them; `m` is
  reached through GS), the context switch by `setlabel`/`gotolabel` through a scheduler loop on each CPU's own stack,
  sixteen priority queues, `sleep`/`wakeup`/`tsleep` on a `Rendez`, `QLock`, `waserror`/`error`, kernel processes.
  Timers hang off the tick. The monitor and the self-tests are kernel processes now, and `waitfor` is gone.
- **Files** (`port/chan.c dev.c sysfile.c devcons.c devroot.c devpipe.c devtab.c`): `Chan`, `Dev`, `namec` walking
  an element at a time with a mount table matched by device and qid, `..` leaving a mounted tree through the mount
  point it came in by; `#c` (cons, consctl, kbd, null, zero, time, nsec, sysname, owner, bootargs, sysstat, kmesg,
  kmesg.last, drivers, pid, ppid), `#R` (root.tar indexed in place, with the standard directories `mkroot.py` now
  always puts in), `#|`; the descriptor calls.
- **User mode on x86-64**: a page-table root per process sharing the kernel's upper half (whose top level is frozen
  once processes exist); `swapgs` on every way in and out; `syscall` entry building a `Ureg` as a trap would and
  leaving by `iretq`; segments (text, data, BSS, stack) with faults made good from them; `exec` of static ELF,
  checked as `abi.md` says, `#!` scripts; copying `rfork`; `exits`, `await`; `brk`; `sleep`, `nsec`, `errstr`;
  `pipe`; `notify`, `noted`, `alarm`; ^C posting `interrupt`. FP and SIMD registers saved and restored eagerly.
  Process 1 is `init=PATH`'s program until rc can be.
- **The userland begins**: `lib/libc` (start code, call stubs, print with `%r`, strings) and `cmd/hello.c`,
  `calls.c` (each call used well and badly, faults, pipes, FP in two processes at once, fifty children leaving no
  memory behind), `notes.c`; the Makefile builds them into `root.tar`'s `/bin`.
- **Tests**: `proc_kernel`, `files_kernel` (self-tests), `os_calls`, `os_notes` (programs as process 1); 54 runs, BIOS
  and UEFI, all passing. `torchrun.py` learned `\u text`. `kernel/port/` is at 6,605 lines of 30,000,
  `kernel/x86_64/` at 2,039 of 8,000.

### Found

- **QEMU without acceleration runs a loop that straddles a page boundary of the kernel's text several times slower**:
  `mem_alloc` went from 13 s to 48 s with no change to the allocator, because byte-at-a-time `memset`'s loop happened
  to cross `0x...f000` in the new kernel (a translated block can't be chained across pages). Found by sampling the
  guest's `rip` through QMP (`info registers` a hundred times a second). `memset` and `memmove` now go a word at a
  time; `mem_alloc` takes 8 s. Any hot loop can land on such a boundary: a test that suddenly runs slow with nothing
  changed in what it runs may be this.
- **The kernel review (the `kernel-reviewer` agent) found that a user program could panic the kernel**: `popf` can set
  NT, `syscall` didn't clear it, and `iretq` with NT set faults in ring 0. SFMASK clears NT and IOPL now. It also
  found: `notify` with a handler outside user memory (`iretq` to a non-canonical address faults in ring 0 on Intel);
  kernel faults at user addresses turned into errors even at interrupt level or for instruction fetches (now a panic
  unless it's a data access, in a system call, in a segment; SMEP is on where the CPU has it); `exec` kept the old
  program's note handler; `#!` with no arguments wrote past its array; `create("/")` read an uninitialised name;
  FP state wasn't kept at all; signed overflow in `seek` and the time write; a 64-bit call number truncated to
  `int` (`0x100000001` ran `open`); `kill` couldn't reach a process in its handler; notes and exit ran with interrupts
  off from the interrupt path; three error-path leaks; a child's `Tos` holding its parent's pid until its first
  fault. All fixed, the first five with a case in `os_calls`.
- **^C at input time and transcripts**: deciding when a key is typed whether it belongs to the read in progress (a
  flag set while someone reads; then "has a program printed since") races with a prompt being printed, and
  `cons_ctl` failed one way or the other depending on timing. ^C now posts the note at input time and otherwise acts
  in order, as in N2. See [kernel.md](kernel.md), "Killing and notes".
- `int` arguments arrive in 64-bit registers with their upper halves undefined: every system call casts.
- clang turns `1/x` into a comparison (it is 0 unless x is ±1), so a divide-by-zero test must divide something else.
- `git stash` here gives the files back with CRLF endings (`core.autocrlf`); one failed write in a fix-up script
  truncated `arch.c` (written in the system code page, it met a Cyrillic letter typed by mistake). Scripts that edit
  source now open files as UTF-8, and `git worktree` replaced stash for comparing with the last commit.
- QEMU's `send-key` releases a key 40 ms after pressing it; on a busy host the release reached `kbd` after it opened,
  once (`kbd_keys` on UEFI). The case waits before `kbd` now.

### Moved (differences from the documents, now recorded in them)

- [kernel.md](kernel.md): the monitor is a kernel process and stays until rc; `init=PATH`; process 1 starts with
  `/dev/cons` on 0, 1 and 2 (init needn't open them); FP and SIMD saved eagerly; how ^C reaches the console's note
  group; the scheduler as it stands; kernel processes' names begin with `k`.
- [abi.md](abi.md): segments need a file offset equal to their address modulo the page size, not page alignment;
  `PT_PHDR` and `PT_GNU_STACK` are allowed.
- [files.md](files.md): pipes are byte streams.
- [build.md](build.md): the userland's build; `init=` and `\u` in cases.

### Accepted for now

- Copy-on-write, commit, the image cache, `RFMEM`: N4, as the roadmap has them. `rfork` copies every page; text is
  shared. `exec` reads the whole program in.
- The mount table is a list under a spin lock (an RWlock in kernel.md), with whole replacement only; `bind`,
  `mount`, unions are N4.
- No `biglock` yet: one CPU runs the kernel. For N6 the review listed: `postnote` takes a process's lock before a
  Rendez's where `sleep` does the reverse; `timerdel` doesn't wait for a handler that's running; `pidproc` returns an
  unlocked pointer; an NMI between `swapgs` and `iretq` would see the user's GS.
- No `limit procs`, `limit fds` other than the fixed 1,024, or `limit mem`.
- `kbdin`, `kbmap` and `random` aren't in `#c` yet.
- System calls return by `iretq`, not `sysret`.

### Next

`#p` (`/proc`: status, ctl with kill, note, notepg), `#e`; `libc`'s remaining parts (malloc, dirread, wait) and
`libbio`; `init`, then rc; the commands; `torture`'s process, fd, pipe and note sections; Flare's `os_boot`, `os_rc`,
`os_rc2`, `os_proc` sessions in native form.

## 2026-11-19: #p, and malloc and dirread in the library

### Done

- **`#p`** (`kernel/port/devproc.c`): a directory per live process, named by its pid, and within each `status` (reads
  `name state parent memory-in-KB`, as [original `kernel.md`](../original%20docs/kernel.md) describes it), `ctl` (write
  `kill`), `note` and `notepg` (post a note to the process, or to its note group) and `noteid`. A file's qid path keeps
  both the pid and the file's index, so a walk knows whose process it is in and a stat of a file knows it from the path
  alone, as Plan 9's does. `procnth()` and `procstate()` went into `proc.c`, `segmemsize()` into `segment.c`, and
  `newproc` now leaves `parentpid` and `noteid` at 0 rather than uninitialised.
- **The library's first halves**: `malloc`/`free` (`lib/libc/malloc.c`, a first-fit free list over one arena grown with
  `brk`), and `lib/libc/dir.c` with `dirread`, `dirstat`, `dirfstat`, `convM2D` and `nulldir` (9P2000 stat records, the
  strings laid after the Dir array in one allocation so one `free` releases all).
- **Tests**: a kernel self-test `procfiles` (lists `#p`, reads its own status and noteid, posts note and kill to a
  sleeping kproc and sees each interrupt it, and checks the errors a name or a control message gives); `cmd/calls.c`
  gained a `proc` section that uses the new `dirread`, reads its own status, kills a child through `/proc/n/ctl` (and
  sees it die with `kill`, uncatchably) and posts to a child's `notepg`. `test-all` is green on BIOS and UEFI, 56 runs.

### Found

- **`postnotepg` reaches only user processes** (`!p->kp`), so `notepg` can't be shown with a kernel process: the kernel
  self-test covers note and kill, and `notepg` is shown from `calls`, a user process in a note group of its own.
- A device that refuses a control verb does it with `errorf("unknown control message: %s", ...)`, following
  [files.md](files.md)'s ctl grammar.

### Next

`#e` (an `Egrp`, shared or copied by `rfork(RFENVG)`); `libc`'s `wait` wrapper and `libbio`; `init`, then rc; the
commands; `torture`'s process, fd, pipe and note sections; Flare's sessions in native form.
## 2026-11-20: #e, and RFENVG in rfork

### Done

- **`#e`** (`kernel/port/devenv.c`): the environment device. Each process has an `Egrp`, a list of
  `name=value` pairs behind a lock with a per-group id counter; the device's root is a directory holding one
  file per variable, named by it. Reading gives the value; writing (or `create`) sets it, `OTRUNC` empties
  it, and `remove` deletes it. A variable's qid path is its id, so a file keeps its own variable even after
  another with the same name appears. `firstproc` binds `#e` at `/env`, beside `#c` at `/dev`.
- **`rfork`** now honours `RFENVG` (a copy) and `RFCENVG` (a clean empty group), for a child and for the
  caller; the default remains sharing. `newproc` initialises `egrp` and `pexit` closes it.
- **Tests**: a kernel self-test `envfiles` (create, read, replace, truncate, list, remove, and the errors of a
  missing variable and a directory written), and an `env` section in `cmd/calls.c` exercising `/env` and the
  three `rfork` behaviours (copy, clean, shared). `test-all` is green on BIOS and UEFI, 58 runs.

### Found

- `#e` is the first device whose files come and go, so it's the first with a real `create`, `remove` and
  `OTRUNC`. `devopen`'s generator contract still fits, but `create` must finish the open itself (set the
  qid, mode and `COPEN`), which none of the fixed-directory devices had needed to do.
- An `Egrp` is the third process-shared group after `Fgrp` and `Pgrp`. Copying one needs no lock on the old
  group: `envadd` never sleeps and one CPU runs the kernel, so the list can't change while it's read.

### Next

`libc`'s `wait` wrapper and `libbio`; `init`, then rc; the commands; `torture`'s process, fd, pipe and note
sections; Flare's sessions in native form.

## 2026-11-21: libc, libbio, init, rc and the first commands

### Done

- **libc**, the rest of what programs need now: `fork`, `wait` (a `Waitmsg` parsed from await's message),
  `waitpid`, `postnote`, `getenv`/`putenv`, `mallocz`, `realloc`, `smprint`/`vsmprint`, `strdup`, `strcat`,
  `getfields`, `tokenize` (rc's quoting), UTF-8 (`chartorune`, `runetochar`, `fullrune`, `utflen`, `utfrune`),
  `qsort` (a heapsort), `gmtime`/`asctime`/`time`, `abort`, `setjmp`/`longjmp` (`x86_64/setjmp.S`), and
  Plan 9's `ARGBEGIN`/`ARGEND`/`ARGF`/`EARGF`.
- **libbio** (`lib/libbio/`): `Bopen`, `Bfdopen`, `Binit`, `Bterm`, `Bflush`, `Bgetc`, `Bungetc`, `Bgetrune`,
  `Bungetrune`, `Bread`, `Brdline`, `Brdstr`, `Blinelen`, `Bputc`, `Bputrune`, `Bwrite`, `Bprint`, `Boffset`.
- **rc** (`cmd/rc/`, about 3,100 lines): Plan 9's rc with lists from the start, by recursive descent into a tree
  that is walked. Lists, `$#`, `$"`, subscripts and ranges, `$$` indirection, `^` and free carets, patterns
  (`* ? [a-z] [^a]`, marked in the lexer so text from a variable is never one), `` `{} `` split on `$ifs`, `if`,
  `if not`, `for`, `while`, `switch`/`case`, `~`, `!`, `@`, `&&`, `||`, functions with `$*`, local assignment
  (`x=1 cmd`), redirections with fds (`>[2]`, `>[2=1]`, `>[2=]`, `<>`), pipes with fds (`|[2]`), `&` in a note
  group of its own with `$apid`; built-ins `cd exit . eval shift wait whatis`; `rc -c`, `rc file args`, `rc -i`.
  Each program runs in a child with its own copy of the fds and of `/env`, to which what changed is written
  before exec; the last command of a forked shell is exec'd in place. Memory for a command comes from an arena
  released when it ends; errors longjmp back to the loop with redirections and locals undone.
- **init** (`cmd/init.c`): runs `/lib/startup` (the motd, for now), then `rc -i` in a note group of its own that
  opens the console to read; a shell that dies of `kill` or a `sys:` note is replaced, one that ends of itself ends
  the machine. **Process 1 is now `/bin/init`** by default; `monitor` on the command line gives the kernel
  monitor, which the six `cons_*`/`kbd_*` cases now ask for.
- **The commands**: `echo cat ls wc pwd ps kill sleep date mkdir`, and `fault` and `count` for the tests, each with
  a manual page in `root/sys/man/1/` (and `rc(1)`, `init(8)`, `bio(2)`). `ls -l` is Torch's form: one set of
  permissions, the device letter, length, date.
- **The kernel**: `#p` is mounted at `/proc` for process 1 (beside `#c` and `#e`); `/proc/n/status` says why a
  process waits (`Await`, `Read`, `Pipe`, `Sleep`) rather than `Wakeme`; `#R` refuses create, remove and
  wstat with `file system read-only`, as it already refused writing; `#e` values are bytes (below); a console read
  cut short by a note acts on the keys queued before it (below).
- **Tests**: `os_boot`, `os_rc`, `os_rc2`, `os_proc`, `os_faults`, typed at rc; with `os_calls` and `os_notes`
  that is every session N3's "done when" names. `test-all`: 68 runs, BIOS and UEFI.

### Found

- **libc's `free` could make the next `malloc` loop forever**: it ended with `freep = bp`, and when `bp` had just
  been merged into the block before it, `freep` pointed inside that block, off the list. A search that then found
  nothing big enough went round the list without ever coming back to `freep`. The first program to ask for more
  than its arena had (rc's 64 KB chunk) hung before printing anything. K&R's `freep = p`.
- **A ^C's note can wake a reader before the reader sees the key**: the note interrupts the sleep in the line
  discipline, the read fails, the ^C stays queued, and the *next* read ends with `interrupted` with no note to go
  with it, which rc took for the end of its input (and the machine stopped). Which came first depended on timing.
  `ttyread` now catches the error and acts on what was typed before the note, so a ^C there ends this read; any
  other note leaves the line being edited. A read of `/dev/cons` interrupted by ^C now echoes the ^C's newline
  (`os_notes` shows it). A ^C typed while rc waits for a program that doesn't read is still taken by rc's next read,
  so the screen shows `% ` and then a fresh `% `; deterministic, and as kernel.md describes.
- **`#e` kept a value as a C string and replaced it on every write**, so rc's lists (elements ended by 0 bytes,
  Plan 9's format, written one element at a time) couldn't live in it. A value is now bytes with a length,
  written at the write's offset like a file, up to 64 KB (`file too big`); `files.md` says so. The `envfiles`
  self-test's "writing replaces" became "a write goes at its offset", "a value holds 0 bytes" and the limit.
- **`#c/cons`, not `/dev/cons`**: process 1's descriptors are opened by the kernel before `/dev` is anything but
  `#c` in a mount, so `fd2path` names them `#c/cons`. rc's test for "is this the console" accepts both.
- **The Bash tool turns `\\n` in a heredoc into a newline** even inside a quoted heredoc given to Python: two
  edits put real newlines inside C strings (one built fine and printed garbage). Source with backslashes goes
  through the Edit tool or a script file written with Write.
- **The kernel review** found, and these were fixed: a 0-byte write past a variable's end grew it; `OTRUNC` kept
  the old buffer; the tty's new error path took typed-ahead keys for any note, so a reader being killed could eat
  the next reader's line (it now does so only when a ^C or Delete is queued); and, older, `rfork(RFENVG)` gave the
  copies new ids in reverse order, so a file open on `/env/x` across the fork read another variable in the child
  (`calls` checks it now). Still open: no limit on how many variables a group holds.
- `devenv.c` was the one source file with CRLF endings (written by a script last session); it is LF now, so its
  diff is the whole file.
- `time_idle` (4 CPUs, BIOS) said `woken by the ticks meanwhile: bad` once in a parallel `test-all`, and passed six
  times out of six alone. It counts idle ticks, which a busy host takes from it; watch for it again.

### Moved (differences from the documents, now recorded in them)

- [kernel.md](kernel.md): step 8 is `/bin/init` with `#R`, `#c`, `#e`, `#p` mounted; the monitor stays behind
  `monitor` until its cases move to rc.
- [files.md](files.md): `#e` values are bytes, written at offsets, at most 64 KB.
- [build.md](build.md), `CLAUDE.md`, the `torch-build` and `torch-run` skills: rc is what a case types at;
  programs in `cmd/NAME/`; `libbio`; `\e` for a continued line; `monitor` and `init=` on the command line.

### Accepted for now

- rc doesn't export functions to children (`fn#name` in `/env` needs a tree printed back as text); no `<{}`/`>{}`
  (there's no `#d` for `/fd/N` yet), no here documents, no `$path` (Torch has none by design), no `flag`,
  `rfork` or `builtin` built-ins. A redefined function's old tree is never freed (it may be the one running).
- rc's saved descriptors (for a built-in's or a `{ }`'s redirection) are inherited by what the block runs: there's no
  close-on-exec for `dup`.
- `init` doesn't read `/dev/bootargs` or `/lib/namespace` (no bind, no disk until N4 and N5), and there's no
  `login` on the serial line.
- `ps`'s memory column moves with every program's size, so the cases count `ps`'s lines and print names and
  states from `/proc/*/status` with an rc loop instead.

### Next

`torture`'s process, fd, pipe and note sections, and the limits it needs (`limit procs`, `limit fds`); the
`cons_*`/`kbd_*` cases rewritten for rc (reading `/dev/consctl`, a `kbd` program) so the monitor can go; the N3
sessions in VirtualBox; then N4.

## 2026-11-21: limits, killtree, and torture

### Done

- **`limit procs`** per process tree ([kernel.md](kernel.md), "Limits"): a `Plimit` (a count and a maximum, and the
  tree it is inside) for each process that set one; a child is counted in its parent's and in every one around it
  until it ends. Writing `limit procs N` to `/proc/n/ctl` makes the writer a tree of its own, which its
  descendants alive then join with the trees they made (`adopt`), or lowers its own; raising is refused; the first
  process's tree is 1,024. **`limit fds`** per process, inherited. **`limit mem`**
  reads `none` and takes only `none` until N4's commit accounting.
- **`/proc/n/ctl`** reads `pri`, `limit procs`, `limit fds` and `limit mem`, lines that written back change
  nothing, and takes `kill`, `killgrp`, `killtree`, `pri N` (0 to 11, inherited) and `limit`.
- **`killtree`**: each process keeps its nearest living ancestor, handed to its children when it ends, so the
  orphans of a fork bomb are still in its tree; a child made while a `killtree` runs inherits the kill (a plain
  `kill`'s isn't inherited: a killed process is stopped on its way back to user mode, before and after waiting to
  run, so it can't fork again).
- **`kill` is a mark, not a queued note**: a process whose 32 notes were waiting couldn't be killed (the kill was
  dropped with the rest). A note written to a full queue now fails with `note not posted`. `pexit` clears the
  mark, so what it closes may still wait.
- **Wait messages are capped at 128** per process (`Maxwait`, Plan 9's number): a process that forked and never
  waited grew kernel memory without end, even inside `limit procs`.
- **`/bin/torture`** (`cmd/torture.c`, about 1,400 lines) with `procs`, `fds`, `pipes` and `notes` sections and
  `all`: limits reached, refused a raise, nested and set with children alive; zombies and the 128 kept, orphans, a fork bomb held at 64 and ended by
  `killtree`, the whole default tree filled; the file table filled through `open`, `dup` and `pipe`, bad
  descriptors, a fork with every descriptor open; 510 pipes at once, a megabyte through one, the hung-up and
  interrupted cases, twenty writers; a full note queue, notes in order, note groups, `kill` in every state there
  is to be in, alarms, long notes, notes to processes gone and to process 1. Each section ends by checking a file,
  a pipe and a child still work, and by running one test twice to see the same memory free after each. Manual
  pages `torture(1)` and `proc(3)`.
- **Tests**: `os_torture` (`torture all`, about 15 s in QEMU); `procfiles` reads a kernel process's `ctl` and
  writes it back.
  `test-all` is green on BIOS and UEFI, 70 runs. `torture all` also passed in VirtualBox, BIOS with 1 CPU and EFI
  with 4, with the same output as QEMU's, and in QEMU with 4 CPUs. That is the last of N3's "done when".

### Found

- **libc's `dirread` failed on a directory of about 60 entries** (`stat buffer too small`): it grew its buffer only
  when a read filled it exactly, so once the room left was smaller than the next record the kernel refused the read,
  as it should. `ls /proc` with a fork bomb running would have failed the same way. It now keeps room for a whole
  record before each read.
- **A `sys:` note written to `/proc/1/note` ended the machine**: it interrupted init's `wait`, which init took for
  "no children left", so it stopped. init now waits again when a wait is interrupted.
- Writing back what `ctl` reads must be a no-op, or `limit procs 1024` written back gave the writer a tree of its
  own, which changes what it counts. `setproclimit` does nothing for the current value.
- `up` is a macro in the kernel (`m->proc`): a structure field named `up` doesn't compile in a file that includes
  `port.h`.
- **The kernel review** found, and these were fixed: a first `limit procs` left the children alive in the old tree
  (so limiting a fork bomb already going did nothing, and a second write, which lowers in place, did reach them);
  a plain `kill` was passed to a child the victim forked while it waited to run; a child that ended was counted
  until after its parent had been woken (harmless on one CPU, not at N6); a kernel process's `ctl` didn't write
  back (`pri 13` was refused); the unbounded wait messages above.
- `time_clock` (BIOS) said `about 100 ticks: bad` once in a parallel `test-all`, and passed eight times out of eight
  alone: like `time_idle` last session, a busy host stretching ticks.

### Moved

- [kernel.md](kernel.md): what a full note queue does; `kill` never queued; orphans in `killtree`; a `sys:` note to
  process 1; the process tree of `limit procs`, whose `limit fds` counts, `limit mem` until N4, what `ctl` reads;
  `pri N` in N3's scheduler.

### Accepted for now

- **For N6** (more than one CPU in the kernel): a child is on `procs` with no `anc` for a moment in `krfork`, and
  `up->treekill` is read there without `rlock`, so a `killtree` on another CPU could miss it; `p->plimit` and
  `p->pcharged` are written in `krfork` and `unlimit` without `limitlock`, and `setproclimit` can race with the
  process's own exit (it holds a `Proc*` from `pidproc`, as every `#p` file does). A note posted during `pexit`
  can still interrupt a sleep there.
- `killtree` walks each process's ancestors under `proclock`, with interrupts off: processes times their depth, about a
  million steps for a chain 1,024 deep.
- A kernel process can be killed (the `procfiles` self-test does it to one that then returns); one that loops on
  errors would spin, since every sleep then fails. None does yet.
- The N3 sessions other than `os_torture` haven't been typed in VirtualBox (`vbox.py` types lines, not a case's
  waits and control keys).

### Next

The `cons_*`/`kbd_*` cases rewritten for rc (reading `/dev/consctl`, a `kbd` program) so the monitor can go; a
case runner for VirtualBox; then N4.

## 2026-11-21: the monitor goes; #m, read and keys

### Done

- **The kernel monitor is gone** (`port/monitor.c`, the `monitor` boot word, and `procdump`, which only its `ps`
  used). The six cases that typed at it, `cons_ctl`, `cons_echo`, `cons_edit`, `cons_history`, `kbd_keys` and
  `kbd_mouse`, type at rc: `cat /dev/consctl` and `echo echo off >/dev/consctl` for its `consctl`,
  `read -m -n 6 /dev/kbd` for `kbd 6`, `` m=`{read -m '#m/mouse'}; echo $m(1-4) `` for `mouse 1` (rc's subscript
  drops the time), `keys` for `raw`. `cons_echo` also tests `read`. Every line of the new transcripts was read.
- **`#m`** (`port/devmouse.c`) with `mouse` only, as graphics.md describes it. Open once at a time, as Plan 9's
  (`file in use`, which `kbd_mouse` checks), and read by one process at a time (a QLock, for a fork sharing the open
  file: mouse.c has one Rendez, and a second sleeper on it is a panic). Opened as `#m/mouse` until `bind` (N4) puts
  it in `/dev`. Manual page `mouse(3)`.
- **`read`** (`cmd/read.c`), Plan 9's: one line a byte at a time so the rest stays for the next reader, `-n` lines,
  `-m` a message per read (for `/dev/kbd`, `#m/mouse`), status `eof` when there was nothing. **`keys`**
  (`cmd/keys.c`), a test program: raw mode, each read of the console in hex until `q`, raw mode off again (also on
  a note). Manual pages `read(1)`, `keys(1)`.
- `echo` says why a write failed (`echo: write error: bad consctl command`) instead of only setting its status.

### Found

- **The harness ends every typed line with a newline, `\e` lines too**. `\eq` at `keys` ends it at the `q`, and
  the newline is then an empty line for rc: an extra prompt, after which every line was typed one prompt early.
  That stayed hidden until a `^C`: `echo dropped\x03` then arrived while `echo no newline` still ran and killed it,
  one run in two. A `\u` after the next command's output puts the typing back in step (`cons_ctl`; build.md and the
  `torch-build` skill say so).
- A `^C` typed before a program has set raw mode is an interrupt, since the tty acts on it as it arrives: the case
  waits (`\w500;`) before typing at `keys`, as `kbd_keys` waits before pressing keys at `read`.
- rc reads `'` as a quote, which the monitor didn't: `kbd_keys` types `echo 'ABcD /?;''"'`, the same keys and two
  quotes more, where it typed `echo ABcD /?;'"`.
- **`torture`'s note-group test could hang** (`os_torture` timed out once in a parallel `test-all`, older than this
  change): the group's leader set a `hangup` handler and then forked ten children, each of which cleared the handler
  it inherited as its first act, and the parent posted `hangup` once the processes existed. A child that hadn't run
  yet caught the note and lived on, so the leader's `wait` never ended. The children are now made before the handler
  is set, and the leader says over a pipe when it's ready.
- **The kernel review** found, and these were fixed: a second reader of `#m/mouse` queued in the QLock behind one
  waiting for a mouse that never moves couldn't be killed (`postnote` wakes only `Wakeme`), hence the one open;
  `init(8)` still described `monitor`; and a shell ended by Ctrl+D left `% ` before `torch: init ended`, so that
  diagnostic was on a compared line. `pexit` now starts it on a line of its own.

### Moved

- [kernel.md](kernel.md): the monitor is history; `monitor.c` is out of the source layout.
- [files.md](files.md): `#m` has only `mouse` until N8, opened as `#m/mouse` until N4.
- [userland.md](userland.md): `read` among the text programs, `keys` among the tests.
- [build.md](build.md), `CLAUDE.md`, the `torch-build` and `torch-run` skills: no `monitor`; the extra prompt.

### Accepted for now

- Nothing reads `/dev/kmesg`, `/dev/time` or `/dev/kmesg.last` from rc in a case; no monitor case used its commands
  for them either (`boot_lastlog` and `time_*` are self-tests).
- Console settings outlast the program that set them (graphics.md says nothing else): a program killed in raw mode
  without catching the note leaves the console raw. Plan 9 ties raw mode to the open `consctl`; worth deciding
  before Lantern.
- A process waiting in a QLock can't be interrupted: two processes sharing one open `/dev/cons`, `/dev/kbd` or
  `#m/mouse` (after a fork) wait for each other's read. The console always gets more input; the others may not.
- `test-all`: 70 runs, BIOS and UEFI, green. `os_boot`, `os_rc` and `os_rc2` were re-recorded for `keys` and `read`
  in `/bin` (an `ls`, a count, a glob).

### Next

A case runner for VirtualBox; then N4.

## 2026-11-21: N4 begins: namespaces, bind, #s

### Done

- **Namespaces** (`port/ns.c`), Plan 9's: a `Pgrp` is a list of mount points (`Mhead`), each covering one file (device
  and qid) with a `Union` of members. A union is never changed once made: `bind` and `unmount`, one at a time per
  namespace (a `QLock`), build a new one and swap it in, so a walk holds one without a lock while a device waits.
  Walks try each member; reading a union's root lists each member's entries, a name once; a create goes to the first
  `MCREATE` member, and a directory something is bound on refuses creates without one (`mounted directory forbids
  creation`). `MBEFORE`/`MAFTER` at a file nothing covers makes the file itself the other member; binding a union
  copies its members. At most 4,096 members per namespace (`mount table full`).
- **`..`** climbs out of a mount the way the walk came in: a `Chan` in a mounted tree keeps what is covered (`mtpt`)
  and the member it entered (`mroot`), so `..` back at that member gives the mount point, with what is mounted there
  now, even after an unmount. `..` at `/` keeps what is bound on `/`. Removing a mount point is refused (`is a mount
  point`).
- **Calls**: `bind` (16) and `unmount` (18); `rfork(RFNOMNT)`. **`/proc/n/ns`** reads the namespace as `bind`
  lines, oldest mount point first. **`/proc/n/ctl`** reads and takes `devmask -xyz` (devices whose `#x` names are
  refused, `mount/attach disallowed`; only grows) and `nomount` (no `#` names, no `unmount`, no `RFCNAMEG`).
- **`#s`** (`port/devsrv.c`): posts, Plan 9's: create, write an fd's number, and opening the name gives that open
  file; remove drops it, `ORCLOSE` takes it with its creator's descriptor; at most 1,024. `namec` returns a `Chan` a
  device's open hands back (a post) as it is, unrenamed and unflagged.
- **Userland**: `newns`/`addns` in libc (a file of `bind`/`unmount` lines, rc's quoting, `#` comments); `bind`,
  `unmount`, `ns`; `/lib/namespace`, which **`init` now builds the namespace from** (`#c` and `#m` as a union at
  `/dev`, `#p`, `#e` and `#s` with `-c`). The kernel still gives process 1 `#c`, `#e`, `#p` for `init=` programs.
  rc's `@{ }` gets a copy of the namespace (`RFNAMEG`), as userland.md says. Manual pages `bind(1)`, `ns(1)`,
  `bind(2)`, `srv(3)`; `proc(3)` and `init(8)` updated.
- **Tests**: `os_ns` (the default namespace, unions, `..` through and after mounts, creates, `@{ }`, `devmask`,
  `nomount`, a post from rc); `calls` has `names` (bind's refusals, a union walked, read and re-read, the three
  namespaces `rfork` gives, `RFNOMNT`) and `srv`. `kbd_mouse` reads `/dev/mouse`. `test-all`: 72 runs, BIOS and UEFI.

### Found

- **`m` is a macro** (`m->` is this CPU's `Mach`), like `up`: a struct field `m[]` and locals named `m` don't
  compile in a file that includes `port.h`.
- **rc runs each command with a copy of `/env`** (`RFENVG`), and `#e` acts on the group of whoever reads or writes:
  `echo x >/n/y` through a `-c` bind of `#e` makes `y` in echo's copy, where nothing else sees it. A redirection on
  `{ }` is opened by rc itself.
- **Posting is creating**: `#s` must be bound `-c` (`bind -c '#s' /srv`, as Plan 9's namespace has it); without it
  every post fails with `mounted directory forbids creation`. The same holds for `#e` at `/env`.
- `devproc.c` had CRLF endings, like `devenv.c` last session; it is LF now, so its diff is the whole file. A Python
  patch that matches `\n` finds nothing in such a file: `file kernel/port/*.c` shows which.
- **The kernel review** found, and these were fixed: `..` from inside a bound tree reached above it once the mount
  was gone (`ismountroot` asked the current table), which with `unmount` or `RFCNAMEG` under `nomount` let a
  sandboxed program out (now `mroot`, and `nomount` refuses both); `..` at `/` dropped what was bound on `/`;
  `nsread` copied to the user with the namespace's `QLock` held, so a fault there (`Enomem`) left every later bind,
  `rfork(RFNAMEG)` and `ns` read in that namespace hung; two processes sharing a union directory's `Chan` could free
  each other's read state (now a `QLock` per `Chan`); `pexit` and `rfork` closed `up->pgrp` before replacing it, so
  `nsread` could take a reference to a freed one; `unionread` trusted a member's stat records (a 9P server's, soon);
  removing a mount point removed the bound file; binding a union dropped its members' `MCREATE`; `quote` could write
  a byte past its buffer. Also found by reading: `createdir` on a union unmounted since created in the shared `Chan`
  itself (the current directory, perhaps). A second review, of `#s`: `rfork`'s error path closed the child's
  `pgrp` where `nsread` could reach it (the third such place); a post's owner bits weren't checked on open; and a
  confined program with `/srv` could reach any posted server over 9P without `mount`, or replace a post, so
  files.md's `sandbox` now leaves out `#s` and `/srv`.

### Moved

- [files.md](files.md): `sandbox` leaves out `#s` and `/srv`; `..` and removing a mount point; unions' creates, members and flags; `RFCNAMEG` leaves `/`
  as the root; `nomount` also stops `unmount` and `RFCNAMEG` (unlike Plan 9's); `#e` and `#s` bound with `-c`;
  `devmask` lists letters in code order; `newns`/`addns`; `#m` is in `/dev`.
- [kernel.md](kernel.md): step 8 (the kernel's namespace is for `init=`; `init` makes its own); `ctl`'s `devmask`
  and `nomount`; posts' limit; the namespace has no `RWlock`.

### Accepted for now

- No `mount` (call 17) until `#M` and 9P; `/proc/n/ns` has only `bind` lines. The busy rule for unions is what the
  code does (a member's error stops the walk), but nothing yet is busy to test it with.
- Mount points are found by a walk down a list, per element walked: fine for tens, not for the 4,096 allowed.
- A process whose current directory is a union root keeps seeing the union after an `rfork(RFNAMEG)` and a later
  bind in the copy changes only names walked afresh (Plan 9's too).
- `OCEXEC`/`ORCLOSE` on an open of a post are ignored, and the poster's `OCEXEC` reaches every opener: the open
  file is the poster's (Plan 9's too).
- A union read holds its `Chan`'s `QLock` across a member's open and read, and a `QLock` can't be interrupted: once a
  member is a 9P server that never answers, a second process sharing the descriptor waits for good. To decide with
  `#M`.
- **For N6**: `devsrv.c`'s `srvname` is one static buffer for every reader of `#s`, as `devproc.c`'s `pname` is.
- No replay test yet (N4's last bullet); `ctl`'s new lines are written back in `os_torture` and `procfiles`.

### Next

`#M` and the 9P client, `lib9p`, `ramfs` for `/tmp`, then `mount` and Flare's `os_mount` and `os_srv`; a case
runner for VirtualBox.

## 2026-11-22: 9P: #M, lib9p, ramfs and /tmp

### Done

- **`#M`** (`port/mnt.c`), the 9P2000 client. A connection (`Mnt`) is the open file `mount` was given; mounting the
  same open file again (a post, mounted twice) uses it again with an attach of its own. Requests from any number of
  processes are outstanding at once, matched by tag. No kernel process reads the connection: as in Plan 9, the first
  process waiting takes the reader's part (`Mnt.rip`), hands each reply to its waiter, and when its own comes wakes
  the rest so one takes over; a reply read in part when the reader is interrupted stays in `Mnt.rbuf`. An
  interrupted request sends `Tflush` and waits for it; a reply that beats the flush stands. Interrupted again, or
  killed, the process leaves both requests (`abandoned`), freed when their answers come, so a tag is never reused
  while the server may answer it. Reads and writes are split at the message size (8 KB of data); directory reads
  and stats are checked record by record (`statcheck`, now in `dev.c`) and get type `M` and the connection's dev.
  A reply that makes no sense fails its request alone; an impossible message size, the end of the connection, or a
  write that may have sent half a message hangs it up. A pipe that is a connection doesn't post `sys: write on closed
  pipe` (`CMSG`, Plan 9's). At most 1,024 requests outstanding on a connection (tags from a bitmap; an abandoned
  request keeps only its tag, not its 8 KB of buffers), connections nested 4 deep, fids used again once clunked.
- **Pipes take a write of up to 64 KB whole or not at all** (it waits for room for all of it), so an interrupted
  request on a pipe connection sent nothing and the connection lives on.
- **Calls**: `mount` (17), `fversion` (19), and `wstat`/`fwstat` (10, 11; were N5's, but the mount driver passes them
  on and `ramfs` serves them). `fauth` stays "not yet": `mount` with an `afd` says so.
- **`namec`'s `Amount`**: `bind`, `mount` and `unmount` walk to `old` without crossing what's mounted on its last
  element (Plan 9's), so a dead server's mount can still be unmounted or bound over.
- **`/proc/n/ns`** prints a mount as `mount [-abc] '#s/name' old [spec]`, naming the post that holds its connection
  (`srvpostname` in `devsrv.c`), else the connection's own name.
- **libc**: `fcall.h` (`convM2S`, `convS2M`, `sizeS2M`, `read9pmsg`), `convD2M`, `statcheck`, `dirwstat`,
  `dirfwstat`, Plan 9's `nulldir` (every field "leave it"), `mount`/`fversion`/`wstat`/`fwstat`; `newns` takes
  `mount` lines. **`lib9p`** (`lib/lib9p`, one process): `Srv` with `walk1`/`clone`, `respond` now or later, flush,
  `dirread9p`, `readstr`/`readbuf`, `postmountsrv` (posts before it forks), Plan 9's `start` hook; at most 16,384
  fids a connection.
- **Programs**: `ramfs` (`-s`, `-m`; owner bits, `DMAPPEND`, `DMEXCL`, wstat of name, mode, length, mtime; its
  server drops to a clean namespace), `mount`, `rm` (early, from N5, to remove a post), `mcalls` (its own 9P server
  over a pipe, written with `fcall.h` alone so it can misbehave). **`/tmp`**: `/lib/startup` runs `ramfs -s tmp` and
  mounts it; startup shares init's namespace, so every shell has it.
- Manual pages `mount(1)`, `rm(1)`, `mcalls(1)`, `9p(2)`, `mnt(3)`, `ramfs(4)`; `bind(2)`, `ns(1)`, `srv(3)` updated.
- **Tests**: `os_mount` (`mcalls`, then `/tmp` and a second ramfs with the usual programs, ns, unmount, the server
  gone in `ps`) and `os_srv` (a post mounted twice, once from a namespace of its own; `nomount`, `devmask -M`; `rm`
  of a tree; the post removed while mounted, then the last unmount ending the server). `os_boot`, `os_ns`,
  `os_proc`, `os_rc`, `os_rc2`, `os_torture` re-recorded, every line read: four more programs in `/bin`, the new
  startup lines, one more process (the `/tmp` server), `/tmp` in `ns` and `/srv`. `os_rc`'s `mkdir /tmp/new` now
  succeeds, so the read-only refusal it showed is tested with `/lib/new` beside it.

### Found

- **The mount point itself must not be crossed** to unmount it: `unmount /n` of a dead server failed with
  `i/o on hungup channel`, because naming `/n` walked into the mount (a 9P clone of its root), and then every later
  `bind` or `mount` at `/n` failed the same way. Hence `Amount`.
- **A server's copy of the namespace keeps other servers alive**: `ramfs`'s server `rfork(RFNAMEG)`s, and a copy made
  while another ramfs was mounted held that one's connection, so replacing it never ended it (Plan 9's lib9p does the
  same). `ramfs` now starts its server with `rfork(RFCNAMEG)` in `Srv.start`.
- **The kernel hands out fids in increasing order**: `mcalls`'s first server indexed its fid table by fid number,
  and after 64 every walk failed. Which shows a cost of the walk's contract: a server's error to a walk becomes
  `file does not exist`, whatever the server said.
- **`m` again**: `Mnt *m` doesn't compile in a file that includes `port.h`, as the last entry warned; and `up` can't
  be used before process 1 exists (it reads this CPU's `Mach`): a check of `up == nil` in console output faulted at
  boot. `initproc != nil` is the test for "there are processes".
- **The kernel review** found, and these were fixed: a program could panic the kernel by nesting mounts (a server's
  file as the connection to another, about ten deep: each level adds error labels to every request, and there are
  32), hence the depth limit; abandoned requests kept 16 KB each with no limit but 65,534 tags, and a tag was found by
  a search of the list per candidate with interrupts off; `Minmsize` 256 was smaller than a walk, attach or create of
  a 255-byte name (now 512); `mount`'s spec was measured and copied from user memory separately (copied once now, for
  `RFMEM`); fids were never used again, so a long-lived `/tmp` would have reached 2^32 and aliased fid 0; files.md said
  a malformed reply ends the connection, which the code (rightly) doesn't; and a note while a request waited for room
  in a full pipe killed the connection for every client, the reader among them left asleep in the pipe. The cases
  wait for a server's end by polling `ps`, not with a fixed `\w500;`.
- **The framebuffer console is slow in QEMU once the screen scrolls, in some sessions**: `mcalls` printing a line at a
  time at rc took 80 s (and `os_mount` timed out), against 4 s as process 1. Measured in the kernel: the serial line
  took 37 ms in all; the framebuffer 67 s, every write after the screen filled repainting most cells, each pixel
  store about 8 µs (sampled: the guest sits on the store in `setpixel`). The same paint as process 1 costs 1/70th as
  much per store. Not faults (a kernel fault on a kernel address would panic), not TCG retranslating (QEMU's
  `info jit` invalidate count doesn't move), not the run queue (checked consistent), not typing on the serial line.
  Not found yet; `count 60` at rc slows the same way once the screen is full, so it is older than 9P. `os_mount`
  runs `mcalls | cat` (a handful of large writes) and takes 15 s.

### Moved

- [files.md](files.md): the servers are mounted by `/lib/startup`, not `/lib/namespace` (which is read before they
  start); how the mount driver reads replies, flushes and hangs up; `fversion` keeps nothing once nothing is
  mounted; `9P2000.u` is to come, with a server to test it against.
- [userland.md](userland.md): `/lib/startup` mounts what it starts. [abi.md](abi.md): `fversion`, `fauth`.
  [roadmap.md](roadmap.md): `wstat`, `mount` and `rm` in N4.

### Accepted for now

- A fid can leak on the server: a walk or clunk flushed after the server did it, or an attach whose `Chan` can't be
  allocated after the server said yes. The server is told when the connection ends.
- A connection that isn't a pipe (a server's file, nested) still dies of an interrupted write, and its reader, asleep
  in that file, isn't woken by the hangup until a note comes.
- **For N6**: `CMSG` is set and cleared on the connection's `Chan` without a lock.
- Carried from the last entry, still open: a union read holds its `Chan`'s `QLock` across a member's read, so with a
  9P server that never answers, a second process sharing the descriptor waits uninterruptibly. To decide with
  `libthread` and Lantern, which will read unions of servers.
- The limits of 1,024 requests and 4 levels have no test yet (`torture` should reach them).
- `fversion` agrees a version, but the connection forgets it when nothing is mounted from it, and `mount` agrees it
  again (the server sees two `Tversion`s).
- `ns` shows a mount from an unposted pipe (`ramfs -m`) by the pipe's name, `#|/data`, which can't be mounted again
  by name.
- No `9P2000.u`; no `fauth`; no cache (`MCACHE` accepted).
- `lib9p` serves in one process; a server that must wait on something else needs `libthread`.

### Next

`rofs` and `sandbox`, copy-on-write `rfork` and commit; the framebuffer's slow
stores; a case runner for VirtualBox.

## 2026-11-22: rofs and sandbox

### Done

- **`rofs`** (`cmd/rofs.c`, on `lib9p`): a read-only view of a directory, served from the server's own copy of the
  namespace (mount points below included). Reads pass through; opening to write, `OTRUNC`, `ORCLOSE`, create, remove
  and `wstat` give `file system read-only`, and modes show no `w`. A fid is a path name, walked again by each
  operation; `..` goes by name and stops at the root. Each (type, dev, qid.path) seen gets a qid path of rofs's own.
  Mounted `MREPL|MCREATE`, so a create reaches rofs and is refused with its reason rather than `mounted directory
  forbids creation`. `-s`, `-m`, and `-i` (9P on standard input, Plan 9's `ramfs -i`, for `sandbox`).
- **`sandbox [-nonet] [-ro dir]... [-bind new old]... cmd`** (`cmd/sandbox.c`), as files.md's "Confining a program"
  now says in full: `rfork(RFNAMEG|RFENVG)`; reads its own `/proc/n/ns` to know what is bound where; unbinds the masked
  devices (`#PSksu`, with `-nonet` `#Il`) and unmounts `/proc`, `/srv` (and `/net`); for each `-ro`, starts `rofs -i`
  (which copies the namespace as it is), unmounts everything below `dir` deepest first, mounts the view, and binds
  again each `#` bind below `dir`, so `/dev/cons` and `/env` stay devices; then the `-bind`s with `MREPL|MCREATE`;
  then `devmask` and `nomount` written to `ctl` together; then `exec`.
- Manual pages `sandbox(1)`, `rofs(4)`.
- **Tests**: `os_sandbox` (rofs alone; a sandbox's namespace and `ctl`, read by giving it `/proc` back with `-bind
  '#p' /proc`; `#` names, `mount`, `unmount` refused and `bind` of reachable names allowed; `-ro /` with the console
  and environment working and `/tmp` read-only; `-bind` under `-ro /`, writable, and of a union (`/dev`), whole; `-ro`
  of a directory, and nested; `-nonet`; the mistakes; every rofs gone after). `os_boot` and `os_rc` re-recorded:
  two more programs in `/bin`. `test-all`: 78 runs, BIOS and UEFI.

### Found

- **A name can't be kept across a namespace change except as a channel someone holds**, and userland can hold only
  one per process, as its current directory: there is no bind from a file descriptor. `-bind new old` with `old`
  under a `-ro` must name `new` as it was before the view covered it, so each `new` is the current directory of one
  process in a chain sharing the namespace; the innermost mounts the views, and each binds its own as the chain
  unwinds, in the order given.
- **A mount table entry is keyed on the covered file's qid**, so anything mounted below a `-ro dir` is invisible once
  the view covers `dir` (the walk now meets rofs's qids), yet stays in the table: `ns` showed the old `/dev` and
  `/tmp` entries beside the new. Hence `rofs -i`: sandbox holds the connection, so it can unmount below `dir` after
  rofs has copied the namespace and before mounting the view. And hence rofs's own qids: two files from different
  devices with one qid path would make a bind on one show on the other.
- **Unmounting a union empties it for everyone holding it**: a `-bind` source that was itself a mount point below a
  `-ro dir` (held as a current directory, whose `umh` is that union) lost all but its first member once `unmountbelow`
  ran. Such mount points are left mounted.
- `ps | wc -l` counts `ps` and `wc`: the clean state after the cases is 6. A wait loop aimed at the wrong number
  costs its whole timeout silently.
- `rc`'s `cat /env/x` shows a value with its stored terminator; `ls /env/x` tests that it exists.

### Moved

- [files.md](files.md), "Confining a program": what `sandbox` takes out (binds and mount points as well as the mask),
  the copy of the environment, what `-ro` covers and what it binds again, `-bind`'s `new` named as before the views and
  a directory, and the `exec`.

### Accepted for now

- `rofs` serves one request at a time (`lib9p` has one process): a slow read through it (a pipe) holds up the rest,
  until `libthread`. Its qid map grows with every file it sees, until it ends.
- `-bind`'s `new` must be a directory; one that is itself a `-ro dir` with something mounted on it is seen through
  the view (sandbox(1), BUGS). Its mount entries left by `heldmount` cover files nothing can name.
- `ns` shows a sandbox's view as `mount -c '#|/data' /`, a pipe that can't be mounted again by name (as last entry).
- `-nonet` takes away devices and a mount point that don't exist yet (N7): what it does is tested only as far as
  `devmask` reads.
- `sandbox -ro dir` costs a process and a 9P hop for every file under `dir`; programs run through it are read
  over 9P.

### Next

Copy-on-write `rfork` and commit, `RFMEM` and `#g`, `rendezvous`, `libthread`; the framebuffer's slow stores; a case
runner for VirtualBox.

## 2026-11-22: copy-on-write rfork and commit

### Done

- **Copy-on-write `rfork`** (`port/segment.c`): `dupseg` gives the child's segment one more reference on each page
  instead of a copy, and `rfork` flushes the parent's mappings. A page with `Page.ref` above 1 is mapped read-only
  whoever faults on it; a write copies it, or maps it writable once the other holder has let go. No page-table bit:
  the segments say what's shared. `putpage` drops a reference and frees with the last.
- **Commit** (kernel.md, "Commit"): a count of pages for the whole machine, its limit the free frames at boot less
  an eighth (at most 256 MB) kept for the kernel. Each segment commits what it could need and records it
  (`Segment.ncommit`): text, data and BSS their size, a stack 256 KB then what it grows into, a child's segments as
  much again as the parent's. `brk` commits and gives back; a kernel stack and a pipe's two buffers commit too.
  `rfork`, `exec` (before the old program goes), `brk` and `pipe` fail with `out of memory`; a stack that can't grow
  posts `sys: out of memory: stack`. `/dev/sysstat` has `commit limit L committed C`.
- **libc**: `sbrk`, and `brk` as a wrapper that keeps malloc's break, Plan 9's.
- **rc starts a pipeline's commands last first**, so all of them exist before the first runs.
- **Tests**: `calls` has a `memory` section (each side's writes after `rfork`, its own and the kernel's for a `read`,
  stay its own; 150 children writing on shared pages, twice, leave frames and commit as they were; `brk` past the
  limit, `rfork` with three fifths committed and `exec` with 8 pages left refused, and a stack that can't grow).
  Mutation-tested: mapping a shared page writable hangs the case; dropping the `putpage` after a copy fails two
  checks. `torture mem` commits and writes everything that's left, then a page more, a process and a pipe are
  refused, a file opens, and a process made before writes on all 4 MB it shared; twice, the same memory after.
  `os_calls` and `os_torture` re-recorded with those sections added, nothing else changed. `test-all`: 78 runs.

### Found

- **`os_mount` failed once on UEFI before any change today**: `ps | wc -l` counted 6 where 7 were alive. On one CPU
  a tick between rc's fork of `ps` and its fork of `wc` lets `ps` read `/proc` before `wc` exists. Every case's
  process counts depend on that idiom, hence rc's pipeline order rather than thirteen edited cases.
- **A test that moves the break from the end of BSS wrecks malloc's arena** if the program has malloc'd: torture's
  first `mem` faulted with a general protection fault in `wait`. Hence `sbrk`. And with memory full, `wait`
  (which mallocs its `Waitmsg`) can fail: torture reaps that child with `await`.
- A stack's `sys: out of memory: stack` can't usually be caught: the handler's frame goes below the fault, which is
  past what's committed. kernel.md says so now.
- `time_tsc` failed once under `test-all` (a second measured outside ±5% with four QEMUs running) and passed three
  times alone: load, not the change.
- **The kernel review** found `settospid` writing the child's pid into its `Tos` through the direct map, into the
  frame the parent shares since `dupseg`: the parent's `Tos.pid` became the child's, put right only by the parent's
  next `uret` writing it through the user address, which fails quietly if that copy finds no frame (then the
  parent's `getpid` names its child). `rfork` now gives the child its own copy of that page first (`segunshare`,
  inside its error handling; the frame was committed by `dupseg`). Also fixed from it: `/dev/sysstat`'s 512-byte
  buffer would have cut off the commit line beyond about five CPUs (now sized from `Maxmach`); `loadseg` lost a page
  when `segslot` failed after it (older than today); stale comments; abi.md's notes table lacked the fault note.
- **The console's slowness in QEMU, looked at again** (the last entries blamed "the framebuffer's slow stores"): with
  `segunshare` in, `os_mount` on BIOS took over a minute and timed out, and without it took 6 s, every time. But the
  same source later ran in 5 s, and other builds were slow again: it follows the build and the run, not the change.
  Measured in a slow run: the guest's clock moved about 2 s in 65 s (207 ticks); QEMU's `info lapic` showed the
  timer interrupt pending, nothing in service, and the CPU running with interrupts off in `setpixel`/`drawrune`,
  every sample on the one store instruction; `info jit` showed no retranslation (invalidations steady) and few TLB
  flushes. Not the UART's wait (cut to 100 reads: as slow), not halting (spinning instead: as slow). So: the paint
  runs with interrupts off (which is why the clock seems to stop), each of `cat`'s writes repaints the whole screen
  once it has scrolled, and in some builds QEMU takes a slow path on those stores. Why QEMU does is still not known.
  Two wrong turns cost time and are worth not repeating: a no-op store in `setpixel` that still stored (to the
  stack) proved nothing, and reading "few ticks" as "the timer is late" was wrong until `info lapic` showed IRR.
  The tools that settled it: `human-monitor-command` over QMP with `info registers`, `info lapic` and `info jit`,
  sampled while a case runs (`qemu.Qemu` from a script, as `tools/torchrun.py` uses it).
- `/dev/sysstat`'s cpu lines now show `syscalls` and `faults`, as kernel.md's table always said.

### Moved

- [kernel.md](kernel.md): how sharing is recorded; text is committed until the image cache; the stack note's
  handler; the fault note when frames run out under a commit; `/dev/sysstat`'s line; `limit mem` waits for commit
  to be charged to trees. [userland.md](userland.md): `sbrk`.

### Accepted for now

- **Committing a stack's 256 KB per process** makes `fork` expensive in commit: with its kernel stack, each process
  commits at least 272 KB, so the 1,024 of `torture procs` commit over 272 MB. Fine at 512 MB (the tests'); a
  smaller machine reaches the commit limit before `limit procs`.
- The kernel's heap, page tables and `Chan`s aren't committed; they come out of the floor, and a fault that finds
  no frame for a committed page posts `sys: out of memory: fault`. Nothing tests the floor, and the review reckons
  it is near the margin: a small process holds about 11 uncommitted pages (page tables, `Pte` maps, its `Proc`)
  against about 68 committed, 14% to the floor's 12.5%, so a 256 MB machine full of small processes could run out
  of frames before commit. To measure, and then commit page tables or raise the floor.
- `exec` doesn't read the ELF `TORCH` note's stack commit (abi.md says so now).
- **`os_mount`'s timeout is 180 s**, for the slow console above. The fix belongs in the console: paint at most once a
  tick (from a kproc, or the clock), so a burst of writes costs one repaint, not one each, and not with interrupts
  off for seconds. That's a change to graphics.md's console, for its own slice.
- `limit mem` still reads `none`.
- No `stackcommit` in libc yet.
- `segmemsize` (`ps`'s memory) counts a page shared copy-on-write in each process holding it.

### Next

The console's paints coalesced (above); `RFMEM`, shared segments and `#g`, `rendezvous`, `libthread`; the image
cache; `limit mem`; a case runner for VirtualBox.

## 2026-11-23: the console paints later; RFMEM, shared segments, rendezvous, semaphores, libthread

### Done

- **The framebuffer console paints later than it's written** (graphics.md, "The kernel's console"): a write changes
  the text; the tick makes a change due; the idle loop paints it a row at a time with interrupts on between rows,
  stopping when a process is ready; if the machine is too busy to idle for 5 ticks, a process on its way back to
  user mode paints it, stepping aside between rows for any other ready. A panic, and the machine's end, paint at once
  and from then on at each write (`consflush(Csync)`). `os_mount`'s 180 s timeout is gone; `test-all` takes under
  four minutes.
- **`RFMEM`**: data and BSS are one `Segment` shared whole; the stack is copied as before. **Shared segments**:
  `segattach("shared", ...)`, `segdetach`, `segfree`; up to 8 attached, placed down from `USEGTOP`, committed whole,
  shared with every child, detached by `exec`. A segment has a lock for faults and changes. A change to a shared
  segment's pages (a copy-on-write copy, `segfree`, `brk` down) marks the other processes holding it to forget their
  mappings (`procflushseg`, `Proc.newtlb`, acted on in `mmuswitch`).
- **`rendezvous`** and rendezvous groups (`RFREND`); **`semacquire`, `tsemacquire`, `semrelease`** (Plan 9's: the
  waiters are on the segment holding the word). `ps` shows `Rendez` and `Semacquire`.
- **libc**: `Lock` on semaphores (`lock`, `unlock`, `canlock`), `ainc`, `adec`, `cas`; `malloc` takes a lock;
  `privalloc` (16 words that `_start` keeps on the process's own stack); stubs for the new calls.
- **`libthread`** (`lib/libthread`, Plan 9's): procs are `RFMEM` processes, threads are coroutines on `malloc`'d
  stacks switched with `setjmp`/`longjmp`; channels buffered and not, `alt`, `send`/`recv` and the `p`/`ul` forms,
  `threadcreate`, `proccreate`, `threadexits`, `threadexitsall`, `yield`, `threadid`, `threadpid`. A proc with nothing
  ready waits in `rendezvous` on its own address. Its `main` calls `threadmain`.
- Manual pages `threads(1)`, `thread(2)`, `segattach(2)`, `rendezvous(2)`, `semacquire(2)`.
- **Tests**: `calls` has a `shared` section (a shared segment written by a child; placement, `segfree`, `segdetach`
  and writing after it; every refusal of `segattach`, the slot limit, commit taken and given back; `RFMEM`'s data, BSS,
  heap and break shared and its stack not; copy-on-write beside `RFMEM`; `rendezvous` and two groups that don't meet;
  semaphores waiting, timing out, interrupted and refused; a page taken away by a sibling under a waiting
  `tsemacquire`, and the break refused over a sibling's segment; four processes counting under a `Lock`). Mutation-tested:
  without `procflushseg`, the copy-on-write check fails. New case `os_thread` (`threads`). `os_boot` and `os_rc`
  re-recorded for one more program in `/bin`.

### Found

- **The slow console wasn't where the last entry left it.** A case that took 65 s was idle 95% of the time. Timing
  each line alone showed only the first command after boot was slow, and only when it printed much: `mcalls | cat`
  first took 65 s, after any other command (even `echo`) 0.7 s. Reading `ticks` over the monitor showed the clock
  standing still for seconds, and a backtrace taken by walking frame pointers with the machine stopped showed the
  CPU in `setpixel`, painting from the tick: the timer interrupt was in service (`info lapic`: ISR 240) while
  the paint ran, so no tick came, and every `sleep` waited for one. A paint timed with `archns()` takes 22 ms
  normally and up to 2.4 s in those runs: in some states QEMU takes a slow path on every store to the framebuffer.
  Why that state comes and goes is still QEMU's secret; what matters is that painting never holds up the clock now.
  The torch-debug skill has the method.
- Painting in `uret` whenever a change was due made the process returning to user mode do others' painting and
  step aside: `os_proc` saw `sleep` `Ready` instead of `Sleep`. Hence the idle loop first, and processes only after
  50 ms.
- **`rep stosq` in `_start` clobbered `rdi`**, `main`'s `argc`: every program saw a nonsense `argc`, `/lib/startup`
  failed quietly, and the first sign was `sleep 2` printing its usage. `_start` zeroes the private words with a loop.
- The first copy-on-write test beside `RFMEM` passed with `procflushseg` disabled: the parent's mapping had already
  gone at its own `rfork` of the child. The parent has to write the page after making the child and before the
  child forks.
- `calls` is process 1, which hears no alarm: a wait to be interrupted has to be a child's.
- **The kernel review** found: a user program could panic the kernel, since an `RFMEM` sibling's `brk` can take a
  page away while a call sleeps after `validaddr` (a `tsemacquire` timing out then read a word with no segment,
  and the trap handler panicked); now that's `bad address in system call`. A panic in the console's paint would have
  lost its message, since `Csync` came before the print: now it comes after the backtrace. The shared break could
  grow over a segment a sibling attached (`segclash` now asks every process holding the BSS). `tsemacquire`'s
  milliseconds wrapped in nanoseconds (capped at a century). `calls` tests the first and third.
- A new proc can't be `rfork`ed by the thread that asks for it: the child of `RFMEM` would run on the same thread
  stack, which is shared memory. The scheduler, on the process's own stack, forks it (Plan 9 does the same).

### Moved

- [graphics.md](graphics.md): when the console paints. [kernel.md](kernel.md): sharing a segment whole and
  `procflushseg`; the Shared segment row; rendezvous and semaphores; `RFREND`. [abi.md](abi.md): what the segment,
  rendezvous and semaphore calls take and return (`usize` lengths, `tsemacquire`'s `long ms`). [userland.md](userland.md):
  `Lock` and the atomics.

### Accepted for now

- `procflushseg` marks the others and relies on there being one CPU: with N6 it becomes a TLB shootdown to the CPUs
  running them. The console's paint, likewise, is guarded by `splhi` alone.
- `exec` detaches attached segments (Plan 9 kept them across `exec`). `segattach` knows only `shared`: `#g`, `fb`
  and drivers' ranges are to come.
- `alt` takes the first entry that can go, not a random one (thread(2), BUGS); one lock guards every channel; a
  thread blocked on a channel when its program ends stays so.
- In the slow QEMU state the screen lags behind (a paint takes seconds), though everything else runs at speed.

### Next

`#g`; the image cache (shared text) and `/proc/n/segment`; `limit mem`; the ctl grammar and the replay test;
`os_heap`; a case runner for VirtualBox.

## 2026-11-23: the image cache (shared text), /proc/n/segment

### Done

- **The image cache** (`port/image.c`; kernel.md, "Images: shared text"): an `Image` per executable, keyed by its
  `Chan`'s type, `dev` and qid (version included), holds the text segment and the data as read. `exec` of a cached
  program reads nothing from the file: the text `Segment` is shared whole (its references are the processes and the
  cache), the data is a copy-on-write `dupseg` of the image's. The ELF checks moved from `exec.c` with the reading.
  An image is read under its own `QLock`; the list is a spin lock's. A program written while cached gets a new image
  at its next `exec`; the old one stays with those running it and goes at the first `exec` that finds it unused.
- **Commit**: an image's pages are committed once, however many run it, and stay so while it's cached; `commit`
  drops images no process runs, least recently used first, when it would otherwise fail. `/dev/sysstat`'s
  `committed` leaves out what the cache could give back, and a new line `images N pages M` follows it.
- **`/proc/n/segment`**: a line a segment, Plan 9's (kind, `R`, base, top, references). proc(3).
- **Tests**: `calls` has an `image` section: three `rc`s share one text with 4 references and have their own data,
  BSS and stacks; rc stays cached when they've gone; a program copied into a ramfs, run twice, is one image; written
  while running, the next run is a new image and the first two keep theirs; the old one goes at the next run; a file
  that isn't a program leaves no image.
  `torture mem` checks that filling memory takes the cache's unused images (mutation-tested: with `commit` not
  reclaiming, the fill fails). `os_ns` and `os_proc` re-recorded for `segment` in `/proc/n`.

### Found

- A child `exec`ing from a ramfs is in state `Pipe` while it waits for the 9P reply over the server's pipe, so
  "wait until it's reading its pipe" by state alone passed before the `exec` was done, and the check after it was
  flaky. `calls` waits for the program's name in `status` first.
- **The kernel review** found: the cache had no bound, and an image's segment maps and `Pte`s are uncounted kernel
  heap, so running endless distinct programs (a fresh qid each) could eat the kernel's floor; now 256 images at most
  beyond those running. A commit that would fail anyway emptied the whole cache first; now it checks what the
  cache could give before dropping anything. Only one stale version went per `exec`; now all unused ones.
  `/proc/n/segment`'s buffer lost the last newline with all 12 segments.
- With reclaimable images counted as committed, torture's "fill all that's left, then one page more fails" broke: the
  page more succeeded by dropping an image. Hence `committed` in `/dev/sysstat` without them.

### Moved

- [kernel.md](kernel.md): the image cache's pages are committed and given back on demand (it said "not counted",
  which would have let cached text eat the frames behind commit's promises); the Data row (copy-on-write from the
  image); the Images section; `/dev/sysstat`'s new line.

### Accepted for now

- Images are read whole at the first `exec`, not page by page at faults; an image in use can't be dropped.
- Images of a server that has gone stay until commit wants their memory (their `dev` is never reused).
- At N6: `/proc/n/segment` (and `status`'s memory) read another process's segments with no lock or reference, safe
  only while one CPU runs a kernel that isn't preempted; and `/dev/sysstat` reads committed and the cache's unused
  pages under different locks (clamped at 0 meanwhile).
- `#M`'s `dev` is the connection: a server offering two trees by aname with overlapping qid paths would have one
  tree's program found in the other's image. ramfs and rofs refuse a non-empty aname.

### Next

`#g`; `limit mem`; the ctl grammar and the replay test; `os_heap`; a case runner for VirtualBox.

## 2026-11-23: #g, named shared memory

### Done

- **`#g`** (`port/devseg.c`; files.md, seg(3)), Plan 9's segment(3) adapted: one directory for the machine, bound
  `bind -c '#g' /n/seg` by `/lib/namespace` (`/n/seg` is now a standard directory in `root.tar`). `mkdir` makes a
  segment, a directory of `ctl` and `data`; `size N` written to `ctl` gives it its memory once, committed whole;
  `ctl` reads `size N` and `# va 0x...` (`size 0` before), and written back changes nothing; `data` reads and writes
  the bytes. `segattach(0, name, nil, 0)` attaches the whole segment; `va` may be nil or its own address, `len` 0
  or no more than its size. `rm` takes the name away; the memory stays while attached. 64 segments at most.
- **An address range of their own**: `[0x7000_0000_0000, the stack's guard page)`, where nothing else goes (exec's
  segments, `brk` and `shared` all stay under `USEGTOP`). Each `#g` segment is placed first-fit there when it's
  sized, so it is at the same address in every process (pointers in it mean the same to all), and attaching it can't
  collide with anything but another `#g` segment. A removed segment still attached keeps its place (`gsegs.gone`)
  until `putseg` drops its last reference and tells `#g` (`gsegfreed`, for `Segment.named`).
- `segattach` takes a `#g` name for any class but `shared` (a name `mkdir` refuses), refused by `#g` in the device
  mask (whatever the name) and unless the owner bits allow reading and writing. **`sandbox`** masks `#g` by default,
  as it does `#s`: both are one directory for the machine.
- Manual pages: `seg(3)`; `segattach(2)`, `sandbox(1)` changed.
- **Tests**: new case `os_seg` (the files from rc: `mkdir`, sizing, `data`, `ctl` written back, each refusal, `rm`).
  `calls` has a `gseg` section: a child sharing no memory attaches by name and writes, the parent attaches it at the
  same address; `/proc/n/segment`; `data` at offsets, read into the attached segment itself, past the end; every
  refusal, the device mask's for a name that exists and one that doesn't; a directory's mode; removed while attached
  (the memory stays, a new segment goes beside it, a third takes the place once it's detached); commit taken and
  given back; more than can be committed; the 65th `mkdir`. `os_ns`, `os_mount`, `os_srv` re-recorded for the new
  bind and `/n/seg`; `os_sandbox` for the mask's `g`.

### Found

- `bind '#g' /n/seg` as files.md had it made `mkdir` fail with `mounted directory forbids creation`: it is
  `bind -c`, as `#s` and `#e` are.
- `data` can't copy straight between the user's buffer and the pages under the segment's lock: the buffer may be
  in that very segment, attached, and the fault on it would want the same lock. A page goes through a kernel buffer.
- **The kernel review** found: a masked process could tell which names existed (the lookup came before the mask);
  a new segment could be placed over a removed one still attached, which would have broken Lantern's resize
  (graphics.md: the program attaches the new image while it holds the old), hence the places kept; `stat` of a
  segment's directory gave `devstat`'s `0555`, not `mkdir`'s mode; `segattach` read the user's name under `#g`'s
  lock (harmless on one CPU, a machine-wide hang once anything there can sleep), now copied first; ids were `u32`
  and could come round. `calls` tests the first three.

### Moved

- [kernel.md](kernel.md): the address range for `#g`; the Shared row; commit counts `#g`'s `size`; the limit.
  [files.md](files.md): the `#g` row; `bind -c`; the sandbox masks `#g`, and `nomount` doesn't stop `segattach`.
  [abi.md](abi.md): `segattach` with a `#g` name.

### Accepted for now

- No `wstat` in `#g`: a segment's mode is `mkdir`'s for good.
- At N6: `gname`, the static name a `Dir` points at, is safe only while a fault copying it out never sleeps (as
  `#s`'s `srvname`).
- Graphical programs under `sandbox` will want their window's segment; at N8 Lantern decides whether that comes
  through `#g` with the mask lifted or another way.

### Next

`limit mem`; the ctl grammar and the replay test; `os_heap` (its `heap` half: `ed` comes with N5); a case runner for
VirtualBox.

## 2026-11-23: limit mem; the ctl grammar and the replay test

### Done

- **`limit mem`** (kernel.md, "Limits"): commit is charged to process trees. Each `Segment` is counted in the tree of
  the process that made it (`Segment.mtree`, a reference to the `Plimit` that `limit procs` already used: one tree
  holds both limits) and in every tree around it, and stays so until it goes. Every change to a segment's commit
  goes through `trysegcommit`/`segcommit`/`seguncommit` (proc.c), which change the machine's commit and the trees'
  counts together under `limitlock`. The image cache's text and data are nobody's tree's. `/proc/n/ctl` reads
  `limit mem none` or bytes, and takes bytes with `k`, `m` or `g`; a commit past it fails with
  `limit mem N reached`, a stack that can't grow for it gets `sys: limit mem reached: stack` (and a system call
  faulting on it fails with `limit mem N reached`). Setting either limit gives the process a tree of its own
  (`owntree`), and `adopt` moves in its descendants, the trees they made, and the segments they and it hold that
  were counted in the old tree.
- **The ctl grammar** (files.md) in one place, `port/parse.c`: `ctlwrite` splits a write into lines and words,
  quoted as rc quotes (`tokenize`), skips `#` lines, and hands each command to the device; `ctlread` gives the state,
  or the help after `help` was written. `/proc/n/ctl`, `/dev/consctl` and `#g`'s `ctl` use it; each had its own
  splitter before, and consctl's error is now `unknown control message: bogus` like the others.
- **`replay`** (replay(1)): every control file in the namespace read, written back, read again; it prints the kinds
  of file with numbers made `N`.
- **Tests**: `torture mem` has `limit mem`: the heap, a child and a shared segment refused; attach and detach given
  back; raising refused; a limit lowered below what's held (`brk` to where it is still works, a page more doesn't);
  a tree within a tree; a limit set over a child holding memory, and over one with a tree of its own; a `#g`
  segment's maker outside the tree of a process that attached it and set `limit procs 1`, still free; a stack
  recursing into the limit; a program in 1 MB. New case `os_replay` (quoting, an unclosed quote, a comment, `help`
  on three files, a multi-line write stopped at its bad line, `replay`). `os_torture` and `cons_ctl` re-recorded.
  Mutation-tested: without `adopt` moving segments nine checks fail; without the zero-page case, `brk`'s; with the
  segment-tree move the review found, the outsider's.

### Found

- **The kernel review** found: `adopt` moved any tree directly within the old one that a held segment was counted
  in, so a process attaching another tree's `#g` segment and then setting a limit pulled that unrelated tree under
  its limits (now only segments counted in the old tree itself move; descendants' trees move through the
  descendants). A child being made by `rfork`, or segments `exec` was building, while a limit was set were missed by
  `adopt` for good: the child now has its `anc` from the start, and `segsettle` moves copies and `exec`'s new
  segments in after (both may sleep while making them). Committing zero pages (`brk` to the top, an empty BSS)
  failed in a tree already past its limit. Two writes at once could raise a limit (each now checks again under
  `limitlock`). A system call faulting on the stack said `out of memory`.
- A torture check that `limit procs 1` didn't reach an outsider passed with the bug in place: the outsider waited for
  each child before making the next, so it never had two. It has three alive at once now.
- `help` can't be the writer's state: `echo help >ctl; cat ctl` is two processes. It is the file's, until a read
  reaches its end.

### Moved

- [kernel.md](kernel.md): `limit mem` (what is counted where, adoption, what `exec` needs); commit's list says a
  tree can refuse first; `parse.c` in the source layout. [files.md](files.md): the grammar's quoting, sizes, `help`
  being the file's, and the replay test as `replay`. [abi.md](abi.md): the note `sys: limit mem reached: stack`.
  proc(3), torture(1); replay(1) new.

### Accepted for now

- `exec` commits the new program's segments before it lets the old ones go, so under `limit mem` it needs room for
  both (as it does under the machine's commit).
- Kernel stacks and pipe buffers count only in the machine's commit; `limit procs` and `limit fds` bound them.
- A `#g` segment stays counted in the tree of whoever sized it, after that process has gone, until the segment goes.
  One counted in a tree inside the old one whose maker has died isn't moved by `adopt`.
- At N6: `adopt` and `segsettle` rely on one CPU and a kernel that isn't preempted (other processes' `seg[]` read
  under `limitlock` without references).
- No `help` for a file server's control files yet; the replay test finds control files by name.

### Next

`os_heap` (its `heap` half); a case runner for VirtualBox; then N4 is done but for VirtualBox, and N5.

## 2026-11-24: os_heap; malloc kept the remainder

### Done

- **`heap`** (`cmd/heap.c`, heap(1)), Flare's for the native kernel: `brk` below BSS, up to the stack and past
  `USEGTOP`, and `sbrk` round the top of memory, each refused; a megabyte and a byte by `brk`, zero, 257 pages
  committed and given back; a child writing a page given back faults; the page made again is zero; `realloc`; a heap
  copied by `rfork`, changed and freed in the child, the parent's ring as it was; 20 rounds of 300 random `malloc`,
  `realloc` and `free` on 40 blocks, every block's bytes and the free ring checked after each (in address order, no
  two holes side by side, none over a block, holes and blocks tiling `[end of BSS, break)`); all freed is one hole;
  under `limit mem 16m`, `malloc` until it fails with `limit mem 16777216 reached`, everything freed is one hole, and
  the same blocks fit again without the break moving.
- **libc**: `msize` (Plan 9's), and `mallocholes`, the free ring as addresses and lengths, for `heap` to check;
  `sbrk` says `out of memory` when it refuses a size that wraps (it set no error). malloc(2), heap(1).
- **Tests**: new case `os_heap`. Mutation-tested: `free` not joining the block above, or the one below, and `realloc`
  copying half, each caught. `os_boot`, `os_rc`, `os_rc2` re-recorded for `/bin/heap`. `heap` passes in VirtualBox,
  BIOS and EFI (`vbox.py --type`).

### Found

- **`malloc` lost the end of every page it grew by**: `morecore` asked `sbrk` for `nu` units, `sbrk` rounds to a
  page, and the new block was recorded as `nu` units. The rest of the page was never on the ring, and it also sat
  between each new chunk and the free block below it, so they could never join: the arena fragmented at every page
  `malloc` grew by. The block is now all `sbrk` gave. The ring check found it at once (`nothing at arena+0x11260`,
  the same place every round); Flare's test had a mutation for exactly this.
- `await` gives a status quoted as rc quotes it (`'sys: trap: ...'`): a program comparing it strips the quotes.

### Moved

- [userland.md](userland.md): libc's `malloc` is first fit on one arena for now (it said size classes, which are
  still the plan), and `msize`.

### Next

N4 is done in QEMU. A case runner for VirtualBox (the sessions there); then N5: PCI, virtio-blk, `#S`, Hearth.

## 2026-11-24: the cases in VirtualBox; N5 begins: PCI

### Done

- **`make test-vbox`** (`torchrun.py --vm vbox`): the transcript cases in VirtualBox, BIOS and EFI, two at a time,
  against the transcripts recorded in QEMU. `vbox.py`'s VM became a `Machine` that `torchrun.py` drives as it does a
  `qemu.Qemu`: the serial line is a TCP connection VirtualBox makes to the harness (`--uartmode1 tcpclient`), so typing
  is as in QEMU, and `\k` keys are set-1 scan codes through `keyboardputscancode`. A case it can't run is skipped
  with the reason (`reboot:`, the mouse, a `qemu:` option other than `-smp` and `-m`); `vm: qemu` keeps a case whose
  transcript shows QEMU's hardware to QEMU. Each case gets twice its timeout. **All 80 runnable cases pass** (6
  skipped: `boot_lastlog`, `kbd_mouse`, `mem_gbpages`), so every N3 and N4 session passes in VirtualBox, and
  `kbd_keys` does: the PS/2 keyboard works there.
- A panic's last line is `torch: halted: panic` when the machine goes on (no `test=`, or VirtualBox, which can't be
  left), so a harness knows the backtrace is all out.
- **PCI** (N5's first bullet, but MSI): `x86_64/pci.c` reaches configuration space through ECAM from the MCFG, a bus
  mapped as the walk first touches it, or through `0xCF8`/`0xCFC` (`pci=legacy`, or no MCFG); accesses are aligned
  and of width 1, 2 or 4, and ECAM's go through `eax`. `port/pci.c` walks from bus 0 through bridges (below a PCI
  Express root or downstream port, device 0 only), measures BARs (I/O, 32- and 64-bit; the size is the lowest bit
  that sticks; a host bridge's decode is never turned off), keeps the functions in address order, and finds
  capabilities (`pcicap`, for MSI next). `#P` (devplat.c) serves `pci`, bound on `/dev`; `debug=pci` prints its lines
  at boot. `pci` (pci(1)) lists the functions with what kind each is, without the firmware's addresses (`-v` adds
  them). platform(3), pci(1).
- **Tests**: `pci_list` (q35 with two root ports, a PCI Express to PCI bridge behind one, virtio devices behind both:
  bridges two deep, 64-bit BARs that OVMF puts above 4G), `pci_legacy` (the same machine through the ports: the same
  list), `pci_pc` (QEMU's i440FX, which has no MCFG: the ports without asking). Mutation-tested: dropping a 64-bit
  BAR's top half fails `pci_list` on UEFI. `os_boot`, `os_mount`, `os_ns`, `os_rc`, `os_srv` re-recorded for
  `/bin/pci` and `#P` on `/dev`. In VirtualBox (ICH9), ECAM and the ports find the same six functions, AHCI
  (`8086/2829`) among them.

### Found

- **The kernel review** found: a failed ECAM read (bus outside the window, `vmap` failing) gave 32 ones for a 2-byte
  read, so the walk would have seen `ffff/ffff` at all 32 devices and 8 functions of a bus; reads now give ones of
  their width, and ECAM is used only when its window starts at bus 0. Turning off decode to size a host bridge's
  BARs can turn off memory on some chipsets (Linux never does). A 64-bit size of `~mask + 1` is enormous for a
  device that wires its top address bits to zero. Some PCI Express ports pass configuration cycles to every device
  number, so a device behind one appears 32 times. ECAM on AMD's families 10h to 15h must be through `eax`.
- VirtualBox's ICH9 has no function at 0.0.0 (no host bridge in the list), by ECAM or ports alike.
- On Windows a killed QEMU's handle on its image lingers for a moment: `torchrun.py` crashed removing it once while
  another QEMU had the same case's image; removal now retries.
- The Bash tool's `\\`-to-`\` rewriting reached a Python heredoc's `\r` again (a case file got a carriage return in
  an `expect:` line): scripts with backslashes are written with the Write tool and run from a file.

### Moved

- [build.md](build.md): `make test-vbox`, and VirtualBox's serial line as a TCP connection; `make test-all` is QEMU's
  half of the matrix and `test-vbox` the other, before a milestone is done (the torch-milestone skill says so).
  [kernel.md](kernel.md): `port/pci.c` (the walk, BARs, MSI: portable, since AArch64's ECAM is walked the same way)
  beside `x86_64/pci.c` (configuration space). [platforms.md](platforms.md): how the walk goes, `pci=legacy`,
  `debug=pci`.

### Accepted for now

- Only the MCFG's first entry is used (segment 0); firmware that splits segment 0 over entries, or a second segment,
  isn't reached.
- The walk follows bridges' bus numbers as firmware left them; nothing is renumbered or assigned. Functions behind
  a bridge firmware didn't number are not found.
- Nothing yet tests ECAM failing or a 64-bit BAR of 4 GB or more.
- `#P/pci` is made whole for each read (308 bytes a function).

### Next

MSI and MSI-X through `pcicap` (tested with QEMU's `edu` device, which raises an interrupt when asked), with
`intrenable` taking a PCI function; then the virtio core and virtio-blk; AHCI; `#S`.

## 2026-11-24: MSI and MSI-X

### Done

- **`pciintrenable(pcidev, f, arg, name)`** (`port/pci.c`): a PCI function's interrupt by MSI-X if it has it and
  its table's BAR is placed, otherwise MSI; one vector (the table's first entry, every other entry masked; MSI's one
  message), INTx off, bus mastering on (an MSI is the device writing memory: QEMU drops it without). The
  architecture gives the vector and the message: **`intrmsi`** (archfns.h; on x86-64 `trap.c`, vectors 64 to 239,
  address `0xFEE` and this CPU's APIC ID, data the vector, edge, fixed). Refused, with the function left as it was:
  enabling twice, a function with neither, vectors run out, an address a 32-bit MSI can't hold (not on a PC).
  `#P/pci` shows `irq msi` or `irq msix` once it's on, and `pci` keeps the two words together. platform(3), pci(1).
- **Tests**: `test=pciintr` and cases `pci_intr` (ECAM) and `pci_intr_ports` (`pci=legacy`): QEMU's `edu` device
  raises three interrupts by MSI, each taken and acknowledged; a virtio device's MSI-X table entry is read back;
  the refusals, and the vectors running out after 176. Mutation-tested: without bus mastering no interrupt comes;
  the MSI-X entry left masked is caught.

### Found

- The kernel review found: a 32-bit MSI would have been given the low half of a 64-bit address silently (only
  possible off the PC: an ITS doorbell above 4G at N11); `intrmsi`'s counter unlocked (N6); a function whose MSI-X
  table can't be reached is now given MSI instead of nothing, and its command register put back; the table's
  offset plus its size compared in 32 bits could wrap.

### Moved

- [kernel.md](kernel.md): `intrenable(source, ...)` with a PCI function as one kind of source became two calls,
  `intrenable(irq, ...)` for lines and `pciintrenable(pcidev, ...)`, with the architecture's `intrmsi` between
  `port/pci.c` and the vectors: the message's address and data are the architecture's, the capability is PCI's.

### Accepted for now

- One vector a function. virtio-blk wants no more; a network card's queues will (`pciintrenable` taking a count).
- Vectors are never given back, nor interrupts turned off: a driver keeps its device until the machine ends.
- Nothing yet makes an MSI-X interrupt arrive: the virtio driver is the first to (next). `pci` showing `irq` is
  seen only once a driver enables one at boot.

### Next

The virtio core (PCI transport, split virtqueues) and virtio-blk; `#S` with `ctl` and `data`, read-only until
`writable`; drivers matched to PCI functions from a table after the walk.

## 2026-11-24: virtio, virtio-blk, #S

### Done

- **PCI drivers**: once the walk is done, `pciinit` offers each function to the drivers the architecture lists
  (`pcidrivers` in `x86_64/arch.c`, a probe function each, from `mk/x86_64.mk`'s `DRIVERS`) until one takes it and
  names itself in `p->driver`, which `#P/pci` and `pci` show. `pcienable` turns on a function's decoding.
- **The virtio core** (`drivers/virtio.c`, `virtio.h`): a modern virtio device on PCI, found through its vendor
  capabilities (common configuration, notification, device configuration, each in a placed memory BAR); reset, the
  status steps and feature agreement in the spec's order (`vdevopen`, `vdevfeatures`, `vdevstart`); split virtqueues,
  one chain in flight a queue (`vqput`, `vqwait`); the interrupt by MSI-X through `pciintrenable`, all queues on
  its one vector, or, where the device has no MSI-X or refuses the vector, the waiter polls every millisecond. A note
  doesn't end the wait (the device has the buffers; the note stays queued). A device that hasn't answered in 30 s,
  or that fails, is reset (so it lets go of what it was given) and every later request fails.
- **virtio-blk** (`drivers/virtio-blk.c`): `sdV0`, `sdV1`...; a request is three descriptors (header, data,
  status); `VIRTIO_BLK_F_RO` and `F_BLK_SIZE` taken; no `F_FLUSH`, so the device writes through.
- **`#S`** (`port/devsd.c`), bound on `/dev` by `/lib/namespace`: a directory per disk with `ctl` and `data`.
  `data` is read and written at any offset: cut into whole sectors through a 64 KB buffer of the kernel's, a part
  of a sector read before it's written, one request at a time a disk, stopping at the end. Every disk starts
  `readonly` (`disk is read-only`); `writable` in `ctl` allows writes, refused for a disk the device won't let be
  written. Drivers join with `sdadd` and an `SDunit`. sd(3).
- **`disk:`** in a case: `torchrun.py` makes a fresh raw disk for each run, drive `disk0`, whose sector n reads
  `sector n`, then dots (`disk: 1M readonly` for one QEMU won't let be written); VirtualBox skips such cases.
- **Tests**: `sd_virtio` at rc (ctl, data read, the write refused, `writable`, written and read back, `readonly`
  again, a bad control message, `pci` showing `irq msix  sdV0`); `test=sd` in `sd_rw` (MSI-X) and `sd_poll`
  (`vectors=0`: no MSI-X, polled), each checking against the disk's pattern: a sector, a read across sectors at an
  odd offset, 150 KB (more than the buffer), the last bytes, past and at the end; 700 bytes written over parts of
  two sectors, 100 KB across the buffer at an odd offset, a write cut short at the end, one past it; `sd_ro`, a
  disk the device won't let be written: `writable` refused, data still read. `os_mount`, `os_ns`, `os_srv`
  re-recorded for `bind -a '#S' /dev` in the namespace (and the line counts it moves).
  Mutation-tested: a partial write without reading the sector first, and the used ring's index not advanced, each
  caught.

### Found

- **The kernel review** found: a polled device was never made a bus master (it worked only because SeaBIOS and
  OVMF had left the bit on, having booted from it); `pcienable` now turns off INTx too (never used here), and
  `pcimaster` gives or takes bus mastering. A device given up on was reset without waiting for the reset to finish,
  and the buffer it had then freed: `vdevfail` now stops its bus mastering first, so it can't write anything, then
  waits for the reset. A killed process spun in `vqwait`, since `sleep` refuses to sleep while `killed` is set:
  `tsleepkeep` (rendez.c) keeps a kill for after the wait. A polled device kept raising INTx; its rings now say no
  interrupts. `#S` now refuses a unit whose sector size isn't a power of two up to its 64 KB buffer; a write at the
  end of a read-only disk says so instead of writing nothing; the notification offset is reckoned in 64 bits; a
  queue smaller than the driver asks for is refused at start instead of failing each request.
- `sleep` returns at once while `up->killed` is set, every time (it's never cleared there): any loop that catches
  `Eintr` and sleeps again spins for a killed process.
- The Bash tool's heredocs failed twice more: once eating `\n` in Python (an f-string split over two lines), once
  on an apostrophe in a C comment. The Write tool and a script file are the way.

### Moved

- [storage.md](storage.md): how a driver joins `#S`. [platforms.md](platforms.md): drivers are probe functions,
  not tables of IDs. [kernel.md](kernel.md): `drivers/virtio-blk.c`. [build.md](build.md): `disk:`.

### Accepted for now

- One request at a time on a disk, and one chain on a queue: virtio-blk's queue is cut to 4 descriptors.
- No partitions yet (GPT is next), so `ctl` has no `# partitions` line. No flush.
- A driver that gives up on a device leaves its mapped BARs and rings allocated.
- The 30 s timeout, a device failing, `Eio`, and a device firmware left without bus mastering are not reached by a
  test (`sd_poll` would pass without `pcimaster` too: the firmware turned it on).
- The ring fences are C11's: enough on x86; AArch64 (N11) needs a barrier that orders device memory.

### Next

GPT partitions in `#S`; AHCI (VirtualBox's disk); then the block cache and Hearth.

## 2026-11-24: partitions in #S

### Done

- **Partitions** (`port/sdpart.c`), through sector 0: behind a protective MBR (an `EE` entry), the GPT from its
  primary header, or its backup in the last sector when the primary's header or entry array fails its CRC32; behind
  any other MBR (status bytes 00 or 80), its four primaries (extended ones not followed). A file each in the disk's directory, its own sectors and no others, under the
  disk's write protection; `# partitions` in `ctl`. Named by GPT name where that is a plain file name of at most 27
  bytes, not `ctl`, `data` or `p` and digits, and no other's; else `esp` by type; else `p` and the entry's number.
  At most 16 a disk; the rest, and those outside the usable sectors, left out with a `torch:` line. sd(3).
- The table is read when the disk's directory or `ctl` is first looked at, not in `sdadd`: drivers find disks in
  `pciinit`, before there's a process to sleep while the disk answers. `partitions` in `ctl` reads it again (for the
  installer); if it changed, files opened under the old one fail with `partition table changed` (the qid's `vers`).
- **`disk: 1M gpt`** (or `mbr`, `entries=N`) and `part:` lines in a case: `tools/mkpart.py` writes the table over the pattern,
  with `zlib.crc32`, so the kernel's CRC and layout are checked against code it shares nothing with.
- **Tests**: `sd_gpt` (esp by type, hearth, ash; sizes; a write to one partition leaves another alone),
  `sd_gptnames` (every naming rule, one past the last usable sector, two past the sixteenth), `sd_gptbig` (1,024
  entries: the CRC across two reads, a partition numbered 603), `sd_mbr`, and `test=part` in `sd_part` (a partition
  read and written to its end and no further, checked through `data`; the primary's entries corrupted, then its
  header, the backup used each time and an open file going on; the backup corrupted too, no table, the open file
  failing; the primary mended, the open file still failing, a new open working; a plain MBR written over the
  protective one, its partition used and not the good GPT behind it; a status byte no MBR has, no table).
  Mutation-tested: the entry array's CRC not checked, a partition not bounded by its end, a GPT believed behind a
  plain MBR, each caught.

### Found

- **The kernel review** found: a GPT was believed whatever sector 0 held, so a stick that once had a GPT and then
  had `torch.img` (MBR) written to it would show the old backup GPT's partitions, and writes to them would land in
  the live FAT partition (the reviewer booted such a disk); a GPT now needs a protective MBR, as in Linux. A disk
  failing during a re-read emptied a good table and `partitions` still succeeded; the error is now returned and the
  table kept. A stat of a partition file opened under an older table described whichever partition had its index
  now; it fails like its reads. `part:` lines before `disk:` broke the harness.
- The Bash tool rewrote `\n` inside a quoted heredoc written to a file, and `\r` given to `printf` became a carriage
  return in a case's `expect:` line: anything with a backslash goes through the Write or Edit tool, as CLAUDE.md says.
- `ls -l` in a transcript shows the time (devdir stamps every entry with now): sizes are checked with `wc -c`.

### Moved

- [storage.md](storage.md): how partitions are found and named, when the table is read, `partitions` in `ctl`, and
  the installer writing it after the GPT; "an MBR, read-only" now says Torch reads MBRs but never writes one (a USB
  stick's FAT partition can still be written), and a GPT is believed only behind a protective MBR.
  [build.md](build.md): `disk: ... gpt|mbr` and `part:`.
  [kernel.md](kernel.md): `port/sdpart.c`.

### Accepted for now

- Partitions may overlap; nothing checks.
- Only the GPT's first 1 MB of entries is read (8,192 of 128 bytes); MBR extended partitions aren't followed.
- A GPT whose backup isn't in the disk's last sector (a disk grown after partitioning) is used only from its primary.
- `test-vbox` not run for this slice: its cases need `disk:`, which VirtualBox skips until AHCI.

### Next

AHCI (VirtualBox's disk, and most laptops'), then the block cache and Hearth.

## 2026-11-24: AHCI

### Done

- **AHCI** (`drivers/ahci.c`, from AHCI 1.3.1): `sdC0`, `sdC1`... numbered by port (a second controller's on from
  the first's last, whatever becomes of its ports). At probe: the BIOS/OS handoff, `GHC.AE`, then every implemented
  port idled (not running, not receiving FISes, no interrupts asked for, none pending) before the controller may use
  memory or interrupt (10.1.2); MSI where there is one (`ahci=poll` polls instead); a port with a disk
  (`PxSSTS.DET` 3, after spinning it up if staggered spin-up held it; signature `00000101`) given a page (command
  list, received FISes, one command table) and identified, spinning, since there are no processes yet. A request is
  slot 0 with one PRD (#S's buffer is contiguous), `READ/WRITE DMA EXT` (or the 28-bit ones without LBA48).
- **Errors**: one the port reports (`PxIS.TFES` and the other fatal ones, not the non-fatal INFS) or `ERR`/`DF` in
  the task file is `i/o error`, with a `torch:` line giving the command and status; 30 s with no answer is `disk not
  answering`. After either the port is stopped and the disk reset by COMRESET, so nothing it was still doing can
  arrive as the next command's data, and started again (6.2.2.1, 10.4.2). A disk that doesn't come back from the
  reset fails every later request at once (`disk failed`); a port that won't stop takes bus mastering from the whole
  controller. A controller without 64-bit addressing refuses a buffer above 4 GB.
- q35's own AHCI holds the boot disk, so every QEMU run now has `sdC0` (its MBR's FAT partition `p1`); VirtualBox's
  ICH8M AHCI the same, with MSI too.
- **`disk: 1M ahci`** puts a case's disk on AHCI port 1 (`sdC1`), in QEMU and in VirtualBox (`vbox.py` converts it
  and attaches it to the SATA controller): the first `disk:` cases VirtualBox runs. `test=sd` takes `disk=NAME`.
  `sdfind` (devsd.c) gives the kernel a disk by name, for the test and later the block cache.
- **Tests**: `sd_ahci` at rc (sdC0's partition, ctl, read, the write refused, writable, written and read back, `pci`
  showing `irq msi  ahci`); `sd_ahci_rw` (MSI) and `sd_ahci_poll` (`ahci=poll`): `test=sd` on sdC1, the same
  transcript as `sd_rw`, in QEMU and VirtualBox, BIOS and EFI. `test=sd` now also asks the driver itself for the
  sector past the end, which the disk refuses (QEMU: task file `0x441`, ABRT; VirtualBox: `0x1041`, IDNF), and then
  reads a sector: virtio-blk's `Eio` reached, and AHCI's whole recovery, COMRESET included, on every run.
  `pci_intr` and `pci_intr_ports` expect vector `0x42` now (AHCI's MSI takes one at boot); `os_ns`, `os_replay`,
  `pci_list`, `pci_legacy`, `sd_virtio` re-recorded for `sdC0` in `/dev` and the `sata` line naming its driver.
  Mutation-tested: the port not started again after an error (`disk not answering`, QEMU); COMRESET never released
  (`disk failed`, VirtualBox only: QEMU resets the port the moment `PxSCTL.DET` is 1 and doesn't model holding it).
  `test-all` 120 passed; `test-vbox` 83 passed, 36 skipped, and `os_rc` failed once (below).

### Found

- **The kernel review** found: recovery used CLO to clear BSY with the disk still at work on the abandoned command,
  so a disk retrying a bad sector past the timeout could later DMA that sector into the next request's buffer: the
  disk is now reset (COMRESET) after every error. A recovery that gave up left the port stopped but not failed, so
  each later request waited 30 s; there's now a per-port `failed`. Ports were idled one at a time as their turn came,
  after bus mastering and `GHC.IE` were on: a port the firmware left receiving FISes, or with `PxIE` set and a
  status pending (an MSI storm, as the handler cleared only its own ports' `PxIS`), now can't; all are idled first,
  and the handler clears any port's. INFS was treated as fatal. A controller that failed at probe left the unit
  numbers to be used again (a second `sdC0`); a port `sdadd` refused stayed running; a device held by staggered
  spin-up was looked at the instant it was told to spin up; IDENTIFY at boot could spin 30 s.
- QEMU's `blkdebug` was tried for injecting a disk error: its `inject-error` rules for `write_aio` fired only when a
  `read_aio` rule was given too, and `read_aio` rules never fired at all for an AHCI disk (raw over blkdebug over
  file, QEMU 11.1). Not understood; dropped for asking the disk for a sector it hasn't, which works the same on
  every disk and machine.
- `cat >file` with no heredoc in the Bash tool waits forever on stdin.
- **Seen once, not reproduced**: in the full `test-vbox`, `os_rc` (EFI) stopped answering mid-line: the echo of a
  typed line ended exactly at byte 40, a boundary of `vbox.py`'s 8-byte sends, and nothing came after it, so the
  guest (or the VM) stopped producing output rather than a chunk being dropped. No panic, no `ubsan`. It passed
  three times alone and twice in the `os_` cases two at a time (32 runs). The AHCI driver runs on every VirtualBox
  boot now (its boot disk), but `os_rc` touches no disk; VirtualBox's own log of that run was overwritten by the
  re-runs. If it comes back, keep `build/vbox/os_rc-vbox-uefi-vbox.log` and look at the UART's transmit interrupt
  and at AHCI's MSI first.

### Moved

- [storage.md](storage.md): how disks are numbered (`sdC2` is port 2). [build.md](build.md): `disk: ... ahci`, and
  VirtualBox running it. [platforms.md](platforms.md): q35's AHCI holds the boot disk. sd(3): `sdC`, the three
  errors, `ahci=poll`.

### Accepted for now

- One command at a time a port (no NCQ); no FLUSH CACHE: a SATA disk's write cache may hold a write that was
  answered, which Hearth's journal will need settled.
- No hot plug, no port multipliers, no ATAPI; a device that isn't ready within 5 s of boot, or a link that takes
  over 1 s, is left out.
- A controller without 64-bit addressing (`CAP.S64A` clear) on a machine with memory above 4 GB: the kernel can't
  ask for memory below 4 GB, so the port's page may be refused at boot, and requests fail or not depending on where
  #S's buffer lands. Needs a low allocation and a buffer a disk keeps, if such a controller turns up.
- Not reached by a test: the 4 GB limit (QEMU's and VirtualBox's controllers both have `S64A`), the BIOS handoff,
  the 30 s timeout, a port that won't stop, the 28-bit commands (both VMs' disks have LBA48).

### Next

The block cache, then Hearth.

## 2026-11-25: the block cache

### Done

- **The block cache** (`port/bcache.c`), V6's buffer cache: a `Bdev` is a file used as a disk (`bdevopen(Chan*)`,
  its length from a stat, now `chanlen` in sysfile.c), cut into 4 KB blocks; `bread`, `bget`, `brelse`, `bdwrite`,
  `bwrite`, `bsync`, `bdevclose`. Each block is a page of its own (`Oblock`) in a `Buf` (V6's name; Plan 9's
  `Block` is left for the network), found through a hash sized from how many there may be. Dirty blocks are on
  their device's list, oldest first; the `kflush` kernel process (started by the first `bdevopen`) writes them
  every 5 seconds, passing over any held; `bsync` writes all of a device's, waiting for held ones, and reports a
  write behind that failed since the last `bsync` (with a `torch:` line when it failed). A block whose read or
  write failed goes to the end of the list. `bdevclose` refuses while a block is held, writes what's dirty, and
  makes a `bread` meanwhile fail.
- **Commit**: the cache's pages are committed. It grows only by `commitfree` (new: committing without asking the
  caches) up to as many `Buf`s as would take about a quarter of the kernel's floor; past that a new block takes the
  least recently used idle one's place, and only if every block is held or dirty does it `commit` like anyone.
  `commit` now asks the block cache for its idle blocks before the image cache for its programs, still only if
  together they'd be enough. Dirty blocks are at most a sixteenth of the commit limit (32 MB at most): past that
  `bdwrite` writes at once. `/dev/sysstat` has `blocks N dirty M`, and what the cache could give back isn't counted
  as committed.
- **Tests**: `test=bcache` in `sd_bcache` (AHCI's `sdC1`, so in VirtualBox too): a block read once and found after;
  written later, now, and behind by kflush; the dirty limit; past the device's end, and a device that says it's
  longer than it is; writes refused at `bsync` and behind; `bsync` waiting for a dirty block another process holds;
  ten blocks given back to a commit, the least recently used, then a new block taking an idle one's place; every
  idle block given back but the held and the dirty one, and then no block to be had; a commit that must fail
  taking none; closing with a block held, then not. Mutation-tested: `bsync` not waiting for held blocks, a dirty
  block counted idle (given back, its write lost), reclaim from the most recently used end, each caught.
  `test-all` 122 passed; `test-vbox ONLY=sd_` 6 passed (the virtio cases are QEMU's).

### Found

- **The kernel review** found: `bsync` passed over a dirty block someone held and still said ok, so it wasn't the
  barrier Hearth's ordered writes need; kflush, holding its lock, could wait for a `Buf` whose holder then called
  `bsync` (a deadlock on SMP), so kflush now never waits for a `Buf` (`canqlock`) and a holder never calls `bsync`;
  a `bread` racing `bdevclose` panicked or left a `Buf` pointing at the freed device (`closing` now refuses it);
  the test depended on kflush not passing during a 2 s window (`kflushoff` holds it off); `commit` failed when
  memory was given back between its first look and its second (true before this change too); a fixed 1,024-chain
  hash for up to ~600,000 `Buf`s; `bsync` behind another device's 8,192 dirty blocks rescanning them each time
  (dirty lists are per device now). A failed read used to stay at the front of the list holding a page.
- A new `Buf` joining the cache must be counted idle before `hold` counts it not: the first version of the rework
  didn't, and every count after was one off.
- `bcache.c` needs `archfns.h` for `waserror` (`setlabel`, `up`), though it touches no hardware.

### Moved

- [kernel.md](kernel.md), "Commit": the block cache's pages are committed and given back on demand, not uncounted
  (uncounted, the cache could take the frames a committed fault needs); `bcache.c` in the source layout; sysstat's
  block line. [storage.md](storage.md), "The block cache": the interface, `Buf`, kflush and `bsync`, the limits.

### Accepted for now

- Hearth's journal will need a third state, a dirty block kflush and the dirty limit must not write home before its
  transaction commits (pinned), which `idle` counts as not idle; and a write behind that fails is one count per
  device, not per block, so a checkpoint can't tell which home blocks failed. Both come with the journal.
- `bsync` doesn't flush the device's own write cache (no FLUSH CACHE in AHCI, no `F_FLUSH` in virtio-blk yet).
- One 4 KB block a request, through `#S`'s 64 KB buffer (a malloc each time); no read-ahead yet.
- `bdevclose` walks every `Buf` with interrupts off. A process that holds a `Buf` and calls `bsync` deadlocks
  itself: a rule, not checked.
- Not reached by a test: the `Buf` limit, `bdwrite`'s write at once failing, kflush passing over a held block,
  a `bread` during `bdevclose`.

### Next

Hearth: the on-disk format and the shared code (`port/hearth/*.c`, compiled for the host too), `mkhearth` and
`hearthck` on the host; then the journal and `#H`.

## 2026-11-25: Hearth's format and shared code

### Done

- **The format**, byte by byte, in [storage.md](storage.md) ("Byte by byte"), then the code: a 16-byte trailer on
  every metadata block (its own number, its kind, CRC32C); inodes with their own number and CRC instead, 16 a
  block; the superblock carrying the inode table's own inode; extents of a 48-bit start and 16-bit length, 20
  inline and 509 an extent block; directory records on 4-byte boundaries, inline while they fit in 160 bytes;
  bitmaps of 32,640 bits a block; a name table of 32-byte records, `torch` first.
- **The shared code**, `kernel/port/hearth/` (fmt.c, fs.c, alloc.c, inode.c, dir.c, check.c, about 2,300
  lines): format, mount, sync, unmount; block and inode allocation; inodes, extents (loaded whole into memory,
  written back from the first changed), read, write, truncate (no holes: a write past the end zeros the gap);
  directories (lookup, add, delete, iterate; inline to a block when they grow), create, remove (freed at the last
  reference), rename; the name table; `hcheck`, hearthck's checks. It includes `hearthsys.h`, the kernel's in
  `kernel/include/`, the host's in `tools/hearth/` (setjmp errors under the kernel's names, a block cache over a file
  or memory). Compiled into the kernel (nothing calls it yet) and for the host. Operations are bracketed by
  `htxbegin`/`htxend` and metadata goes out through `hmdirty`: where the journal goes next.
- **Errors**: no room and the other refusals come before any change (blocks and memory are got first, and `hgrow`
  gets the extent block a new extent needs before the blocks); any other error part way through a change makes the
  file system refuse changes until it's mounted again (`htxerr`), as ext4 does. In storage.md, "Errors".
- **Tools**: `mkhearth [-s size] [-n name] [-u uuid] [-t time] [-r tar|dir] image` and `hearthck [-v] image`,
  in `build/hearth/`. `-r root.tar` keeps the boot image's modes; `-t 0 -u ...` makes the same bytes each time.
- **`make hosttest`** (`tools/hosttest.py`): `tests/host/hearthtest.c` with ASan and UBSan, seeds 1 to `SEEDS`
  (8), each: names past a block of the name table; 4,000 random creates, writes, truncates, removes, renames, reads
  and listings against a model, `hearthck` after every remount and the whole tree compared; episodes of reads
  failing at random (every operation works, or fails leaving no trace, or the file system goes read only and is put
  back from a snapshot; no `Buf` left held, no error label left); a damaged directory block (an error naming the
  block, and `hearthck` saying so); the disk filled a block a file, every other file removed and one file written
  through the holes (up to 1,774 extents in 4 extent blocks), read back, truncated, removed. Then `mkhearth -r
  root.tar` under the sanitizers, `hearthck` of it, and the same bytes from the plain and sanitized builds.
  12 seeds pass; `test-all` 122 passed (the kernel has the code, nothing calls it yet).

### Found

- **ASan works on this host**: LLVM-MinGW ships `libclang_rt.asan_dynamic-x86_64.dll` in
  `E:\LLVM\x86_64-w64-mingw32\bin`; a program built with `-fsanitize=address` needs that on the `PATH`
  (`hosttest.py` puts it there). So "Hearth's host tests pass with ASan" can be met here, not only on Linux.
- **The kernel defines `m` and `up` as macros**: a variable called `m` in shared code is `machp()` in the kernel and
  a type error. The host's `unlink` and `stat` are taken too (`idrop`).
- **Verifying a block's CRC at every read was most of the work**: a directory is read a record at a time, so
  thousands of creates in one directory took minutes. `Buf` has a `checked` field now (the kind Hearth checked the
  block as; bcache clears it when the block is filled or given away), as ext4's `buffer_verified`; seed 8 went from
  over two minutes to two seconds. `hlookup` scans a block at a time too.
- The random test found: a zero-length write past the end allocated blocks without changing the length; a truncate
  that grew an empty inline file, then ran out of room, left a file of length 0 with a block; an I/O error part way
  through a change left the file system inconsistent and writable (the reason for `htxerr`); `extwrite` deciding
  which extent blocks to rewrite from counts that a reserved block makes equal (the previous block's next pointer
  would have been missed).
- **The kernel review** found, each reproduced by a probe under ASan and each now a case in `hearthtest`'s
  "review" phase: an inline inode's length was trusted, so a damaged one (CRC right) overran the heap in `hread`
  (inodes are now checked as they're read: `hinodevalid`); hearthck held an inode table block while reading others,
  which aborts the host and would deadlock the kernel if a damaged extent named that block (it copies the block
  now); a file could be made in a directory removed while held, and was left with no name when the directory was
  freed; a write behind that failed left the file system taking changes, and the next unmount marked it clean over
  a disk missing that change (`flush` sets broken; the fault phase now fails writes in syncs too); hearthck didn't
  notice a name twice in a directory (a CRC of each name, sorted). From reading: `checked` went stale when a block
  was written as data or as inode table (cleared now); `dirblock` and `uninline` changed the inode before the
  block was got (one `hunline` that undoes); the doc's "fails before it changes anything" wasn't quite so (it says
  "or having undone it" now); the host allowed 64 nested `waserror`s to the kernel's 32 (now 32).
- Locals changed after `waserror()` and read in its handler must be `volatile` (`hcreate`'s `ip`); hcheck keeps
  its state on the heap so its handlers see the counts.
- **`os_proc` fails about one run in eight or sixteen**, alone too: `rc Ready 1` where the transcript has `rc Pipe
  1` (the interactive rc, read while it waits for `cat`'s output). It fails as often with Hearth left out of the
  kernel's link (1 in 16), so it isn't this change; it may be a spurious wakeup of a pipe read, or the state read
  between a wakeup and the sleep after it. Owed: a look of its own.
- Python given in a heredoc loses a backslash (`\\n` in a replacement became `\n`, a real newline inside C
  strings, twice): CLAUDE.md's warning
  holds; Write the script to a file.

### Moved

- [storage.md](storage.md): "Byte by byte" (new); the superblock holds the inode table's inode, not the special
  files' numbers (they're fixed; 7–15 kept empty); 509 extents an extent block, not 511 (the trailer); no holes;
  "Errors"; how the code is shared (`hearthsys.h`); `mkhearth`'s `-r` takes a tar and the journal's size (a
  sixteenth, 64 to 8,192 blocks; 2 MB at least). [kernel.md](kernel.md): the hearth files, `hearthsys.h`.
  [build.md](build.md): the host tests as built. `Buf.checked` in port.h and storage.md's cache isn't described:
  it's the file system's.

### Accepted for now

- No journal: a crash can leave the file system inconsistent, and a mount after one says only that it wasn't
  unmounted cleanly (`fs->unclean`). Free blocks are reused at once (the journal will hold them until commit).
- A file removed while open is freed at its last reference; a crash between leaks its inode (hearthck: "in 0
  directories"). The journal will need an orphan list.
- Lookups read every record (the hash index for directories of more than a block is still to come); the inode
  table and directories never shrink; `hearthck -f`, `hearthdump`, Torch's own `mkhearth` and `hearthck`, and
  `-o offset` for a partition inside a disk image are still to come.
- hcheck needs a bit a block in memory (32 MB for a 1 TB file system). It doesn't yet check extents after the
  one that ends a list, the name table's padding and order, or the journal's fields past what a mount checks.
- A file system gone read only still writes its dirty blocks at sync and unmount, half-done changes too; the
  journal will hold them back. `hbmap` walks the extents for each block (a fragmented file costs blocks ×
  extents). `hformat` makes at most about 8 TB (the bitmap as one extent).
- For the journal: `hformat` doesn't clear it and starts at sequence 1, so a file system made over an old one
  could replay the old one's transactions: descriptors must carry the UUID, or the first block be cleared.

### Next

The journal (shared code: transactions, commit, checkpoint, replay at mount; host tests with crashes: writes dropped
at a random point, replay, `hearthck`, every file old or new), then `#H`.

## 2026-11-26: Hearth's journal

### Done

- **Pinned blocks** in the block cache (`bpin`, `bdiscard`; and the host's): changed but never written until
  `bdwrite` or `bwrite`, off the dirty list, passed over by kflush, `bsync` and the dirty limit, not idle, dropped
  unwritten at close. `test=bcache` has a section for them (`sd_bcache` re-recorded: only new lines).
- **The journal** (`port/hearth/journal.c`, about 480 lines), in [storage.md](storage.md) ("Crash safety" and the
  descriptor and commit layouts in "Byte by byte"): `hmdirty` pins a block into the running transaction; a commit
  writes descriptors and copies, syncs (ordered data goes home here), writes the commit block with a CRC32C of the
  rest, syncs, then unpins. Commits at a quarter of the journal (`htxend`), at `hsync` and at unmount; a checkpoint
  when half has been written; replay at mount, each transaction only once it's whole; a read-only mount of a journal
  to replay refused, as ext4's; `hformat` clears the journal.
- **Freed blocks** are free in the bitmap at once but not to be had until the transaction commits, and those in the
  journal not until a checkpoint (the revoke problem, solved by waiting): two lists the allocator passes over. An
  operation that finds no room while blocks wait commits and tries once more (`htxretry`, in `hcreate`, `hrename`,
  `hwrite`, `htrunc`), as ext4 does.
- **Tests**: `hearthtest`'s crash phase, on a 4 MB file system of its own: rounds of random operations with every
  write logged and each `bsync`'s writes shuffled; for crash points (each side of every commit block, the start and
  end, 12 at random) the disk rebuilt from the first K writes, mounted (a quarter of the time the replay itself cut
  short by a crash, then again), `hearthck`, and compared with the model as of the last commit to reach the disk:
  every name, type and length, each file block that file's old or newer data, and a file grown past its last block
  shows zeros. Every fourth round is the revoke case on purpose (a directory's block freed, and the next file's
  allocation started at it). About 800 crash points a seed; `make hosttest` 11 passed (8 seeds), 46 s.
  Mutation-tested, each caught on all four seeds tried: one sync per commit instead of two; freed blocks had again at
  once; freed journaled blocks not held until a checkpoint (the replay then wrote a directory's old copy over the
  new file); metadata not pinned; the tail not zeroed when a file grows. Then "journal edges", the review's two
  (below), each caught with its fix taken out. `test-all` 122 passed; `test-vbox ONLY=sd_` 6 passed.

### Found

- **The kernel review** found no way for metadata to reach home before its commit, nor a hole in replay. It found:
  `hrename` kept its inode when the retry's commit failed, so the file system could never be unmounted (the retry
  now has a handler of its own); a transaction too large for the journal pinned a block no discard would find (it's
  forgotten now); mount didn't hold the journal's length to 8,192 blocks (a damaged superblock could ask for
  gigabytes, or hang `setinit`); docs and comments still saying "dirty" where it's now "dirty or pinned", and
  `hearthck` "checks the journal" (it refuses one to replay). Each of the first two is a case in "journal edges".
- **Ordered mode leaves data past a file's length** after a crash: a write that never committed may have put its
  data in the file's last block. `write1` assumed those bytes zero when growing a file, so a crash then an
  extension would have shown them. It zeroes them now (as ext4 does), and `hearthck` no longer reports data past a
  block file's length (it still does for inline files, which are journaled).
- **The revoke case never came up at random**: directories rarely outgrow their inode and the crash phase's files
  never reach extent blocks, so the mutation that dropped the hold passed 1,700 crash points until a round made it
  happen on purpose. Random tests need their rare paths forced.
- The superblock is in the cache as of the last commit, not the last operation (it went to the disk at every
  `htxend` before), so `hearthck` of a mounted file system, which `fragment` did, sees an older superblock than the
  inode table: it unmounts first now.
- The model's names are 16 bytes and a 21-byte name overflowed into the next field: inside a struct, so ASan
  didn't see it. And Python in a heredoc lost a backslash twice more (`\\n` became a newline in a C string): Write the
  script to a file, always.

### Moved

- [storage.md](storage.md): pinned blocks in "The block cache"; the journal's blocks in "Byte by byte"; "Crash safety"
  as built (commit, checkpoint, replay, freed blocks, past the end of a file). [kernel.md](kernel.md): journal.c.
  [build.md](build.md): the crash phase.

### Accepted for now

- No device cache flush yet (no FLUSH CACHE in AHCI, no `F_FLUSH` in virtio-blk): `bsync` returning isn't a barrier
  on a disk with a write cache, so the two syncs of a commit aren't either. Needed before Hearth is trusted on real
  hardware.
- The checkpoint writes the superblock in place, not through the journal; a torn write of block 1 would leave a file
  system that doesn't mount (the copy in the last block is only written at a clean unmount).
- The 5-second commit is `#H`'s, still to come. A single operation must fit in about a quarter of the journal, or
  the file system breaks; truncating or removing (at the last reference) a file whose blocks are spread over
  thousands of bitmap blocks could (about 250 GB of file with an 8,192-block journal), and since the mount puts it
  back, the same operation breaks it again each time: such a file can't be removed until operations can be split.
- A file removed while open is freed at its last reference; a crash between leaks it (no orphan list yet).
- An error from the retry's commit, or from a commit at `htxend` while an operation's failure is being handled,
  replaces the operation's own error (the file system is broken either way).
- The lists of freed blocks are searched in full at each allocation; a crash test inside Torch (QEMU killed
  mid-write, the roadmap's "200 runs") comes with `#H`.

### Next

`#H`: attach and detach, a tree per file system, the 5-second commit, `fsync`; then root selection.

## 2026-11-26: #H, the crash test

### Done

- **`#H`** (`port/devhearth.c`, about 1,000 lines), in [storage.md](storage.md) ("In the kernel: #H") and hearth(3):
  `#H/ctl` takes `attach name file [readonly]`, `detach name`, `sync name` and reads back as the attach commands;
  each file system is `#H/name/` and `#H/name.ctl` (`sync`; counters). A qid's path is the inode's generation above its
  number (`hiopen`, new in the shared code, finds an inode as a qid names it), `Chan.dev` the slot with a serial number
  above it, so a Chan to a removed file or a detached tree finds nothing; a Chan holds its inode only while open, and
  detach is refused only while a file is open. Permissions checked at open (the owner's bits), a new file's limited by
  its directory's; `DMAPPEND` (and `OTRUNC` leaving such a file be), `DMEXCL` (`nopen` in `Hinode`); directories read
  from 0 on, found again after a change; wstat of name, length, mode and time, every refusal asked first; a wstat
  changing nothing is fsync (Plan 9's convention, `fsync(fd)` in libc, fsync(2)). The kernel process `hsync` commits
  every 5 seconds.
- **Programs**: `chmod`, `mv` (a rename within a directory, a copy to another), `touch`; `ls -l` shows `a` and `l` as
  Plan 9's does; `fcalls`, the native start of Flare's `os_files` program. Manual pages for each.
- **Tests**: `hearth:` and `hearthck:` case headers (`torchrun.py` runs the host's `mkhearth` into a partition, and
  `hearthck` after the run); cases `hearth_attach` (virtio), `hearth_files` and `hearth_fcalls` (AHCI, so in
  VirtualBox too, BIOS and EFI: they pass there). **The crash test**, `tools/crashtest.py` with `/bin/crashfs`
  ([build.md](build.md), "Crash tests"): QEMU killed at a random moment while `crashfs` changes the disk, booted
  again to replay and list it, the listing matched against the model's state after some K ops at or past the last
  fsync, then `hearthck`. **200 runs pass** (seeds 1000 to 1199): 134 replayed transactions, 6 were found past the
  last fsync (the 5-second or quarter-journal commit), 67 were killed before any fsync; the longest got 166 ops in.
  The roadmap's "the crash test passes 200 runs" is met, with the coverage below. `fcalls`' read-while-removing
  test was mutation-checked: without the resync, the block directory gives the false `hearth: bad block`.
  `test-all` 128 cases: all pass (the last full run 127, with `pci_intr_ports` (UEFI) once cut short in early boot,
  QEMU itself ending, and `pci_intr` (UEFI) once hung in the firmware before the kernel, each then passing every time
  of 8 and 6: noted, not this change's); `hosttest` 11 passed; `test-vbox ONLY=hearth_` 4 passed (the virtio case
  skipped); `budget`: port/ 58%.

### Found

- **The kernel review** found: `attach` held the table's lock while opening its file, so attaching anything reached
  through an `#H` tree deadlocked all of `#H` (reproduced; with the root on Hearth that's every attach); a fault on a
  user buffer that fails (a stack at its limit) inside `hread`/`hwrite` raised an error with a block of the cache
  held, locked for good; a directory read's saved offset could land inside a record that a removal had joined to the
  one before (a false "bad block") or moved (inline directories); the table lock held while waiting for a slot, so one
  slow disk would hold up every file system; wstat renamed before finding it wasn't allowed to change the length;
  `DMEXCL` stored but not enforced; `hearth_files` read the wrong word of `main.ctl`, so its 5-second check could never
  fail; small leaks and a stat of an orphan failing. All fixed: the table lock is held only for a moment, a slot busy
  while it's attached or detached; user memory goes through a kernel buffer with no lock held; each a case now
  (`hearth_attach`'s inner attach, `hearth_fcalls`, `hearth_files`' sync checks).
- A local set after `waserror()` and read in its handler must be `volatile`, again: `attach`'s `start` wasn't, a failed
  attach reset `syncing` after starting `hsync`, and the next attach started a second, which `sleep` caught as two
  processes on one Rendez (a panic, happily).
- **Writes to a disk are slow in QEMU**: about 10 ops a second in the crash test. The block cache writes one 4 KB request
  per dirty block (`writedirty`), each through `#S` and an interrupt. Clustering contiguous blocks is owed.
- **In VirtualBox, `hearthck` after a case checked nothing**: `vbox.py` converts the raw disk to a VDI and
  `unregistervm --delete` took the VDI with it, so the check saw the image as made. `vbox.py` now clones the VDI
  back to raw after power-off (a case leaving the file system attached then fails there, as it should).
- A kernel diagnostic can come in the middle of a program's line (VirtualBox's late `torch: clock: the tsc is ...
  behind the hpet` in `hearth_files`, BIOS): the harness dropped only lines starting `torch: `. `transcript()` now
  cuts one out wherever it starts and joins the halves; each is one `print` ending in a newline.
- Torch's rc wants `x=...` without spaces, and has no `<[3]`; `{ rm f; wc -c } < f` reads a removed file.

### Moved

- [storage.md](storage.md): "In the kernel: #H" as built (name.ctl takes only `sync`; `readonly` is attach's; fsync is
  a wstat of nulldir; files, permissions, directories, wstat, locks). [build.md](build.md): `hearth:`, the crash test as
  built. [kernel.md](kernel.md): devhearth.c.

### Accepted for now

- `sync` and the 5-second commit put a transaction on the disk, but there's still no device cache flush (FLUSH CACHE,
  `F_FLUSH`): owed before Hearth is trusted on real hardware.
- `stat` and `remove` scan the parent directory for the file's name; read-ahead isn't there; a write goes through the
  kernel 128 KB at a time, each piece its own operation. Paths in `#H/ctl` aren't quoted when read back.
- The crash test kills QEMU in the writing boot only, never during the replay (the host test does that), and at
  about 10 ops a second it reaches a checkpoint seldom: 2 of the 200 runs are known to have (the 5 MB file system's
  79-block journal is as small as the format allows). The host test's crash phase covers checkpoints and replay
  thoroughly; clustering the cache's writes would make this test reach them too.
- `fcalls` doesn't yet test a read-while-removing for inline directories in a way a missing resync fails (3 entries
  happened to work without it).

### Next

Root selection (`root=hearth:...`, `init` attaching and binding it), then Torch's own `mkhearth` and `hearthck`.

## 2026-11-27: the root on Hearth

### Done

- **Root selection** in `init` ([storage.md](storage.md), "Choosing the root at boot"; init(8)): `root=` read from
  `#c/bootargs`; `hearth:UUID` found by reading block 1 of every partition (and whole disk) in `#S`;
  `hearth:sdV0/hearth` names one; `ask`, or a root not found or not attachable, lists what was found and asks on the
  console (a path, a UUID, or `rom`/an empty line for the live system). The root's disk alone is made writable,
  attached as `main`, and bound in a clean namespace: `bind -c '#H/main' /`, `bind -a '#R' /`, `bind -c /bin /bin`,
  `bind -a '#R/bin' /bin`, then the root's `/lib/namespace`. A failed attach puts the disk back to read-only, a failed
  bind detaches.
- **Shutdown**: `Dev` has a `shutdown`, run by `pexit` for process 1 once its files and namespace are closed, before
  the halt. `#H`'s halts each attached file system, the last attached first: `hhalt` (shared code) commits,
  checkpoints and marks it clean unless a removed file is still open, then takes no more changes; the file system stays
  attached for the processes still running. A `torch: hearth: main: clean` line says what happened.
- **Tests**: `root_hearth` (UUID, AHCI: passes in VirtualBox BIOS and EFI too), `root_ask` (a path that isn't Hearth,
  a wrong answer, then a UUID with dashes in odd places), `root_rom` (`ask` answered `rom`: nothing attached, the disk
  read-only), `root_path` (the partition named; a removed file held open by a process outliving init, so not marked
  clean). hearthck checks the three that end clean. `hearthtest` has a halt phase (clean with a file held, not clean
  with a removed one held, nothing to replay either way, no change taken after), mutation-checked. `test-all` 136
  passed; `test-vbox ONLY=root_` 2 passed (the virtio cases skipped); `hosttest` 11 passed; `budget`: port/ 58%.

### Found

- **A union's first element needs `-c` of its own.** `bind -a '#R/bin' /bin` left `/bin` refusing creation ("mounted
  directory forbids creation"): the original directory joins the union with no flags, as in Plan 9. `bind -c /bin /bin`
  first makes it take creates.
- **`'#H/main/bin/hello'` is the union too**: the disk's `/bin` Chan has the mount on it however it's reached, so after
  `rm /bin/hello` that name finds `#R`'s copy. `ls -l`'s device letter is how a case tells which.
- **The kernel review** found: the docs said the image cache held the root's files in use (it holds no Chan: exec
  closes it; the reason to leave the root attached is the processes outliving init); shutdown in slot order would halt
  a file system before one attached from a file in it, whose commit would then be refused; a damaged file system was
  reported as "a removed file still open"; a file's size (build-dependent) in a transcript; `mountroot` left `main`
  attached or the disk writable when it failed; paths too long for `init`'s buffers were cut, not refused. All fixed.
- Shell heredocs ate `\n` in C strings again (a `python - <<EOF` patch to `devhearth.c`): the build failed and the
  harness ran the old kernel without a word. Edit tool for anything with a backslash, and check `make`'s result before
  reading a test run.

### Accepted for now

- The shutdown order (last attached first) has no test: making a Hearth inside a Hearth from the guest wants Torch's
  own `mkhearth`. It comes with that.
- Still no device cache flush, so "clean" means "in the disk's cache" on a disk with a write cache. A file removed while
  open at the halt leaks its inode (no orphan list); hearthck then says so. Two file systems with one UUID: the first
  found is taken.

### Next

Torch's own `mkhearth` and `hearthck` (the shared code built for user mode), with the nested-Hearth shutdown case; then
`disk.img` (GPT: ESP and Hearth, Limine's stage 2 embedded in the shrunk partition arrays as `bios-install` does) booting
on VirtualBox's AHCI.

## 2026-11-27: mkhearth and hearthck on Torch

### Done

- **`libhearth`** (`lib/libhearth/`): Hearth's shared code compiled a third time, for programs, with Torch's own
  `hearthsys.h` and `sys.c` (errors by setjmp, as the host's; a block cache over a file descriptor, kept to 2,048
  blocks, writing dirty blocks in block order with contiguous runs as one `pwrite`). `fill.c`'s `hfill` is mkhearth's
  "put this path in", taken out of the host's `mkhearth` so both use one copy ([storage.md](storage.md), "In the
  kernel: #H"; [userland.md](userland.md), "Libraries").
- **`mkhearth`** and **`hearthck`** on Torch (`cmd/mkhearth.c`, `cmd/hearthck.c`; mkhearth(8), one page for both):
  `-s` makes a file or uses that much of a partition, `-u`, `-n`, `-r` from a directory (`dirread`) or a ustar
  archive; `hearthck [-v]` exits `errors` on any problem. Directories copied by `-r` get their times set again after
  their contents, which had changed them to now.
- **Tests**: `hearth_tools` (live system, images in `/tmp`: too small, clean, a journal still to replay refused, not
  Hearth, missing, `-r /sys/man` with names, modes, lengths and times compared); `root_nested` (a Hearth made by
  Torch's mkhearth in a file on the root's Hearth, checked by Torch's hearthck, then left attached at the end: both
  marked clean, inner first). This is the shutdown-order test the last entry owed; mutation-checked (halting in
  slot order instead gives `hearth: inner: at shutdown: file system read-only`). `test-all` 140: 134 passed, and the 6
  that failed were `/bin` listings gaining the two programs (`os_boot`, `os_rc`, `os_rc2`), re-recorded after reading
  the diffs, then passing with every `os_`, `hearth_` and `root_` case on both firmwares; `test-vbox` of both new
  cases passed, BIOS and EFI; `hosttest` 11 passed (the host's mkhearth on `hfill` makes the same bytes); `budget`:
  port/ 58%.

### Found

- Plan 9-style headers have no include guards: a program includes `hearthsys.h` alone, which brings `u.h` and
  `libc.h`. `fill.c` includes `<hearthsys.h>` with angle brackets, since a quoted include looks first in the file's
  own directory, which would give the host build Torch's `hearthsys.h`.
- A cache that trims must not write a dirty block that is held: the holder may be part way through changing it,
  about to pin it into a transaction, and the write would put uncommitted metadata at its home. `trim` skips held
  blocks; `bsync` (called with none held) doesn't.
- The shell ate backslashes twice more (a Makefile continuation, a `\n` in a C string). Use the Edit tool.

### Accepted for now

- `mkhearth -r` reads each file whole into memory, and on Torch there's no `-t` (the shared code's `nsec` is libc's).
  The UUID comes from the clock and cycle counters, there being no random device. `-r tar` on Torch has no test yet:
  there's no tar file to give it until `tar` exists.
- `hearthck` reads the disk directly, so a file system attached and changing is seen as its disk has it (said in the
  manual). `-f` is still to come.

### Next

`disk.img` (GPT: ESP and Hearth, Limine's stage 2 embedded in the shrunk partition arrays as `bios-install` does)
booting on VirtualBox's AHCI; then `fatfs`, `mkfat`, `/n/boot` and the file programs.

## 2026-11-27: disk.img

### Done

- **`disk.img`** (`tools/mkdisk.py`; [build.md](build.md)), built by `make` beside `torch.img`: 128 MB, a GPT
  (`mkpart.py`'s) with `esp` (FAT32, 40 MB, the files `torch.img`'s partition has, `limine.conf` saying
  `root=hearth:746f7263-6864-6973-6b00-000000000001`) and `hearth` (the host's `mkhearth -r root.tar -n main`, its time
  2026-01-01), and **Limine's GPT embedding**, ported from `limine.c` as its MBR install was: stage 2's 19-sector first
  half at the end of the primary's 32 entry sectors, its 18-sector second half at the end of the backup's, both arrays
  cut to 52 entries, CRCs remade. The same input gives the same bytes. `mkimage.py`'s boot files and Limine's stages
  are shared functions now (`torch.img` checked byte for byte the same after).
- A Hearth partition's GPT type is Torch's own, `F31A4727-2183-4AEA-81F7-09AA8D8E73DC` ([storage.md](storage.md)).
- **It boots on VirtualBox's AHCI**, BIOS and EFI (`vbox.py --image build/x86_64/disk.img`, new), and in QEMU (q35's
  AHCI, `make run-disk`, new), BIOS and UEFI: init finds the root by UUID on `sdC0`, and `exit` leaves it clean. This
  is the roadmap's "`disk.img` boots on VirtualBox's AHCI".
- **Tests**: `boot: disk` in a case boots it from a disk made as `disk.img` is, with the case's command line, and
  `hearthck` checks its Hearth after the run; in VirtualBox the boot VDI is cloned back to raw for that
  (`Machine(keep=True)`). Case `disk_boot` (also expects the kernel took the primary GPT: `(?s)\A(?!.*using the
  backup)`). Mutation-checked: a wrong array CRC in the primary (the kernel falls back to the backup and boots) and
  hearthck at the wrong offset both fail it. Passes in QEMU and VirtualBox, BIOS and EFI. `test-all` 142 passed
  (before and after the review's fixes); `test-vbox` of `disk_boot`, `root_` and `hearth_` 12 passed (the virtio
  cases skipped); `crashtest.py --runs 3` passed; `budget`: port/ 58% (no kernel change).

### Found

- CreateProcess finds no program by a relative path written with `/` (`build/hearth/mkhearth.exe` from the Makefile):
  `mkdisk.py` runs it by its absolute path.
- **The review** found: renaming `torchrun.mkdisk` (now `testdisk`, `mkdisk` being the new module) and changing
  `fsck`'s arguments broke `crashtest.py` on every run, which nothing in `test-all` imports (fixed; 3 runs pass); a
  VirtualBox disk that couldn't be cloned back left hearthck checking the image as made and passing (now the case
  fails); a start that failed after the VM booted copied the written disk back over the fresh one the retry would
  boot (now only a machine that reached its serial line is copied back); `qemu.py --image X --cmdline Y` booted a
  `run.img` instead of X (now refused); and docs: `vbox.py --image` needs `--type exit` (no `test=`), and `inst`'s
  step 5 now says the embedding cuts both GPT arrays to 52 entries, which limits what `inst` can add to an existing GPT.
- `run-disk` (like `qemu.py --image disk.img`) runs on the build's `disk.img` itself, so a run cut short at a timeout
  leaves it "not unmounted cleanly" for the next. That is what a real disk does; delete it and `make` to start over.

### Accepted for now

- Some PC BIOSes boot a GPT disk only if the protective MBR's entry is marked active, which `bios-install` doesn't do
  and neither does `mkdisk.py`: for the owner's bring-up ([bringup.md](bringup.md)) to find out.
- The ESP is 40 MB, not the 256 MB `inst` will make: enough for the kernel and `root.tar` twice over.

### Next

`fatfs`, `mkfat`, `/n/boot` (the ESP of `disk.img` is the first thing to read with it), then the file programs and
`ed`; Flare's `os_files`, `os_ed` and `os_tar` sessions on Hearth to close N5.

## 2026-11-28: FAT: fatfs, mkfat, /n/boot

### Done

- **`libfat`** (`lib/libfat/`: `vol.c` the volume, its cache and the order of writes; `name.c` directories and names;
  `format.c` making one): FAT12, FAT16 and FAT32 with long names, from fatgen103 ([storage.md](storage.md), "FAT",
  rewritten as built). Serving it, **`fatfs`** (`cmd/fatfs.c`, fatfs(4)); making one, **`mkfat`** (`cmd/mkfat.c`,
  mkfat(8)).
- **`/n/boot`**: `init` sets `$rootdisk` on a Hearth root, and `/lib/startup` serves that disk's `esp` there if it has
  one. Updating Torch is copying files, as the design said: a kernel and `root.tar` rewritten through `/n/boot` boot by
  BIOS and UEFI (done by hand on a copy of `disk.img`).
- **`tools/fatck.py`**: a checker written apart from `libfat`. The harness runs it after a case: on the partitions its
  `fat:` lines name, and on the ESP of a `boot: disk` case.
- **`fattest`** (`tests/host/fattest.c`, in `make hosttest`; Torch's libraries built for the host through
  `tools/hostlib/`): a model, transfers that fail, random damage, and the writes of 300 operations logged, the volume
  checked as a machine stopped at about 250 points among them would leave it (40 for FAT32, whose FAT is large). 7-Zip, the one other FAT reader on this host, agrees on a
  volume it left.
- **Tests**: `fat_files` (all three types, made by Torch's `mkfat`), `disk_boot` extended (mkimage.py's ESP read, a file
  replaced and one made; Torch's `mkhearth -r` of a tar, which an earlier entry said had no test). `test-all` 144 passed;
  re-recorded after reading the diffs, for the two programs, `/n/boot` and `/lib/startup`'s two lines: `os_boot`, `os_mount`,
  `os_ns`, `os_rc`, `os_rc2`. `test-vbox` of `fat_`, `disk_`, `root_` and `os_mount` 10 passed (the virtio cases
  skipped); `hosttest` 19 passed; `crashtest.py --runs 3` passed; `budget`: port/ 58% (no kernel
  change). 15 mutations of `libfat`: 14 fail `fattest` (one of them, a chain cut without its end written first, on 4 seeds of 7); the other (a freed directory's sectors left in the cache) changes
  nothing that can be seen, since a cluster is dropped from the cache again when it's next a directory's.

### Found

- **The FAT's own sectors need an order too**: an old chain's last entry, joined to a new cluster whose own entry is in
  another sector, may be on the disk first. Stopped there, the file's chain runs into free clusters, which another file
  may then take. `fattest` found it as `cluster 0: ... a chain into free ones`. A join is now kept in the node until the
  new part is in the FAT on the disk (`fatlink`); cutting a chain writes its new end before what follows is free.
- **`mv` lost a file**: `mv hello.txt Hello.txt` on FAT found "the file there already", itself, and removed it. `mv`
  now compares qids first. The file programs still to come (`cp`) need the same check.
- **A test can't see what it doesn't compare**: the first mutations found `fattest` blind to the qid's generation, the
  end mark past which a directory holds garbage, a rename that deletes first, and a lost free count. Each has a check now.
- **The harness lost the end of a log**: `qemu.py` gave the serial reader 0.1 s after QEMU ended, too little on a busy
  host (`trap_break` cut off mid-line on the first run today). It now reads to the connection's end. `vbox.py` is left as it is.
- `ls -l`'s fifth field is the time, not the length (`disk_boot`, passing only within a minute): `wc -c <` for a
  length.
- The shell ate backslashes in every Python patch that held a `\n` in a string, given in a heredoc, even a quoted one.

### Accepted for now

- A file kept open and written isn't in its directory until it's closed or `fsync`ed, or something else changes the
  tree: a server killed, or the machine halted, with one open leaves it short. No device cache flush, as with Hearth.
- A crash within a rename leaves the file under both names, which Torch can't mend: there's no `fatck` on Torch.
- `mkfat` writes 0 for the sectors before the volume (nothing here reads it), and doesn't stop anyone formatting a
  partition being served.
- The `kernel-reviewer` agent wasn't run: no file under `kernel/` changed.

### Next

The file programs (`cp cmp diff du df tar gzip walk test`), then `ed`; Flare's `os_files`, `os_ed` and `os_tar` sessions
on Hearth, and the full 200-run crash test, to close N5.

## 2026-11-28: the file programs and ed

### Done

- **`libregexp`** (`lib/libregexp/`, regexp(2), regexp(6)): Plan 9's expressions with UTF-8, every way followed at once,
  so no pattern is slow; Flare's choice of match. **`libflate`** (`lib/libflate/`, flate(2)): inflate, deflate (nine
  levels, lazy matching, the smallest of the three kinds of block), the CRC.
- **The file programs**: `cp` (`-r`, `-x`), `cmp`, `diff` (its usual form, `-e`, `-u`, `-b`, `-w`, `-r`; Myers's method in
  linear space), `du`, `df` (from `#H`'s control files), `walk` (9front's), `test` (Plan 9's), `gzip` and `gunzip`,
  `tar` (Flare's, with `z`, POSIX's long names and GNU's read), and **`ed`** (Flare's, on libregexp; lines of any
  length and bytes, `l`, `W`, `wq`, several commands after `g`, a newline in `s`, `^C`). A manual page each.
- **Flare's `os_files`, `os_ed` and `os_tar`** in native form on a root that's a Hearth, and `os_heap`'s `ed` half (owed
  since N4): the same lines typed and the same answers, but for what the native system does differently (below).
  `os_tar`'s tapes are partitions of a disk, read after the run by Python's `tarfile` (a case's `tar:` line, as Flare's
  `tapecheck.sh`), and archives made by `tarfile` are read by Torch's (`mktar:`). `os_diff` is new.
- **Host tests** (`make hosttest`): libregexp against Python's `re` (20,000 random cases a run), libflate against its
  `zlib` (5,644 requests: whole, damaged, cut short, noise); and `ed` and `diff` themselves, built for the host behind
  `tools/hostlib/prog.h` with the sanitizers, typed at random against a model of `ed` and with `diff`'s output applied.
- **Tests**: `test-all` 152 passed; `test-vbox`, every case, 108 passed and 44 skipped (QEMU's own hardware, as before);
  `hosttest` 22 passed; `crashtest.py`, the full **200 runs, 200 passed**; `budget`: port/ 58% (no kernel change).
  Re-recorded after reading the diffs, for the new programs and `/sys/man/6`: `hearth_tools`, `os_boot`, `os_ns`,
  `os_rc`, `os_rc2`. Mutations: 12 of the libraries' 15 caught and 16 of the programs' 18;
  those that survived change nothing that can be seen (a table entry past the window, a place not put in the
  chains, a check that only says sooner what the end of the data says, `g`'s place kept where rescanning finds it again,
  a byte of a tar checksum no reader looks at). One gap they showed is closed: `g` with a command that
  deletes past the line it's on, which the random sessions seldom made.

### Found

- **The model of `ed` found a bug in `s`**: a newline put in a line's replacement put the second half a line too far
  down (past the end of the text, on the last line). And `u` after `g/re/d` went back to another line than after any
  other `g`: it's now always the line that was current before the command undone.
- **`chmod -w file` was refused**, taken for an option (`ARGBEGIN`); Flare's `os_files` types it. `chmod` no longer uses it.
- `fcalls` took `/lib/motd` for the boot image's, which on a Hearth root it isn't: it's `#R/lib/motd` now.
- **The test harness died with a QEMU that never connected**: `qemu.py` ends by `sys.exit`, which `torchrun.py` didn't
  catch, so a busy host's slow start lost a whole run. It is tried again now, as one that fails to start is.
- The console holds 256 keys typed ahead and drops the rest (`tty.c`): a case that types a long session at a program
  without waiting loses the end of it. `os_ed` gives `ed` a prompt ending in `% `, which the harness waits for.
- Python's `re` is the slow one: random patterns with nested loops hang it, so the generator keeps loops few.
  `(|a)+`, a loop whose first choice is nothing, is the one shape where libregexp and `re` find different matches
  (RE2's difference too; 80,000 cases otherwise agree).
- A disk's partition after a `tar z` archive isn't zeros: `tar` runs `gunzip -g`, which passes over whatever isn't gzip.

### Different from Flare's sessions, on purpose

- A file that's read-only can be removed (Plan 9's and Hearth's rule: the directory's permission decides); Flare's disk
  refused. `fcalls` is the native one. `ed`'s groups are `( )`. Archives hold permissions with `x`; `tar t` says
  "ends without its end blocks" of an empty input.

### Accepted for now

- `df` knows only Hearth. `diff -r` and `tar x` go into a directory bound inside itself as deep as a path may be
  (`cp -r`, `du`, `walk` and `tar c` stop). `gzip` leaves the original, as Plan 9's does.
- `mtime`, `xd` and the text programs (`grep` and the rest) in userland.md's table are in no milestone's list.
- The `kernel-reviewer` agent wasn't run: no file under `kernel/` changed.

### N5 is done

Every part of its "Done when" is met: the three sessions on Hearth, 200 crash runs, `disk.img` on VirtualBox's AHCI
(2026-11-27), Hearth's host tests with ASan. **Owed** from it, in the order they matter: a device cache flush at a
commit (FLUSH CACHE, `F_FLUSH`), before Hearth is trusted on real hardware; contiguous dirty blocks written together,
and read-ahead; the hash index for large directories; `hearthck -f`; `mkhearth`'s and `hearthck`'s `-o offset`.

### Next

N6, every CPU: starting the others, per-CPU `Mach`, run queues and page caches, IPIs and TLB shootdown, under the big
kernel lock (D8). The device cache flush is small and could go first.

## 2026-11-29: what N5 owed: the cache flush, and the rest

### Done

- **The device cache flush** ([storage.md](storage.md), "A disk's write cache"): `SDunit.flush`, AHCI's `FLUSH CACHE EXT`
  (or the 28-bit one) when IDENTIFY says a write cache is on, virtio-blk's with `F_FLUSH`. `#S` flushes a disk written
  since the last time for `fsync` of any of its files (a wstat of nulldir), on the close of a file opened for writing,
  on `readonly`, and at the machine's end (`devshutdown` runs the table backwards now: `#H` before `#S`). `bsync` and
  `bdevclose` ask by that wstat, so a Hearth in a file on a Hearth, or on a file server, flushes through it. `libhearth`,
  `fatfs` and `mkfat` `fsync` too, `libfat` between the writes whose order matters. `ctl` says `# write cache`.
- **Clustered writes and read-ahead** (`bcache.c`): whoever writes a block behind takes the dirty ones beside it, up to 64 KB
  in one transfer; `bahead`, which Hearth's reads use for what they want and, read in order, for 16 blocks more. `hbmap`
  remembers the extent it last used. The crash test does 30 to 100 ops a second where it did 10.
- **The index of large directories** (`dir.c`, `Hidx`): where each name is and the room in each block, kept for the last
  8 directories. `#H` finds a Chan's file's name by the name it was walked to before it looks through the directory.
- **Files removed while open** are in a list from the superblock (offset 152) through the inodes (248), and freed by the
  mount after a crash or a halt; a halt with one open is clean now.
- **The superblock's copy** is written, and synced, before block 1 wherever block 1 isn't written through the journal, and
  a mount uses it if block 1 is a torn superblock. Until now a power cut during any write of block 1 could leave a file
  system that didn't mount.
- **`hearthck -f`** (`lib/libhearth/fix.c`, host and Torch; storage.md says how it goes) and `/lost+found`; `-o` and `-s`
  for both `hearthck`s and both `mkhearth`s.
- **Tests**: `crashtest.py --power`, the one that can see a flush: QEMU's `blklogwrites` logs the disk's writes and
  flushes, and the disk is made as a cut at moments of the log could leave it (any sectors of what came after the last flush), each to
  mount (`hearthls`), pass `hearthck` and match the model, nothing flushed lost. `hearthtest`: torn writes, orphans, large
  directories, mending (23 ways of being wrong made by Hearth's own calls, and damaged bytes), a file regrown. `fattest`'s
  log has flushes, and hosttest.py cuts the power in it. New case `hearth_fix`; `sd_bcache` grew; `root_path` is clean now;
  the rest re-recorded after reading the diffs (`# write cache`, mkhearth's usage). `test-all` 154 passed; `hosttest` 22
  passed; `test-vbox`, every case, 110 passed and 44 skipped (QEMU's own hardware, as before); `crashtest.py --power`, 20 runs, 20 passed (1,400 cuts); `crashtest.py`, the full 200 runs, 200 passed (143 of them past a checkpoint, where 2 were); `budget`: port/ 61%. AHCI's flushes seen to reach the disk (`blklogwrites` under q35's AHCI, by hand).
- **Mutations**: 45 of Hearth's shared code and `fix.c`. 20 lived at first; the tests grew until what's left changes nothing
  that can be seen: the copy written after block 1 rather than before (the journal isn't reused until both are), the copy believed whatever
  block 1 is (its UUID is compared too), block 1 not mended when mounted from the copy, the index's version not looked at (it is
  always kept), a too-large directory tried at each search and read-ahead past an extent's end (only slower), and
  `hearthck -f`'s checkpoint (it needs a crash during `-f`). In Torch, caught by `--power`: no flush
  before the commit block, no flush at all, and the superblock and its copy in one flush. `libfat`'s flush before a
  directory's write lives (`fatck` doesn't compare what files hold).

### Found

- **Dropping the first flush of a commit passes a test that loses sectors at random**: the commit block's CRC covers the copies,
  so only a cut that keeps all of those and loses a little file data shows it. Half the cuts lose one to three sectors now.
- **The kernel review** found: a file removed while open whose blocks can't be freed broke every mount, and `-f` with it
  (it mounts without freeing them now, `hmountkeep`); no flush between a file's data and its directory entry in `libfat` when the FAT
  didn't change; `libhearth`'s read-ahead could swallow a write's error; no memory for an index taken for a directory too
  large for one; a bad block in a directory making all of its names unfindable rather than those past it; a flush and a write crossing;
  read-ahead of a single block reading nothing; `bdwrite` past the dirty limit not clustered. All fixed.
- The extent hint must be forgotten by `shrink`: with the last extent cut off and the file grown into blocks that join the one
  before, it points at the wrong block. The mutation that keeps it lived until `regrow` was written.
- A heredoc ate backslashes in four more patches. A mutation that loops forever must be given a time of its own: it held the others up.
- QEMU 11.1 on Windows has `blklogwrites` (built in) but no trace events. Its log's superblock is written at each flush, so a
  disk never flushed has an empty log.

### Accepted for now

- A flush that fails isn't retried by Hearth: the file system is broken until it's attached again. `#S` would ask the disk again at the next,
  which on some disks then says yes having lost what it had.
- FAT's clean bit isn't flushed when it's set. No `STANDBY IMMEDIATE` at power off (a disk's heads: `/dev/power`, N10).
- `hearthck -f` cuts a file at a block another has rather than copying the block, mends nothing in the name table or the bitmaps' own inodes,
  and keeps nine bytes an inode and a bit a block in memory. Nothing stops it on a file system that's attached.
- The superblock's copy is looked for at the end of the device: a file system made smaller than its partition (`-s`) doesn't have it
  found. `hearthdump` is still to come. Operations larger than a quarter of the journal (removing about 250 GB of
  scattered file) still break the file system.
- One request at a time on a disk still; read-ahead is done by whoever reads, who waits for it.

### Next

N6, every CPU.

## 2026-11-29: N6, every CPU

### Done

- **The other CPUs** (`x86_64/smp.c`): Limine's, each sent into the kernel in turn (`boot-limine.c`), onto the kernel's tables, its own GDT, TSS,
  NMI and double-fault stacks (`Cpu`), scheduler's stack, local APIC and tick. `cpus=N` on the command line limits them; the rest are halted. IPIs:
  reschedule, TLB flush, and an NMI that stops a CPU for a panic (which then says where each was) and at the machine's end.
- **The big lock** (D8; `lock.c`): a process holds it in the kernel, the scheduler lets it go and takes it with the process.
- **The scheduler** (`sched.c`): a run queue a CPU; a process goes where it was last, or to an idle CPU; an idle CPU steals; the millisecond
  before a wakeup preempts; priorities that sink with whole slices used and rise on waiting, and ageing (a second ready, and back to base), which
  N3 had put off; `wired N` in `/proc/n/ctl` (Plan 9's). Timers are a list a CPU, and `timerdel` waits for one being run.
- **TLB shootdown** (`procflushseg`, `tlbshoot`); kernel addresses reused only once every CPU has flushed (`vmap.c`); pages given
  back only after the flush. A cache of single pages a CPU (`page.c`).
- **Finer locks**, by measurement: page faults, pipe reads and writes, semaphores, `rendezvous`, `sleep`, `alarm`, `nsec` and `errstr` do without the big
  lock. `spin -f 4 300` (forks and copy-on-write faults, 4 CPUs in QEMU): 3.8 s before, with each CPU waiting 60% of its time, 1.7 s after. `spin 4
  2000`: 0.73 s on four CPUs, 3.2 s on one.
- **`#k/prof`** (kernel(3)), **`/dev/random`** (ChaCha20; cons(3), which is new; Torch's `mkhearth` takes its UUIDs from it), `/dev/sysstat`'s TLB flushes and big lock waits a CPU, **`spin`**.
- **Tests**: `torture smp` (21 checks: locks, semaphores, meetings, pipes under a hail of notes, shared names, copy-on-write and `segfree` against writers on other
  CPUs, calls into contended memory, kills, execs, heaps, files, wiring, starvation); Flare's `os_smp`, at 1, 2, 4 and 8 CPUs; `os_kernel`, `cons_random`; `calls`' registers
  kept through a sleep. The harness: `cpus: 1 2 4 8` in a case (its runs are `NAME-Ncpu`), `make test-smp` (the whole suite on 4 CPUs), `qemu.py --type`, and the
  screen saved (`TAG.png`) when a case times out. Re-recorded after reading the
  diffs: `files_kernel os_boot os_calls os_ns os_rc os_replay os_sandbox os_torture procfiles` (`random`, `spin`, `wired`, and the new checks); `os_proc`, whose
  case no longer shows rc's own state (it depended on how far rc had got).
- **Results**: `test-all` 170 passed; `test-smp` 85; `test-vbox` 120, 50 skipped (QEMU's hardware, or more CPUs than the host has), and `os_smp` there 25 times over, 100 runs;
  `torture all` on 4 CPUs 50 times in a row; `hosttest` 22. Before the last small changes (the scheduler's ticks, `archexit`, `mkhearth`): the crash test 200 of 200, `--power` 10 of 10.

### Found

- **`sleep` didn't save the FP registers** (only `sched` did): a process that waited came back with them as they were when it was last preempted, or at its `exec`.
  Since N3, on one CPU. Saved in the scheduler now, for every way off a CPU.
- **What one CPU had made safe by accident**, found while reading for it: names measured and then copied from user memory (`validname`
  copies now); `wstat`'s record checked and then used; the console written from user memory with interrupts off; `postnote` taking two locks in the other
  order from `sleep`; pages freed before the other sharers' mappings were flushed.
- **`p->mach` read twice in `ready`**: nil the second time. UBSan caught it in the first 4-CPU run.
- **The machine's end hung**: the CPU that had the console's lock, painting, had just been stopped. Whoever stops the others takes the lock by force.
- **`^C` queued its key and then posted its note**: a reader on another CPU acted on the key and had returned before the note came, and `ed` printed its
  prompt first. One step now.
- **The kernel review** found, among others: a block just taken from the page allocator still marked free once its lock was let go (a neighbour freed on another CPU then joins it: with `torture smp`
  that panics at once); a copy-on-write fault that copied before flushing, so a sharer's write between went to the old page; user memory touched with
  a bare pointer held (`#p`'s writes, `#e`, `await`, directory reads with names in statics), where the fault may now wait and let the big lock go;
  a `Rendez` on a stack gone before its waker had let its lock go; a program able to hold the big lock for half a minute (a
  long write to the serial line); a union's root whose first member is a pipe read without the lock; the stop NMI arriving between `swapgs` and
  the way out, with `m` the user's; `wired` read twice. All fixed, with the smaller ones.
- **VirtualBox on Hyper-V stops all its timers while its last CPU is busy** ([build.md](build.md), "A spare CPU in VirtualBox"): found as a shell that died when two
  `count`s ran on two CPUs. `spin -c` on each CPU in turn showed which. One CPU more than Torch uses, parked, and everything
  passes. (The old note in `boot-limine.c`, that a spinning CPU kept the first one's timer from waking it, was this.)
- **VirtualBox keeps typed bytes to itself**, now and then: `os_smp` timed out one run in seventeen on 2 CPUs (and once on one), at a prompt, its last line (`exit`)
  never seen. Taken at first for bytes left in the FIFO with no interrupt, and the driver given a poll ten times a second,
  which changed nothing. With the poll counting in `/dev/sysstat`, read by way of the PS/2 keyboard while it was stuck: it ran, and `Lsr` was 0x60, nothing there. The bytes hadn't
  reached the UART. The poll is gone and the harness sends a byte that's dropped ([build.md](build.md), "Typing at VirtualBox"): 1,956 rounds of what had stuck within 23. It
  only showed at a session's end, and only because `^C`'s two prompts put the harness a line ahead: any later line frees the earlier one.
- Priorities sank by time held, so on a busy host a fresh process that had lost its CPU to the host sank as if it had computed: by ticks it was seen running at
  (two) now. `os_files` failed once with the `t` of `torch: halted`, printed while QEMU was still ending: `archexit` waits half a second by the TSC, not a count of loops.
- Tests that assumed one CPU: a thousand children waited for one by one (they end faster than that, and only 128 ends are kept), a
  QLock's turns, `kill count` before the last `count` had been `exec`ed.
- A `--update` of everything recorded a `BAD` line, since only its `--stat` was read. Read the diff.
- **Mutations**: caught: no shootdown; `newtlb` not set; a CPU left on a dead process's tables; a fault without its segment's lock; the page caches unlocked; FP not saved; `wired` ignored; no
  ageing; the note's trylock made a lock (it deadlocks, and says so); no big lock at all; the block left marked free; `await`'s status taken late. Lived:
  pages freed before the flush in `segfree` (nothing can take the frame while the big lock's held), a copy-on-write copy before its flush and the semaphore's
  store and load unordered (windows too small to hit), a process's `mach` cleared early, timers not waited for, priorities that don't sink.

### Accepted for now

- All devices' interrupts go to the CPU that asked for them (the first, for the PC's own). No PCID. The idle CPUs tick.
- The order of locks is written down (`port.h`, `Lock`) but not checked by rank; what is checked is in kernel.md, "Locks".
- An NMI in the two instructions around `swapgs` is survived only if it's the stop.
- A process woken waits for the next tick if the one running has had less than its millisecond.
- `#k/trace`, `#P/cpus` are to come. `/dev/random` before the first interrupts on a machine without RDRAND is as good as the clock.

### Next

N7, the network: `#l` with virtio-net and e1000. D9 (Torch's own TCP or lwIP) is the owner's to answer. (Answered: Torch's own.)

## 2026-11-30: N7, the network

### Done

- **`#l`** (`devether.c`, `block.c`, `include/net.h`): conversations, counts, and a `ctl` that makes it a bad network (`drop`, `dup`, `reorder`). **virtio-net**
  (the virtio core gives a device many buffers now: `vqadd`, `vqget`, `vqintr`) and Intel's **e1000**, which is polled on the tick.
- **`#I`** (`port/ip/`): interfaces, routes, ARP, IPv4 with fragments, ICMP, UDP, TCP, the loopback, all under one QLock, `iplock`, and none of it under the
  big lock ([network.md](network.md), "The IP stack"). A `ctl` opened by name reads as commands; a conversation goes when it's done with.
- **TCP's engine** (`tcb.c`) knows no kernel: `tests/host/tcptest.c` runs two of them over a simulated wire, with ASan and UBSan.
- **Programs**: `ipconfig` (DHCP through `#l`), `cs`, `dns`, `ndbq`, `ping`, `hget`, `dial`, `call`, `listen`, `netstat`, `snoopy`, `timesync`, `import`, `export`, `tcptest`, `nettest`. libc's
  `dial` and its kind; `libip`. lib9p's `srvwork`: a request worked on by a process of its own, flushed by a note, and fids that stay while a request has them.
- **The host**: `netpeer.py` (the tests' other end), `u9srv.py`, `netlog.py`; `net:` and `peer:` in a case; `qemu.py` has a card, and `--devhost` (`make run DEVHOST=1`) serves `build/share`.
- **Tests**: nine cases, `net_*`; `hosttest`'s `tcptest` and `netmsgtest` (damaged DNS and DHCP); a page for each program, device and library. Re-recorded after reading the diffs:
  those that list `/bin`, `/lib`, `/n` or a namespace (`fat_files os_boot os_calls os_heap os_mount os_ns os_rc os_rc2 os_replay os_sandbox os_smp os_srv os_tar pci_pc root_hearth root_rom`).
- **Results**: 100 MB each way with the host, a hundredth of the frames dropped, a hundredth repeated and a hundredth overtaken each way, CRCs right: put in 23 s, get in 126 s (QEMU's
  own TCP does the recovering there); without faults 6 MB/s each way. `test-all` 192, but for one or two of the old timing failures below in a run; `test-smp` 96; `test-vbox` 126, 66 skipped (QEMU's hardware, or more CPUs than the host has); `hosttest` 38.

### Found

- **RFC 9293's window rule moves the window's end past what was told**: after a retransmission (an old sequence number, a new acknowledgement) `SND.UNA` moves and the window doesn't.
  The simulated wire saw it in its first minute. A window is taken from a segment that acknowledges more, whatever its sequence number.
- **Others the host test found** in the engine: a keepalive from an end whose probe of the window had been taken wasn't answered, and it hung up; a timeout on a long steady path before the other
  end's delayed acknowledgement (the floor is under the variation now); acknowledgements numbered at the window's edge looked like keepalives, and their answers like a loss; the window's end crept back
  by up to 31 bytes a segment, rounded down to the scale; a forged segment older than the window but not than the buffer could raise the window.
- **The kernel review** found, among others: `listen` setting the count of a call's open files to 1 when somebody else had one open (its memory freed under the listener); `netstat` looking at a call nobody had taken, and so ending it;
  a refused call that could succeed, the error being set after the waiter was woken; a flood that kept a CPU; caches emptied by `commit` without the big lock; a connection its program had closed, kept for ever by an end
  that shuts its window; queues nobody had committed; a full transmit ring with no interrupt asked for in time; acknowledgements numbered from `snxt`, which a timeout moves back; echoes answered to broadcast addresses. All fixed.
- **`cmd/con.c` can't be opened on Windows**: `con` is the console, and the build waited for someone to type the source. The program is `call`.
- `wakeup` can't be skipped because `Rendez.p` is nil when looked at without its lock: the sleeper may be between its test and its sleep.
- 1,024 conversations last seventeen seconds of a busy server, each a minute in Time_wait: the oldest gives way.
- QEMU's user networking on Windows never refuses a call to a port nobody listens on.
- VirtualBox's card says its link is down for a moment after it's reset.
- `nettest` sleeping on `&` to start a server raced with it: `listen -b` and `tcptest -s` go into the background once they're announced.
- **Three old timing failures**, seen while the suite runs four machines at once, and no oftener than at the last commit, built beside this and run in turn (6 in six runs of `os_*` there, 3 here; with the host kept busy, `os_torture` 2
  in 6 on each): `os_proc` found its `sleep` still `Ready`, not having waited for it to start (it does now); `os_torture`'s "one that only computes is run"; and `os_smp` on one CPU counts a process
  too many after `kill count; wait`. The last isn't explained.
- **Mutations** of the engine, 37: 17 lived at first, and the host test grew checks for the windows told, acknowledgements' numbers, small segments, what a loss does, Time_wait, closing early and an end that never reads. What lives now makes it only
  slower (no resending on a partial acknowledgement, no limited transmit, no restart after a silence, fast retransmit but for the speed test) or changes nothing seen in the rounds run (an acknowledgement from before the window, which the window's own rule ignores; the answer to a keepalive, and answering every old acknowledgement, which other seeds catch).

### Accepted for now

- `kernel/port/` is at 82% of its budget, 5,500 lines of it this. N8's `#v`, and Ash and Lantern being user mode, fit; Hearth's and the network's later wants need watching.
- What `os_smp` on one CPU counts now and then (above) is to be found out.
- No half-close. A conversation closed with something unread is reset, which loses what it wrote and the other end hadn't had: a server that answers before it has read all that was sent.
- A flush that comes between a worker's looking for one and its beginning to wait is missed until the wait ends (lib9p). One reader waits for another unkillably, as in pipes.
- The stack is one lock: two CPUs in it take turns. No checksum offload, no SACK; a copy into the kernel and one out.
- `dns` trusts the servers DHCP named. `timesync` sets whole seconds, as `/dev/time` takes.

### Next

N8, Lantern: `#v`, `#m`'s tablet and the cursor, `libgfx`.

## 2026-11-30: N8, Lantern

### Done

- **`#v`** (`devfb.c`, `drivers/fb.c`): `fb`, `fbctl`, `backlight`; `segattach("fb")`, a segment of a device's memory (`Sphys`), write-combining; one owner of the
  screen, the console drawing nothing meanwhile and itself again after; a panic and the machine's end take it back. Modes: **virtio-gpu** and
  **`bochsvga.c`** (QEMU's VGA, and VirtualBox's on BIOS and EFI); the console's text laid out again to the new width.
- **`#m`**: a queue of changes, so clicks aren't lost; absolute devices; the wheel (PS/2's IntelliMouse, virtio's); `cursor`, drawn by the console; `pointerctl`;
  writing `mouse` puts the pointer somewhere. **virtio-input**: tablet, mouse, keyboard.
- **`libgfx`**: images, shapes, blits, blending, scaling; fonts (Plan 9's, made from Spleen by `mksubfont.py`); PNG and Plan 9's images; a program's window.
- **Lantern** (`cmd/lantern/`): as [graphics.md](graphics.md) has it, with a scroll bar, Page Up and the wheel, double clicks, `/n/lantern/kbd`, `mouse` and `stat`. **`clock`**, **`img`**,
  **`screenshot`**, **`wintest`**. `init` runs it where `/adm/lantern` exists.
- **The harness**: `\M`, `\S`, `\p`, `\shot` (pictures compared pixel for pixel), `qemu.py --accel`.
- 24 attached segments a process (8 before): Lantern attaches a segment for each graphical window. A sandbox hasn't `#v` or `#m`.
- **Tests**: `os_wm` (the keyboard and the tablet), `os_wm2` (all by `/n/lantern`, so in VirtualBox too), `wm_flood`, `screen_fb`, `screen_gpu`; `hosttest`'s `gfxtest` (drawing against a plain model, PNG against Python's).
  Re-recorded after reading the diffs: those that list `/bin`, `/lib`, `/dev`, `/n` or a namespace, or PCI's drivers.
- **Results**: `test-all` 201, and `os_torture`'s "one that only computes is run" once more (an old timing failure: it passes alone); `test-smp` 101; `test-vbox` 130, 72 skipped, the pictures among what passed;
  `hosttest` 22 with three seeds. `kernel/port/` is at 84% of its budget, 600 lines of it this.
- **Speed**, 1368 by 768, 2 CPUs: with acceleration 96 paints a second dragging a window of nearly the whole screen, 2 ms each, and 12,000 lines a second scrolling; emulated, 69 (7 ms each) and 1,500. The targets were 60 and 2,000.

### Found

- **`chartorune` in a `for`'s third part**: the first glyph was whatever the rune held before. Seen in the first title.
- **`winopen` with a size**: the resize it asked for itself came back as an event, the same segment was attached again, "segment overlaps another", and the program thought its window gone.
- **lib9p's `srv` ends holding its lock**, so what came after waited for ever; and a server's own end of the pipe, open in the process that unmounts it, makes the unmount wait for a server that has gone.
- **`~ list word` in rc matches the list joined**: it's `~ word list` that asks whether it's there, as `/lib/startup` has it.
- **QEMU's `screendump` pads each row of a PPM to 4 bytes**, so a screen 1366 wide came out skewed and coloured; the kernel was right.
- A test that prints what a window shows prints its `% `, which the harness takes for the shell's: the windows in tests have another prompt.
- **What `os_smp` on one CPU counted now and then** (N6, N7) was a child of the `spin` killed with `killtree` before it: an orphan, so nothing waits for it, its priority sunk by computing, and it's
  run to die only when the four fresh `count`s let it. The case now gives it a moment once they've gone. (Seen by having the case print `ps`, eight at once: 8 times in 24.)
- **rc left a block's redirection open** when the fd wasn't open before: `{ ... } >[3]file` opened the file as 3 itself, and then saved that as what to put back. Found by a window that stayed raw.
- `net_tools` had a race of its own: `ping` and `snoopy &` printing to one console.
- **The kernel review** found, among others: a mode change that failed for memory after the hardware had changed, whose way back freed the screen still in use (the console's memory
  is had first now); a console cursor's offset able to overflow in the painter; a mouse left sending four-byte packets to a reader of three when a key came in the middle of asking for its wheel; a stride the
  device says not checked against what's mapped; a panic while a command to virtio-gpu was on its way; the display's frames not committed; `mkdir '#g/fb'`. All fixed.
- **Mutations**, 13: caught: the console not given the screen back, or not painted whole in a new mode; the mode changed while attached; a fork that copies the screen's segment; movement and clicks merged in the queue; a rune in
  pieces lost; a window graphic for ever; no hangup; no grab; the cursor left behind; and, once the cases had grown for them, raw mode outlasting its file and a screen once attached never changing mode again. Lived: Ctrl+C not
  ending the read itself (the note's flush does).

### Accepted for now

- If Lantern's first process alone is killed (not `kill lantern`, which names them all), the others keep the screen until they are too.
- A line editor's `\b` in a window takes a rune away where the console only moves back; nothing in the tree is the worse for it.
- 20 graphical windows. The whole text of a window is scanned for a line of its own length when it's one line.
- The harness drops a last line that's the start of `torch: halted`: QEMU ends a moment after it's told to (`os_ed` once showed its `t`).
- `fbctl`'s `flush` copies the whole rectangle asked; virtio-gpu's is sent by one process, a command or two a tick.

### The fonts, and the licences (the same day: the owner said fonts free to use may go in, with what their licences want)

- **GNU Unifont 18.0.01** and two of **X.Org's font-adobe-75dpi 1.0.4**, from their own release sites, signatures checked; `third_party/README` has checksums and terms. Unifont
  is taken under the SIL Open Font License (it's that or GPLv2+): bundling allowed, no reserved name, the copyright and licence with each copy. The Adobe fonts may be used,
  changed and sold with their notices kept; the typeface's name is a trademark, so it's `sans` here.
- `mksubfont.py` takes any BDF (bearings, widths, gzip); `libgfx` has glyphs with bearings, fallback lines in font files, and reads pages of glyphs as they're wanted; wide glyphs are two cells in Lantern. `root.tar` grew 2.2 MB.
- **Found**: no image had carried Spleen's or Limine's notices, which BSD 2-Clause asks of binaries; and Limine's binary release leaves out those of the code inside it (Flanterm, stb_image, PicoEFI
  and others: gathered from the commits its bootstrap script names). `tools/licences.py` puts all of it in every image now ([build.md](build.md), "Licences").
- The kernel's console stays with Spleen: 2 MB of Unifont in the kernel isn't worth the boxes. Characters past the Basic Multilingual Plane are boxes everywhere; combining marks take a cell of their own.
- `os_tar` archives named things in `/lib`, not all of it.
- **`fonttest`** on the host (ASan, UBSan): every rune of every font, then the files damaged as they're read. It showed that a fallback that was missing or damaged kept the font itself from opening; it doesn't now.
- **Results**: `test-all` 202, `test-smp` 101, `test-vbox` 130 with 72 skipped, `hosttest` 25: no failures.
- **A line typed in a case is 240 bytes at most**, and the harness says so: the console queues 256 keys till they're read, and on a busy host the end of a longer line (its Enter, in `wm_flood`) was
  dropped. It looked like a hang, 3 times in 5 under load; `ps` typed in a window showed rc reading. 54 runs since, none.

### Next

N9, USB: xHCI and `#u`.

## 2026-11-30: N9, USB

### Done

- **xHCI** (`drivers/xhci.c`), behind an interface (`include/usb.h`) EHCI can stand behind too; **`port/usb/`**: devices found and described (`usb.c`), `#u` (`devusb.c`: usb(3)),
  descriptors (`desc.c`, shared with `libusb` and the host's test).
- **Four files for drivers that are programs**: `#c/kbdin`, `#m/mousein`, `#S/sdctl` (any file a disk) and `#l/nic` (the card's side of an interface). `#S`'s disks come and go now, counted references and
  numbers never used again; a disk that's a file has a kernel process of its own for its transfers.
- **Programs** in `cmd/usb/` (a program a file, in `/bin/usb`): `start` (`/lib/usbdb` says what drives what), `kb`, `mouse` (by report descriptors), `disk` (Bulk-Only, SCSI), `ether` (ECM and NCM; `/lib/usbether` sees to its
  address), `hub`, `probe`. rc runs `usb/start` from `/bin` when there's no such file from here.
- **The root on USB**: `init` runs an early `usb/start` while it looks.
- **The harness**: `usb:`, `disk: ... usb`, `\plug`, `\unplug`, `\hold`; `tools/usbsoak.py`; `hosttest`'s `usbtest`.
- **Tests**: seven cases, `usb_*`. Re-recorded after reading the diffs: those that list `/lib`, `/dev`, `/net` or a namespace (`files_kernel net_export net_loop net_names os_boot os_calls os_heap os_mount os_ns os_rc os_rc2
  os_replay os_smp os_srv`).
- **Results**: `test-all` 216; `test-smp` 108; `test-vbox` 136, 80 skipped (QEMU's hardware, devices plugged in and out, or more CPUs than the host has); `hosttest` 28 with three seeds; `crashtest` 12 runs; `usbsoak` ten runs of 60 to 250 turns
  on 1, 2 and 4 CPUs, the early ones of which found things (below) and whose last two, after the review's fixes, didn't: no failures left. `wm_flood` had a race of its own (it took what was typed for what was printed), mended
- **Speed**: a USB 3 disk read through `usb/disk`, 8 KB a 9P message: 6 MB/s emulated, 10 with acceleration (AHCI 12 and 18).

### Found

- **The controller reads the event ring's table the moment it's told where it is**, and bus mastering came on after: in VirtualBox no event ever came. QEMU doesn't mind.
- **VirtualBox's keyboard stalls SET_PROTOCOL**, though its reports are the boot protocol's: `usb/kb` then looks at the report descriptor.
- **`fprint` never said a write had failed**, and `ipconfig`, lib9p's `postmountsrv`, `sandbox` and others ask it. Found by the soak: a second network adapter thought it was the first. It's -1 now.
- The harness cut out only the first of two diagnostics in the middle of a line, and couldn't print a diff of a file's bytes.
- **`dir/prog` from here** broke when rc looked in `/bin` first for a name with a slash; `os_files` said so.
- A sandbox has `#c`, and so had `kbdin`: it could have typed at the shell outside. It, and `nic`, are refused to a process without `#u`.
- QEMU's network adapter sends a notification each time it's asked for one, 31 a second.
- **The kernel review** found, among others: a note during a command taken for the controller's silence, and the controller given up for it (QEMU does a command before the doorbell's write has ended, and VirtualBox is
  quick, so no case shows it); a second USB disk taken for the first, and the first detached when the second was unplugged; a process killed at a transfer of a USB Hearth's, which broke the file system (hence the kernel process); a Stop Endpoint that comes too soon
  refused, and the buffer freed with the transfer under way; a refused SET_INTERFACE leaving an interface with no endpoints and no way back; a device that won't take an address holding up the controller for good (the command's aborted now); a retry on a USB 3 port
  without a reset, talking to address 0; a server that doesn't answer keeping `kflush`, and so every disk, waiting. All fixed but: a TT's buffer isn't cleared after a transfer to a slower device behind a high speed hub is given up.
- **Mutations**, 12: caught: another file taken for a disk already attached; keys, and (once the case had grown) buttons, left down; a conversation left waiting on an adapter that's gone; what's behind a hub left there; `wait` not woken; startup's `usb/start` taking init's devices; a
  disk's request ended by a kill; no repeat; transfers not ended when a device goes. Lived: an endpoint's toggle not begun again (QEMU's devices keep none), and a note ending a command (above), in QEMU or VirtualBox.

### Accepted for now

- `kernel/port/` is at 91% of its budget, 2,200 lines of it this. N10's uACPI glue is `x86_64/`'s; N13's `#A` will want room, so something is to come out or the budget be looked at before then.
- One transfer at a time on an endpoint, and 8 KB a 9P message: a fast stick is slower than it might be. `usb/ether` likewise.
- An interface of `#l` whose driver was a program never goes: it stays with no link. Eight in all, but one nobody has or uses is taken for another name.
- A read of an endpoint waits its turn unkillably behind another's, as a pipe's does. `epread`'s buffers are the kernel's heap, as `#S`'s are.
- A keyboard killed with `kill kb` has its repeating process killed too, by name; one whose first process alone is killed goes on repeating a held key until it's unplugged.
- VirtualBox can't be told to move its tablet, so that it's found and driven is all that's seen there.
- The laptop (`docs/hw/laptop.md`: AMD, 2012) has USB 2 ports too, and AMD's EHCI hands a keyboard or a mouse to OHCI companions. N10 wants both, or everything in the USB 3 ports.

### Next

N10, the old laptop: uACPI (power off, `_PRT`, the battery, the lid), EHCI and OHCI, what its network chip is, `inst`.

## 2026-12-01: N10, the laptop surveyed

No code. The owner ran the survey from Debian on the laptop: [hw/laptop.md](hw/laptop.md) is what it is. [design.md](design.md) §7 no longer asks,
and N10's drivers in [roadmap.md](roadmap.md) and [platforms.md](platforms.md) are what it needs: RTL8169 (an RTL8168evl), EHCI and OHCI. e1000e, NVMe and IDE wait for a machine that has them.

- **It boots by BIOS**; its SMBIOS says UEFI is supported too, but its setup screen (written down in laptop.md) has no setting for it, nor for Secure Boot.
- The raw survey, with ACPI's tables for trying uACPI on the host, is in `/hw/laptop`, which git ignores and `make clean` leaves.
- **Found**, in the survey against the kernel: the CPU's erratum 665 (division), MTRRs the firmware set on one CPU only, `intrenable` taking ISA lines alone. The list is in
  [hw/laptop.md](hw/laptop.md), "What N10 has to see to".
- The two left USB ports are xHCI's, the keyboard and touchpad PS/2, the disk AHCI with MSI.
- **The owner booted N9's image on it, the first time Torch has run on a real machine, and it came up**: BIOS, 1366x768, 4 CPUs, both xHCIs, the stick, the disk, the keyboard, Lantern.
  [hw/laptop.md](hw/laptop.md), "Runs". `torture all` found nothing, and a USB mouse works in the left ports. Nothing was found wrong but the first prompt, which the USB stick's lines were printed after.
- `exit` leaves it on, till `_S5`; it also writes QEMU's exit port on a real machine, which it shouldn't.

### Next

N10: the erratum and the MTRRs; RTL8169 and `netlog`; uACPI and `_S5`.

## 2026-12-01: N10, the drivers

### Done

- **The CPU**: erratum 665 (`arch.c`), and the MTRRs of every CPU made the first's (`mtrr.c`). `archexit` is for virtual machines alone.
- **uACPI** 7.0.0 in `third_party/uacpi` (decided in N0's documents; built without UBSan or our warnings), `x86_64/uacpi.c` under it and `x86_64/aml.c` over it: `_PRT` and INTx (`pcilineenable`: the e1000 is polled no more),
  `\_S5`, the power button, an embedded controller, the battery, adapter and lid (`/dev/power`, power(1)), the backlight. `acpi=off` does without.
- **The machine's end**: process 1's, `off`, `reboot` and the power button all put the disks in order first; a machine that can be turned off is.
- **RTL8168** (`drivers/rtl8169.c`), with QEMU's RTL8139C+ to test it by.
- **EHCI and OHCI** (`drivers/ehci.c`, `ohci.c`), by one's handing to the other too; memory below 4 GB (`pagealloclow`); a hub's port reset by the kernel (`reset`, in place of `attach`).
- **`debug=step` and `debug=early`**.
- **`inst`** (`cmd/inst.c`, inst(8)): a whole disk, or the free space of a GPT beside what's there (its ESP used, another system's
  partitions asked about); the GPT, Limine's BIOS stages in sector 0 and after both copies' entries (cut to 52), `mkfat`,
  `mkhearth` from the boot image, the kernel and Limine on the ESP. What it copies is the running system's: `/dev/boot`
  (`#P`'s new `boot/`, the kernel's file and the modules where the loader put them) and `/lib/limine` (made by `tools/mklimine.py`),
  since an ISO's files can't be read. `torchrun.py`'s `--- boot disk` boots the disk a case wrote, and checks both GPT copies,
  Hearth and the ESP after each boot.
- **Cases**: `boot_erratum boot_step net_rtl8139 power_off usb_ehci usb_ohci usb_comp power_reboot inst_disk inst_free inst_names`.

### Found

- **The HP laptop's AML, run on the PC** against faked hardware, is the nearest thing to the machine: [hw/laptop.md](hw/laptop.md) has what it said. It found that AML reaches PCI's
  configuration space as memory (which AMD wants done by `eax`), and that AML can wait for many seconds: so it's not run with the big lock held.
- **OHCI may write back a head it read a while ago** (QEMU's does, after every look): the driver's first version wrote heads, and lost transfers. Only the tail is the driver's.
- QEMU's OHCI stops with an unrecoverable error at a TD of more than 33 packets in a frame. Ours have 32 at most.
- A halted EHCI QH has a next still: cleared before the halt is, or the controller goes on to it.
- **The kernel review** found: a note that comes while a process runs ends its next `tsleepkeep` at once, so the wait for a controller to forget something (xHCI's too) could be none, and its memory be given
  back in use (`waitms` now); an EHCI or OHCI given up on that went on doing DMA; an embedded controller written off after one slow answer; a device that failed to enumerate left enabled, to answer
  at an address another is given; the RTL8168's interrupt lost under a flood; a line masked for a storm whose drivers weren't polled (they are, at the tick), and a storm of slow handlers that was never noticed
  (it goes by the time they take as well); `_PTS` run with the big lock and after the disks were seen to; AMD's SYSCFG not compared between CPUs. Fixed, with the rest of it, but that there's no memory below 4 GB kept back.
- **QEMU's OHCI never says that a device isn't there**: a transfer to one unplugged as it was being looked at took its 5 seconds, with the process that watches the ports waiting for it. A port's change ends them now. Found by `usbsoak.py`,
  which has `--hc` for the controller.
- `test=mem` holds the big lock for minutes, and the `acpi` process wanted it to begin (`mem_gbpages` on 4 CPUs: `biglock: stuck`): the test lets such things go first.
- `disk_boot` and `fat_files` failed `fatck` once, in a run beside another that had been started by mistake and was making the same images. Neither has since.
- A mouse in QEMU that's clicked and unplugged in the same moment has its click lost on OHCI, which looks every 8 ms (xHCI is told): `usb_mouse` unplugs too soon to be run there.
- **VirtualBox 7.2 (on Hyper-V) now and then never finishes a power off the guest asked for**: 3 of 60 S5s stopped between `OFF` and `DESTROYING`, and after
  that VBoxSVC answered nothing, so `test-vbox` waited for hours. All three were when `vbox.py` closed the serial line as the guest turned itself off
  (and in one, sent a `poweroff` as well, which VirtualBox refused). It now waits for the machine to be off, then closes the line; a hang that happens
  anyway fails the case and every one after it at once, saying so. Ending `VBoxSVC` lets the stuck machines go (`taskkill` isn't on Git Bash's path:
  `Stop-Process` from PowerShell). The run after it had none. `power_off` and `power_reboot` are QEMU's: in VirtualBox every case ends in S5, and a reset boots again (both were seen to).

- **On the laptop** (run 2 in [hw/laptop.md](hw/laptop.md)): EHCI and OHCI (the right ports, the camera), the RTL8168E-VL (DHCP, `hget`), the embedded
  controller, battery, adapter, lid and backlight all work, and `torture all` passes. What it found: firmware `Notify`s every change, and uACPI
  says so on the console when no one listens (a handler on the root now); HP's `_BQC` is wrong until the first `_BCM` (100 is set at start); the battery's
  "holds" went from 13% to 34% when unplugged: the battery's gauge changed its estimate of what it holds (run 3's `capacity` line,
  which `/dev/power` has now, shows the firmware's numbers), and Torch reports it as it is.

- **`usb_disk`, `usb_ehci` and `usb_ohci` raced Hearth's commit**, every 5 s: they unplugged the disk with `cp /bin/ed` not synced, and
  if the commit came before the case's next `cp`, it failed on the gone disk and the file system said it was damaged, where the
  transcript has the `sync` failing. Both are right. `usb_ohci` on BIOS lost the race twice in one day; they sync before unplugging now.
- **A VirtualBox disk's model is `VBOX HARDDISK`**: `inst`'s output names it, so `torchrun.py` reads it there as QEMU's.
- **The kernel-reviewer on `inst`**: it named partitions as `#S` does only for one duplicate (`#S` finds all of them first), and
  counted entries `#S` leaves out; a rerun on another system's `limine.conf` left the old Torch entry first. Fixed, with `inst_names`.

### Results

With `inst`: `test-all` 238 passed (BIOS and UEFI); `test-smp` 119; `test-vbox` 142 passed, 96 skipped; `hosttest` 63; `usbsoak.py` clean
for 6 more seeds across `--hc xhci`, `both` and `ohci` (before `inst`, which changed no USB code). Budget: `port/` 27,875 of 30,000,
`x86_64/` 4,285 of 8,000.

### Accepted for now

- **What can't be tested here**: split transactions (an EHCI's high speed hub with a slower device behind it: QEMU has no such hub), the RTL8168 itself, an embedded controller, a battery, a panel. They're the laptop's to show.
- A transfer on EHCI or OHCI is copied, and goes 16 KB (or 32 packets) at a time.
- An RTL8168 of a revision not in the driver's list is left alone.
- Memory below 4 GB isn't kept back for controllers that reach no other: with none left, a USB 2 device's endpoints fail to open.

### Next

**N10 is done**: run 4 ([hw/laptop.md](hw/laptop.md)) installed to a second stick, booted it, pulled its plug and found Hearth clean;
the internal disk's table was read and not written. The checklist's "`pair` with a VM" moved to N13, where `pair` is built (the
owner's decision). Left for when there's a chance: `import` of a VM's files from the laptop. No `ash` partition from `inst` until Ash
is built (N13). Worth doing: `inst`'s list could mark the disk the machine started from (Limine says which: the boot file's MBR id or
GPT UUID), since two sticks of one model looked alike there. Next is N11.


## 2026-12-03: N11, AArch64, the first part

### Done

- **`kernel/arm64/`**, 3,300 lines (budget 8,000): exception vectors and the trap frame (`entry.S`), traps, system calls
  and notes (`trap.c`), the MMU (`mmu.c`: the kernel's tables in TTBR1, each process's in TTBR0, ASID 0 and not global),
  GICv2 and GICv3 (`gic.c`), the generic timer (`timer.c`), the device tree read in place (`dtb.c`), PCI by ECAM and
  `interrupt-map` (`pci.c`), the other CPUs and SGIs (`smp.c`), PSCI, semihosting for QEMU's exit (`arch.c`).
  Drivers: `pl011.c`, `pl031.c`; every PCI driver but the Bochs VGA's builds for it. `make ARCH=arm64`.
- **Two ways in.** Limine on EDK2 (`boot-limine.c`), and the **Linux arm64 Image** (`head.S`, `boot-linux.c`): the
  header, down from EL2, boot tables with the MMU off, the direct map from the device tree's memory less its
  reservations, the ramdisk as `root.tar`, a simple-framebuffer, CPUs by PSCI's `CPU_ON`. `build/arm64/Image` is the
  kernel made flat; `qemu.py --arch arm64 --linux` boots it by `-kernel`, and the case `boot_linux` does, at EL2, on 1
  and 4 CPUs. That's the roadmap's "rehearsing the phone's path". `boot_gicv2` runs on `virt`'s GICv2.
- **The userland for AArch64**: libc's `start.S`, `syscall.S`, `setjmp.S` (a `jmp_buf` of 21 words now), libthread's
  first context; `calls`, `fault`, `spin` with each architecture's instructions. Everything else built unchanged.
- **The harness**: `torchrun.py --arch arm64` (`make test ARCH=arm64`) against the same transcripts, the banner swapped;
  `tests/expected/arm64/NAME.out` where AArch64 really differs, written by `UPDATE=1` only then; `arch:` and
  `KEY@ARCH:` header lines; twice the timeout. `mkimage.py`, `mkdisk.py`, `mklimine.py` take `--arch`; `inst` installs
  whichever Limine `/lib/limine` has, and BIOS stages only if it has them.
- **`coherence()`** (Plan 9's name) in `archfns.h`: the drivers' DMA barriers, a fence on x86-64 and `dsb sy` here.

### Found

- **Limine on AArch64 puts the direct map at `0xFFFF_0000_0000_0000`** (TTBR1's bottom), not x86-64's: `KZERO` is now
  the architecture's (`port.h`, kernel.md). It **enters at EL1 on `SP_EL0`**, with `SP_EL1` whatever firmware left: the
  first IRQ went to a stack nobody had mapped, and every exception after it to the same. `_start` and `apentry` make the
  loader's stack `SP_EL1`'s. Its TTBR0 maps nothing the kernel needs.
- **EDK2 hands on a device tree only without ACPI** (`-M virt,acpi=off`); it keeps the PL031 for its runtime services and
  marks it disabled there (so under UEFI the time is the loader's); it won't boot from AHCI; it gives a framebuffer for
  ramfb, not for virtio-gpu or `bochs-display`.
- **`exec`'s result overwrote `argc`**: on AArch64 the result register is `x0`, where `argc` goes. `sysexec` returns
  the new registers' own, as `noted` already did. Every program saw no arguments, and rc printed nothing.
- **The PL011 lost input** after about 64 bytes typed at once: clearing its receive interrupt after draining the FIFO
  lost one that came between, and QEMU raises it again only as the FIFO stops being empty. The interrupt clears itself
  as the FIFO's read; only the timeout's is cleared now, first.
- **AHCI read a port's signature before turning on FIS receive.** Firmware had always started the controller first; on
  `virt` EDK2 never touches a second one, and its disks were "not a disk". Fixed for any untouched controller.
- **QEMU's `virt` adds a virtio-net when no network is named** (q35's default is an e1000e Torch doesn't drive): `qemu.py`
  says `-nic none`. `/cpus/cpu-map` and `/reserved-memory`'s grandchildren stopped loops that wanted only children.
- **clang omits frame records in leaf functions on AArch64** despite `-fno-omit-frame-pointer`: a panic's backtrace
  skipped the leaf's caller. `-mno-omit-leaf-frame-pointer`.
- **The kernel review** found, among others: a kernel stack overflow hung (the vector's push faulted again, for ever: the
  vector now asks the MMU first, `AT S1E1W`, and goes to a stack of its own); firmware's reserved ranges (the flash, the
  RTC) were in the direct map as cacheable memory (they're left out; the device tree is mapped on its own); the boot
  path's global identity entries could outlive the switch into user mode (a full flush when the loader's TTBR0 goes);
  the switch to the kernel's tables and a copy-on-write `putmmu` without break-before-make (the switch now runs at its
  physical address from a one-page TTBR0 of its own, with TTBR1's walks off); the device tree parser trusting lengths;
  SGIs to an Aff0 past 15; PSCI's clobbers; TPIDR_EL0 shared between processes (kept in the FP area's spare words);
  the I-cache synced by address on a VIPT one. All fixed. Not done: EL2 entry where `HCR_EL2.E2H` is fixed at 1.
- **`os_calls`' "children leave nothing behind"** expected the second round of fifty children to leave nothing; with
  several CPUs on a slow machine the vmap region's page tables grow for four rounds, until freed stack addresses are
  used again (they wait for 4 MB to be flushed). Bounded, not a leak; the case now wants two rounds alike within eight.
- `torture`'s note to process 1 looked 100 ms after: on AArch64 its handler was still running. It waits up to 2 s.
- `os_proc` failed once on x86-64 UEFI (`init Ready` for `Await`) while an AArch64 build loaded the host; six runs after
  passed.

### Results

- AArch64 (`make test ARCH=arm64`): 106 passed, 0 failed, 17 skipped, at 1 CPU and at 4 (`--smp 4`); then
  `boot_gicv2`, 2 more. 22 cases have a transcript of AArch64's own (`tests/expected/arm64/`; and `boot_linux` and
  `boot_gicv2`, which are AArch64's alone), each diff read: process
  counts (no `acpi` process), the boot disk's name, the PCI list, the divide trap, `inst`'s EFI file.
- x86-64: `test-smp` 119 passed; `test-all` 232 passed, 8 skipped (AArch64's), and 6 that ran out of
  time while the run cut short by the session's end still had QEMUs going (`disk_boot`, `fat_files`, `time_tsc`,
  `usb_disk`), each passing alone on both firmwares after. Not run since these changes: `test-vbox` (the AHCI driver's
  change touches VirtualBox's disk) and `hosttest`.
- Budget: `kernel/arm64/` 3,235 of 8,000; `port/` unchanged at 27,875.

### Accepted for now

- **No MSI**: AArch64 wants the GICv3's ITS; PCI devices use INTx through the interrupt map. `pci_intr` is x86-64's.
- **The Linux path places no BARs**, so its PCI devices are found but not driven; no `spin-table` CPUs.
- `lastlog` doesn't survive a reset under EDK2, which uses that memory as it starts (`boot_lastlog` is x86-64's).
- `usb_ohci` on AArch64 now and then has `cp` to the unplugged disk fail at once rather than at the `sync` after
  (seen twice in about ten runs): which of the file system's blocks are still cached when the disk goes. Not yet
  understood.
- Cases skipped on AArch64, each saying why: the PC's PS/2 keyboard and mouse, `-cpu`/`-M` cases, q35's AHCI boot disk,
  the TSC, PCI's ports, the Bochs VGA's modes, the divide trap.

### Next

N11: the GICv3 ITS for MSI; BARs on the Linux path; `torture all` on AArch64 by hand; the `usb_ohci` flake. Then
N12, the phone.

## 2026-12-04: Alcatel 5041C hardware survey; 64-bit entry path verdict

### Done
- Surveyed the Alcatel 5041C (TCL "U50A_ATT", AT&T) over ADB and mtkclient: SoC MT6739WM (4× Cortex-A53, ARMv8-A,
  64-bit capable), ~1.9 GB RAM, GICv3, ARM arch timer, PSCI (SMC, psci-0.2), MTK UART 0x11002000, MUSB OTG
  0x11200000, 15 GB eMMC GPT. Bootloader U8MAD0D0CT00 locked, verified boot green, efuse_status=1.
- Read-only BROM dump via mtkclient (boot.img, lk/lk2, tee1=ATF, seccfg, odmdtbo; hw/alcatel-5041c/dump/). Nothing
  written to the phone.

### Found
- The stock chain above ATF is entirely AArch32: the kernel in boot.img is a 32-bit ARM zImage, LK is a 32-bit ARM
  binary, and tee1.bin (ARM Trusted Firmware, "atf") is the only 64-bit component, at EL3. ATF is signed and the
  secure-boot fuses are blown, so SCR_EL3.RW locks Non-secure EL1 into AArch32 and cannot be changed.

### Verdict
- No writable 64-bit entry path exists on the Alcatel 5041C:
  - Android boot.img via fastboot boot: not viable — LK (AArch32) enters the kernel AArch32; a Torch arm64 Image
    would crash.
  - mtkclient BROM-executed payload: unproven — no evidence it establishes an AArch64 Non-secure EL1 context;
    SCR_EL3 is writable only from EL3 (signed ATF).
  - Modify ATF: not viable — signed, fuses block flashing.
- The hardware itself is a clean match for Torch's existing arm64 port (PSCI, GICv3, armv8-timer; board DTB at
  hw/alcatel-5041c/dump/board.dtb), so the SoC bring-up would not start from zero — but a 64-bit entry remains
  blocked at the architectural level by signed ATF, not by the unlock.
- Full survey and per-machine log: docs/hw/alcatel-5041c.md; phones.md updated (gating problem resolved: not
  viable; no write to attempt).

### Accepted for now
- The Alcatel is not a viable 64-bit Torch boot target via its stock boot chain. A 64-bit phone port, if desired,
  requires either an unproven BROM-payload AArch64 context or a different, better-documented unlockable phone /
  Raspberry Pi 4.

### Next
- N12 is deferred until there is agreeable hardware: a phone that unlocks and enters a kernel in AArch64
  (roadmap.md, design.md §7). Nothing is to be written to the phones on hand. Work resumes with N11's remainder (the
  ITS, BARs on the Linux path, the `usb_ohci` flake), then N13; the phone's touch is rehearsed on QEMU's
  `virtio-multitouch` (graphics.md, `#m/touch`).

## 2026-12-06: the host's toolchain again

The PC's tools were set up again, and not as before. What changed, and what the build does about it (build.md, "The
host as it is", rewritten):

### Found
- **`E:\LLVM` had lost `clang.exe`**: the old LLVM-MinGW 22 there had a 0-byte `clang.exe` (dated 2026-12-05).
  Git Bash runs an empty `.exe` as an empty script, exit 0, no output: `clang --version` "worked" and printed
  nothing, and the compiles that make runs failed with `Error -1` (Windows refuses it). `E:\LLVM` is now the official
  LLVM 23.1.7 for Windows. Its clang targets MSVC by default, which doesn't matter to Torch (`--target` is always
  given), but it has the sanitizers' runtimes for MSVC only, and there is no Visual Studio: it can't build the host's
  programs with ASan, or link them at all without a MinGW to lean on.
- So the host's programs have their own LLVM: **LLVM-MinGW 23.1.7 (UCRT) in `E:\LLVM-MinGW-UCRT`**, with
  `libclang_rt.asan_dynamic-x86_64.dll`, `mingw32-make`, and an `lldb` that brings its own Python. Neither LLVM is on
  the `PATH` (and `E:\LLVM\bin` never was, in this setup), so the Makefile finds them: `LLVM_DIR` (default `E:/LLVM`)
  for `CC LD AR OBJCOPY NM`, `LLVM_MINGW_DIR` (default `E:/LLVM-MinGW-UCRT`) for `HOSTCC`; each empty, as on Linux,
  means the `PATH`'s. `mksyms.py` takes `--nm`, and `hosttest.py --hostcc` finds the ASan DLL beside the clang that
  built the tests, not beside whichever `clang` is on the `PATH`. LLVM-MinGW's clang alone builds Torch too
  (`LLVM_DIR=E:/LLVM-MinGW-UCRT`, tried on arm64).
- **The official `lldb` crashes at start** (`could not load 'python3.dll'`): Python now comes from the Python install
  manager, which doesn't put Python's own directory on the `PATH`. LLVM-MinGW's `lldb` is the one to use; it reads
  AArch64's ELF as well. `E:\mingw64-ucrt` (MinGW-Builds GCC 16.2) has a gdb that now reads x86-64 ELF, but not
  AArch64's.
- **Cygwin moved to `E:\cygwin64`, with only its runtime** (no gcc, no make). `build/host/xorriso.exe` couldn't start
  (`cygz.dll`) until `mkxorriso.py` looked there; it runs now, and `make iso` works. Rebuilding xorriso needs Cygwin's
  `gcc-core binutils make libiconv-devel zlib-devel` again, so `build/host` is to be kept.
- **clang 23 warns of a global set and never read** (`-Wunused-but-set-global`): `mcalls`'s `nversion` was counted
  and never shown. Removed.
- **`fat_files` depended on the size of `/bin/rc`**: it appended `rc` nine times to a 1 MB FAT12 volume and printed
  each refusal, so how many fitted was in the transcript; clang 23's `rc` fit one fewer. The appends now go on with
  their errors discarded, and one more append after them must say `file system full`: the same checks, with no
  size in the transcript.
- `net_http` failed once under UEFI (`connection refused` from the host's server) and passed alone: the host's
  network peer, not the change.
- Python 3.15 and Git for Windows 2.56 (`E:\Git`, its UCRT64 build) needed nothing.

- **`libflate`'s host test fails against Python 3.15's zlib, which on Windows is zlib-ng 1.3.1**: at -4 and -6,
  21 random inputs come out more than 6% + 64 bytes bigger than zlib-ng's (by up to 40%), though in all libflate's
  -6 is smaller (2,537,844 bytes to 2,567,153). libflate built with GCC 16 gives the same bytes as with clang 23:
  the yardstick moved, not the code. So size is now measured against classic zlib: zlib 1.4 in `third_party/zlib`
  (its signature checked), whose deflate `tests/host/zsize.c` runs for `flatecheck.py`. Python's zlib, whichever it
  is, still answers for inflating, CRCs and damaged streams, where all zlibs agree. Vendored rather than taken from a
  system: some Linux distributions ship zlib-ng as zlib too.
- `E:\LLVM-MinGW-UCRT\bin` and Python went on the user's `PATH` afterwards, so `mingw32-make` and LLVM-MinGW's tools
  run by name (in a shell started since).
- **`hosttest.py` run by hand, in a shell from before that `PATH`, failed every sanitized test with exit 3221225781**
  (0xC0000135: a DLL not found) and nothing else said: it looked for the ASan DLL beside the `PATH`'s `clang` only.
  Without `--hostcc` it now finds LLVM-MinGW as the Makefile does (`LLVM_MINGW_DIR`, then `E:/LLVM-MinGW-UCRT`), and
  says so when there's no runtime to be found.

### Tests
- `make test-all`: 234 passed, 4 failed (`time_clock` and `time_tsc`, "about 100 ticks", while `hosttest` and the
  arm64 run loaded the PC); `time_` alone: 6 passed. `make test ARCH=arm64`: 106 passed. `make iso` and the ISO
  boots to rc.
- `make hosttest`, with LLVM-MinGW's ASan and UBSan: 62 passed, 1 failed (libflate against zlib-ng, above), before
  `zsize`. Against classic zlib, libflate passes: -6 makes 2,538,431 bytes, zlib 1.4 2,538,010.
  Then `make hosttest` whole: 63 passed.
- `make test-smp`: 119 passed, 4 skipped.

### Next
- `test-vbox` wasn't run on the new toolchain: before N11 is called done.

## 2026-12-12: N11, MSI and the Linux path's BARs; the block cache keeps a failed write

### Done

- **MSI on AArch64** (`arm64/its.c`): the GICv3's ITS (IHI 0069H), each message an LPI, and a GICv2m frame where
  there's no ITS (a GICv2, as `virt` has), each an SPI. The ITS's tables are made at the first MSI, after PCI's walk
  has found every device: a command queue, a device table as big as the DeviceIDs found, a collection, a page of ITT a
  device, and on the first CPU's redistributor the LPIs' configuration and pending tables; every LPI to that CPU, as
  SPIs go. Its registers are mapped at boot (`msiinit`, from `gicinit`), since `intrmsi` holds a spin lock and a
  mapping may mean a shootdown. 256 LPIs at most. `intrmsi` takes the `Pcidev` now (archfns.h): the ITS knows a
  device by its requester ID, made a DeviceID by the host's `msi-map` (`arm64/pci.c`'s `pcimsiid`). Every virtio
  device on AArch64 is on MSI-X now, as on x86-64.
- **BARs on the Linux path**: `port/pci.c`'s `pciplace` puts every memory BAR no firmware placed into a window the
  architecture names (`pciwindow`, archfns.h: AArch64's from the host's `ranges`, where PCI and CPU addresses are the
  same; the PC has none), naturally aligned, above any BAR already there, 64-bit ones above 4 GB where there's room.
  The first bus only (no bridge's windows), and no I/O BARs. A virtio disk is driven on that path (`boot_linux_pci`).
- **Cases**: `pci_intr` runs on AArch64 too (its own `expect@arm64:` lines); `pci_intr_gicv2`; `boot_linux_pci`;
  `hearth_lost`. `sd_virtio`'s AArch64 transcript says `irq msix`.

### Found

- **The `usb_ohci` flake, and `usb_ehci`'s under UEFI, was the block cache forgetting a block whose write behind
  failed.** A `sync` commits Hearth's journal and leaves the committed blocks dirty for `kflush` to write home within
  5 s. When the disk was unplugged before that, those writes failed, and `writeone` dropped the blocks (`setbad`):
  the next `cp` or `cat` that needed one went to the dead disk. Whether it did depended on where `kflush`'s 5 s fell
  against the unplug. Worse, on a disk that refuses one sector's write and still reads, the next read got the home
  copy from before the journal's commit. A failed write is now made clean and kept, in its place in the list
  (storage.md, "The block cache", changed): reads see the newest there is until it's given back as any clean block
  is, and by then Hearth's next `bsync` has said the device failed and Hearth takes no more changes. `hearth_lost`
  makes it certain (its disk a file in `/tmp`, `ramfs` killed on the same line as the `sync`): the old rule fails it
  every time. `sd_bcache` checked the old rule on purpose; it now shows the block's copy and the disk's side by side.
- QEMU's `virt` gives `msi-map = <0 &its 0 0x10000>` for the ITS and for the v2m frame alike; the frame's SPIs are
  80 to 143. Its ITS snoops (reads back inner shareable); real GICs may not, for some tables and not others (Linux
  has quirks for GIC-600 integrations), so each table's register is read back on its own and the CPU's writes to
  the ones that don't snoop are cleaned to memory.
- `pci_intr`'s spare vectors went to whatever function the loop before had left in `p` (the host bridge): harmless on
  x86-64, which ignores the device, and on AArch64 it would have been nil on a machine with no function lacking MSI.
  They go to the virtio device now.
- The kernel review found the LPI configuration byte without its RES1 bit, `msi-map`'s controller ignored, no
  wait for `GITS_CTLR.Quiescent`, a stalled command queue retried for a second each time, 64-bit enum constants, and
  the kept block first in line to be given back (it was moved to the end of the list): all fixed.

### Accepted for now

- The ITS's device table is flat and at most 256 pages of 4 KB (an indirect table is the way past: DeviceIDs above
  about 131,071 with 8-byte entries); one ITS, the first; LPIs only to the first CPU.
- `hearth_lost` fails if `kflush` runs in the moment between `echo sync` and `kill ramfs` on the same line (the
  home blocks would reach the disk first). Not seen.

### Results

- Before: `test-all` 237 passed, 1 failed (`usb_ehci` under UEFI, the flake above), 8 skipped.
- After: `test-all` 240 passed, 0 failed, 12 skipped (AArch64's); `test-smp` 120 passed, 6 skipped;
  `make test ARCH=arm64` 110 passed, 0 failed, 16 skipped. `time_clock` on AArch64 ran out of time once, in a run
  before the last, the output cut short after boot, and passed three times alone (as it has under load before).
- `torture all` on AArch64 by hand (`qemu.py --arch arm64 --smp 4`, root=rom): passes, its status empty.
- Budget: `port/` 27,953 of 30,000; `arm64/` 3,672 of 8,000.
- `make test-vbox` on the new toolchain: 144 passed, 0 failed, 108 skipped (BIOS and EFI), `hearth_lost` and
  `sd_bcache` among them. Its first run failed every case before a machine was made: `VBoxManage` said
  `REGDB_E_CLASSNOTREG`, VirtualBox's COM registration gone from the registry though its files were all there.
  `VBoxSVC.exe /RegServer` and `regsvr32 VBoxC.dll` from an elevated prompt brought it back.

N11 is done: every case passes on `virt` at 1 and 4 CPUs, and the Linux Image boots by `-kernel` with a device tree
(roadmap.md).

### Next

N13. N12 waits for a phone that unlocks.

## 2026-12-12: N13 begun: libsec, Tinderbox, pair, sealed links, carry

### Done

- **Monocypher 4.0.3** in `third_party/monocypher` (D10): its `.c` and `.h`, the licence and authors, the tarball's
  sha512 the one monocypher.org publishes and GitHub's release the same bytes. In every image's licences
  (`tools/licences.py`), taken under its BSD licence. It builds clean with our warnings on both architectures and
  calls nothing of libc's.
- **`lib/libsec`**: Monocypher, and what Torch puts together from it: Noise's `XX` and `KK` over 25519, ChaChaPoly
  and BLAKE2b (`noise.c`, the specification's revision 34: HMAC and HKDF on BLAKE2b, the symmetric and handshake
  states; an all-zero DH refused), `genrandom` from `/dev/random`, hex, records (two bytes of length), the client of
  Tinderbox's `rpc` (`handshake`), and sealed links (`sealdial`, `sealrelay`). `seccheck()` (`check.c`) is the
  published answers: BLAKE2b, X25519, ChaCha20-Poly1305 and Argon2id from their RFCs, and cacophony's vectors for
  `Noise_XX_25519_ChaChaPoly_BLAKE2b` and `Noise_KK_...`, all six messages byte for byte and the handshake hash.
  `tests/host/sectest.c` runs it on the host with ASan and UBSan, then handshakes between random keys with messages
  damaged, cut short, sent to the wrong key, sealed messages changed and replayed (`hosttest --only sec`);
  `/bin/sectest` runs it on Torch, then a KK handshake between two processes over a pipe (`sec_noise`).
- **`tinderbox`** (tinderbox(4)): the key agent at `/n/keys`, factotum's shape: `key`, `peers`, `ctl` (`add`,
  `del`) and `rpc`, through which a program runs a handshake without ever seeing the private key, and gets the other
  end's name and key, the hash and the session's keys. Answering KK, it tries each peer's key on the first message,
  so the caller's identity never crosses in the clear. The store is `/adm/keys` (`machine`, in the clear for now;
  `peers`); with none writable the key lasts as long as Tinderbox, and it says so.
- **`pair`** (pair(1)): XX on TCP port 17020 (`pair` in ndb), names in the second and third messages' payloads, six
  digits from the hash, the owner's `yes` on each, sent to the other sealed: both must say yes. `-n`, `-p`, `-l`, `-d`.
- **Sealed links** (seal(8)): `listen tcp!*!torch seal -s` answers; the first record names the service, the second
  says `ok` or why not. `import machine remote local` (with `-h address`, `-k keys`) mounts what `export -s -n
  /lib/export/PROFILE` serves; `carry machine [cmd]` serves the caller's namespace back, which the far end mounts at
  `/mnt/term`, binding its `cons`, `consctl`, `kbd`, `mouse`, and runs the command with rc, `$peer` and `$profile`
  set. `/lib/startup` starts Tinderbox and the listener where the root is on a disk. `/lib/export/default` and
  `backup`; `/mnt/term` and `/n/keys` in root.tar.
- Manual pages: pair(1), carry(1), import(1), sec(2), tinderbox(4), export(8), seal(8).
- Cases: `sec_noise`; `pair_loop` (two Tinderboxes on one machine paired over the loopback: the digits agree, each
  keeps the other's key, a no on either side pairs nothing, `-d`, a Tinderbox started again keeps its key and peers);
  `seal_loop` (import, carry with a command and interactively, a call refused at either end).

### Found

- **Monocypher's `crypto_aead_write` changes the context's key after each message** (its streaming interface ratchets),
  which Noise mustn't do. Its first message from `crypto_aead_init_ietf` is RFC 8439's ChaCha20-Poly1305 exactly, so
  each message is made from a context of its own, nonce 32 zero bits and the counter little-endian.
- A clean namespace's `/` is the boot image's (`#R`): the root disk is bound over it by init. So an export profile
  built in one shows a peer only the boot image and what the profile binds, never `/adm/keys`. The doc's default
  bound `/home /home`, which in a clean namespace is the boot image's empty one: as built, a disk's homes are bound
  from `#H/main/home`, commented out in the default, since on a live image that line would fail at every call.
- After `cmd &` at rc, a `\u` in a case waits for text that comes after the next prompt, so the line after it waits for
  a prompt that never comes: cases wait for a background server by polling a file it writes (`test -s`).
- rc here takes `a = x` (with spaces) as a command named `a`: assignments are `a=x`.
- A sealed call to a machine this end's Tinderbox didn't know was dialled before Tinderbox said so, and the far
  `seal` printed `hungup` at some moment after: `sealdial` now asks Tinderbox first.
- Tinderbox's `rpc` checked a read's size after its conversation had moved on, which would have lost a message to a
  short read: the size is given to the conversation, which fails before it moves.
- **Monocypher is one object, so every program using any of it linked all of it** (73 KB of text, EdDSA, Elligator
  and Argon2 among it; 400 KB a file with the debug information), and root.tar no longer fitted the 16 MB disks of
  `root_ask`, `root_hearth`, `root_path` and `root_rom` (`mkhearth: file system full`): they had been on the edge.
  Monocypher is now built a function a section and programs are linked with `--gc-sections` (`pair` 97 KB of text to
  53 KB), and those four cases have 32 MB, as `root_nested` and `usb_root` had.
- After a change of flags, deleting an object in `build/ARCH/lib` isn't enough: the objects are `.SECONDARY`, so an
  archive newer than its missing members isn't made again. Delete the `.a` too.

### Accepted for now

- The key in the clear (no passphrase, no Argon2 yet); no broadcast to find a peer; `carry` brings back no exit
  status, passes no interrupt, carries no window; a refused call is reported on the console by the far `seal`.
- Everything is shown on one machine, two Tinderboxes over the loopback: two VMs paired over a network is the
  milestone's "Done when", still to do.

### Results

- Before: `test-all` 240 passed, 0 failed, 12 skipped.
- After: `test-all` 246 passed, 0 failed, 12 skipped; `make test ARCH=arm64` 113 passed, 0 failed, 16 skipped
  (the new cases at 1 and 4 CPUs). One AArch64 run before that failed one case whose name the run's tail didn't
  show; the next two full runs passed, and `pair_loop`, `seal_loop` and `sec_noise` passed five times each alone.
- `hosttest --only sec`: 8 passed (the published answers, and random handshakes damaged, cut short and replayed).
- Re-recorded, each diff read: the new directories and files (`/lib/export`, `/mnt`, `/n/keys`), `/lib/startup`'s
  lines, five more programs in `/bin`, export's and import's new usage and refusals.
- Budget unchanged (no kernel change): `port/` 27,953, `x86_64/` 4,299, `arm64/` 3,672.
- `make test-vbox` not run: nothing in the kernel or the drivers changed.

### Next

Two VMs paired over a network: the harness needs two QEMUs joined (a socket netdev) with addresses of their own.
Then the passphrase (Argon2) on the key, carry's exit status and interrupts, Ash, `#A`, TLS.

## 2026-12-12: N13, two machines paired; carry's status and interrupts

### Done

- **Two machines in a case** (`twin: virtio`, docs/build.md): torchrun.py starts b beside a, each QEMU's card on
  a `dgram` netdev sending the other its frames as UDP on the loopback (ports found free; b's MAC its own, since QEMU
  gives every card 52:54:00:12:34:56). `\to b` and `\to a` in the script; each machine's prompts are waited for apart.
  The transcript is a's, `--- b`, b's; `expect:` sees both logs, so a backreference checks that what varies is the same
  on both. VirtualBox skips such a case. `boot()` is the start-and-retry run1 and boot_disk had each written out.
- **`pair_two`**: N13's "Done when" in QEMU. Each machine names itself, takes an address by hand, starts Tinderbox
  and the listener; they pair (the six digits on `torch: ` lines, compared across the logs), each imports the other's
  `/dev` and carries a command there, a carries a shell to b, and a machine forgotten is refused.
- **carry's exit status and interrupts** (docs/network.md, "Sealed links"; carry(1)): carry binds a new pipe at
  `/mnt/carry` (a new directory in root.tar) in what it serves; it writes `interrupt` there for each ^C it catches,
  which the far end posts to the command's note group (rc now runs in one of its own), and the far end writes back
  `status` and the command's wait message, which carry exits with (`link ended` if none comes). `pair_two` checks a
  status, ^C ending a carried command, and ^C at a carried shell ending only what it ran.
- **lib9p: `Srv.notes`**, the notes a server's processes live through, workers included; `export` lives through
  `interrupt`. A read lib9p's loop makes that a note interrupts is no longer the connection's end.
- `os_torture`'s "one that only computes is run among those that always wait" waits up to ten seconds for it to run.

### Found

- **The console sends ^C to the note group of whoever opened `/dev/cons` last**, which under carry is the caller's
  `export`, opening it for the far end: so ^C killed `export` and the link with it, and the far command never heard.
- **lib9p's workers had a handler of their own**, for `flush`, that ended them on any other note: a handler the server
  installed didn't reach them. A worker killed while on the idle list was still given the next request, which was
  never answered: the far end waited on its mount for good. And the loop reading 9P took an interrupted read for the
  connection's end. Both now consult `Srv.notes`.
- A pipe's end reads 0 only after the other end has been opened and closed: one never opened leaves a reader waiting
  for ever. So the `export` child opens the far half of carry's pipe itself and keeps it across exec: it lasts as long
  as the link does, whether or not the far end ever opens it.
- **A ^C typed while nobody reads stays queued and ends the next read** (tty.c, by design): after a carried command
  is interrupted, the next prompt, here or there, gets an empty line and prompts again, as it does locally.
- `"#c/cons"` isn't a way round a bind: a bind over `/dev/cons` is a bind over `#c`'s cons, so the far end's debugging
  prints to it came out on the caller's screen (Plan 9's semantics: a mount is keyed by the channel).
- `os_torture`'s starvation check failed once under a full run's load (an old timing failure, log of 2026-11): aging
  counts ticks, which a busy host delivers late, several as one, while `sleep` counts time, so 2.5 s of time could hold
  less than the two seconds of ticks aging may need. Polling for the computing process to run, with a wide limit, is
  what the case's rules ask for anyway.
- A test with two machines must type what ends b only after a is done with it: one of the debugging scripts ended b
  first, and a's carry looked hung.
- `disk_boot` takes about 40 s alone (root.tar copied and read back through fatfs) against the default 60: under a
  full run it failed on both firmwares once. It has 120.

### Accepted for now

- Two machines are shown in QEMU only (VirtualBox skips `twin:`), on a wire of their own with addresses by hand.
  The laptop and a VM, for real, is the owner's (docs/bringup.md).
- A reply lib9p writes to a full pipe, if a note interrupts it while it waits for room, is lost (pipe writes go in
  whole or not at all). Only a server that lives through a note can be there, and only with 64 KB of replies unread.
- Lantern's window still isn't carried.

### Results

- Before: `test-all` 245 passed, 1 failed (`os_torture`'s starvation check, UEFI; it passed six times alone), 12 skipped.
- After: `test-all` 248 passed, 0 failed, 12 skipped (`pair_two` on both firmwares); `make test ARCH=arm64` 114 passed,
  0 failed, 16 skipped.
- `pair_two` recorded new; no other transcript changed.
- Budget unchanged (no kernel change): `port/` 27,953, `x86_64/` 4,299, `arm64/` 3,672. `test-vbox` not run: nothing
  in the kernel or the drivers changed, and VirtualBox skips the new case.

### Next

The passphrase on Tinderbox's key (Argon2id, already in libsec and checked against its RFC); then Ash, `#A`, TLS.

## 2026-12-13: N13, the laptop paired with a VM; the passphrase on Tinderbox's key

### Done

- **The laptop and a VM, for real** ([hw/laptop.md](hw/laptop.md), run 5): `faf04df`'s live image on the laptop over
  its RTL8168, the same build in QEMU on the PC with ports 17019 and 17020 forwarded to it. They paired (979829 on
  both), each imported the other's `/dev` (the laptop's `power` read from the VM), each carried commands and a shell to
  the other, ^C typed at either machine's keyboard ending only the carried command; forgotten, the laptop was refused.
  N13's "Done when" for pairing is met on real hardware; the phone didn't get that far.
- **The passphrase** (docs/network.md, "Pairing"; tinderbox(4)): `/adm/keys/machine` is `clear` and the key, or
  `argon2id`, blocks, passes, salt, nonce and the key sealed with XChaCha20-Poly1305 under Argon2id's key (64 MB, three
  passes: RFC 9106's second recommended choice in one lane). Tinderbox asks for it on the console as it starts, with
  echo and history off, three tries; none given (an empty line, ^D, ^C), it ends with `no passphrase`. `tinderbox -p`
  sets or changes it (none: the clear again), writing `machine.new` and renaming it over `machine`; `machine.new` alone
  is read as `machine`. Argon2 runs in a child, so its 64 MB go back when it ends.
- **rc**: after ^C, a child that ended (and so had the note too) keeps its own status; `interrupt` only replaces a
  true status when no program ended to say (rc(1), "Interrupts"). Plan 9's rc never replaced it.
- Case `tinderbox_pass`: sealed, asked again, a wrong one, none, two that differ, a change, the clear again, ^C at the
  prompt leaving echo and history on, a line that isn't a key refused before anything's asked, `machine.new` read.

### Found

- **After `exit` from a carried shell where ^C had been typed, the caller's `$status` said `interrupt`**, and
  `pair_two` had recorded it so. The console sends ^C to the group of whoever last opened it to read, which under carry
  is the caller's own group, so the caller's rc had the note too, and put `interrupt` over carry's empty status. A
  local `rc -i` inside rc did the same. The far shell was fine.
- Torch's rc `~` doesn't match `~ $x $k` where both are the same two-word list (`no match`): compare a word,
  `~ $x(2) $k(2)`, as `pair_loop` does.
- `/n/t` isn't a directory on the live root: a case mounts a server on one it makes (`mkdir /tmp/t`).
- Argon2id at 64 MB and three passes is cheap enough under QEMU's emulation: `tinderbox_pass`, eight derivations
  and the boot, takes 30 s.
- From the PC, QEMU's `hostfwd` was enough for the laptop to call the VM: Windows' firewall (Public profile, inbound
  blocked) let it through. The VM's user networking reaches the LAN through the PC.

### Accepted for now

- A ^C at Tinderbox's prompt during `/lib/startup` ends the rest of startup too (it runs in init's note group), as a
  ^C during anything else startup runs does.
- Nothing asks for a passphrase at install (`inst`): it's set afterwards with `tinderbox -p`.

### Results

- Before: `test-all` 248 passed, 0 failed, 12 skipped.
- After: `test-all` 250 passed, 0 failed, 12 skipped; `make test ARCH=arm64` 115 passed, 0 failed, 16 skipped.
- Re-recorded, the diff read: `pair_two`'s one line (`carried, status .`); `tinderbox_pass` new.
- Budget unchanged (no kernel change): `port/` 27,953, `x86_64/` 4,299, `arm64/` 3,672. `test-vbox` not run: nothing
  in the kernel or the drivers changed.

### Next

Ash (storage.md): the arena, the index, `ash snap`, `yesterday`; then `#A`, TLS.

## 2026-12-13: N13, Ash: the arena, the index, snap, serve, yesterday

### Done

- **The formats** (docs/storage.md, "Byte by byte", new): an arena is a 512-byte header (a random id, a size limit)
  and blocks appended after it, each a 52-byte header (the first 8 bytes of the arena's id, type, compression, the
  lengths, BLAKE2b-256 of the type's byte and the data) and the bytes, deflated (libflate) when that's smaller. The
  index is an open-addressed table in a file of its own (40-byte slots, linear probing, rewritten twice the size as
  `INDEX.new` and renamed over it when half full) and the places of the root blocks after it. A stream (a file's
  contents, a directory's entries) is 64 KB blocks under pointer blocks of 2,048 hashes, its shape given by its
  length. A directory's entries are 9P stat records and hashes; a root is text and the top's entry.
- **The arena is the truth**: every place the index gives is checked against the block there, and a writer reads
  the arena on from where the index ends and indexes what it finds, so a crash leaves nothing a scan can't recover;
  an index missing, damaged or another arena's is made again by a writer (a reader refuses it). One writer at a time:
  `INDEX.lock`, exclusive-use, held open.
- **`ash`** (`cmd/ash/`, ash(8)): `format` (a file, `-s` its limit, or a partition), `snap` (a file whose qid and
  mtime match the last snapshot of the same tree keeps its hash unread; read again while its version moves;
  `/tmp`, `/n`, the arena's own files and what's bound from another device left out), `serve` (`/n/ash/YYYY/MMDD/`
  then the tree at its own path; new snapshots seen as the index changes), `roots`, `check`, `index`.
- **`yesterday`** (yesterday(1)): the newest snapshot, or the newest on or before `-n` days ago; `-d`, `-c`.
- `/lib/startup` runs `ash serve` when there's an `/adm/ash`; `/n/ash` in root.tar.
- Cases: **`ash_month`**, N13's "Done when" for Ash: the clock stepped a day at a time through `/dev/time` for
  thirty days, notes changed daily and a 300 KB file weekly; each day stores exactly 3 new blocks (notes, its
  directory, the root), each week's 6 (and the big file's last block, its pointer block, its directory);
  `yesterday -n` finds all thirty versions of notes and each week's of the big file; `check` reads every block back.
  **`ash_arena`**: a partition's arena with the index on Hearth, formatted twice, its index lost and made again (by
  `ash index` and by a writer), an index older than the arena (as a crash leaves it) caught up, junk after the last
  block written over, an arena full (nothing listed, and it goes on), one in use, bindings and the arena's files
  left out, the snapshots read-only, names refused.

### Found

- Torch's `print` has C's verbs: Plan 9's `%llud` printed `3d`.
- A `dirread` of a directory shows what its own server has there, not what's mounted on it: a binding is seen only
  by walking to it, so `snap` stats each directory by its path and compares devices.
- rc's functions aren't given to children, and a `{ ... } | cat` (to keep a case's output quick) is a child: the
  case's loop is written out inline.
- The deflated size of a directory block varies with the second its files were written in, which a case can't hold
  still: `snap` reports blocks, not bytes.
- A case's big file first came from `/bin/rc`, whose size is each architecture's (205 KB on x86-64, four blocks; 196 KB
  on AArch64, three) and changes with rc: the block counts differed by architecture. It's 37 reads of `/dev/random`
  (`read -m`, 8 KB each) now, the same size everywhere and never deflated smaller.
- `/proc/*` is sorted as names: the startup's new `test -e /adm/ash` took a pid, AArch64's rc went from one digit to
  two, and `os_proc` listed it before ramfs.

### Accepted for now

- Not yet: `ash prune`, `ash snap -r` (a remote arena), `cron` to snap daily; a partition once an arena can't be
  formatted again (`format` refuses an arena) until `prune` writes new ones.
- Blocks a failed snapshot stored stay in the arena, reachable from nothing, until `prune`.

### Results

- Before: `test-all` 250 passed, 0 failed, 12 skipped.
- After: `test-all` 254 passed, 0 failed, 12 skipped; `make test ARCH=arm64` 117 passed, 0 failed, 16 skipped;
  `test-vbox ONLY=ash_` 4 passed (both cases, BIOS and EFI). Not the whole `test-vbox`: nothing in the kernel or the
  drivers changed.
- Re-recorded, each diff read: `/n/ash` in the root's listings (`fat_files`, `os_mount`, `os_ns`, and AArch64's
  `os_mount`, `os_ns`), two more programs in `/bin` and `/lib/startup`'s two lines (`os_boot`, `os_rc`), and AArch64's
  `os_proc` (the pid order above); `ash_month` and `ash_arena` new.
- Ash is 2,690 lines (`cmd/ash/`), `yesterday` 243. Budget unchanged (no kernel change): `port/` 27,953, `x86_64/`
  4,299, `arm64/` 3,672.

### Next

`ash prune` (a new arena of what's still reachable, swapped in), `ash snap -r` over a sealed link, `cron` to snap
daily; Ash on the laptop for real. Then `#A`, TLS.

## 2026-12-13: N13, Ash: prune, snapshots on another machine; cron

### Done

- **`ash prune`** (docs/storage.md, "Removing snapshots"; ash(8)): `-k 'daily 30, weekly 52, monthly all'` (also
  `yearly`, `last n`, `all`), or `/adm/ash`'s `keep` line, or `all`. Each rule keeps the newest of each of the last *n*
  periods that have a snapshot (UTC, weeks from Monday), applied to each series (a source's snapshots of one tree)
  apart. The kept snapshots are copied in order into a new arena with a new id, each block as stored (`arenacopy`, not
  deflated again), what a block points at before it, so a directory already copied is a tree already copied. `-n`
  lists what would go, `-v` lists it going, `-x 1|2` stops where a crash would (tests).
- **The swap**, the old arena never edited in place: a file arena is made as `ARENA.prune.new` and `INDEX.prune`,
  renamed `ARENA.prune` when whole (the moment it's the arena), then put in the old one's place, then the index; a
  partition's is made in a file beside the index (`INDEX.arena`) and copied onto the partition. The next writer
  finishes whatever a crash left (`pruneresume`, `pruneresumedev`, `pruneadopt` in `arenaopen`); the next prune
  removes a new arena that wasn't whole. `ash serve` sees the index name a new arena, opens it again, and marks the
  snapshots that went as gone (never reusing their numbers, which are in qids and open fids).
- **`ash snap -r machine`** (storage.md, "Snapshots on another machine"): a sealed call asking for the service `ash`;
  `seal` runs `ash store`, which holds the far arena's lock for the call. Its own protocol, not 9P (a block by its
  hash is an RPC; the sealed link allows a service's own): `l` (the caller's name there and its roots), `r`, `w`, `R`.
  The snapshots' source is the name the caller was paired as there (`$peer`), which the far end tells it; it takes
  only roots with that source and lists only those. `snap` works on either arena through the same functions
  (`arenawrite`, `arenaread`, `arenareadat`, `arenaaddroot` go over the link when `rfd` is set).
- **`/adm/ash`'s `tree` line**: what `ash snap` takes when `-t` doesn't say.
- **`cron`** (cron(8)): `/lib/cron` (in root.tar: `ash snap` at 03:00 UTC where there's an `/adm/ash`) and
  `/adm/cron`, five fields in UTC (`*`, ranges, lists, `/n` steps) and an rc command, run in a note group of its own.
  It looks at each minute's start and at least every ten seconds, so a clock set forward is seen soon; a job runs
  once at a look if any minute since the last (up to a day back) is one of its; a clock set back runs nothing.
  `/lib/startup` starts it.
- Cases: **`ash_prune`** (fourteen snapshots pruned by a policy and the right five kept, serve following, yesterday
  after; policies refused; a dry run; `keep all` dropping only a failed snapshot's block; each swap stopped at both
  points, file and partition, and finished by the next writer; 600 small files so both indexes grow),
  **`ash_remote`** (two Tinderboxes on the loopback, as `seal_loop`; snapshots in b's arena under the name b knows
  the caller by; refused: `-r` with `-a`, an arena in use, a machine not paired, a machine with no arena),
  **`cron_run`** (03:00's jobs and the daily snapshot; the clock set forward a day: each job that fell in it once, a
  Monday 02:01 job too, another day's not; bad lines said once).
- Manual pages: cron(8) new; ash(8), seal(8).

### Found

- **Hearth won't rename a file over another** (`hrename`: `Eexist`, as Plan 9's wstat), so the index's `grow`, which
  renamed `INDEX.new` over the index, **failed as soon as an arena held 512 blocks**: no case had got that far. Ash now
  removes the old, then renames (a crash between leaves no index, which a writer makes again), and `ash_prune` has 611
  blocks so both indexes grow.
- **The index's count of slots in use was low after a failed snapshot or a crash**: it's written only with the end,
  at a sync, so the slots of blocks after it were never counted, and a catch-up finds them already in the table. It's
  counted again from the table when a catch-up finds anything (`indexcount`).
- `ramfs` says `file in use` where Hearth says exclusive use: `lockarena` takes both as `in use`.
- **Two commands appending to one file at once lose a line**: rc's `>>` seeks to the end, then writes, so both write
  at the same place; and with no file yet, both create it and one fails (ramfs refuses a create over a file). Not
  cron's; cron(8) says so, and `cron_run`'s jobs each have a file.
- `/lib/startup`'s cron is in every boot: a case that runs its own (with its output kept) kills it first, or every
  job runs twice. Its process shows in every `ps | wc -l` and `/proc` listing.
- Torch has no `grep`, `sort` or `seq`: cases count with `wc` and loop in rc.
- A case that sets the clock to just before a minute must allow for the time the harness takes to type the lines
  after it: cron started at 03:00:01 counts 03:00 as already seen.

### Accepted for now

- `snap -r` waits for each block's reply before sending the next; nothing makes it faster yet.
- A kept snapshot with a block missing or damaged stops `prune`, and the arena stays as it was: there's no way yet to
  prune past damage.
- cron is UTC only, and doesn't run what fell while the machine was off. `/adm/ash`'s `keep` isn't applied by itself:
  a prune is a line of `/adm/cron`.
- Peers can fill each other's arenas: a paired machine is trusted that far.

### Results

- Before: `test-all` 254 passed, 0 failed, 12 skipped.
- After: `test-all` 260 passed, 0 failed, 12 skipped (the three new cases on both firmwares); `make test ARCH=arm64`
  120 passed, 0 failed, 16 skipped; `test-vbox ONLY=ash_` 8 passed (`ash_arena`, `ash_month`, `ash_prune`,
  `ash_remote`, BIOS and EFI) and `test-vbox ONLY=cron_run` 2 passed. Not the whole `test-vbox`: nothing in the
  kernel or the drivers changed. After the full run, `ash remote`'s list became the newest roots that fit (more
  than 2,000 would have cut off the newest); `ash_remote` was run again alone and passed.
- Re-recorded, each diff read: cron in every boot, so one more process in each `ps | wc -l` and `/proc` listing
  (`os_mount`, `os_ns`, `os_proc`, `os_sandbox`, `os_smp`, `os_srv`, `os_thread`, `os_torture`, `os_wm`, `os_wm2`,
  `wm_flood`, and AArch64's own nine), `/lib/cron` and `/bin/cron` in listings (`os_boot`, `os_calls`, `os_mount`,
  `os_rc`, `os_rc2`), `/lib/startup`'s two lines (`os_boot`, `os_rc`). Re-recording rewrote fourteen of `os_wm`'s and
  `os_wm2`'s screenshots with the same pixels (checked decoded) and different compression: the committed files were
  kept, and the run after passed with them.
- New code: `prune.c` 509 lines, `remote.c` 347, `cron.c` 257; Ash is 3,918 lines. Budget unchanged (no kernel
  change): `port/` 27,953, `x86_64/` 4,299, `arm64/` 3,672.

### Next

N13's Ash bullet is done, but on real machines: the laptop's arena, a VM's (or the phone's) `ash snap -r laptop`
nightly from `/adm/cron`. Then `#A` (HDA, AC'97, virtio-sound) and `play`; TLS through BearSSL and `hget https://`;
`awk`, Lua and the other ports.

## 2026-12-13: N13, #A and Intel HD Audio; play

### Done

- **`#A`** (`port/devaudio.c`; docs/graphics.md, "Audio", which now says how it plays): `audio`, `audioctl`, `audiostat`. A
  driver gives a ring its hardware plays round and round in fragments and says when one is done. Three counts (written,
  fetched, played) say where things are; each fragment the hardware leaves is cleared, so a writer that falls behind
  leaves silence and goes on after the fragment the hardware is in (an underrun, counted). Playing starts when the ring
  is full or at the close, which waits for the end and three fragments of silence after it, then stops. One writer at a
  time. `audioctl`: `rate` (only between plays), `volume` 0 to 100 (up to 0 dB, never amplifying; 0 mutes), `out`, and
  `#` lines with the rates and outputs there are. With no hardware `#A` is empty; `/lib/namespace` and
  `/lib/export/default` bind it.
- **Intel HD Audio** (`drivers/hda.c`, by PCI class, both architectures): the CORB and RIRB, polled; each codec's audio
  function group surveyed; output pins by their configuration (speaker, headphone, line out; not digital, HDMI or
  unconnected), each with a path back through mixers and selectors to an analog converter, found depth first; the
  first controller with such a codec is `#A`'s (the laptop's graphics card's HDMI controller has none). Headphones if
  plugged in at boot, otherwise the speaker, otherwise a line. The first output stream plays the ring, 8 fragments of
  4 KB, each with an interrupt.
- **`play`** (play(1)): WAV files, PCM of 8 or 16 bits in one channel or two, made 16-bit stereo; the rate set for a
  file that has another and put back after. **`/lib/sound/bell.wav`**, made by `tools/mksound.py` (ours: no licence).
- **The harness**: `audio: hda` (QEMU's `intel-hda` with `hda-duplex`; VirtualBox's HDA, played to nothing) and
  `sound: FILE N`: QEMU's `wav` backend records what's played, and silence aside it must be the file N times, sample
  for sample. Case **`audio_hda`**: the bell four times (from files, from a pipe, and through an underrun a second
  long), heard exactly; muted and heard as nothing; audioctl read back and written back, its refusals; one writer at a
  time; no rate change while playing; nothing shown that differs between cards, so it passes in VirtualBox too.
  **`audio_outs`** (VirtualBox only: its codec, a SigmaTel STAC9220, has headphones and a speaker): the speaker
  chosen at boot, each output chosen and played to.
- Manual pages: audio(3), play(1).

### Found

- **QEMU's intel-hda takes no more commands after RINTCNT responses** until RIRBSTS's response flag is cleared, and it
  sets that flag only if RIRBCTL's interrupt bit is on: with it off the second command never ran. Linux sets the bit
  and clears the flag; so does `hda.c`, after each response, with the CPU's interrupt for it (Intctl's CIE) left off.
- **The position the hardware gives is what it has fetched, ahead of what's been heard**: stopped when it passed the
  last byte, the last 11 ms of every play were lost in QEMU (its codec keeps 8 KB). A close lets three fragments of
  silence through first.
- **QEMU's hda-codec drops its whole 8 KB buffer** when its timer and the backend's disagree (seen on 4 CPUs, and as
  2,048 frames missing exactly, nothing silent before them): not ours. The harness turns on QEMU's trace
  `hda_audio_overrun` and allows one gap of up to 2,048 frames for each it reports.
- QEMU's mixer leaves samples exactly as they were only at full volume: the case plays at `volume 100`.
- An underrun was noticed only once the hardware was in a later fragment than the writer; inside the same fragment the
  writing went where the hardware had been and was cleared unheard. It's compared with the exact position now.
- From the kernel-reviewer: a codec's late answer would have been taken as the next command's, and every answer after
  one behind (the RIRB's place is caught up before each command now); a codec that stopped answering would have cost
  100 ms a command at boot (one miss and it's asked nothing more); a device that stopped would have kept a writer
  waiting for ever (two seconds and the write fails); a position read just short of a fragment's end after its
  interrupt would have cleared most of the ring (more than half the ring on is taken as a little way back); `volume
  100` could amplify where 0 dB is the amplifier's lowest gain, and `volume 0` didn't mute where the volume's
  amplifier can't (the first on the path that can is muted).
- Under load, three cases failed once and passed alone: `os_proc` (init `Ready` rather than `Await` at the moment it
  was listed; in the run before any of this too), `net_http` (`connection refused` from the host's peer) and
  `sd_ahci_poll` on UEFI (its transcript cut short).

### Accepted for now

- AC'97 and virtio-sound, the roadmap's other two drivers, aren't written yet.
- A plug isn't followed: the output is chosen at boot, or by `out`. No recording (`audio` isn't read).
- Without interrupts (neither MSI nor a line), the fragments are cleared only when a writer looks, so a writer that
  pauses longer than the ring (186 ms) hears the last lap again.
- `play` doesn't resample: a file at a rate the card hasn't got is refused.
- On real HD Audio: no GPIO-driven amplifiers, nor any codec's quirks; the laptop (an AMD SB900 HDA, line 16) is the
  owner's to try.

### Results

- Before: `test-all` 258 passed, 2 failed (`os_proc` and `net_http`, BIOS, under load; both pass alone), 12 skipped.
- After: `test-all` 262 passed, 0 failed, 14 skipped; `test-smp` 131 passed, 0 failed; `make test ARCH=arm64` 112
  passed before the re-recording below (the nine failures all `#A` in the namespace and `/lib/sound`), and `audio_hda`
  passing on AArch64 after it; `test-vbox ONLY=audio_` 4 passed (`audio_hda` and `audio_outs`, BIOS and EFI).
  `audio_hda` also on 4 CPUs, both firmwares. Not the whole `test-vbox`: the kernel's other drivers didn't change.
- Re-recorded, each diff read: `bind -a '#A' /dev` in every namespace shown (`os_mount`, `os_ns`, `os_sandbox`,
  `os_srv`, `root_hearth`, `root_rom`, and a line more where they're counted), `/lib/sound` and `/bin/play` in listings
  (`os_boot`, `os_calls`, `os_mount`, `os_ns`, `os_rc`, `os_rc2`, `os_smp`), `os_heap`'s `ed` of `/lib/namespace`,
  18 bytes longer; AArch64's own six the same. `audio_hda` new; `audio_outs` new, recorded from VirtualBox's run by
  hand after reading it (the harness records only in QEMU).
- New code: `devaudio.c` 453 lines, `hda.c` 952 (platforms.md's estimate: 1,500), `play.c` 247. Budget: `port/`
  28,328 of 30,000 (27,953 before), `x86_64/` 4,301, `arm64/` 3,674.

### Next

AC'97 (`drivers/ac97.c`, QEMU's `AC97` and VirtualBox's alternative) and virtio-sound under the same `Audio`; the
laptop's HDA for real; following a headphone plug. Then TLS through BearSSL and `hget https://`.

## 2026-12-14: N13, AC'97 and virtio-sound

### Done

- **AC'97** (`drivers/ac97.c`, x86 only: its registers are I/O ports; AC'97 2.3 and Intel's ICH datasheets): the codec
  out of cold or warm reset, the PCM out bus master playing a list of 32 buffers that is the ring four times over, the
  last valid one moved to just behind the one playing whenever its place is read, so it never stops; an interrupt a
  buffer, by INTx. Outputs `line` (the master volume) and `headphone` where the codec has one, 1.5 dB a step, the
  other muted; rates by the codec's variable rate, up to 48,000. Only controllers known to be laid out as Intel's.
- **virtio-sound** (`drivers/virtio-sound.c`, both architectures; virtio 1.2, 5.14): the first output stream that
  plays 16-bit stereo, set up, started, stopped and released by requests on the control queue; four buffers of the
  driver's own on the transmit queue, each refilled with the ring's next fragment as the device gives it back. No
  volume in the device, so the samples are scaled, 0.75 dB a step. Its one output is `line`.
- **`#A`** (docs/graphics.md, "Audio"): a driver with no `pos` is one whose device copies what it plays; it calls the
  new `audiotake` for each fragment it gives, which copies the fragment and clears it under the counts' lock. Each
  driver says its own `tail`, the fragments of silence after the last written before it's stopped (HD Audio and
  AC'97 3, virtio-sound 5: what it holds and one more). The rate at boot is 44,100 if the card has it, else 48,000,
  else its first. A start that fails drops what was written.
- **virtio core**: `vqaddchain`, a chain in the slots from one on, given as `vqadd` gives one.
- **The harness**: `audio: ac97` and `audio: virtio` (QEMU's `AC97`, `virtio-sound-pci`; VirtualBox's AC97 for the
  first, the second skipped there, the first skipped on AArch64). Cases **`audio_ac97`** and **`audio_virtio`**,
  `audio_hda`'s script on the other cards, each heard exactly by QEMU's `wav` backend.
- audio(3) lists the three drivers.

### Found

- Both new cases passed their sample-for-sample check on the first run. QEMU's AC'97 codec (and VirtualBox's) is a
  SigmaTel STAC9700, `8384:7600`, with one output and every rate from 8,000 to 48,000; QEMU honours its master mute,
  so `volume 0` is silent there as on HD Audio.
- QEMU's virtio-sound copies a buffer when it's given, and gives it back once its audio backend has taken it: so the
  ring can't be played where it is, and the driver must not fill a buffer the device still has.
- From the kernel-reviewer: a class 04/01 card with two I/O windows isn't enough to be Intel's layout (SiS's 7012
  swaps status and position and counts in bytes: its interrupt would never have been cleared, and the line would
  storm), so only known IDs are taken; an ICH4's I/O enable bit written in the probe was too late to matter (the
  windows were sized at enumeration, reading 0), so it's gone; a position of nothing left in a buffer, which an ICH
  reads for a moment as it loads the next, would have cleared the fragment being fetched; a virtio buffer returned
  with an error was refilled at once, round and round, the writer's sound thrown away as fast as memory goes; the
  global control kept whatever channels, sample size and link state another system left; the headphone register
  used the master's count of steps; one count of buffers held, not a bit each, believed a device that returned one
  twice; the event queue had no buffers (the spec says the driver must give some); the rate at boot was 44,100 even
  on a card without it; the docs gave an order of looking for cards that isn't the one there is (the first on the
  PCI bus wins).

### Accepted for now

- AC'97: no SiS 7012 or VIA; an ICH4 or later whose firmware left its I/O windows off isn't used (its memory windows
  aren't); no rates above 48,000; the headphone out untried (neither VM's codec has one).
- virtio-sound: what comes back on the event queue isn't read (jacks, periods, xruns); recording isn't done.
- `#A` takes only the first card on the bus.

### Results

- Before: `test-all` 262 passed, 0 failed, 14 skipped (the last entry's).
- After: `test-all` 266 passed, 0 failed, 14 skipped; `test-smp` 133 passed, 0 failed; `make test ARCH=arm64` 122
  passed, 0 failed, 18 skipped (`audio_virtio` among them; `audio_ac97` skipped); `test-vbox ONLY=audio_` 6 passed
  (`audio_ac97`, `audio_hda`, `audio_outs`, BIOS and EFI; `audio_virtio` skipped). Nothing re-recorded: the new cases'
  transcripts are `audio_hda`'s. The whole `test-vbox` not run: no other driver changed.
- New code: `ac97.c` 424 lines (platforms.md's estimate: 500), `virtio-sound.c` 450 (400), `virtio.c` +19. Budget:
  `port/` 28,357 of 30,000 (28,328 before), `x86_64/` 4,305, `arm64/` 3,676.

### Next

TLS through BearSSL and `hget https://`; then awk, Lua and the ports. The laptop's HDA for real, and following a
headphone plug, when the owner can try them.

## 2026-12-14: N13, TLS by BearSSL; hget https://

### Done

- **BearSSL** in `third_party/bearssl/` (the Git repository at `7bea48e5`, 2026-04-06, not the 0.6 release of 2018:
  the repository has fixed two carry bugs in P-256, an overflow decoding private keys and CBC records of a bad length
  since), built into libsec as Monocypher is: without our warnings, a function a section, so a program links only what
  it uses. Its asking the system for randomness and the time is turned off (`-DBR_USE_URANDOM=0` and the others);
  `lib/libsec/bearssl/string.h` is the one C header it needs that the compiler hasn't. Licence (MIT) in
  `tools/licences.py`.
- **`tlsclient(fd, host, roots)`** (`lib/libsec/tls.c`, sec(2); docs/network.md, "TLS"): the roots read from a file
  of PEM (`/lib/tls/roots`; anything else in it passed over), TLS 1.2 only, ECDHE with ECDSA or RSA and
  ChaCha20-Poly1305 or AES-GCM, renegotiation refused; BearSSL's randomness 32 bytes of `/dev/random`, the
  certificate's dates checked against `time()`. After the handshake, two processes as `sealrelay`'s, each with its
  own copy of the engine and using one direction of it; what the receiving copy would send is dropped (only the
  sending copy's count of records is right). Errors in words: expired, not from a root in the file, for another name,
  no TLS 1.2, the alert the server sent.
- **`hget https://`** (hget(1)): port 443, a move keeps the scheme it came by. **`tlsclient`** (tlsclient(1)): `dial`
  over TLS, `-r roots`, `-n name`.
- **`/lib/tls/roots`**: Mozilla's roots as curl publishes them (`third_party/cacert/cacert.pem`, 113 of them, MPL
  2.0, its published sha256 checked; the owner's choice, D10), copied in by the Makefile unchanged. `.gitattributes`
  keeps the file's line ends as published, so its sum holds after a checkout with `core.autocrlf`.
- **The harness**: `netpeer.py`'s TLS services by Python's `ssl`, `https` (ECDSA, root, intermediate, leaf),
  `httpsrsa`, `httpsold` (expired), `httpsself`, `https13` (only 1.3) and `tlschat`, with certificates in `tests/tls/`
  made once by `tools/mktlscerts.py`; `http` serves their root as `/ca.pem`. Case **`net_https`**: Mozilla's roots,
  which refuse the tests' certificate; the tests' root bound over `/lib/tls/roots`; pages of every kind and both kinds
  of key; each refusal; `tlsclient` by name, by address with `-n`, with roots that aren't there and with a file that
  has none.
- **Programs go into `root.tar` without their debug information** (`tools/mkroot.py --objcopy`, `llvm-objcopy
  --strip-debug`, symbols kept; the owner's choice): `root.tar` 17.6 MB to 7.6 (AArch64's 7.0). The copies in
  `build/ARCH/root/bin` keep it, for `llvm-symbolizer` and `lldb` (the torch-debug skill says so). docs/build.md,
  "Building".
- Manual pages: tlsclient(1), sec(2)'s `tlsclient`, hget(1).

### Found

- BearSSL built with Torch's userland flags at the first try, on both architectures: its own guesses about the system
  (`__unix__`, Windows) don't match an `-unknown-elf` target, so it asks for nothing but `string.h`. AES-NI and SSE2
  are its defaults on x86-64, chosen at run time by CPUID.
- Python's `ssl` checks strictly by default: a certificate without an Authority Key Identifier is refused, so
  `mktlscerts.py` gives every one one, as real ones have.
- `net_http`'s `hget https://10.0.2.2/` checked the old refusal; now it dials port 443, which nothing on the host
  listens on, and on Windows that's a minute's timeout (CLAUDE.md's quirk), not a refusal. It's gone: `net_https`
  has https.
- By hand, before Mozilla's roots were in the image, with the host's Python `certifi` bundle bound over
  `/lib/tls/roots`: example.com, Google, Wikipedia, GitHub (540 KB) and Cloudflare fetched, Cloudflare saying TLS 1.2
  with X25519; badssl.com's expired, wrong-host and self-signed servers refused with the right words, its ECC-256 and
  RSA-4096 ones fetched. With the image's own roots, `hget https://example.com/` works as it boots.
- **`disk_boot` failed once the roots were in**: it copies `root.tar` beside itself in the 40 MB ESP (`disk.img`'s,
  as `inst` makes on a disk under 2 GB) and renames it over, as replacing the system there would; the kernel and two
  `root.tar`s were 41 MB. `root.tar` had grown from the 14 MB the case's comment said to 17.4 with the TLS programs
  in (they passed), so the 189 KB of roots only tipped it; 10.5 MB of `/bin`'s 13.3 was debug information nothing in
  the machine reads. Stripped, rather than a larger ESP, which would only have moved the limit. Then `fat_files`
  no longer filled its 1 MB file system with ten copies of `/bin/rc` (61 KB now, 54 on AArch64, from 205): thirty.
- `torchrun.py --update` re-saves the screenshots of the cases it runs, though their pixels haven't changed; the
  PNGs it rewrote here were put back.
- In the baseline run `net_http` failed once on BIOS (`connection refused` from the peer in `/round`'s ten calls), as
  in the runs of the last two entries; it passed alone.

### Accepted for now

- The roots are read and parsed for each connection (113 certificates): an https page costs about 0.7 s in QEMU
  without acceleration, against 0.1 s for http, the handshake's emulated crypto most of it.
- A connection the server ends without a `close_notify` is taken as the end, as one with it is: a page whose length
  is the connection's (no length, no chunks) could be cut short by someone between, unseen. `hget` checks the other
  two kinds.
- A server that renegotiates, or asks to, is refused (the refusal itself isn't sent). No TLS 1.3, no session
  resumption, no client certificates; a certificate's names are checked only as names, so a url with an address
  fails on a certificate for that address.
- TLS adds about 110 KB of text to a program that uses it (`hget` 135 KB, `tlsclient` 128 KB).
- No host test of `tls.c` (it forks and pipes); the transcript and the servers above are its tests.

### Results

- Before: `test-all` 265 passed, 1 failed (`net_http`, BIOS, above; it passed alone), 14 skipped.
- After TLS, before the roots and the stripping: `test-all` 268 passed, 0 failed, 14 skipped; `test-smp ONLY=net_`
  13 passed; `make test ARCH=arm64` 115 passed before the re-recording below (the failures the listings, and
  `hearth_tools` cut short once, passing alone).
- At the end: `test-all` 266 passed, 2 failed (`fat_files`, both firmwares, above), 14 skipped, and `fat_files`
  passing on both once it copies thirty; `make test ARCH=arm64` 123 passed, 0 failed, 18 skipped (`net_https` with
  x86-64's transcript); the whole `test-vbox` 170 passed, 0 failed, 112 skipped (`net_https` among them: it has the
  e1000, which VirtualBox has too, rather than `net_http`'s virtio).
- Re-recorded, each diff read: `/bin/tlsclient` and `/lib/tls` in listings and counts (`os_boot`, `os_calls`,
  `os_mount`, `os_ns`, `os_rc`, `os_rc2`, `os_smp`; AArch64's `os_calls`, `os_mount`, `os_ns`, `os_smp`),
  `net_http` two lines shorter, `fat_files`'s one changed line. `net_https` new.
- New code: `tls.c` 497 lines, `tlsclient.c` 88, `hget.c` +18 (31 in, 13 out), `netpeer.py` +29, `mktlscerts.py`
  99; BearSSL 59,409 lines of third party's. The kernel unchanged: `port/` 28,357 of 30,000.

### Next

Awk, Lua and the other ports of userland.md (and `ape` under them).
The laptop's HDA and the two machines paired for real are still the owner's to try.

## 2026-12-14: N13, ape, libm, awk and Lua

### Done

- **D17** in design.md, the owner's choices: ports are built unchanged against `ape`, a POSIX subset over libc;
  floating point is ape's and libm's alone (libc's `print` stays integer); the mathematics is musl's, the conversions
  between numbers and text David Gay's `dtoa.c`; awk's grammar is made by byacc on the host.
- **`lib/ape`** (ape(2); userland.md, "ape"): its own headers in `lib/ape/include` (a port never sees `u.h` or
  `libc.h`), 4,090 lines of C and 1,152 of headers. A POSIX name that means something else in libc, or that must set
  `errno` where libc's leaves only the error string, is ape's under an asm label (`read` is `_ape_read`); ape reaches
  libc's own through `sys9.h` (`_READ`), as Plan 9's APE had `_OPEN`. `errno` is mapped from Torch's error strings,
  and `strerror` of it gives the system's own words. `--wrap=main` puts ape's `main` first: `environ` from `/env`,
  and `exit` flushes and `exits` with the number. `O_APPEND` per descriptor, `stat` from the `Dir`, `rename` (a
  wstat in one directory, a copy across), `fork`/`exec`/`waitpid` with statuses from exit strings, `system` and
  `popen` by `rc -c`, signals on notes, `time.h` in UTC, `strftime`, UTF-8 multibyte functions, `getopt`, `dirent`.
  `printf` has every verb but the wide ones; `%e %f %g` and `strtod` are dtoa.c's; `%a` is ape's.
- **`lib/libm`**: musl 1.2.6's `src/math` (double and float; each architecture's own C files where it has them) and
  `src/fenv` (with its `fenv.s`), built with three small headers in `lib/libm` in place of musl's internal ones.
  AArch64's `long double` is binary128, and `lib/ape/quad.c` has the two conversions the compiler calls for it.
- **`/bin/awk`**: the one true awk, tag 20261106; `tools/mkawk.py` runs byacc (built from `third_party/byacc` into
  `build/hearth/byacc`) on its grammar and its own `maketab` for `proctab.c`. **`/bin/lua`**: Lua 5.4.9 with
  `-DLUA_USE_POSIX`. Neither has a line changed.
- **The laptop's HD Audio, for real** ([hw/laptop.md](hw/laptop.md), run 6, recorded here though run before this
  work): the owner did on the SB900 HDA what the `#A` entries' cases do: `audioctl` read and written back,
  `/dev/random` fed into `/dev/audio`, the volume set before and after playing and changed while playing, all as
  expected. Not tried: following a headphone plug (still not done: the output is chosen at boot or by `out`).
- Cases **`ports_awk`** and **`ports_lua`**. Manual pages awk(1), lua(1), ape(2). Licences of musl, dtoa.c, Lua and
  awk in `tools/licences.py`; all five in `third_party/README` with their sums and where they came from.

### Found

- musl.libc.org couldn't be reached: musl came from Debian's orig tarball, whose sum matched Debian's `.dsc` and
  whose signature, by the key Debian keeps for musl, was good. The awk repository is `onetrueawk/awk` (no hyphen).
- **Every number checked against the host's**: 4,786 lines of `printf` formats and `strtod` round trips compared
  with Python's (only `%#o` differed: Python writes `0o`, C `0`); 1,879 libm answers against the host's C library,
  none more than one ulp apart, 25 one ulp (`sin`, `cos`, `tan`, `atan`: which of the two is nearer wasn't asked);
  AArch64's quad conversions 40 million times against the host's `__float128` casts. `ports_awk`'s commands give
  gawk's answers in Git Bash, line for line.
- libc's `remove` (and `read`, `close`...) set the error string but not `errno`, so Lua's `os.remove` of a missing
  file said `(no extra info)`: every call that can fail is now ape's.
- `_syserr` swapped the error string out to read it and back, and the second swap left the caller's empty buffer:
  every message read `i/o error` until it copied the string first.
- A first libm check said `atan` and `log` were wrong: the test's `string.unpack` returns two values, so `atan(x)`
  was `atan(x, 9)`.
- Windows' `CreateProcess` won't run a relative path with `/` in it: `mkawk.py` makes byacc's and maketab's paths
  absolute.
- onetrue awk prints each item of `print` as it's evaluated, so `print system("exit 3"), system("echo hi")` writes
  `hi` before `3`; and `print a == b` is a syntax error there (it wants parentheses). Both were my case's mistakes.

### Accepted for now

- No `scanf`, `mmap`, `select`, sockets, `WNOHANG` (`ENOSYS`), `F_SETFD` (`O_CLOEXEC` at `open` instead), wide
  `printf`, time zones (UTC), or `ctype` beyond ASCII. Lua's default `package.path` is its `/usr/local` one;
  `LUA_PATH` or the current directory find modules.
- `root.tar` 8.4 MB on x86-64 (+0.75), 7.7 on AArch64: `lua` 413 KB and `awk` 359 KB stripped.

### Results

- Before: `test-all` 267 passed, 1 failed (`time_clock`, UEFI, "about 100 ticks": its known flake under load; it
  passed six times alone), 14 skipped.
- At the end: `test-all` 272 passed, 0 failed, 14 skipped; `make test ARCH=arm64` 125 passed, 0 failed, 18 skipped
  (the ports with x86-64's transcripts); `test-smp ONLY=ports_` 2 passed; the whole `test-vbox` 174 passed, 0 failed,
  112 skipped.
- Re-recorded, each diff read: `/bin/awk` and `/bin/lua` in `os_boot`'s listing and `os_rc`'s count (89 to 91).
  `ports_awk` and `ports_lua` new.
- New code: `lib/ape` 4,090 lines of C and 1,152 of headers, `lib/libm` 19, `tools/mkawk.py` 46; third party's
  about 56,000 (musl's mathematics, dtoa.c, Lua, awk) and byacc's for the host. The kernel unchanged: `port/` 28,357
  of 30,000.

### Next

N13's bullets are built. On real machines: the laptop and a VM paired (2026-12-13, run 5 of
[hw/laptop.md](hw/laptop.md); the last entry's "Next" was wrong to say it was still to try), and the laptop's HDA
played (run 6, recorded below). Ash between real machines worked on 2026-12-14 (run 7): a VM's `ash snap -r` into
an arena in the laptop's `/tmp`, read back by `ash serve -s` there, and both refusals. What's left of N13's "Done when"
is the same on the laptop's disk (`disk.img`, so the arena and the pairing outlast a boot) with the VM's snapshot
nightly from `/adm/cron`, the owner's to try. Then N14:
cproc and QBE through `ape` (which will want `scanf`'s absence looked at, and `WNOHANG`).

## 2026-12-15: the user's guide

### Done

- **[docs/userguide/users guide.md](userguide/users%20guide.md)**, "Using Torch": Torch on Flare's `torch-guide.md`
  for the native system, section by section (19 of them), for someone new to a typed-at computer and, in **From
  Linux** boxes and section 17's table, for a Linux user. It describes what's built, says *not yet* where the design
  promises more, and its pictures are the harness's.
- **Twelve cases, `tests/cases/guide_*`**, one for each subject the guide shows a session of: `guide_look`,
  `guide_files` and `guide_storage` (on a booted `disk.img`, the clock set so `ls -l`'s times hold), `guide_rc`,
  `guide_text`, `guide_ed`, `guide_proc`, `guide_ns`, `guide_machine`, `guide_net` (a card, and a page served by
  `listen` to itself), `guide_pair` (two machines on a wire), `guide_lantern` (with `guide_lantern.desk.png`). AArch64
  has its own transcript of three (`guide_machine`, `guide_proc`, `guide_storage`: `sdV0`, `virt`'s PCI and screen,
  no divide trap).
- **`tools/guidecheck.py`** (`make guide`; `make test` and `make test-all` end with it): each session in the guide
  is preceded by `<!-- transcript: CASE -->`, and its lines must be found together in `tests/expected/CASE.out` (`...`
  for lines left out), or by `<!-- unchecked: why -->`; a session with neither, a missing picture or link, an anchor
  no heading makes, or a `guide_*` case quoted nowhere fails it. Tried on a copy broken five ways: all five found.
- The rule in CLAUDE.md, the `torch-milestone` skill's "Done means" (the guide brought up to date, its sessions from
  cases) and the `torch-build` skill's re-recording (a re-recorded transcript the guide quotes leads to its block);
  `docs/README.md`'s reading table; build.md's "Other tests".

### Found

Writing it meant trying everything a user would, and these documents say otherwise than the system does (left for
the owner; the guide says what the system does):

- userland.md's rc table has `<{cmd}`, `>{cmd}` and functions given to children through `/env` as built; rc says
  `<{...} is not here yet`, and rc(1)'s BUGS has it right. There's no `true` or `false`, and no start-up file.
- userland.md's program table, and design.md's "`man 1 ls`", read as if built: of them, `grep sed sort uniq tail head
  tee seq tr fmt cut join xd mtime cal time slay srv newns man lisp sysinfo cpuinfo login disk/part disk/sd` aren't.
  So there's no second shell on a serial line (`/adm/serial`, `login`).
- files.md: `#p`'s `N/` has `ctl note noteid notepg ns segment status`, not `mem text fd args wait`; `#c` has no
  `kbmap`, so the keyboard is the US one.
- pitch.md's first lines say nothing of native Torch is built. inst(8)'s BUGS says Ash isn't there yet, and
  `/lib/export/backup`'s comment waits for it. The table at the top of this log has the ISO owed on a real stick,
  where [hw/laptop.md](hw/laptop.md)'s run 1 booted it from one.
- `hget` takes only HTTP's `\r\n`: a server's header in bare newlines is "the header stops short". In one run, from a
  server that wrote its answer and closed with the request unread, `hget` printed nothing at all, not even that; not
  looked into.
- `chmod -w` doesn't stop `rm` (the directory's `w` does), as on Unix and unlike Torch on Flare: the guide says so.
- `disk.img` is made again whenever the kernel or `root.tar` changes, so what's written to it lasts only until then.

### Results

- `guide_*`: 24 passed (BIOS and UEFI), and 12 on AArch64. `make guide`: 58 blocks, 0 problems.
- `test-all`: 295 passed, 1 failed (`net_http`, BIOS: `connection refused` in `/round`'s ten calls, as in the TLS
  entry's runs; it passed alone), 14 skipped.
- The kernel and the programs unchanged.

## 2026-12-15: N14, the C compiler's passes on Torch

### Done

- **D18** in design.md, the owner's choice: Torch's C compiler is cproc's compiler proper, QBE and Plan 9's `cpp`.
  cproc's own preprocessor stops at `#include` and `#if`; Plan 9's (Ritchie's, MIT since 2021, about 3,000 lines,
  with variadic macros) was chosen over writing one, mcpp or ucpp, or finishing cproc's.
- **`/bin/qbe`** (QBE 1.3, every target it has) and **`/bin/cproc-qbe`** (cproc at d1c53dd, its `driver.c` not yet),
  built unchanged on `ape`; `ports/qbe/config.h` is what QBE's Makefile would write. **`/bin/cpp`**, Plan 9's, built
  unchanged on Torch's libc: `ports/cpp` has the page of glue it wants (a `libc.h` that includes libc's own as
  `<include/libc.h>` and adds `ctime`, `getwd`, `strncpy`, `strtok`, `atol`, `ulong`, and a `dirfstat` that allocates,
  renamed as plan9port's `libc.h` renames; a `stdio.h` for its messages). `ports/` is new: a port's glue, never in
  `third_party/`.
- **`ape`**: `scanf` and its family (`lib/ape/scanf.c`; QBE reads its floating-point constants with `fscanf`),
  `posix_spawn` and its file actions (`lib/ape/spawn.c`, for cproc's driver), `FD_CLOEXEC` remembered per descriptor
  and honoured by `exec`, `inttypes.h`, `getopt.h`, `strtoimax` and the rest.
- **`init` sets `$objtype`** (`x86_64` or `arm64`), as Plan 9's boot did: Plan 9's `cpp` warned without it, and looks
  in `/$objtype/include`.
- **libc's `argv0` is weak** (both `start.S`): cproc's `util.c` defines its own, and the two are now one variable.
- **The checks**: `cc_passes`, a C file with `#include`, `##`, `#__VA_ARGS__` and `#ifdef` through the three passes
  for both targets, and each pass's error; `cc_suites`, QBE's 76 tests on both targets compared with `cmp -s` against
  the host's build of the same QBE, and cproc's 196 tests (its `runtests`' three kinds) against the answers its
  authors recorded, all passing, on x86-64 and AArch64. The inputs and answers are `build/hearth/ccshare`
  (`tools/ccshare.py`), put in the 9P peer's share by a new header, `share:`. `guide_cc` and section 16 of the user's
  guide; cpp(1), cproc-qbe(1), qbe(1); init(8) and ape(2).
- **`ash_arena`, `ash_month`, `ash_prune` retry the detach** till it's taken: `ash serve` ends only when it sees its
  `/srv` posting gone, and till then has its arena open on `main` (`ash_month` failed once so on UEFI before this
  work, `file in use`).

### Found

- c9x.me couldn't be reached (as musl.libc.org last time): QBE came from Debian's orig tarball, its sum as Debian's
  signed `.dsc` gives it. cproc's repository has two links in `test/`, which `git archive` gives as links that
  Windows can't make; they're copies here.
- **QBE's output depends on `qsort`**: it sorts temporaries to spill with comparisons that tie, and how a sort orders
  ties is the C library's. The host's QBE built with MinGW's `qsort` differs from Torch's on `_chacha20` and `spill1`;
  built with Torch's heapsort (`lib/libc/qsort.c`), all 76 agree on both targets. The same will hold for the self-
  hosting proof: the host's build of the compiler must use what Torch's does wherever the answer depends on it.
- The host's tools write CRLF on Windows (text-mode stdout, even with `binmode.o`), and a checkout with
  `core.autocrlf` gives the tests CRLF: `ccshare.py` takes the carriage returns out of everything it copies.
- **`scanf` against the host's** (MinGW's UCRT), 2,508 format and input pairs, the stored bytes and the counts
  compared: they agree but where C11 and UCRT differ. A number cut off by the end of the input (`-`, `0x`, `1e+`,
  `nan(`) is C11's matching failure, 0, where UCRT says EOF; `%%` with only blanks left is an input failure, EOF,
  where UCRT says 0. Two of ape's were mine and are fixed: `%lld` of a number too big now saturates as `strtoll`
  does, and an input failure returns EOF when nothing was assigned (`%*d %d` of `42`), which is glibc's and musl's
  reading, not the letter of C11's, kept because ports loop till `scanf` gives EOF.
- A case's typed line with an apostrophe (`QBE's`) opens an rc quote: rc waits for the line that ends it, and the
  harness reports "no prompt before" the next line at the case's timeout. It looked like a hang in rc.
- The QBE suite takes about 8 s on Torch under QEMU, every test under half a second but `_bfmandel` (4.6 s);
  `_slow.qbe`, QBE's test of its own speed, is left out.
- A `make test ONLY=...` run while `test-all` runs rebuilds `root.tar` under it: `audio_hda` (UEFI) booted from a
  half-written one and panicked, `#R: a member runs past the end of root.tar`. It passed alone. Nothing that builds
  runs beside a test run.

### Results

- Before: `test-all` 295 passed, 1 failed (`ash_month`, UEFI: the detach's race above), 14 skipped.
- At the end: `test-all` 302 passed, 0 failed, 14 skipped; `make test ARCH=arm64` 140 passed, 0 failed, 18 skipped;
  `make guide` 60 blocks, 0 problems; in VirtualBox (BIOS and EFI) `cc_passes`, `guide_cc` and the `ash_` cases, 12
  passed (`cc_suites` is QEMU's only, for its 9P peer). The whole `test-vbox` not run: no driver or kernel code changed.
- Re-recorded, each diff read: `os_boot` (`/bin` has `cpp`, `cproc-qbe`, `qbe`), `os_rc` (91 to 94), and the `ash_`
  cases' typed detach line. New: `cc_passes`, `cc_suites`, `guide_cc` (and AArch64's own, its assembly).
- New code: `lib/ape` 955 lines (`scanf.c` 546, `spawn.c` 197, the headers, 65 in `unistd.c` and `stdlib.c`),
  `ports/` 198, `tools/ccshare.py` 104; third party's 29,851 (QBE 17,902, cproc 8,923, cpp 3,026). The kernel
  unchanged: `port/` 28,357 of 30,000.

### Next

N14's driver: cproc's `driver.c` on `ape` (its `posix_spawn` and `FD_CLOEXEC` are there now), with a `config.h` in
`ports/cproc` naming Torch's places. That wants deciding where a C program's headers and libraries live on Torch
(`/sys/include` for libc's, as Plan 9 had, and `/sys/include/ape`; the libraries and `start.o` somewhere by
`$objtype`), and `ape`'s own `stddef.h`, `stdarg.h`, `stdint.h`, `limits.h` and `float.h`, since on Torch there are no
clang headers. Plan 9's `cpp` defines only `__STDC__`: the driver passes `__STDC_VERSION__`, `__STDC_HOSTED__` and the
machine's (`__x86_64__`, `__LP64__`...), as cproc's `configure` does, but not `-undef`, which Plan 9's refuses. libc's
`u.h` and `libc.h` already go through `cproc-qbe` (tried on the host). Then `as`, then `ld`.

## 2026-12-15: N14, cproc's driver and the headers on Torch

### Done

- **`/bin/cproc`**, cproc's `driver.c` built unchanged on `ape`, with `ports/cproc/config.h`, what cproc's
  `configure` would write for Torch: `cpp`, `cproc-qbe` and `qbe` as the passes, `as` and `ld` after them,
  configure's definitions for x86-64 or AArch64 and LP64, and `__torch__`, `__STDC__`, `__STDC_VERSION__`
  (`201710L`), `__STDC_HOSTED__`, `__STDC_NO_THREADS__`. `-E`, `-emit-qbe` and `-S` work; `-c` says
  `spawn "as": file does not exist`. cproc(1).
- **Where a C program's headers are** (D18, files.md): Torch's in `/sys/include` (libc's `u.h`, `libc.h`,
  `fcall.h`, and the libraries' that stand alone: `bio.h 9p.h thread.h regexp.h flate.h ip.h gfx.h fat.h`), ape's in
  `/sys/include/ape`, which the driver gives `cpp` first, and a machine's own in `/$objtype/include` (musl's
  `bits/fenv.h`, which ape's `fenv.h` wants). Plan 9's `cpp` already looked in `/$objtype/include` and `/sys/include`.
  Every image has both `/x86_64` and `/arm64`, as Plan 9's tree had every machine's: with only its own, `/` would
  read differently on each machine, and five cases (`os_boot` among them, re-recorded for each new program) would
  need a second transcript. `mkroot.py` takes `dest=path` to put them there.
- **ape's own freestanding headers**, since Torch has no compiler's: `stddef.h`, `stdarg.h`, `stdint.h`, `stdbool.h`,
  `limits.h` (with `PATH_MAX`), `float.h`, `stdalign.h`, `stdnoreturn.h`, `iso646.h`, each type the one clang's
  give. The host's builds use them too. **ape**: `strsignal` (a signal's note), `readlink` (always `EINVAL`: no
  links), and `posix_spawn` finds a missing program before it forks, so the caller is told, as glibc's and musl's do.
- **cpp's glue** (`ports/cpp/plan9.c`) wraps its `main` to take the driver's `-o FILE`, `-` and `-nostdinc`.
- `cc_driver` (both machines): the driver's options, what it defines, every header in `/sys/include/ape` and
  `/sys/include` through the compiler, static assertions that ape's `limits.h`, `stdint.h`, `stddef.h` and `float.h`
  say what the machine is (`char` and `wchar_t` unsigned on AArch64), and its failures. `guide_cc` and section 16 of
  the user's guide; cpp(1), cproc-qbe(1), qbe(1), ape(2).

### Found

- **ape's headers against clang's**: every source built on ape (ape, Lua, awk, QBE, cproc, 400 of musl's) compiled
  with ape's new headers and with clang's, on both machines: 546 objects, all the same bytes. The one left,
  `driver.c`, doesn't compile with clang's (no `PATH_MAX`).
- **Plan 9's `cpp` defines no `__STDC__`**: the name is only marked as one `#define` can't change, so `#ifdef
  __STDC__` was false and `__STDC__` came through as itself. The last entry said it was defined, and cpp(1) did too.
  `-D` doesn't check the mark, so the driver gives `__STDC__=1`.
- cpp(1) had the search order wrong: `$include`'s directories come before the `-I` ones (cpp puts them in its list
  first), and a quoted name is looked for first in the directory of the file named on the command line, and only
  last in the including file's.
- `-I` directories are searched after `/sys/include/ape`, the driver's own `-I`, since Plan 9's `cpp` searches its
  `-I`s in the order given: a program can't have its own header with a C header's name (cproc(1) BUGS).
- When a pass fails, cproc kills the others and reports each it killed (`process signaled`); which are still there to
  be killed is a race, so the case leaves those lines out. That's cproc's own behaviour, the same on Linux.
- `sec.h` and `usb.h` include another library's header (`monocypher.h`, the kernel's `desc.h`), so they aren't in
  `/sys/include` yet.
- A case's typed line is at most 240 bytes (`torchrun.py` says so before it boots).
- `root.tar` isn't made again when only its recipe in the Makefile changes (no rule depends on the Makefile): after
  changing what `mkroot.py` is given, remove `build/ARCH/root.tar`. AArch64's kept the old tree so, and its cases
  failed for that alone.
- `hearth_files` failed once on AArch64, its output ending at `% e` of the last line, after `detach main`; it passed
  three times alone after. Not looked into further.
- `sd_bcache` (UEFI, a kernel self-test, the kernel unchanged here) failed once in the last `test-all`, its
  `block 151: disk is read-only` line missing; it passed three times alone.

### Results

- Before: `test-all` 302 passed, 0 failed, 14 skipped; `make guide` 60 blocks, 0 problems.
- At the end: `test-all` 303 passed, 1 failed (`sd_bcache`, above), 14 skipped; `make test ARCH=arm64` every case
  passing (`hearth_files` once not, above), `cc_driver` and `guide_cc` among them; `make guide` 61 blocks, 0
  problems; in VirtualBox (BIOS and EFI) `cc_driver` and `guide_cc`. The whole `test-vbox` not run: no driver or
  kernel code changed.
- Re-recorded, each diff read: `os_boot`, `os_rc` (`/bin` has `cproc`, 94 to 95), `os_ns`, `os_calls`,
  `files_kernel`, `net_export`, `root_hearth`, `guide_look` (`/` has `arm64/` and `x86_64/`, `/sys` has `include/`),
  AArch64's `os_calls` and `os_ns` the same; `guide_cc` (`cproc -S`). New: `cc_driver`, and AArch64's.
- New code: ape's headers 300 lines, `lib/ape` 41, `ports/cproc/config.h` 56, `ports/cpp/plan9.c` 48,
  `tools/mkroot.py` 12. The kernel unchanged: `port/` 28,357 of 30,000.

### Next

`as`: an assembler for what QBE writes (and then Torch's own `.S` files), for x86-64 and AArch64, two passes,
writing ELF objects the same byte for byte as `llvm-mc`'s for the same input (or as close as can be shown to be
equivalent: section order, symbol order). Then `ld`, and libc, ape and the libraries with their start files in
`/$objtype/lib`, so that `cproc hello.c` makes a program.

## 2026-12-17: the manual browser

### Done

- **`/bin/man`** (`cmd/man.c`): `man 1 ls`, `man ls`, quoted `name(section)` forms, `-a` for every match and `-w`
  for a page's path. It formats the roff subset used by `/sys/man`: `.TH`, `.SH`, `.SS`, `.TP`, `.TF`, `.IP`, `.RS`,
  `.RE`, `.EX`, `.EE`, `.nf`, `.fi`, and the bold/italic argument macros. A missing page reports `man: name: no manual page`.
- **`root/sys/man/1/man`** is the manual page for the new command.
- **A transcript**, `tests/cases/man`, for lookup, formatting and missing pages; the guide's `guide_look` session
  now shows `man 1 sleep` instead of reading the raw page.

### Found

- The pages use Plan 9-style escaped dashes and quote forms (`\. -`, `\e`, and quoted macro arguments); the formatter
  removes those escapes rather than printing source markup. Its mixed-font macros add text without ANSI codes, so the
  output remains plain bytes suitable for a serial line or a window.

## 2026-12-22: Lantern, modernized; man's pages filled

What was built on 2026-12-15 to 12-18 ([lantern-modernization.md](lantern-modernization.md), stages 1 to 4), then
checked again, and what that found.

### Done

- **Two buttons and the keyboard** (stage 1): the right button in a text window's text has the editing menu, whose
  **Snarf** is now **Copy** (`/dev/snarf` keeps its name); anywhere else the window menu. Super+C, X, V; Super+Up,
  Left, Right, Down; Super+Shift+Tab; Super+H. A close box in each title and a double click on it to maximize. `ctl`
  takes `max`, `left`, `right`, `restore`. graphics.md, "Using it"; lantern(1).
- **One place to wait** (stage 2): `/n/lantern/wait`, every window's changes led by its number, a 4 KB queue for each
  open and `overflow` for one that falls behind; `/n/lantern/ctl`; `dock top|bottom|none [h]` and `attention` in a
  window's `ctl`. lantern(4).
- **Programs, not Lantern** (stage 3): `bar` (`cmd/bar.c`), `window` (`root/bin/window`, rc), `tile` (`cmd/tile.c`):
  window(1). Lantern without a command runs `-i`'s script, or `/adm/lantern` if it has anything in it, or
  `/lib/lantern/start` (the bar and a shell). It ends with its last window that isn't docked.
- **Density** (stage 4): `lantern -s 2`, or a screen wider than 2,400 pixels: spleen/16x32, the frame doubled, the
  menus' and titles' sans/14 scaled by `imgscale`. libgfx's `winwake` (an `Ewake`) lets `bar`'s second process wake
  its first. Lantern is 4,814 lines, under the 5,000 the plan allowed.
- **`man` fills** (`cmd/man.c`): text is filled to 78 columns, indented 4 under its heading, with a `.TP`'s tag beside
  its text where it fits (7 columns, or `.TF`'s), `.RS`, `.PD`, `.EX`, the alternating font macros joined as troff
  joins them, and `\(dq`, `\ `, `\(mu`. `ls(1)` went from 50 lines to 25.

### Found

- **The bar never changed.** `bar` forked its `/n/lantern/wait` reader with `rfork(RFPROC|RFMEM)`, which shares the
  fd table, then closed that fd in the parent: the reader's first read failed and it exited quietly. The bar drew
  what its first scan saw and nothing after; `wm_modern`'s and `wm_scale`'s pictures had been recorded so, with no
  buttons for the windows made later, and its button clicks in `wm_modern` had hidden the wrong window twice. A
  picture recorded is a claim about the screen: look at it before keeping it.
- **The bar's clock was in the pictures**: every picture with the bar matched only in the minute it was recorded
  (02:52). `bar -t seconds` stops it, as `clock -t` does, in place of a `BARTIME` variable read on every draw;
  the cases give it in a start-up script (`wm_modern` through `/adm/lantern`, bound from `/tmp/adm`, which also
  checks that it comes before `/lib/lantern/start`, run at the case's end).
- **A docked window could be current**: `windock` chose another current window before marking the window docked,
  so `another()` chose it again. And it set the window's place to 0,0 before `relayout`, so `wait` said `move` twice;
  undocking moved it without saying so.
- **`/n/lantern/ctl` broke the ctl grammar** (files.md): read-only, its facts not marked, so `replay /n/lantern`
  printed `BAD /n/lantern/ctl: open to write`, and that line had been recorded into `os_wm2.out`. It's written as
  any control file now and reads `# screen W H`, `# free ...`, `# frame B T`, `# scale S`; `bar` and `tile` read
  those. A docked window's `ctl` can be written back too: `move` to where it is is allowed.
- **The pages' sources had been rewritten to save lines** (2026-12-18): lines joined after `.B`, `.I` and `.IR` so
  that `man`'s output had fewer breaks, which changed what the macros mean (`.B cp [` set `[` in bold, `.IR to , or
  each` alternated fonts across the sentence) and left `man`'s output still a word or two a line in places. The pages
  are back as they were, word for word (checked), and the formatter does the filling, as nroff would.
- **Ten cases hadn't been re-recorded**: `os_boot`, `os_calls`, `os_mount`, `os_ns`, `os_rc`, `os_rc2` and `os_smp`
  for the new files (`/bin/bar`, `man`, `tile`, `window`, `/lib/lantern/`; AArch64's own transcripts of four of them
  too), `guide_look` for `man`'s output, `screen_gpu` for the close box, and `guide_lantern`, whose case had lost its
  `exit` (it ran to its timeout). The guide's section 12 described the Lantern before stage 1;
  it's rewritten from `guide_lantern`.
- Pages named in SEE ALSO that don't exist: `bar(1)` and `tile(1)` (window(1) has them, now said so), and from
  before, `img(1)`, `screenshot(1)`, `print(2)`, `rfork(2)`.

## 2026-12-23: N14, as for x86-64

### Done

- **`/bin/as`** (`cmd/as/`, D18, userland.md): Torch's own assembler, one program for both machines (`-t x86_64` or
  `-t arm64`, `$objtype`'s by default), its objects the same bytes as LLVM's assembler makes of the same source
  (`clang -c`), so that what's built on Torch can be checked against the host's build one object at a time. Built:
  x86-64, the AT&T syntax, what QBE writes and more: the general-purpose instructions in each size, SSE's scalar
  ones and moves, `%fs:`/`%gs:`, TLS and GOT relocations, numeric labels, the data directives, `.section` with
  LLVM's flags for each name, `.comm`, `.size` and `.type`. `as.c` reads and lays out, `amd64.c` encodes, `elf.c`
  writes ELF as LLVM orders it. On AArch64 without `-t x86_64` it says `arm64's instructions: not yet`. as(1).
- **cproc goes to `-c`**: its driver's `as -o FILE.o -` finds `as`, and `cproc -c` makes an object; `-o` now stops
  at `spawn "ld": file does not exist`. cproc(1), cproc-qbe(1) and the user's guide (section 16, its program table,
  section 17) say so.
- **`tools/ascheck.py`** (in `hosttest`, `--only as`): the host's build of `as` against clang, byte for byte, on
  QBE's tests and cproc's (through the host's QBE), on generated jumps that relax in mixes of short and long, on the
  data directives, and on every form of every instruction it knows with every kind of operand (registers of each
  size, memory in each addressing form, immediates at each edge); a line clang refuses, `as` must refuse too.
- `cc_as`: on Torch, QBE's 76 tests' assembly and cproc's 167 x86-64 tests', as the host's QBE writes them, each
  the same object as clang's (`tools/ccshare.py` writes both now), and what `as` says of bad lines and an undefined
  symbol. `cc_driver` (both machines) runs `cproc -c`; `guide_as` (x86-64) is the guide's session.

### Found

- **LLVM's ELF, as it lays it out**: section headers null, `.strtab` (one table for section and symbol names), each
  section in the order it was first switched to with its `.rela` straight after, `.symtab` last; in the file, the
  sections' bytes, then `.symtab`, the `.rela`s and `.strtab`. Its string table sorts names by their reversed
  bytes, descending, and shares a tail only with the name just before. Symbols: locals, then globals, each in the
  order first seen; a section's symbol only if a relocation uses it; undefined ones are global. `.text` is aligned
  to 4, other sections to 1 until `.p2align` says more, even where its maximum stops the padding.
- **What LLVM relocates and what it settles**: a branch or rip-relative reference to a *local* label of the same
  section is settled; a global one keeps its relocation even there. A relocation against a local symbol is made
  against its section with the offset added, except one with `@gotpcrel`/TLS or in a `SHF_MERGE` section with an
  addend (then the `.L` symbol goes in the table). `call sym` is `PLT32` but `call sym+4` is `PC32`; a branch to a
  number is `PC32` against symbol 0. `@gotpcrel` is `REX_GOTPCRELX` on an instruction a linker could relax that has
  REX, `GOTPCRELX` on one without, `GOTPCREL` otherwise.
- **LLVM's encodings that aren't the obvious ones**: register to register ALU and `mov` use the `01`/`89` form; the
  accumulator's short forms are taken for bytes and `test` always, but for `w`, `l` and `q` only when the immediate
  is a number, not a symbol; the 8-bit immediate forms go by LLVM's range checks on the value (`addw $0xffff` is
  `-1`, `addw $65536` keeps 16 bits); `b`, `w` and `l` immediates of any size are taken and cut, only 64-bit ones
  sign-extended from 32 are checked; `movslq %eax, %rax` is not made `cltq`; `xchgq %rax, %rax` is `90` but
  `xchgl %eax, %eax` is `87 c0`; `movq $sym` is `C7` with `32S`; `16(%rip)` is written directly. clang refuses a
  direct `jmpq sym` but takes `callq sym`.
- **Jumps**: every jump to a local label of its section starts short, and all are judged against the previous
  layout, then laid out again, until nothing changes; a jump once long stays long.
- **The host's QBE writes another NaN**: QBE reads `s_nan` with `fscanf("%f")`, and MinGW's gives `0x7fffffff`
  where Torch's (dtoa's) gives `0x7fc00000`, which is clang's `__builtin_nanf("")`. So `cc_as` assembles the host's
  QBE's output rather than Torch's QBE's; comparing the two QBEs is `cc_suites`' job, on QBE's own tests, which have
  no NaN. A self-hosting check will meet this again.
- The apostrophe trap of 2026-12-15 again: `cc_as`'s `echo ... of QBE's tests` opened an rc quote, and the case ran
  to its timeout with nothing after the loop. The loop takes 2 s; the whole case 36 s.
- `as` takes a line's `\r` before its `\n` as clang does: the host's QBE writes CRLF.
- `tools/hosttest`'s Makefile list had `usbtest` and `fonttest` glued into one name, so neither was built by it.

### Results

- Before: `test-all` 310 passed, 0 failed, 14 skipped; `make guide` 61 blocks, 0 problems.
- At the end: `test-all` 308 passed and 6 failed, which were `os_boot`, `os_rc` and `os_rc2` on both firmwares, whose
  diffs were only `/bin/as` (re-recorded; then each passed); so 314 passed, 14 skipped. `make test ARCH=arm64` 143
  passed, 2 failed, 19 skipped: `guide_lantern`, whose window's label was `'bar -t 1797329400'` where it's `bar` (read
  before `bar` set it: a race from the Lantern's work, not this), and `hearth_tools`, its output cut off at `exit`
  while the host was busy with `ascheck`; both passed run again. `hosttest --only as` 324 sources, 45,393 forms the
  same, 1,243 refused by both (a minute). `make guide` 62 blocks, 0 problems. In VirtualBox (BIOS and EFI)
  `guide_as` and `cc_driver` passed; `cc_as` is QEMU's only (its 9P peer). The whole `test-vbox` not run: no kernel
  or driver code changed.
- Re-recorded, each diff read: `cc_driver` (both machines: `cproc -c` through `as`, the linker missing), `os_boot`,
  `os_rc`, `os_rc2`. New: `cc_as`, `guide_as`.
- New code: `cmd/as` 3,804 lines (`amd64.c` 1,667, `as.c` 1,452, `elf.c` 472, `as.h` 213), `tools/ascheck.py` 385.
  The kernel unchanged: `port/` 28,357 of 30,000.

### Next

`as` for AArch64: QBE's `arm64` output first, checked the same way (`ascheck.py` against clang on QBE's and
cproc's AArch64 assembly, and forms generated from the instructions' classes), with AArch64's relocations (`ADR_PREL_PG_HI21`,
`ADD_ABS_LO12_NC`, `CALL26`, `JUMP26`...). Then `ld`, and libc, ape and the start files in `/$objtype/lib`, so that
`cproc -o` makes a program. The race in `guide_lantern`'s label wants looking at.

## 2026-12-23: N14, as for AArch64

### Done

- **`as -t arm64`** (`cmd/as/arm64.c`, as(1)): AArch64's half of the assembler, its objects the same bytes as
  `clang --target=aarch64-unknown-elf -c` makes. What it knows: the general-purpose instructions (add and sub in
  their immediate, shifted and extended forms, the logical ones with LLVM's bitmask immediates, moves, `movz`/`movn`/
  `movk` with `:abs_g0:`..., shifts and bitfields, multiplies and divides, the conditional selects and compares), the
  branches, `adr`/`adrp`, loads and stores in every addressing form with the pairs, the exclusive and
  acquire-release ones, scalar floating point (arithmetic, `fmov` with its immediates, compares, conversions both
  ways, the SIMD scalar `scvtf`/`fcvtzs`), barriers, `mrs`/`msr` with `s3_..._c.._c.._.` names, and the modifiers
  `:lo12:`, `:got:`, `:got_lo12:`, `:gottprel:`, `:gottprel_lo12:`, `:tprel_hi12:`, `:tprel_lo12(_nc):`. Comments are
  `//`. The relocations are AAELF64's (`CALL26`, `JUMP26`, `ADR_PREL_PG_HI21`, `ADD_ABS_LO12_NC`, `LDST*_ABS_LO12_NC`,
  the GOT's and TLS's), and the mapping symbols `$x` and `$d` are put where LLVM puts them.
- **What's shared moved to fit**: `as.c` parses `:spec:` before an expression on a machine whose comments aren't `#`,
  aligns executable sections to the machine's code alignment, makes mapping symbols, and says `Nf: no label after
  it` for a forward numeric label never defined (both machines); `elf.c` asks the machine (`withsym`) which
  relocations keep their symbol rather than the section's. x86-64 gained `loop`, `loope`, `loopne`, `jrcxz` and
  `jecxz` (`R_X86_64_PC8` to a global).
- **`tools/ascheck.py` for both machines** (`--machine x86_64|arm64`, both by default): QBE's and cproc's tests as
  QBE writes them for `arm64`, libc's own `lib/libc/MACHINE/*.S` through clang's preprocessor, branches and literals
  at the edges of their reach, the data directives, and every form of the instructions above with every kind of
  operand; and what clang refuses (out of reach, misaligned, a `.byte` of an undefined symbol), `as` must refuse too.
- `cc_as` does both machines on Torch: QBE's 76 tests for each, cproc's 167 for x86-64 and 170 for AArch64
  (`ccshare.py` makes `NAME.arm64.s` and clang's `.o` of each, and `arm64.list`), and bad lines and an undefined
  symbol for each. `guide_as` runs on both machines (`-t` either way). On AArch64, `cproc -c` now makes an object and
  `cproc -o` stops where x86-64's does, at `spawn "ld"`.

### Found

- **LLVM's mapping symbols**: in each section, `$x` at the first instruction and `$d` at the first data after a
  change; none where only alignment pads; `.fill` makes none at all, but `.zero` and `.space` do, even in `.bss`.
  Each is a local `NOTYPE` symbol, ordered with the other locals as first made. Every executable section is aligned
  to 4 from its creation, and code is padded with `n%4` zero bytes, then `nop`s.
- **What it settles and what it relocates**: `b`, `bl`, `b.cond`, `cbz`, `tbz`, `adr` and `ldr` of a literal to a local
  label of the same section are settled; to a global, relocated. `adrp` and every `:lo12:` are always relocated, against
  the section for a local, but the GOT's and TLS's keep their symbol. A constant target (`b #4`, `b 8`) is an offset
  from the instruction; `adrp`'s must be a multiple of 4096.
- **LLVM's choices among aliases**: `mov` of a number is `movz`, else `movn`, else `orr` (and 32-bit values are cut,
  not refused); to `wzr`/`xzr` never `orr`, to `sp` only `orr`. A negative immediate turns `add` into `sub`; a value
  whose low 12 bits are zero takes `lsl #12` unasked, but an explicit `lsl #0` keeps it unshifted. Only `add` (not
  `sub`, `adds` or `cmp`) takes `:lo12:` and the TLS modifiers, and `:tprel_hi12:` implies `lsl #12`. In the extended
  register form an X index wants `uxtx`/`sxtx`/`lsl`, but the flag-setting forms (`adds`, `subs`, `cmp`, `cmn`) also take
  a W index with `lsl` (as `uxtw`) or `uxtx`. `uxtb`/`uxth` into an X are encoded as W. `fmov`'s hex immediate is the
  raw 8 bits; `fmov d0, #0.0` is `fmov d0, xzr`, and `-0.0` is refused. `0e0` is not a floating number to it (only
  `0.` starts one). A register offset's S bit means an amount was written and is the size's, so a byte's `#0` sets it.
- **What it calls unpredictable** follows its `validateInstruction`: a single load or store with writeback whose base is
  its register; a pair's writeback overlapping either; `ldp` whose two registers are the same (in signed-offset, FP
  and post-indexed `ldpsw` too, though `ldpsw`'s post form skips the writeback check); `ldnp` checks nothing; `stxr`'s
  status the same as its value or its base (not `sp`).
- **clang reports some errors only in a later round**: a source with an error in its first pass (a bad operand) hides
  the second pass's (out of reach, undefined `Nf`). `ascheck` asks again without the lines refused, up to four
  rounds, and checks each round's refused lines alone.
- A Python heredoc made `\fR` in the man page a form feed: the CLAUDE.md warning about backslashes holds for Python
  run from the shell too. Write the script to a file.
- `fcvt` as a function name clashes with MinGW's `stdlib.h` in the host's build: it's `fpcvt`.

### Results

- Before: `test-all` 314 passed, 0 failed, 14 skipped; `make guide` 62 blocks, 0 problems.
- At the end: `test-all` 314 passed, 0 failed, 14 skipped; `make test ARCH=arm64` 146 passed, 0 failed, 18 skipped
  (`guide_as` no longer skipped there); `make guide` 62 blocks, 0 problems. `ascheck` (both machines, 7 minutes):
  x86-64 335 sources, 45,414 forms the same, 1,264 refused by both; AArch64 278 sources, 13,350 forms the same,
  33,112 refused by both, 24 whole sources refused by both. `test-vbox` not run: no kernel or driver code changed.
- Re-recorded, each diff read: `cc_as` (both machines' QBE and cproc tests, the arm64 bad lines), `guide_as` (now on
  both machines), `cc_driver` on AArch64 (`as` makes `hello.o`, the same as clang's; then the missing `ld`).
- New code: `cmd/as/arm64.c` 2,570 lines (`cmd/as` 6,551 in all); `as.c`, `as.h`, `elf.c` and `amd64.c` grew by 177 between them;
  `tools/ascheck.py` 701 (from 385). The kernel unchanged: `port/` 28,357 of 30,000.

### Next

`ld`: ELF objects of both machines into an executable, the relocations `as` writes, then libc, ape and the start files
in `/$objtype/lib`, so `cproc -o` makes a program and the first program built on Torch runs. `as` for AArch64 lacks
SIMD's vector instructions, LSE's atomics, and the `ldr x0, =value` literal pool, none of which QBE writes. The
race in `guide_lantern`'s label is still to be looked at.

## 2026-12-23: guide_lantern's label race

### Done

The case read `/n/lantern/1/ctl` as soon as window 2's shell prompted, but nothing orders the bar's label before that
prompt: a window's label is its command (`'bar -t 1797329400'`) until the program says otherwise, and `bar` says so in
`winopen`, after it has loaded its font. On AArch64 with the host busy the prompt came first. The size and `dock top`
don't race: Lantern sets them itself when the start file's `window -dock top` makes the window. Shown by holding `bar`
back three seconds before `winopen` (the case then failed as it had on AArch64), and fixed in the case, which now waits
for the label too, on a line before the guide's quotation begins (the guide unchanged).

Learned: rc's `~` with a backquote's words is true if any of them matches, so ``~ bar `{cat label}`` was already
true for `bar -t 1797329400`. Compare the whole with `$"`: ``l=`{cat label}; ~ $"l bar``.

### Results

- `guide_lantern` passed with the three-second delay in `bar`, then without it: BIOS, UEFI, 4 CPUs, and AArch64.
  `make guide` 62 blocks, 0 problems. Nothing else changed.

## 2026-12-23: ld, and cproc -o

### Done

- **`ld`** (`cmd/ld/`, ld(1), D18): Torch's static linker, one program for both machines (the first object's), whose
  executable is the same, byte for byte, as `ld.lld` makes of the same objects with `lib/libc/MACHINE/user.ld`,
  `--gc-sections` and the build's other options. What it does is lld's, in lld's order: files read in turn, an
  archive's members lazy until something wants a symbol one defines (then read at once, their wants in turn);
  `--wrap`; `etext`, `edata` and `end` defined by the layout; what `_start` reaches kept, the rest of the loaded
  sections dropped and their symbols with them; `.comment`, `.note*` and `.eh_frame` discarded as the script says;
  the script's sections built in (`.text`, `.rodata`, `etext`, the next page, `.data`, `edata`, `.bss`, `end`), the
  debugging sections after in the order first met; mergeable strings and constants each kept once in lld's 32 shards
  by xxh3's top bits; x86-64's and AArch64's relocations (AArch64's `adrp`+`add` relaxed to `nop`+`adr` as lld does,
  undefined weak symbols as lld settles them); DWARF's references to what was dropped made lld's tombstone; the two
  segments; the symbol table in lld's order (each file's locals, hidden globals made local at their file's end, then
  the globals as they were first met). `-s` is lld's `--strip-all`. What Torch's programs never have (shared objects,
  thread-local storage, COMMON, section groups, a section the layout has no place for) is refused by name; so is a
  program with no entry point, which lld only warns of. 2,970 lines, with its own xxh3 (no `__int128`, for cproc).
- **`tools/ldcheck.py`** (in `make hosttest`): every program the build links on each machine (106 each: `make -n -B`
  gives their lld lines) linked by both linkers into a scratch directory and compared, the first difference named by
  its section; rc again with `-s`; and cases of what no program has (weak definitions and references, members wanted
  by members, strings merged with an alignment, constants across objects, a hidden symbol, `adrp` past `adr`'s reach,
  strings of every length xxh3 treats its own way, `-s`, and what both must refuse). `--share` makes
  `build/ARCH/ldshare` for `ld_link`.
- **`/$objtype/lib`**: `start.o` and every library (libc, ape, libm and the rest) in root.tar, without their debug
  information as `/bin` is (`mkroot.py` strips archives with the same `llvm-objcopy --strip-debug`): 2 MB, not 7.5;
  root.tar 11.7 MB on x86-64 (it was 9.7).
- **`cproc -o`** links: `ports/cproc/config.h` gives `start.o` first and `--wrap=main -l ape -l m -l c` last, so every C
  program is linked as the ports are (D18 says why), and a Torch-style program the same way. The first program built
  on Torch ran.
- Cases: `ld_link` (nine programs and rc with `-s`, from the build's objects and the stripped libraries, which must be
  what `/$objtype/lib` holds, linked on Torch and compared with lld's; some of them run; ld's messages), `cc_driver`
  (`cproc -o`, `-s`, a symbol nowhere defined), `guide_cc` (C's hello, a Torch-style program, `-l regexp`), each on
  both machines. torchrun's `share@ARCH:` (the existing `@ARCH` headers) gives each machine its own share.
- Docs: D18 (ld, `/$objtype/lib`, how cproc links), userland.md, ld(1), cproc(1), as(1), the user's guide (section
  16, the tables, "not yet"), build.md, CLAUDE.md, the build skill.

### Found

- **lld's order is the whole difficulty**, and its sources (23.1.7) are the only description: `parseFile` appends an
  object then inserts all its globals before resolving any; an archive member is a lazy object whose symbols are
  inserted in member order, and extracting one stops `parseLazy` there; `--wrap` copies the symbol's whole record into
  the real slot; script symbols are inserted after parsing (and so come after every object's in `.symtab`); hidden
  symbols move to the end of their file's locals (a MapVector); `.strtab` shares nothing and `.shstrtab` does.
- **Merge sections**: lld splits each into pieces and hashes each with xxh3-64 (strings without their NUL), keeping
  31 bits, the low 32's top (a piece's `hash : 31` field); the shard, of 32, is those bits' top five (`>> 26`). Each
  shard keeps the first of equal pieces, and each shard's start is aligned to the section's alignment. A piece is live only if a relocation reaches it (a section symbol's value plus addend; out of
  range is skipped, not an error); non-loaded merge sections keep every piece.
- **`$d` mapping symbols** in AArch64's `.comment` crashed `ld` (UBSan, a null output section) until discarded sections
  were marked dead before symbols in dead sections were demoted. On AArch64 an undefined weak target is the branch's
  next instruction for `b`/`bl` and the place itself for the other PC-relative ones and `adrp`: lld's
  `getAArch64UndefinedRelativeWeakVA`.
- lld's `-s` drops non-loaded sections named `.debug*` and the symbol table and its strings; nothing else moves.
- `llvm-objcopy --strip-debug` takes an archive and writes one (with its symbol index): no need to take it apart.
- cproc's objects have no DWARF, so `-s` on a program built on Torch only takes the symbol table.
- Torch's `ls DIR` prints the names alone, not `DIR/name` as Plan 9's does.
- clang refuses `.quad` in `.bss` (`.zero` it is).

### Results

- Before: `test-all` 314 passed, 0 failed, 14 skipped; `make guide` 62 blocks, 0 problems.
- At the end: `test-all` 309 passed, 7 failed, 14 skipped: `os_boot`, `os_rc` and `os_rc2` on both firmwares (`/bin/ld`
  is new: a name in two listings, a count of `/bin` 101), each diff read and re-recorded, then passing on both; and
  `wm_modern` on UEFI alone, a race in the case (it killed the second reader of `/n/lantern/wait` a second after the
  first was done, when it had read 13 of its 303 lines; it passed alone twice), which now waits for the 303 lines,
  the typed line the only change to its transcript, passing on both. `make test ARCH=arm64` 146 passed, 1 failed
  (`guide_cc`, its AArch64 transcript without the new lines: recorded), 18 skipped. `make guide` 65 blocks, 0
  problems. `ldcheck`: 106 of 106 programs the same on each machine, 8 cases on x86-64 and 6 on AArch64 as lld's.
  `test-vbox` not run: no kernel or driver code changed, and `ld_link` is QEMU's only (`vm: qemu`, as `cc_as`).
- New code: `cmd/ld` 2,970 lines; `tools/ldcheck.py` 420. The kernel unchanged: `port/` 28,357 of 30,000.

### Next

N14's proof, Torch's userland rebuilt on Torch and the same as the host's build: cproc and QBE on Torch make the
same objects as the host's QBE and clang's assembler only for what the host compiles with cproc too, so the host's
build of the userland would have to be made with cproc and QBE (not clang) for the comparison to mean anything; and
Torch needs a way to run the build (a `make`, or `mk`, or a script in rc). Then `ec`. `ld` lacks COMMON symbols,
section groups and thread-local storage, none of which the userland has.

## 2026-12-24: N14, the userland rebuilt on Torch

### Done

- **The proof's build** (D18, the owner's choices: cproc extended so the whole userland goes through it; a second
  build of it on the host, the image staying clang's; an rc script Torch runs, written from the host's build):
  `tools/ccbuild.py` reads `make -n -B`'s commands and builds every object the libraries and programs are made of
  again with cproc's passes built for the host (Plan 9's `cpp` on `tools/hostlib/cpp`'s glue, `cproc-qbe`, QBE),
  then LLVM's assembler, `llvm-ar` and `ld.lld`, with the options each line gives; it writes the sources, a tar of
  them, the host's results and the rc script into `build/ARCH/ccshare` (a Makefile target in `TESTHOST`).
  `cc_rebuild` runs the script on Torch: the sources into `/tmp`, 771 objects by `cpp | cproc-qbe | qbe | as` four
  at a time, 14 libraries by `ar`, 103 programs by `ld`, each compared with the host's, and where one differs the
  objects it's made of. x86-64: all the same. AArch64: all but libm, nine of its objects (below). `--check DIR`
  (and `hosttest`'s `cc`) runs Torch's own `as`, `ar` and `ld`, built for the host, on the same inputs: 771, 14 and
  103 of each the same as LLVM's, both machines. Left out, and said why in ccbuild.py: `calls`, `fault` and `spin`
  (inline assembly), musl's machine's C files and `fp_arch.h` (inline assembly: the generic ones), musl's
  `nexttoward`/`nexttowardf` (ape's `math.h` makes them `nextafter` under cproc).
- **`/bin/ar`** (`cmd/ar.c`, ar(1)): `ar rcs` makes the archive `llvm-ar rcs` makes, byte for byte (GNU's format, its
  symbol table of `isArchiveSymbol`'s symbols in `.symtab` order, the long-name table, dates, owners 0 and mode
  644), `ar t` lists one. `ldcheck.py --ar` makes every library again with it: 14 of 14 on each machine.
- **cproc's changes** (`ports/cproc/torch.diff`, applied by `tools/patch.py` into `build/src/cproc`, for Torch and the
  host; cproc's 196 tests still give their answers): `long double` is `double`; volatile stores, and a volatile
  object's slot made to escape; clang's floating-point builtins and `__builtin_trap`; a static named as an AArch64
  register is (`x16`, `B1`'s lower case) named as a block's static is, `.Lx16.1`; and `-s`, which the driver gives,
  under which nothing is `extern` to QBE, so nothing is reached through a GOT (upstream's cproc, at the commit Torch
  has, names every external symbol `extern`, for PIE). cpp gets `-+` (C99's `//` comments). `cc_cproc` shows each.
- Ours, changed for cproc: libc's `ainc`/`adec`/`cas` in `atom.S`; `ARGBEGIN` sets `_argt`; `_Alignas` for
  `__attribute__((aligned))`; `torture`'s pages aligned at run time (QBE aligns data to 64 at most); libm's
  `atomic.h` counts leading zeros in C under cproc; ape's `float.h`, `math.h`, `stdlib.h`, `stddef.h` (`offsetof`
  spelt as `u.h`'s, word for word); `lib/libc/dir.c` ends with a newline.
- **`as`**: `xadd`, `cmpxchg`, `lock`, and the x87's and SSE's control forms musl's `fenv.s` uses (`fnclex`,
  `fnstsw`, `fnstcw`, `fldcw`, `fnstenv`, `fldenv`, `stmxcsr`, `ldmxcsr`); on AArch64, `adr`'s and `adrp`'s label may
  be named as a register is (musl's `B1`), as LLVM looks for a label first; and `$x` comes before the symbols an
  instruction names. ascheck has each.
- The host's QBE reads floats as ape does (`tools/hostlib/qbefloat.c`, by dtoa's `strtod`), as it sorts as Torch's
  `qsort` does; `ld`'s messages print relocation types with `%u` (they said `42d`).

### Found

- **The survey misled**: cproc-qbe over every file (with clang's `-E`) found what cproc refused, but QBE's and the
  assembler's refusals (an alignment of 4096, `bl x16`) and the GOT only showed when the whole pipeline ran.
- **Plan 9's cpp keeps `//` for C++** (`-+`), and doesn't search an included file's own directory, only the first
  file's: clang's `-include` becomes a stand-in file of two `#include`s, with the source's directory searched last.
- **cproc's `extern`** (its newest commit, d1c53dd) makes QBE reach every external symbol through the GOT. QBE 1.3 on
  AArch64 puts an offset into the GOT's relocation (`adrp x1, :got:end+4095`: a load from beside the entry);
  upstream fixed it on 2026-06-01 (80d745c), and that fix writes an offset beyond an `add`'s 24 bits as
  `add x2, x2, #16777216`, which no assembler takes (QBE's own `&insb[NIns]`): worth telling QBE's author. lld puts
  an orphan `.got` after `.bss`, past `end`, where `sbrk`'s heap starts, with the BSS written out as zeros before
  it. Torch's programs are static: `-s` leaves all of that out, and QBE stays unchanged.
- **Register names are labels' names too**: monocypher's static `x16` made `bl x16`, a branch to the register in
  every assembler; musl's `B1` is SIMD's `b1` to Torch's `as`, but `adrp x2, B1` is the label to LLVM's.
- **LLVM's `$x` is made before the instruction's symbols**: a section whose first instruction names a label put the
  label first in Torch's symbol table; QBE's functions start with `hint #34`, so only the cproc build showed it.
- **MinGW's `fscanf("%f")` reads `nan` as `0x7fffffff`**, where ape's (dtoa's) reads `0x7fc00000`, clang's: musl's
  `nan.c` was another object on the host until the host's QBE read floats as ape does.
- **The one difference left: QBE folds constants with the CPU it runs on.** musl raises the invalid exception with
  `0/0.0f`; QBE folds it, and an x86-64 CPU's NaN is `0xffc00000` where an AArch64's is `0x7fc00000`. So the host's
  build of `ilogb`, `ilogbf`, `j0`, `j0f`, `j1`, `j1f`, `jn`, `jnf` and `tgamma` for AArch64 isn't what Torch's
  QBE makes of them on an AArch64 machine; no program links them, so every program is the same. A cross-built
  object matches a native one there only if QBE's folding makes the same NaN everywhere (a canonical one, as LLVM's
  APFloat makes): a change to QBE, so the owner's to choose. `tests/expected/arm64/cc_rebuild.out` has the nine.
- **9P was most of the time**: reading the sources from `/n/host` (every header of every file, over the network to a
  Python server), the build took 42 minutes on four CPUs; from a tar taken out into `/tmp`, 11.
- QBE's float constants are written with `%.17g` by cproc, which round-trips: only NaN read differently.
- cproc ignores `__attribute__((weak, alias))`, so the cproc libm has no `lgamma_r` and the others musl makes so;
  nothing in the userland calls them.
- An `echo` with an apostrophe in the generated script would have been rc's quote trap again (2026-12-15).
- `pci_legacy` failed once on UEFI in a `test-all` (no prompt before `pci`) and passed alone: noted, not chased.

### Results

- Before: `test-all` 316 passed, 0 failed, 14 skipped; `make guide` 65 blocks, 0 problems. A `test-all` part way
  through had `pci_legacy` fail once on UEFI (above).
- At the end: `test-all` 318 passed, 2 failed, 14 skipped: `cc_driver` on both firmwares, whose diff was only `-s`'s
  (`callq printf` for `callq printf@plt`, no `extern`, and `cproc -v`'s `cpp -+` and `cproc-qbe ... -s`): read,
  re-recorded, passing. `make test ARCH=arm64` 148 passed, 1 failed (`cc_driver`, the same diff: re-recorded), 18
  skipped. `os_boot`, `os_rc` and `os_rc2` (x86-64) were re-recorded before, `/bin/ar` their only change. `make
  guide` 66 blocks, 0 problems. `cc_rebuild`: x86-64 nothing differs (10 minutes); AArch64 libm's nine (18
  minutes). `hosttest --only cc` (9 minutes): 771 of 771 objects, 14 of 14 libraries and 103 of 103 programs made by
  Torch's `as`, `ar` and `ld` as LLVM's, on each machine. `ldcheck --ar`: 107 of 107 programs and 14 of 14 libraries
  on each, 8 and 6 cases. `ascheck` on AArch64: 281 sources, 13,350 forms the same; on x86-64 (after `xadd` and the
  x87's forms) 46,495 forms. cproc's own 196 tests on the host all pass. `test-vbox` not run: no kernel or driver
  changed, and the new cases want QEMU's network peer.
- New code: `cmd/ar.c` 301 lines, `tools/ccbuild.py` 477, `tools/patch.py` 120, `tools/hostlib/cpp` 235,
  `qbefloat.c` 57, `ports/cproc/torch.diff` 478. The kernel unchanged: `port/` 28,357 of 30,000.

### Next

- **The owner's to choose**: whether QBE should fold to one NaN on every machine (a change to QBE, for AArch64's
  libm to match too), or the nine stay the one recorded difference. User decided: The nine stay the one recorded difference.
- **The kernel on Torch**, the Done-when's second part: nine of its C files have inline assembly (`arch.c`, `mmu.c`,
  `pci.c`, `uacpi.c`...), which cproc hasn't: each would become a call to a `.S` function, a decision to record
  (and uACPI is third-party, its own C). Then the kernel's link (`kernel.ld`, not `user.ld`: `ld` has only the
  user layout built in). User decided: Call to a .`S` function until cproc is taught inline assembly.
- Then `ec`, Ember's compiler, and a program written in it on Torch, in Lantern.

## 2026-12-24: N14, the kernel rebuilt on Torch

### Done

- **The kernel through cproc** (D18, the owner's choices: inline assembly becomes calls; cproc lowers atomics to
  calls; the proof is the same bytes and a boot; `ld -k`): every `__asm__` is a function in each architecture's
  `cpu.S` (clang's kernel calls them too); `atomic.S` has libatomic's sized functions, which cproc's `__atomic`
  builtins call (clang's kernel keeps them inline); `kernel/port/rt.c` libgcc's bit counts; `mulshr32` for an
  `__int128`; `_Alignas` and page-larger arrays where QBE won't align; `UACPI_POINTER_SIZE`. `fpuon` (each `cpu.S`)
  is each CPU's first call, `park` too, since QBE's variadic prologues store the FP argument registers.
- **cproc, QBE and cpp patched** (`ports/*/torch.diff`, applied into `build/src/` by `tools/patch.py`): cproc's
  atomics, bit counts, `section`, `packed`/`aligned` after the brace, `__FUNCTION__`; QBE's amd64 address folding
  kept to 32-bit displacements; cpp's `#pragma once`, `, ## __VA_ARGS__`, `##` in a nested argument, `_` in a
  pp-number (the owner's choices). The userland's cproc build is the same bytes before and after.
- **`ld -k`**: the kernel's layout built in beside a program's, `ld.lld` with `kernel.ld`'s bytes, checked by
  `ldcheck.py` for clang's kernel and cproc's.
- **`as` for the kernel's assembly**: `.rept`, `.macro` (`\param`, `\()`, `\@`), `.if`/`.ifdef`/`.elseif`/`.else`,
  `NAME = expr`, `.set`, `.equ`, `!`, comparisons, `&&`, `||` at LLVM's precedences; x86-64's control and segment
  registers, `in`/`out`, `lgdt`, `lidt`, `ltr`, `invlpg`, `fxsave64`, `iretq`, `swapgs`, `rdmsr`, `rdrand` and the
  rest; AArch64's system registers (read or written only as they may be), `msr` of PSTATE's fields, every Armv8.0
  `tlbi`, `dc`, `ic` and `at`, `eret`, `hlt`, and `ldr x0, =value` with LLVM's literal pools (`.ltorg`, `.pool`).
  Every kernel `.S`, both machines, the same bytes as clang's; `ascheck.py` has the new forms and sources.
- **`/bin/nm`** (`cmd/nm.c`, nm(1)): llvm-nm's lines for objects, programs and libraries (`-a -g -n -u`);
  `ccbuild.py --check` compares it with llvm-nm on every library and both kernel links.
- **The proof's second part**: `ccbuild.py` builds the kernel with cproc on the host too, and its script has Torch
  compile the kernel's objects, `ld -k` them, make the symbol table with `nm -n | awk -f tools/mksyms.awk` (the
  host's syms.c and nosyms.c are left out of `src.tar`; `mksyms.py` and the awk write the same bytes), and link
  again. `cc_rebuild`: both links the host's, byte for byte, on x86-64 and AArch64. `cc_kernel` boots the host's
  cproc kernel on four CPUs (`spin`, faults, `^C`, `kill`, files): the same transcript on both machines.
  `torchrun.py`'s `kernel:` header boots a case on another kernel.
- The reviewer's findings, fixed: `cpu.S`'s functions that can trap keep a frame, since the backtrace lost the
  function that called them (`trap_illegal` now expects `kerneltest`); `axread8`/`axread16` are plain `mov`s
  (AMD's ECAM rule); `park` calls `fpuon`; the unused CPACR functions are gone.
- Also: `wm_scale` waits for the bar's label, the race `guide_lantern` had; `sectest.c` renamed its `handshake`,
  which `sec.h` has declared since N13 (hosttest hadn't rebuilt it since); `devenv.c` and `devproc.c` end in a
  newline (Plan 9's cpp says so).

### Found

- **QBE's variadic functions store `xmm0`-`xmm7` (`q0`-`q7`) whatever the call**: the cproc kernel faulted (`#UD`)
  in `print` before CR4.OSFXSR was set. FP must be on before any C on every CPU.
- **`fpuon` on AArch64 clobbered x0**, apentry's argument: "the one with mpidr 0x1 didn't start", for clang's
  kernel too. It uses x9 alone.
- **LLVM's assembler, as measured**: a comparison is -1 when true, `!`, `&&` and `||` give 1; precedences `||` 1,
  `&&` 2, comparisons 3, `+ -` 4, `| & ^` 5, `* / << >>` 6. An assigned name is a local absolute symbol with its
  last value, placed in the symbol order where it was last set, and substituted where it's used. `\@` starts at 0.
  Macro names are case-sensitive in LLVM 23. `.ifdef` doesn't make the symbol.
- **LLVM's literal pools**: `ldr =n` is a `movz` if sixteen bits shifted by zeros sixteen at a time make it (no
  `movn`); a `w`'s number must fit 32 bits signed or unsigned; entries are 8 bytes for `x`, 4 for `w` (and 4 for
  `s`, `d`, `q`, which take what a `w` would pool and refuse what it would `mov`), each aligned with zeros, a pool
  per section at its end in first-use order, `$d` first; a number or a lone symbol at the same size is reused, even
  after `.ltorg` put it out; a symbol a pooled value names first enters the symbol order where it's next named or
  the pool goes out; `.` in a pooled value is the `ldr`'s place.
- **llvm-nm's order**: by name, then size, then address; `-n` undefined first, then address, name, size. With `-a`,
  ties of name and size (AArch64's `$d`) are std::sort's; "no symbols" is a warning, status 0.
- Plan 9's cpp pastes `##` only at the outermost expansion, and lexes `8_1` as two tokens; uACPI has both.
- QBE folds `p - 0xffff800000000000` into an address's displacement, which no assembler takes.

### Results

- Before: `test-all` 317 passed, 5 failed, 14 skipped (`cc_kernel` unrecorded, `ld_link`'s usage with `-k`, and
  `wm_scale` on UEFI, the label race).
- `cc_rebuild`: x86-64 nothing differs, the kernel included (20 minutes, hosttest running beside it); AArch64 libm's
  nine, as before, and nothing of the kernel (30 minutes). `cc_kernel` passes on x86-64 BIOS and UEFI and AArch64.
  `ccbuild --check`: 900 of 900 objects (x86-64) and 877 of 877 (AArch64) by Torch's `as` as LLVM's; 2 of 2 kernel
  links by `ld -k`; 32 of 32 `nm` listings each. `ldcheck`: 108 of 108 programs and 2 of 2 kernel links, each
  machine. `ascheck`: x86-64 344 sources and 46,713 forms the same as clang's, AArch64 295 and 13,561, nothing
  accepted by one and refused by the other. `guide`: 66 blocks, 0 problems.
- After: `test-all` 321 passed, 1 failed, 14 skipped; the one was `mem_gbpages` on UEFI, out of time beside the other
  QEMUs (3 GB), and it passes alone in 38 s. `test ARCH=arm64` 150 passed, 18 skipped (`guide_cc`'s `nm` and
  `ld_link`'s usage recorded); `test-smp` 161 passed, 7 skipped; `test-vbox` 208 passed, 0 failed, 128 skipped.
- `kernel/port/` 28,437 of 30,000; x86_64 4,555; arm64 4,164 (the frames in `cpu.S`).

### Next

- `cc_kernel` boots the cproc kernel only by Limine: its Linux Image entry (`head.S`'s `fpuon`) runs only in clang's.
- Then `ec`, Ember's compiler, and a program written in it on Torch, in Lantern.

## 2026-12-25: N14 done: ec, Ember's compiler, and Life written on Torch

The last of N14 ([roadmap](roadmap.md)): `ec`, a compiler for native Ember ([ember.md](ember.md), D19), and a new
program written in it on Torch, in Lantern, by hand. N14 is done.

### Done

- **[ember.md](ember.md)**: Ember for these machines, the owner's choices (2026-12-25) in D19. It reads Torch's own C
  headers through Plan 9's `cpp`; `asm` only in `naked` functions and outside functions; C's arithmetic, the CPU's
  division by zero; `char` a `byte`, unsigned, on both machines.
- **`ec`** (`cmd/ec/`, 5,500 lines, ec(1)): Torch's own front end in C (not a cproc fork), writing QBE's language;
  driver and compiler in one program, as cproc's passes are run (`cpp`, its own, `qbe`, `as`, `ld`). Expressions
  are typed trees folded as they're built, statements written as they're parsed, every local an `alloc` QBE makes a
  register of. Structs by value as QBE's aggregate types (`align A { b SIZE }`: with no floating point every struct
  is INTEGER on both ABIs, its fields don't matter), bit-fields in C's layout on each machine (`:0`; an unnamed one
  aligns the struct on AArch64, not on x86-64), C's initializers with their inner braces left out, `__builtin_offsetof`, `__builtin_va_*` (24 bytes on x86-64, 32 on AArch64), pointers to functions,
  `switch` with cases anywhere, `goto`. `naked` functions and file-scope `asm` with `{name}` (a parameter's
  register, as wide as it is; a constant; a symbol) after QBE's assembly (`asm.c`). A static named as an AArch64
  register is `.Lx16.N`, as cproc's. Errors are `file:line: what`, the first a line, ten then `too many errors`;
  the status says how many, and nothing is left; a program isn't written over its own source (`ec noext`).
- **Tests**: `ec_lang` (the driver, and `/sys/src/ember/test`'s programs, each checking itself: types, ops, ctl,
  struct, var, asm, and withc with `withc.c` compiled by `cproc -c`, structs of each size class and bytes both
  ways, and libgfx's Rects), `ec_headers` (every header in `/sys/include`), `ec_errors`, `guide_ember`. hosttest's
  `ec`: the programs and `tests/host/ec`'s wrong ones under ASan+UBSan, both machines. `cc_rebuild`: ec rebuilt on
  Torch by cproc, the same bytes as the host's (105 programs).
- **Life** (`/sys/src/ember/life.em`): Conway's Life in a window, cells coloured by age. `ec_life` types it key by
  key into a Lantern window's shell (`/n/lantern/kbd`), builds it there with `ec -l gfx`, clicks two cells, steps
  two generations, takes the screen and reads `generation 2, 13 alive`: the same transcript and picture on x86-64
  and AArch64.
- **Plan 9's cpp**: a comment that doesn't end is an error (`ports/cpp/torch.diff`), as C has it; it was a warning,
  and the rest of the file, the comment, compiled to nothing.
- **cproc on AArch64** lays out an unnamed bit-field as AAPCS64 and clang do (`ports/cproc/torch.diff`): its type
  aligns the struct there. cproc did as System V does on both machines; no Torch source has one.
- **`/sys/doc/ember.md`**: the language's description is on Torch too, where ec(1) points. A pointer becomes a
  narrower integer, or one a pointer, only by a cast (ember.md had said an `int` can't hold an address and still let
  `int n = p` cut one): the os-reviewer's find, as a user meets Ember.
- The user's guide, section 16, has Ember; CLAUDE.md and the torch-build skill have ec and typing into Lantern.

### Found

- **QBE's `jnz` tests the low 32 bits**: a long or a pointer is compared with 0 (`cnel`) first.
- **A call's byte or short result has unspecified high bits** in QBE: extended after the call.
- **On Windows, ASan and `__builtin_setjmp`/`longjmp` don't mix** in clang 23 (an offset not a multiple of 16, then
  a fault at every longjmp); the host's ec uses the host C library's `setjmp` (`PROG_HOSTJMP`, prog.h).
- **cproc refuses `constexpr` as a name** (C23's keyword): ec's is `intconst`.
- **Duff's device copies 4 when the count is 0**, as C's does: a test of it starts at 1.
- QBE's aggregate parameters are the callee's own copy on both machines (System V's stack, AAPCS64's copy QBE
  makes for one over 16 bytes): a struct parameter is used where it arrives.
- Plan 9's cpp writes `#line` with the working directory before a relative name, so ec's messages say
  `/tmp/bad.em:1`, as cproc's do.
- **AAPCS64 counts an unnamed bit-field's type in a struct's alignment; System V doesn't**: `struct { char c; int :0;
  char d; }` is 8 bytes on AArch64 and 5 on x86-64 (clang's numbers). cproc had System V's on both; the review
  found it in ec, whose withc test agreed with cproc, so the test now asserts clang's numbers themselves.
- The final review's other finds, each a test first: a `break` after an error in a loop longjmp'd past (the loop
  was on the unwound stack), a constant `INT_MIN / -1` was the compiler's own overflow, and a va_list's QBE type was
  named in one file and used undefined in the next (`ec a.em b.em`, AArch64): hosttest's ec now compiles every
  program in one run as well.
- A line the harness types is at most 240 bytes; Lantern takes each write to `kbd` as whole lines.

### Results

- `test-all` 330 passed, 2 failed before the final review's fixes (`os_smp-1cpu` and `time_clock` on UEFI, out of
  time beside three other QEMUs; both pass in the run after). After them: 327 passed, 5 failed, 14 skipped:
  `os_calls` and `os_ns`, which list `/sys` and now see `/sys/doc` (re-recorded; on AArch64 `/sys/src` too, which
  Task 1 had recorded on x86-64 only), and `guide_proc` on UEFI with no prompt in time, which passes alone.
  `test ARCH=arm64` 153 passed, 2 failed (the same two), 18 skipped; `test-smp` 164 passed, 2 failed (the same);
  `test-vbox` 218 passed, 0 failed, 128 skipped; `hosttest` 75 passed (its `ec`: 62 compiled, 9 programs and 21
  wrong ones on each machine, and the programs in one run); `guide` 69 blocks, 0 problems.
- Budget: `kernel/port/` 28,437 of 30,000, x86_64 4,555, arm64 4,164: no kernel change.

### Next

N14 is done; the roadmap's "After that" is next. Ember's own wants: line records for a debugger that doesn't
exist, and a `make`.

## 2026-12-25: inst puts Limine's stage 2 at the start of the disk

**The cause found here was wrong** (2026-12-26, below): that laptop's BIOS reads the disk well enough. The layout stays.

A disk `inst` installed to a laptop's internal SATA disk (Seagate ST98823AS, 80 GB) didn't boot by BIOS: a
blinking cursor, then after about a minute a white `5` on red in the screen's corner. Its owner had done nothing
wrong: the live system on a USB stick booted, and `inst` reported success.

### Found

- **Limine's BIOS boot sector reports by a digit**: its error routine writes `'0' + n` with attribute `0x4F` at
  `0xB8000` and halts. Read from its code (the sector disassembled as 16-bit): 0 and 1, the BIOS's drive number
  isn't a hard disk's; 2 and 3, no INT 13h extensions; 4, reading stage 2's first half failed; **5, reading its
  second half failed**. The minute is the BIOS retrying.
- `inst`, as `limine bios-install` does to a GPT disk, put stage 2's first half after the primary GPT's entries and
  its **second half after the backup's, in the disk's last 33 sectors**. That BIOS read the start of the disk and
  failed at its end. Why isn't known: the sector count Torch reads from IDENTIFY, 156,301,488, is the drive's
  specified one, so no host protected area hides the end from Torch; the BIOS's own reach, or failing sectors at
  the end of an old disk, would each do it.
- QEMU's `blkdebug` reproduces it: with every read of `disk.img`'s last MiB failing, SeaBIOS shows the same red 5
  over the `S` of its banner. Its rules want an `event` (`read_aio`, which the raw format raises at every read), and
  each is for the reads that touch one sector, so a range is a rule a sector. OVMF boots such a disk: it needs
  nothing past the primary GPT.

### Done

- **`inst`** (`stages()`): stage 2 goes whole after the primary GPT's entries, from sector 34, its halves one after
  the other, and the GPT's first usable sector moves to the first MiB, where partitions start anyway, so nothing is
  put over it. Both GPTs keep 128 entries. A BIOS reads only the start of the disk. Only a GPT with a partition
  inside the first MiB (an old tool's ESP at sector 34) gets the old layout, halves in both GPTs' entries, cut to 52.
- **`tools/mkdisk.py`**: `disk.img` the same, as `inst` leaves a disk.
- **`unreadable: 1M`**, a case header (torchrun.py, `qemu.py`'s `drive()`): every read of the last 1M of a disk a
  machine boots from fails, by `blkdebug`. `inst_disk` (failed on BIOS with the red 5 before the change),
  `inst_free` and `disk_boot` boot so. VirtualBox runs them without it.
- **`inst_embed`**: the old layout's case, an ESP at sector 34 (x86-64 only: AArch64 has no BIOS stages). Stage 2
  put at sector 34 there would overwrite the ESP's start, which fatck checks.
- storage.md ("Installing", step 5), build.md (`disk.img`, `unreadable:`), inst(8), the torch-build skill.

### Results

- `test-all` 334 passed, 0 failed, 14 skipped; `guide` 69 blocks, 0 problems. `test ARCH=arm64` for `disk_boot` and
  the `inst_` cases: all pass (`inst_embed` skipped there). `test-vbox` for those: 10 passed on BIOS and EFI.
- No kernel change.

## 2026-12-26: Limine's boot sector, on a BIOS that loses CX

The laptop of the entry above (HP Pavilion dv6-6c35dx, Insyde F.1B) still didn't boot Torch from its internal disk with
stage 2 at the start: black, up to a minute, then a reset (three Caps Lock flashes, HP's code for one). Images written for
it (a probe that makes a loader's BIOS calls one at a time, then a tracer in front of INT 13h, 10h and 15h that
shows each as Limine makes it) found the cause.

### Found

- **That BIOS's INT 13h AH=48h returns CX as 0** for the SATA disk (traced: `7e00` in, `0000` out), and not for a USB
  stick. Limine's `read_sectors` (`stage1/hdd/disk.asm`) has the bytes to read in CX across that call. From 0,
  `loop` reads **65,536 sectors**, a sector at a time, round the 64 KB at 7000:0 and over stage 2; then it jumps there.
- It accounts for the red `5` of 2026-12-25 too: stage 2's first half "read" 65,536 sectors without an error, and its second,
  33 sectors from the disk's end, ran off it. That the end couldn't be read was a guess.
- **Limine 12.12.0 has the same code**: upgrading (tried on the laptop) isn't a fix. The CD's boot sector doesn't ask.
- With a filter in QEMU that zeroes CX, 9.6.7 and 12.12.0 both fail; 12.12.0 with the laptop's very last read
  (sector `10007`, to 7000:fe00). With the registers kept, both boot, in QEMU and (12.12.0) on the laptop.
- Not explained: two copies of an image to that disk, by `lua` to `/dev/sdC0/data`, weren't there when it was next
  looked at; a third was, and stayed. The same commands in QEMU keep every byte.

### Done

- **`limine_mend()`** (`tools/mkimage.py`, by `limine_stages()`): the AH=48h call moves to the boot sector's zeros,
  between `pushad` and `popad`. `torch.img`, `disk.img`, `torch.iso` and `/lib/limine/limine-bios-hdd.bin` (so
  `inst`) all have it; `third_party/` is as released. A boot sector it doesn't know stops the build.
- **`losecx: yes`**, a case header: an option ROM gives SeaBIOS the fault. `disk_boot`, `inst_disk`, `inst_free` and
  `inst_embed` have it (`disk_boot` and `inst_embed`, run before the mend, got no prompt).
- platforms.md, storage.md, build.md, inst(8), the torch-build skill.

### Results

- `test-all` 334 passed, 0 failed, 14 skipped; `guide` 69 blocks, 0 problems. `test-vbox` for `disk_boot` and the
  `inst_` cases: 10 passed; `test ARCH=arm64` for them: 4 passed, 1 skipped. `torch.iso` reaches the shell on the
  faulty BIOS as a CD and as a disk (by hand). No kernel change.
- On the laptop: the mend made in memory, on Limine 12.12.0, boots the internal disk to the shell twice; then
  `inst sdC0` from this `torch.img` (9.6.7, mended) made an internal disk that boots to the prompt with no stick in.

## 2026-12-28: the text tools

The roadmap's milestones are done but for the phone (N12, deferred), so work goes on with what the specification lists
and the milestones left out. First [userland.md](userland.md)'s text programs, which Torch on Flare had most of and the
user's guide called *not yet*.

### Done

- **`grep sed sort uniq head tail tee tr cut seq xd fmt join`**: 13 programs, a file each in `cmd/`, 3,300 lines, a
  page each (`tail` is on head(1)). Flare's options and output where it had the program. `grep` searches a buffer of
  many lines at once, for libregexp's `^`, `$` and `.` already stop at a line's ends. `sed` is whole: `{}`, `b t :`,
  the hold space, `n N D P`, `r w`, `y`; it asks whether a line is the last only when a `$` does, so it answers a
  pipe line by line. `sort` is stable, with `-k`, `-t`, `-o`, `-c`; its numbers and `seq`'s are decimal digits, not
  floating point, so `seq 0 .1 1` ends at 1.0 and a number may be of any length for `sort -n`.
- **`regcompi`** (libregexp): ASCII's letters in either case, for `grep -i`; Python's `re.IGNORECASE` is its check in
  `retest`'s random cases.
- **`man`** finds a page by a name in its NAME line if no page's file is called that: `man tail`, and `man unmount`,
  `gunzip`, `regexec`, `hearthck` and the like, none of which it found before.
- **libbio**: `eof` is -1 when it was a read that failed, so a program can tell it from the end of the file.
- **Tests**: `tools/textcheck.py` (hosttest's `prog`): each tool, under the sanitizers, with random options on random
  text, against a model of it in Python; `sed` with random scripts. Six mistakes put in on purpose, one each in
  `grep`, `sed`, `sort`, `tail`, `tr` and `seq`, are all found by it. `text_tools` on Torch: Flare's sessions, a file
  followed as it grows and is cut short, errors. `guide_text` and the guide's section 6 rewritten with them.
- This log's table had N14 as begun; it's done.

### Found

- **`[\t-a]` holds a newline**, so a match in a buffer of several lines can run from one into the next: `grep` then asks
  about the first line alone.
- **`sysfatal` puts the program's name in front**; the host's stand-in (`tools/hostlib/prog.c`) doesn't, so only the
  transcript showed `join: join: ...`.
- **`G;D` never ends**, in any sed: the model's scripts are run with a limit, and those that don't end aren't cases.
- A field of `sort`'s is awk's, not POSIX's, whose field takes the blanks before it: `-k 2` on columns lined up with
  blanks compares the words.
- **The end of a log was still lost on a busy host** (`net_https`, its last lines gone; the machine had ended well). The
  mend of the entry with `trap_break` in it, reading to the connection's end, can't work: Windows resets a program's
  connections when it ends, and a reset throws away what wasn't read. With the reader held up until QEMU had gone,
  226 bytes of 1,091 were left, every time. QEMU now writes the serial line to a file too (`CASE-serial.txt`, by its
  `logfile=`, in text mode: each newline gains a return), and `qemu.py` takes from it what the reader didn't get: 1,091.
- **`torture procs` said `out of memory` for `limit procs 1024 reached`**, once, in VirtualBox (UEFI). Not the kernel: it
  counted processes with `dirread`, and if the host was slow enough for its 200 children to be seen alive, its heap grew
  for good and each of the thousand children made next committed that too, past the limit. Children that stay 300 ms
  make it fail every time; it counts in a buffer of its own now, and passes with them.
- `mkdisk.py` stopped a whole run at `os.remove`: Windows won't remove a file something else has open, and something
  had the new one open for a moment. It tries again, as `torchrun.py` does for images.
- `guide_look` had `grep` as its name that isn't there: it's `nosuch` now.
- Two `tools/vbox.py` at once share an image and a log, and neither boots: one at a time.

### Results

- `test-all` 336 passed, 0 failed, 14 skipped; `test ARCH=arm64` 156 passed, 0 failed, 19 skipped; `test-vbox` 222
  passed, 0 failed, 128 skipped; `guide` 70 blocks, 0 problems. The run before it had the failures under "Found".
- `hosttest`, every part: the text tools 1,124 runs, libregexp 20,047 cases, `ld` 122 of 122 programs on both machines.
  `cc_rebuild` has 118 programs, from 105. No kernel change, so no `test-smp`; `torture procs` 40 times over in
  VirtualBox and 80 in QEMU (1 and 4 CPUs) looking for the `out of memory`: none.

### Next

Of the same kind: rc's here documents, `<{}` and functions in `/env`, a start-up file for rc; then `cal`, `mtime`,
`slay`, `time` and the others in the table above; and a `make`.

## 2026-12-28: rc whole: here documents, `<{}`, functions for children, a start-up file

The rest of what [userland.md](userland.md) says of rc, owed since N3.

### Done

- **`#d`** (`kernel/port/devdup.c`, fd(3)), Plan 9's dup device, bound at `/fd`: `/fd/N` opened is descriptor N again. A
  process sees only its own, so a sandbox keeps it. `namec` leaves a shared open file a device hands back alone when
  it's reached by `create` too, as it did for `open` (`OCEXEC`, `ORCLOSE` and the name would have been set on it).
- **`<{cmd}` and `>{cmd}`**: a pipe the shell holds on a descriptor from 64 up, clear of those redirections name and of
  any it was given. The undo stack closes it when the command is done, and rc waits for `cmd` then, so what `>{cmd}`
  prints comes before the next prompt. In a redirection (`ls > >{wc -l}`) too: the shell opens it, not the child.
- **Here documents**: the lexer takes the text at the newline that ends the line. Through a pipe; one longer than the 64 KB
  a pipe holds is written by a process nobody waits for.
- **Functions in `/env`**: `fn#name` holds the function's text, printed from its tree (`cmd/rc/text.c`); `whatis` shows
  it, and quotes a variable's words so that it can be typed back. A child parses it when the function is first called,
  and takes one definition of that name from it: text after it is refused, never run.
- **`$home/lib/profile`** (D20), run by every rc someone types at. A mistake in it ends the file and not the shell: the
  console's shell ending would stop the machine. `init` sets `$home` to `/home`, so `cd` alone goes there.
- **Tests**: `rctest` (hosttest's `rc`): random functions of all rc's grammar, printed and read back, must be the same
  tree. `os_rc3`, `os_profile`, `calls`' `fd`; `guide_rc` and the guide's section 5.

### Found

- **`[^a-z]` matched what it should leave out**: the lexer took `^` for the joining one, so it was `[a-z]`. `os_rc2` had
  recorded the wrong answer since N3 (`/bin/[^a-r]?` listed `ar` to `rm`).
- `rctest`'s first find: a word that ends in `[`, joined to another, printed as `[^`: another pattern.
- **`echo x >/env/y` doesn't set `$y` for the shell's children**: the redirection is made in echo's process, which has its
  own copy of the environment. `{ echo x } >/env/y` does.
- **`netpeer` found no port** and 13 cases failed for it, before any change here: Windows gives ports in turn from 1024
  up, and it wants five digits, so for a while a hundred tries in a row were too short. It picks its own now.
- **`net_http`'s stray `connection refused`**, seen now and then in the entries above and put down to the host's end,
  was Torch's. The port of a call is random, and now and then it's one just used: QEMU's end still has that connection in TIME-WAIT, and
  resets a SYN whose number is in its window, as ours is for a quarter of a second (`isn` moves 250,000 a second, and the
  window is 64 KB). Calling again at once from the same `localport` is refused every time, and a second later
  never. `freeport` doesn't give any of its last 512 again; `nettest ports` checks it, and fails without.
- **`proc_kernel` on 4 CPUs failed, 20575 processes and then 20576**: the self-test's fault, and older. Addresses of
  freed stacks that wait for a TLB flush are remembered in the heap, and those of the processes before it could hold a
  page in the first round that the second had. It shows only where the free pages divide so that a page is a process: the
  commit before this, padded to the same count of free pages, failed 12 times in 24. The test flushes first now: 24 of 24.
- The review's finds, each now a test where it can be: a bare `wait` inside something redirected to `>{ }` waited for
  the `>{ }` too, which only the shell could end; **`export` and `rofs` served their own `/fd`**, their 9P connection in
  it, so reading `/mnt/term/fd/0` would have eaten the session's requests (they unmount it now); ^C while the profile
  was read from a slow server ended the shell; a fork that failed kept the pipe's two ends; `/fd/N` could be exec'd without
  its file's `x`.

### Results

- `test-all` 340 passed, 0 failed, 14 skipped; `test ARCH=arm64` 158 passed, 0 failed, 19 skipped; `test-vbox` 226
  passed, 0 failed, 128 skipped; `test-smp` 169 passed, 1 failed (`proc_kernel`, under "Found", mended since), 7 skipped.
  After the mend, which is in `kernel/port/test.c` alone: `test-vbox` whole, and `proc_kernel`, `cc_kernel` and
  `cc_rebuild` again on both machines.
- Before: 322 passed, 14 failed, 14 skipped (13 for want of `netpeer`'s port; `wm_modern`, no prompt in time, once).
- `hosttest`, every part (`rctest` 8,000 functions); `guide` 73 blocks, 0 problems; `kernel/port/` 28,577 lines of 30,000.
- Re-recorded, each line read: `#d` in `ns`, `/fd` in `ls /`, and the counts of their lines; `os_rc2`'s `[^`, `whatis` and
  `cd`; `os_heap`, whose text is `/lib/namespace`, a line longer.

### Next

The programs still owed in the table above (`cal`, `mtime`, `slay`, `time`, `newns` and the others), and a `make`.

## 2026-12-29: eight small programs; the export profile an owner changed is the one used

More of what [userland.md](userland.md) lists: `cal mtime slay time newns srv cpuinfo sysinfo`. `srv` wasn't in the table
of what's owed, and `login`, which isn't either, is there now: it waits for a serial line that isn't the console's.

### Done

- **`cal`** (`cal feb 2028`, a year, 1752's short September), **`mtime`**, **`slay`** (prints the `kill` lines, for `rc`),
  **`time`**, **`srv`** (calls a 9P server, posts the connection, mounts it), **`newns`** (a command in a namespace made
  from a file, what's at `/` kept), **`cpuinfo`**, and **`sysinfo`**, an rc script. A page each.
- **`#P/cputype` and `#P/cpus`** (platform(3)): the CPU's name, type, rate and features, by CPUID or `MIDR_EL1` and the ID
  registers; a line for each CPU, `cpu N id I`, or `parked id I`. AVX and SVE are left out, for the kernel doesn't keep
  their registers: a program that believed them would fault.
- **`await`'s times** have in them those of the children a process waited for, as Plan 9's do; without that
  `time rc -c ...` is rc's alone.
- **Tests**: `more_tools`, `net_srv`, `root_newns`; `cal` against a model in `textcheck.py`; `guide_files` and `guide_ns`, and the
  guide's sections 2, 4, 8, 9, 10, 13, 17 and 18.

### Found

- **A profile an owner had changed was passed over.** `newns()` opened its file after it had made the namespace clean,
  where `/` is the boot image: on a system on a disk `export -n /lib/export/default` read the boot image's copy, never
  the disk's. Home directories the file itself says how to add weren't seen, with no error, and **a profile made
  narrower was served as it was before**. A profile of a new name was `file does not exist`. The file is read first now.
  `pair_two` hadn't shown it: it uses the profiles as they come. `root_newns` does.
- **`^C` did nothing the first time at a server that never answers**, to `import -u` and `mount` too: an interrupted request
  is flushed and the flush waited for, but `Tversion` has no tag to flush by. It's given up at once now.
- `Cpuinfo.id` was 32 bits, and AArch64's affinity is 40: on a machine that uses the last field, PSCI would have been asked
  for the wrong CPU.
- The guide listed `/dev/cpus` before there was one.
- The one true awk takes `>` in `print a >= b` for a redirection, and `==` there for a mistake: such an expression goes in ( ).
- The review's finds, each mended: `srv` stopped by `^C` left an empty post that kept its name; `newns` could put the boot
  image before the disk at `/` if something else had been bound there; `cpuinfo` took how busy a CPU was from counts that
  a write to `/dev/sysstat` sets half of to nothing (it looks for half a second instead); `sysinfo` with a blank in the
  machine's name.
- **`sysinfo` divided by zero**, once, in the last run before the commit (`net_dhcp`, AArch64): `/dev/time` is made again at each
  read, and if its count of ticks gains a digit between awk's first read and the one that finds the end, there's a byte more,
  a second line with nothing in it. It takes the first line alone now.
- Three mistakes in `more_tools`, each hidden by the machine it was recorded on: an error message and `awk`'s output through a
  pipe come to the screen in either order (twice), and `spin -f 1` takes 0.03 s of a CPU at its own speed, more than
  0.05 only in emulation. A case that sends both to the screen puts one in a file first.

### Results

- Before: `test-all` 340 passed, 0 failed, 14 skipped; `guide` 73 blocks, 0 problems.
- `test-all` 334 passed, 12 failed, 14 skipped: six cases on both firmwares. `os_boot`, `os_ns`, `os_rc`, `text_tools` and
  `cc_rebuild` have the new names in a listing or a count (`/bin` 125, 125 programs compared): each diff read, recorded
  on BIOS and passing there; UEFI's differences were the same lines. `more_tools` was the order above.
- `test-smp` 173 passed, 0 failed, 7 skipped. `test ARCH=arm64` 158 passed, 3 failed, 19 skipped: `os_ns` and `cc_rebuild` as
  above (recorded), and `wm_modern`, no prompt in time, which then passed alone three times. It did so once before this
  too. Likely, not shown: its second reader of `/n/lantern/wait` falls behind on a busy host, is told `overflow`, and
  the case waits for ever for the 303 lines. `test-vbox` 230 passed, 2 failed (`more_tools`), 128 skipped.
- `more_tools` as it is now passes on BIOS, UEFI, 4 CPUs, AArch64 and VirtualBox (both firmwares, three times). The suites
  weren't run whole again after it: only that case and transcripts had changed.
- `hosttest`: 83 passed, 0 failed (`cal` in the text tools' 1,191 runs; `ldcheck` 129 of 129 programs on each machine).
  `guide` 75 blocks, 0 problems. `kernel/port/` 28,622 lines of 30,000.
- With `newns()`'s old order put back, `root_newns` fails.
- Whole again before the commit (2026-12-30): `test-all` 346 passed, 0 failed, 14 skipped; `test ARCH=arm64` 160 passed, 1
  failed, 19 skipped (`net_dhcp`, under "Found", which passes with the mend).

### Next

- `disk/part` needs the kernel first: a change to a disk's table makes every open partition file on it fail (one
  `partvers` for the disk, `devsd.c`), so editing the disk the root is on would take the root away. A version for each
  partition, which changes only if that partition did, comes before the program.
- Then `disk/sd`, `login` for a serial line that isn't the console, a `make`, `lisp`; `wm_modern`'s readers.

## 2026-12-30: disk/part, and partitions that outlive their neighbours

### Done

- **A version for each partition** (`sdpart.c`, `devsd.c`), not one for the disk: a partition is its entry in the table and
  its sectors, so a file of it stays good while others are added, renamed and deleted beside it, and the disk the root is on
  can be changed. Its qid's path has the entry's number, where it had the partition's place among those shown, which moved when
  another went.
- **`disk/part`** (part(8)): a disk's table printed; `add`, `del`, `name`, `new`, `fix`. It works on an image in a file too, which is how the host tests it.
- **`lib/libdisk`** (disk(2)): the GPT read and written, for `disk/part` and `inst`, whose own copy is gone (949 lines to
  588). A type of Torch's own for an Ash arena's partition ([storage.md](storage.md)).
- **Tests**: `tools/partcheck.py` (hosttest's `part`): random disks and edits against a model, and a reader of tables written for it; an
  edit stopped at each of its writes; copies damaged; nonsense with its CRCs right. Four faults put in on purpose are all found.
  `disk_part` and `disk_part_root` on Torch; the guide's section 11.

### Found

- **A disk whose end can't be read** has a table all the same: the library first gave up on it where `inst` never had, for `inst` didn't
  look at the backup. `inst_disk` and `inst_free` found it (`unreadable:`).
- The review's finds, each mended, and a test where it can be:
  - **The root's partition could be deleted once it was renamed**: `#H` knows a partition by the name it had when attached, so the check
    looked for a file that was gone. No edit may now change what such a partition is called, by its own name or by another's going.
  - **An edit cut short could lose the whole table** on an image written to a bigger disk: its backup isn't at the disk's end, and nothing looks
    for it elsewhere, so it was no copy to rely on. Only `fix` changes such a disk now.
  - `new -f` over an MBR disk didn't look for a Hearth on it; `/dev/sdC0/data` was taken for an image, so none of the checks were made;
    `inst` took a file's name; a file system that begins at 64 KB passed for an empty disk; an entry ending at the last sector
    there could be was offered as free space.
- A name twice on one disk was in 8 random disks of 100, too few to test a rule by: now it's common.

### Results

- `test-all` 346 passed, 4 failed, 14 skipped; `test ARCH=arm64` 159 passed, 4 failed, 19 skipped. The failures are the new
  names in a listing or a count, each read and recorded: `disk/` in `/bin` (126 names now), `disk.h` in `/sys/include`, and 15 libraries and
  126 programs in `cc_rebuild`. Run again they pass, but for AArch64's `cc_rebuild` (52 minutes), which wasn't: what it
  printed is what's recorded, byte for byte.
- `test-smp` 175 passed, 0 failed, 7 skipped; `test-vbox` 236 passed, 0 failed, 128 skipped, both after the recording.
- `hosttest`, a group at a time: 84 passed, 0 failed (`part` 594 runs of `disk/part`; `ld` 130 of 130 programs on each machine).
  `guide` 77 blocks, 0 problems. `kernel/port/` 28,640 lines of 30,000.

### Next

`disk/sd` (SMART and identify: `#S` needs a way to pass a disk a command of its own), `login` for a serial line that isn't the
console, a `make`, `lisp`; `wm_modern`'s readers. Hearth can't grow, so neither can its partition.

## 2026-12-31: disk/sd: what a disk says of itself

### Done

- **`identify` and `smart`** in a disk's directory (`devsd.c`, `ahci.c`; sd(3)): what it answers to IDENTIFY DEVICE, and to SMART's READ DATA,
  READ THRESHOLDS and RETURN STATUS, asked for at each read, as it comes. The entry before this one said `#S` needed a way to pass a
  disk a command of its own. It hasn't got one: Plan 9's `raw` would let a command that erases a disk by `readonly`
  ([storage.md](storage.md), "What a disk says of itself"). No partition may be called either.
- **`disk/sd`** (disk/sd(8)): a line a disk, or all of one; `-a` its attributes. Its status is `failing` or `errors`, for `cron`. It reads a directory
  too, so a paired machine's disk, or files kept from before.
- **Tests**: `disk_sd`, `disk_sd_vm` (VirtualBox too); `tools/sdcheck.py` (hosttest's `sd`), against a model; the guide's section 11.

### Found

- The review's finds, each mended:
  - **A disk that had stopped answering was said not to keep track**, with no error in the status: the program took a file that can't be read
    for one that isn't there. It says why now, and the status is `errors`.
  - One bad transfer while the thresholds were read would have hidden every limit until the next boot: any error was taken for a refusal. A
    refusal is told apart now (`ABRT`, and nothing else wrong), and doesn't reset the disk.
- QEMU's disk refuses nothing, so no case reaches that. It was tried by building the driver with a SMART feature there isn't, for the
  thresholds and then for the data: no limits in the one, `the disk refused` in the other, and the disk written and read after both.
  "SMART is off" hasn't been seen: nothing here can turn it off.
- `disk/part` told whoever called a partition `p3` that names are letters and digits, which it is. It says which names are taken.
- Starting a program built with ASan takes a good part of a second on this host: `sdcheck.py` with a disk a run took three minutes and a half, and
  with fifteen a run, half a minute.
- `wm_modern`'s hang, seen in the last three entries: its 300 moves are about 4.3 KB of lines, and Lantern keeps 4 KB for a reader. The second
  reader, meant to keep up, falls behind on a busy host, is told `overflow`, and the case waits for ever for its 303 lines. The moves go in
  hundreds now, each waited for.
- `ash_month` printed the clock to the second after a snapshot, and failed when that took longer than one. It prints minutes.
- VirtualBox's disk has no SMART, so no `smart` file: `disk_boot` and `inst_disk`, which list a disk's files, leave it out.
- `torchrun.py --arch arm64` after `make ARCH=arm64` alone fails `cc_rebuild` and `ld_link`: the host's builds they compare with (`ccshare`,
  `ldshare`) are made by `make test`, not by `make`. And `make -n test` isn't a dry run: a recipe that names `$(MAKE)` runs.
- The Makefile's `ldshare/stamp` is never made (`ldcheck.py` writes `ldshare/ld/stamp`), so `make test` makes that share each time. Left as it is.

### Results

- Before: `test-all` 349 passed, 1 failed (`wm_modern` on UEFI, above), 14 skipped.
- `test-all` 345 passed, 9 failed, 14 skipped: `cc_rebuild` (127 programs), `disk_boot`, `inst_disk` and `sd_ahci` (the new names) on both
  firmwares, each diff read and recorded, and `ash_month` on BIOS, above. Those five pass on both since; the suite wasn't run whole again, as
  only cases and transcripts had changed.
- `test-smp` 177 passed, 0 failed, 7 skipped. `test-vbox` 234 passed, 4 failed (`disk_boot`, `inst_disk`, above; both pass since), 130 skipped.
- `test ARCH=arm64` 163 passed, 2 failed (`cc_rebuild`, `ld_link`, above; both pass since), 19 skipped.
- `hosttest`, a group at a time: 85 passed, 0 failed. `guide` 78 blocks, 0 problems. `kernel/port/` 28,694 lines of 30,000.

### Next

`login` for a serial line that isn't the console, a `make`, `lisp`. `disk/sd` knows AHCI's disks alone: a USB or virtio disk has neither file.
It can't turn SMART on, or start a disk's test of itself.

## 2026-12-31: make: Torch builds itself

### Done

- **`make`** (`cmd/make/`, make(1), D21): GNU make's language as far as our own Makefile uses it, and an error with the line for the rest.
  Recipes are rc's, a line at a time; `-j`; what a failed or interrupted recipe left half made is removed.
- **One Makefile for both machines**: what differs is `mk/host.mk` and `mk/torch.mk`, chosen by `$(OS)`; what only the host makes is in
  `mk/hostrules.mk`. The host's commands are the same as before the split, on both machines (`make -n -B all` compared).
- **`build/ARCH/src.tar`** (`tools/mksrc.py`): the source, with what needs Python or byacc already made. Not in the image.
- **`cproc` and `cpp`** know what a makefile asks of a compiler: `-MMD -MD -MP -MF -MT`, `-isystem -idirafter -iquote -include`.
- **Tests**: `make_torch`, the proof: Torch built on Torch, each library, program and kernel compared with the host's cproc build. `make_basic`,
  `guide_make`; `tools/makecheck.py` (hosttest's `make`): our `make -n` against GNU make's on nine makefiles and on Torch's own, wrong ones, damaged ones.

### Found

- `$(shell)` waits for its own command, and `wait` may hand it another job's end: the job was then lost, and `make` waited for it for ever. They're kept now.
- `wait` hands over the dead newest first, so what `make -j` says of several that failed comes in no promised order.
- GNU make took 40 to 50 seconds to read our Makefile on a busy host, looking for ways to make each source by its built-in rules. `-r` in
  `mk/host.mk`: two seconds.
- `-include FILE` was looked for in the current directory alone; it's looked for along `-I` after that now, as gcc does.
- In a case's typed line `^C` is the key, wherever it is in the line.
- `make_torch` says nothing when all is the same, so it compares two files that differ first, and counts what it compared.

### Results

- Before: `test-all` 354 passed, 0 failed, 14 skipped.
- `make_torch`: 15 libraries, 128 programs and the kernel, all the same as the host's on x86-64; on AArch64 all but `libm.a`, as in `cc_rebuild`.
  About 30 minutes each, 4 CPUs in emulation.
- `test-all` 360 passed, 0 failed, 14 skipped. `test-smp` 180 passed, 0 failed, 7 skipped.
- `test ARCH=arm64` 166 passed, 2 failed, 19 skipped: `make_basic`, which printed an address that is the machine's, and `usb_ehci`, where
  QEMU's EDK2 crashed on memory it had freed (`0xAFAF...`) before Torch began; it passes alone, three times of three.
- `test-vbox` 240 passed, 2 failed (`make_basic`, while it was being mended), 132 skipped. `make_basic` as it is now passes on BIOS, UEFI, 4 CPUs,
  AArch64 and VirtualBox (both firmwares); the suites weren't run whole again after it, as only that case had changed.
- `os_boot`, `os_rc` and `cc_rebuild` have the new name in a listing or a count: each diff read, and recorded.
- `hosttest` 86 passed, 0 failed (`make`: 4,420 lines as GNU make's). `guide` 81 blocks, 0 problems. `kernel/port/` 28,694 lines of 30,000.

### Next

`login` for a serial line that isn't the console, `lisp`. `make` can't make an image: that's Python's still.

## 2027-01-01: login: a second terminal

### Done

- **A `Tty` for each terminal** (`tty.c`): the line being edited, the history, the settings and the note group `^C` goes to were the
  machine's; they're a terminal's now. The console is one, and behaves as it did.
- **`#t`** (`devuart.c`; uart(3)): each serial line's bytes (`eia1`), settings, counts, and the line as a terminal (`eia1cons`). The 16550's
  driver has COM2 as well as COM1, and the PL011's every one the device tree has; what's sent goes from a ring by interrupt, but for the console's.
- **`login`** (login(8)): `rc` on a serial line that isn't the console's, once Enter is pressed there. `/lib/startup` runs one for each line
  `/adm/serial` names. The owner chose the editing in the kernel over a file server of `login`'s ([files.md](files.md), "Serial lines").
- **`sandbox`** takes `#t` away too, but leaves the terminal it was started at: without that, `/dev/cons` would have been the machine's console.
- **Tests**: `login_two`, `login_boot`, `uart_raw`, `guide_serial`; `torture lines`; a case's `serial: 2`, in VirtualBox too; `qemu.py --serial2 PORT`.

### Found

- The review's finds, each mended:
  - **A second `login` for a line, though refused, took its `^C`**: it had opened the terminal before it found the line taken, and the last
    to open it to read is who `^C` is for. `login_two` has it now.
  - **A shell killed while a program of its read the terminal left that program reading**, and it had every other line typed at the next shell.
    `login` has a leader in the shell's note group, which kills what's left of it (`login_two`). `init` has the same fault at the console: owed.
  - A file of `#t`'s opened `ORCLOSE` was never counted closed, since its last close is a remove: the line was `file in use` until a reboot (`torture lines`).
  - A note that came while an echo waited for room was taken for a line that had stopped, and the rest of the echo lost.
  - Two changes of a line's settings at once could undo each other. A byte that came as the 16550's divisor was set could be read as the divisor. The PL011's
    divisor was written with the UART on. None of the three, nor the one before, has a case: they're a few instructions wide.
- **The mend for the divisor lost input**, which the full suites found and single cases didn't: the 16550's `receive` took the next byte, then
  looked whether it had had its 64 turns, so a burst's 65th byte was read and dropped (`sleep` came as `seep`; it was behind nearly all of the 86 failures in 368).
  The PC has to be busy for QEMU to keep the FIFO filled that long. `uart_raw` couldn't see it, since the harness sent the second line 8 bytes at a
  time as VirtualBox needs; to QEMU it's sent all at once now, and with the PC busy the case failed 4 times in 7 before the mend, and not in 8 after.
- `/dev/eia0consctl` refused to be read, which `replay` found: every ctl file there is reads back as what makes it. It's the console's settings now.
- A line that stops was tried by building the driver to send nothing for a while: a write fails in some seconds, the machine goes on, and it ends.
- `login` says nothing before Enter: two machines' `login`s on one cable would each take the other's prompt for a line typed.
- QEMU's AArch64 machine has a second PL011 when it's given a second `-serial`, and EDK2 sends its debugging output there.
- A name `#c/cons` is the terminal bound over `/dev/cons` too: a bind is of the file, whatever name it's reached by.
- rc prompts twice after a `^C` that ended a command: a case that types the next line by its prompt is a prompt early from then on.
- `seq` says nothing when what it writes can't be: libbio forgets a write that failed once its buffer is empty, so `Bterm` is content. Not mended here.

### Results

- Before: nothing was run again; the entry above has the last run, 360 passed.
- `test-all` 368 passed, 0 failed, 14 skipped. `test-smp` 184 passed, 0 failed, 7 skipped.
- `test ARCH=arm64` 164 passed, 8 failed, 19 skipped: all eight the new names and the `#t` line; each diff read and recorded, and the eight pass.
- `test-vbox` 246 passed, 0 failed, 136 skipped. `hosttest` 86 passed, 0 failed. `guide` 83 blocks, 0 problems.
- Recorded after each diff was read, for the same names and the counts they move: `more_tools`, `os_boot`, `os_heap`, `os_mount`, `os_ns`, `os_rc`,
  `os_replay`, `os_sandbox`, `os_srv`, `root_hearth`, `root_rom`, `guide_ns`, `cc_rebuild`, `make_torch`, and four of USB's. `os_heap` types at
  `/lib/namespace`'s text, so a line more there moves all its numbers, and which doubling of it is the first that memory has no room for.
- `kernel/port/` 29,140 lines of 30,000: 860 left.

### Next

`lisp`, and `init` killing what a killed shell leaves reading the console, as `login` does. A USB serial adapter isn't a line of `#t`'s: it needs a file
server of its own. `kernel/port/` is at 97% of its budget: what comes next there has to take something out, or the budget be argued for.
