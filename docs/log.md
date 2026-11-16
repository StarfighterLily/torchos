# Torch: the log

What was done, what was found, and what moved, milestone by milestone, newest last
([roadmap.md](roadmap.md) asks for an entry per milestone, as `os.md` kept one for Torch on Flare).

## Where things stand

| Milestone | State |
|-|-|
| N0 Toolchain and "hello" | Done: QEMU and VirtualBox, BIOS and UEFI. **Owed**: the ISO (needs xorriso; `torch.img` stands in) |
| N1 Memory and traps | Done: QEMU and VirtualBox, BIOS and UEFI. **Owed**: `lastlog` on a machine that keeps memory over a reset other than QEMU (VirtualBox clears it); the per-CPU page cache and the allocator's lock (with N2's interrupts and N6's CPUs); `smalloc` (N3) |
| N2 onwards | Not started |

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
