---
name: torch-debug
description: Debug the Torch kernel in QEMU. Use when the kernel panics, faults, triple-faults (QEMU resets or exits with no output), hangs, prints garbage, or when you need to turn an address into a function and line, disassemble, or step with a debugger.
---

# Debugging the kernel

Start with the cheapest thing that could show the cause. In order:

The `llvm-` tools and `lldb` below are LLVM-MinGW's (`E:\LLVM-MinGW-UCRT\bin`, on the `PATH`).
For a user program, give them `build/ARCH/root/bin/NAME`: the copy in `root.tar` has its symbols but not its debug
information (`tools/mkroot.py --objcopy`), so it gives no file and line.

## 1. Read the panic

A fault in the kernel prints, on the serial line and the screen:

```
panic: fault write addr=0x0
torch: ax  ... (the registers at the fault)
torch: pc  ffffffff80001bfb cs  0008 ss 0010 flags 00010046 vector 14 error 0x2
torch: backtrace:
torch:   ffffffff80001bfb nullwrite+0xb
torch:   ffffffff80001aa7 kerneltest+0xb7
```

Get it with `python tools/qemu.py --headless --timeout 20 [--cmdline "..."]`, or from a failed test's
`build/x86_64/test/NAME-FW.log`.

- Page fault `error` bits: 1 present (a protection fault, not a missing page), 2 write, 4 from user mode, 8 reserved
  bit set in a page table (a corrupt entry), 16 instruction fetch.
- `addr` a small number: a nil pointer plus a field offset. `addr` just below a stack: an overflow.
- `vector 13` (general protection) with a wild `pc` or a non-canonical address in a register: a corrupted pointer or
  return address.
- `panic: panic in panic`: the backtrace itself faulted, usually a smashed frame pointer chain.

## 2. Address to source

```
llvm-symbolizer -e build/x86_64/torch -f -p 0xffffffff80001bfb     # function, file:line
llvm-objdump -d --no-show-raw-insn build/x86_64/torch --disassemble-symbols=nullwrite
llvm-objdump -dS build/x86_64/torch --disassemble-symbols=trap      # with source interleaved
llvm-nm -n build/x86_64/torch | less                                # every symbol by address
llvm-readelf -lS build/x86_64/torch                                 # segments and sections
```

The kernel is linked at `0xffffffff80000000`; the direct map of physical memory starts at `0xffff800000000000`.
An address between is neither.

## 3. No panic at all: triple faults, resets, silent hangs

QEMU ending by itself with a status other than 33 or 35 and a cut-off log (it runs with `-no-reboot`, so a reset
ends it) is most likely a fault whose handler faulted: before `trapinit`, or with a broken IDT, GDT or stack. QEMU
can log every exception:

```
python tools/qemu.py --headless --timeout 15 --log-int [--cmdline "..."]
grep -n "IP=0008:ffffffff8\|Triple\|CPU Reset" build/qemu.log | tail -20
```

The log is tens of thousands of lines, mostly the firmware's own software interrupts; the `IP=0008:ffffffff8` filter
keeps only exceptions taken in the kernel. Each is a line like
`v=0e e=0002 ... IP=0008:ffffffff80001bfb ... CR2=0000000000000000` (`v` the vector and `e` the error code, in hex)
followed by the registers. The first exception before the reset is the bug; the ones after it are consequences. Feed
its `IP` to `llvm-symbolizer`. (Two `CPU Reset` lines at the top of the log are the normal power-on.)

A hang with no exception: add `--shot build/shot.png` to see the screen, and use the debugger to see where it is.

**On AArch64** (`--arch arm64`) the log is `Taking exception N [Data Abort] on CPU 0` followed by `ESR`, `FAR`, `ELR`
lines; `grep -n -A6 "Taking exception" build/qemu.log` and look for `ELR 0xffffffff8...`. ESR's top six bits (the
first number) are the class: 0x25 a data abort in the kernel, 0x21 an instruction abort, 0x15 a system call; the low
bits of the second say which fault (0x04-0x07 translation at level 0-3, 0x0c-0x0f permission). The same exception
over and over at `vectors+0x204` (ELR) is the vector's own push faulting: the stack pointer is bad (`FAR` is where
it points). `llvm-symbolizer -e build/arm64/torch` turns ELR into a line.

**Slow, or a case that times out without hanging**: sample the machine while it runs, from a Python script that
starts `qemu.Qemu` as `tools/torchrun.py` does, types at it with `q.send(b"...\r")`, and asks QEMU's monitor every
fraction of a second: `q.command("human-monitor-command", **{"command-line": "info registers"})` (RIP, and RFL: bit
0x200 is IF, `HLT=1` is idle), `info lapic` (IRR pending, ISR in service, the timer's count) and `info jit`
(retranslations, TLB flushes). Symbolise RIPs with `llvm-symbolizer -e build/x86_64/torch 0xADDR`. Run it with
`python -I`, and print monitor text as ASCII (`info jit` has block characters the console's cp1252 can't print).
Few clock ticks in `/dev/sysstat` don't mean a late timer: interrupts may just be off (see the log, 2026-11-22,
"copy-on-write rfork and commit"). `/dev/sysstat` also counts syscalls and faults per CPU.

To see where time goes, read a kernel variable while it runs: `llvm-nm build/x86_64/torch | grep ' ticks'` gives its
address, and `x /1gx ADDR` over the monitor reads it (`ticks` standing still means no clock interrupts are arriving).
When it stands still, `stop`, `info registers`, then walk the frame pointers (`x /1gx RBP` is the caller's RBP,
`x /1gx RBP+8` its return address) and symbolise each: a backtrace of the stuck moment; `cont` after. That is how
the log's 2026-11-23 entry found the console painting inside the tick handler. Keep a time and a count of the thing
you suspect in a global the same way (`archns()` before and after), rather than guessing from samples. And time each
command of a case alone before blaming the slow one: the slowness may depend on what ran before it.

## 4. The debugger (LLVM-MinGW's lldb)

`E:\LLVM-MinGW-UCRT\bin\lldb` reads both architectures and brings its own Python. `E:\LLVM\bin\lldb` crashes at
start unless Python's own directory is on the `PATH`, and `E:\mingw64-ucrt`'s gdb reads x86-64 ELF but not AArch64.

Scripted, so it works without a terminal. Start QEMU stopped at reset, in the background, then attach:

```
python tools/qemu.py --headless --debug --timeout 60 --smp 1 --cmdline "root=rom test=null" > build/dbg.out 2>&1 &
sleep 3
timeout 40 lldb -b -o "target create build/x86_64/torch" -o "gdb-remote 1234" \
    -o "breakpoint set -n kerneltest" -o "continue" -o "bt" -o "register read" -o "kill"
```

Useful `-o` commands: `breakpoint set -f trap.c -l 150`, `breakpoint set -a 0xffffffff80001bfb`, `frame variable`,
`p *bootinfo`, `memory read -fx -s8 -c16 $rsp`, `stepi`, `next`, `finish`, `watchpoint set expression -w write --
0xADDR`. To inspect a hang: attach with no breakpoint, `continue`, and let lldb's own `timeout` interrupt it, or use
`process interrupt` then `bt`.

Breakpoints by name work from the first instruction. Always finish with `kill` (or kill QEMU: see below), or the next
run finds port 1234 and the image busy.

## 5. Print

`print()` works from the first line of `main()` and inside trap handlers. Prefix temporary output `torch: ` so it
stays out of transcripts, and remove it before finishing. `backtrace((uintptr)__builtin_return_address(0),
(uintptr)__builtin_frame_address(0))` prints how the kernel got somewhere without stopping it.

## Known traps for the unwary

- Limine (base revision 3) maps only usable, loader, kernel and framebuffer memory in the direct map. Touching ACPI or
  reserved memory through it faults until Torch's own page tables map it.
- Everything Limine's responses point to is in loader-reclaimable memory: don't reuse that memory until it's copied.
- The kernel is built `-mgeneral-regs-only`: a `double`, or a struct copy the compiler wants SSE for, won't compile.
  That's intended.
- `-mno-red-zone` matters: if it's ever dropped, interrupts corrupt locals in leaf functions, at random.
- Stale QEMU: `tasklist | grep -i qemu`, then `taskkill //F //IM qemu-system-x86_64.exe`.
