# Torch: the kernel

How the kernel is built: memory, processes, scheduling, many CPUs, traps, errors, time, and debugging. Devices,
namespaces and 9P are in [files.md](files.md); the system call interface is in [abi.md](abi.md); hardware drivers
are in [platforms.md](platforms.md). Decisions (D1...) are in [design.md](design.md).

The kernel's vocabulary is Plan 9's where Plan 9 had a word for it (`Proc`, `Mach`, `Chan`, `Dev`, `Segment`,
`Rendez`, `up`, `m`), so that Plan 9's papers and source are a guide to reading Torch's.

## Source layout

```
kernel/
  port/        portable: proc.c sched.c sysproc.c sysfile.c chan.c ns.c mnt.c (9P client) dev*.c
               page.c segment.c commit.c image.c alloc.c error.c rendez.c timer.c parse.c (the ctl grammar)
               pci.c (enumeration, BARs, MSI: the same wherever there is PCI) sdpart.c (GPT and MBR, for #S)
               bcache.c (the block cache) devhearth.c (#H: Hearth's trees, over the shared code)
               hearth/*.c (fmt.c the format, fs.c alloc.c inode.c dir.c, journal.c, check.c hearthck: shared with the host tools and libhearth)
               devfb.c (#v, the screen) block.c (packets) devether.c (#l) ip/*.c (#I: devip.c ipifc.c arp.c ip.c icmp.c udp.c tcp.c, tcb.c TCP's engine, netlog.c)
               usb/*.c (usb.c what's plugged in, devusb.c #u, desc.c descriptors, shared with libusb)
               lock.c cons.c tty.c (the line discipline, a Tty for each terminal) devuart.c (#t) kbd.c mouse.c random.c devkern.c (#k)
               rt.c (libgcc's bit counts, which cproc's builtins call: D18)
  x86_64/      entry.S cpu.S (what was inline assembly, one function an instruction; fpuon) atomic.S (libatomic's
               sized functions, which cproc's atomics call: D18) trap.c mmu.c apic.c ioapic.c acpi.c pci.c (configuration space) hpet.c tsc.c rtc.c smp.c fpu.c
               boot-limine.c
  arm64/       entry.S (vectors, labels, FP registers) head.S (the Linux Image's entry) cpu.S atomic.S arch.c trap.c mmu.c gic.c (v2 and v3) its.c (MSIs: the ITS, GICv2m)
               timer.c dtb.c pci.c smp.c boot-limine.c boot-linux.c
  drivers/     virtio.c (the PCI transport, virtqueues) virtio-blk.c virtio-net.c ahci.c nvme.c ide.c e1000.c rtl8169.c xhci.c ehci.c i8042.c uart16550.c pl011.c bochsvga.c virtio-gpu.c virtio-input.c
               hda.c ac97.c virtio-sound.c fb.c simplefb.c ...
  include/     u.h (types), lib.h, port.h (Proc, Mach, Chan...), archfns.h, error.h, hearthsys.h (what Hearth's
               shared code is given); dat.h and fns.h per arch
```

`port/` never includes an architecture's headers; each architecture provides the functions listed in
`include/archfns.h` (page tables, context switch, interrupt control, cycle counter, `Ureg` access).

## From boot to process 1

Both boot paths ([platforms.md](platforms.md), "Boot") end in `main(Bootinfo*)` with the CPU in the kernel's
privilege level, interrupts off, on a boot stack, with the kernel mapped high. `main` then runs, in order:

| Step | What happens |
|-|-|
| 1. Early console | The framebuffer from `Bootinfo` and the first serial port, so every later step can print. `print()` goes to both, and to `kmesg` |
| 2. Memory | The physical allocator over the usable ranges; the kernel's own page tables replace the loader's (the direct map, the kernel image, the vmap region); the kernel heap |
| 3. CPU | Trap vectors; this CPU's `Mach`; FPU/SIMD state saving; on x86 the GDT, TSS and `syscall` MSRs |
| 4. Platform | x86: ACPI tables (MADT for CPUs and interrupt controllers, HPET, MCFG for PCI, FADT for power). ARM: the device tree. Interrupt controllers, the clock |
| 5. Time | A calibrated cycle counter, the tick, the real-time clock read once into `#c/time` |
| 6. Devices | Each `Dev`'s `reset()`, then PCI or device-tree enumeration and driver attach, then each `Dev`'s `init()` |
| 7. Other CPUs | Started, each to `schedinit()` on its own idle stack |
| 8. Process 1 | Made by hand: an empty address space, a namespace with `#R` at `/`, `#c` at `/dev`, `#e` at `/env` (with `MCREATE`) and `#p` at `/proc`, enough for a program run by `init=`, then `exec("/bin/init")`. `init` makes the namespace again from `/lib/namespace` (`newns`) and does the rest ([userland.md](userland.md), "Startup") |

Before rc (N3), step 8 was the **kernel monitor**, a command line inside the kernel with a command for each thing
`#c` serves as a file; it went when its cases moved to rc, `read` and `keys` (N3). `init=PATH` on the command line
makes process 1 that program instead of `/bin/init`, which is how the user-mode tests run (`init=/bin/calls`); and `test=NAME` runs a kernel
self-test in a kernel process (`ktest`) in its place.

Process 1 starts with `/dev/cons` open as file descriptors 0 (to read), 1 and 2, in a note group of its own, so any
program can be process 1 for a test; `init` may close and reopen them. When process 1 ends, the machine does: once
its files and namespace are closed, each `Dev`'s `shutdown()` runs (`#H` puts the file systems still attached on the
disk, [storage.md](storage.md), "Choosing the root at boot"), then QEMU's exit device, or a halt.

`cpus=N` on the command line starts no more than N, and those past it (or past 64) are **parked**: sent to a halt with
interrupts off, instead of being left spinning in the loader's loop. A spinning CPU wastes a core, and under VirtualBox on
Hyper-V it kept the first CPU's timer from waking it out of `hlt`. One that doesn't say within a second that it has
started is left, with its memory, and no more are started.

One part of step 3 runs early: the trap vectors are installed straight after the early console, before memory, so
a fault in any later step is a panic with a backtrace rather than a reset.

`print` takes C's `printf` verbs (`%d %llu %lx %s %p`...), not Plan 9's, so the compiler checks every call's
arguments against its format. Lines beginning `torch: ` are boot diagnostics, which tests don't compare
([build.md](build.md)).

The banner (`Torch x86_64: 4 CPUs, 7.6 GB`) goes to the console and the serial line. It carries no build sizes
or times, so test transcripts don't change with every edit (a Flare lesson).

## Memory

### Physical memory

The **direct map**: all of physical memory is mapped at a fixed offset in the kernel's half of the address space
(`KZERO`; Limine provides one there, the Linux arm64 path builds it), so the kernel reaches any frame through a
pointer. The page allocator starts on the loader's map, so a loader that puts it anywhere but `KZERO` (Limine asked
to randomise it) is refused with a panic; the kernel's own tables then map every range of the memory map there,
reserved and ACPI ranges included, in 2 MB and 1 GB pages where they fit. This
replaces Torch on Flare's window page and its `kmap` translations: DMA addresses are physical addresses, and a
kernel pointer converts with `PADDR(p)` and back with `KADDR(pa)`.

**The page allocator** is a buddy allocator over the usable ranges, orders 0 (4 KB) to 10 (4 MB), with a per-CPU
cache of up to 64 single pages, filled and emptied 32 at a time, so that most allocations meet no other CPU (the cache has a
lock of its own, only so that another CPU may empty it when memory is short); one lock, taken with interrupts off,
guards the allocator, and another the heap. Memory below 1 MB on a PC is never handed out. Each frame has a `Page` structure (an array indexed by frame
number, in the direct map) with its reference count, its owner (free, kernel, user, image cache, block cache) and
links for the image cache.

**The kernel heap** (`malloc`, `free`, `smalloc`): size classes from 16 bytes to 2 KB in slabs of a page each,
larger requests from the page allocator directly. `smalloc` may sleep until memory is free and is used where
failure isn't an option for the kernel's own bookkeeping; `malloc` returns nil, and every user-caused allocation
uses it and turns nil into the error `out of memory`.

**The vmap region** holds what must be virtually contiguous but needn't be physically: kernel stacks (each 16 KB
with an unmapped guard page below, so an overflow faults instead of corrupting the neighbour), and device memory
(`vmap(pa, size)` for MMIO, uncached). A stack that overflows faults on its guard page; on x86 that arrives as a
double fault on a stack of its own and is reported as `panic: kernel stack overflow`; on AArch64, whose exception would push onto the same stack again, the
kernel's synchronous vector first asks the MMU (`AT S1E1W`) whether the room below the stack pointer can be written,
and if not takes the exception on a stack of its own, to the same panic. One guard page catches
frames up to 4 KB, so kernel functions keep large buffers off the stack.

**The kernel image** is mapped at its link address with its text read-only and executable, its read-only data and
symbol table read-only, and its data writable; nothing but text can be executed (NX). The direct map's alias of
the same frames stays writable.

### The address spaces

Both architectures use 4 KB pages and 48-bit virtual addresses, user space in the low half and the kernel in the
high half.

| x86-64 virtual address | |
|-|-|
| `0` – `0x3F_FFFF` | Never mapped: null pointers and small offsets from them fault (4 MB, as Flare kept page 0 unmapped) |
| `0x40_0000` | Text (read, execute), then data (read, write), BSS, and the heap, growing up with `brk` |
| below `0x7000_0000_0000` | Segments attached by `segattach` with no address given are placed downward from here |
| `0x7000_0000_0000` up to the stack's guard page | `#g`'s segments, each at a place of its own chosen when it's given its size, the same in every process that attaches it, and kept until its memory goes (a removed segment still attached keeps it). Nothing else goes here, so attaching one never collides with a process's own segments or another of `#g`'s |
| `0x7FFF_FFFF_F000` and down | The stack: 16 MB reserved, growing down; an unmapped guard page below the reservation. The top page holds `Tos` ([abi.md](abi.md)) and the arguments |
| `0xFFFF_8000_0000_0000` | The direct map of physical memory (at the loader's offset) |
| `0xFFFF_C000_0000_0000` | The vmap region: kernel stacks, device memory |
| `0xFFFF_FFFF_8000_0000` | The kernel image (the top 2 GB, so `-mcmodel=kernel` addressing works) |

AArch64 uses the same layout: `TTBR0_EL1` maps the user half, `TTBR1_EL1` the kernel half, and the kernel image is
linked at the same top-2 GB address. The direct map alone is elsewhere, at `0xFFFF_0000_0000_0000`, the bottom of
`TTBR1_EL1`'s half, since that's where Limine puts it there and it can't be asked for another (`KZERO` is the
architecture's, in `port.h`). A process's tables are its own root in `TTBR0_EL1`; the kernel's are never copied into
them. User mappings are not global, and all of them go with one `TLBI ASIDE1` (every process is ASID 0 for now).

### Segments

A process's address space is a list of **segments** (Plan 9's), not a list of arbitrary mappings:

| Segment | Contents |
|-|-|
| Text | The program's code and read-only data, from the image cache, shared by every process running that program |
| Data | Initialised data: the image's pages, copy-on-write, so each page is copied at its first write, then private |
| BSS | Zeros, private; extended upward by `brk` |
| Stack | Private, grows down on fault within its reservation |
| Shared | `segattach("shared", ...)`: anonymous memory, committed whole when attached, shared with every child `rfork` makes after (with `RFMEM` or not); or a segment of `#g`, attached by name at its own address, committed whole when it was given its size and kept while `#g` names it or any process has it. Up to 24 attached segments a process; `exec` detaches them |
| Physical | `segattach` of a named physical range a driver offers (so far `fb`, the screen: [graphics.md](graphics.md)); only within the device mask. It has no pages of its own and commits nothing; `segfree` refuses it |

Each segment has a page table of its own (a two-level map of `Page*`), and the hardware page tables are a cache
rebuilt from segments on a fault, so `fork`, `exec` and shared segments only touch segments. A fault looks up the
segment holding the address: no segment is a note (`sys: trap: fault read addr=0x0 pc=0x401234`); a page not yet
there is made (zeros, a copy of data from the image, a page from the image cache); a write to a copy-on-write page
copies it.

### Copy-on-write rfork

`rfork(RFPROC)` without `RFMEM` gives the child the parent's segments: text shared outright, every private writable
page shared with a reference count and write-protected in both processes. The first write by either faults into the
copy: the page is copied if others still hold it, or just made writable again if not. This is Torch on Flare's M11
design unchanged, except that a copy is `memmove` through the direct map rather than DMA. The kernel's own writes to
user memory (a `read` into a buffer) take the same path, through `validaddr` and the fault handler.

Which pages are shared is in the segments alone: a page whose `Page.ref` is above 1 is mapped read-only whoever
faults on it, so the page tables need no copy-on-write bit. `rfork` gives each of the child's segments one more
reference on every page, then flushes the parent's mappings, which fault back in read-only.

**Sharing a segment whole** is the other way: text, attached segments, and with `RFMEM` data and BSS, are one
`Segment` held by several processes, and a page in it is the same memory for all of them. Each process still has
page tables of its own, so a change to such a segment's pages (a page copied for copy-on-write, given back by
`segfree` or `brk`) is a change to what the others may have mapped: the one making it marks each of them to forget
its mappings when it next runs (`procflushseg`), and the CPUs running them to do it at once (a TLB shootdown, below). The case
that needs it: an `RFMEM` child forks a copy, which shares the data's pages copy-on-write; the parent, which had them
mapped writable, must fault before its next write, or the write reaches the copy. Faults and changes in one segment
take its lock.

### Commit: memory is never overcommitted

Torch on Flare's hardening found that copy-on-write without accounting meant that once memory ran out, the next
process to write on a shared page died, whoever had used the memory. Torch keeps the fix as a principle.

- **The commit limit** is the frames left after the kernel's image, the boot reserve, and a floor kept for the kernel
  (an eighth of memory, at most 256 MB).
- **Committed** is the sum, over every private page that could ever need its own frame, of one frame each: data and BSS
  pages, heap pages up to the break, the committed part of each stack, every page shared copy-on-write counted once
  per process that could write it, and shared segments (`segattach`'s and `#g`'s), once each.
- Every operation that adds to it checks first and fails with `out of memory` if it would pass the limit: `rfork`
  (counting the parent's writable pages), `exec` (before the old image is released, so the failure is reported to a
  program that still exists), `brk`, `segattach`, `size` written to a `#g` segment's `ctl`, a pipe's buffer, a network conversation's buffers, a kernel
  stack. What a segment commits is counted in its process tree's `limit mem` too ("Limits", below), which can
  refuse it first.
- **Stacks** commit 256 KB when made (more if `exec`'s arguments need it). Growing past what's committed commits
  more at the fault; this is the one place a commit can fail outside a call, and it posts the note
  `sys: out of memory: stack`. A handler can catch it only if its frame fits in what's already committed, which,
  since the fault was below that, it usually doesn't: the process ends with the note as its status. A program that
  knows it will recurse deeply commits its stack ahead with `stackcommit(n)` (a library call that touches the
  pages).
- **The image cache's** pages (each program's text and data as read) are committed once per image, however many
  processes run it, and stay committed while the image is cached. An image no process runs can be given back: when
  a commit would fail, `commit` drops such images, least recently used first, until it fits (unless even all of them
  wouldn't be enough: then it fails without touching the cache). So the frames behind
  every promise stay real (a fault still finds one), and cached programs cost nothing that's wanted.
- **The block cache's** pages ([storage.md](storage.md)) are committed as the cache takes them, and it grows by
  itself only while there is memory nobody has been promised (past that a new block takes an idle one's place; only
  when every block is held or dirty does the cache commit like anyone else). When a commit would fail, the blocks nobody holds that aren't
  dirty are given back first, least recently used first (one read to have one again), and then the image cache's
  programs; again only if together they'd be enough. Dirty blocks are kept few for the same reason.

Each segment knows what it has committed (`Segment.ncommit`), and gives it back when its last reference goes. A
fault that finds no frame for a committed page (the kernel's own use has gone past its floor) posts
`sys: out of memory: fault addr=...`.

`/dev/sysstat` shows the limit and what's committed, in pages: `commit limit 110000 committed 3400`, after the line
`memory pages N free M`. What the caches could give back isn't shown as committed, so the limit less what's
committed is what a program can still have. Then `images N pages M`: the images cached and the pages they hold; and
`blocks N dirty M`: the block cache's.

### Images: shared text

The **image cache** (V6's text table, Plan 9's image cache; `port/image.c`) maps an executable, by its `Chan`'s
device, `dev` (for `#M`, the connection) and qid, to an `Image`: the text segment and the initialised data as read from the file, and the
entry point and BSS range. `exec` of a cached program reads nothing from the file: the process gets the text segment
itself (one `Segment` shared whole, its references counting the processes and the cache) and a copy-on-write copy of
the data (`dupseg`), so a data page is copied at its first write and an unwritten one stays shared. When the last
process running it exits, the image stays until commit wants its memory (above). A program file that's written while
cached (its qid version changes) gets a new image at its next `exec`; processes running the old one keep it, and the
old images go at the first `exec` of the file that finds them unused. Past 256 images, making one drops the least
recently used that no process runs: an image's segment maps and tables are the kernel's heap, which commit doesn't
count, so the cache mustn't grow without end. `/proc/n/segment` shows the sharing: a text
segment held by three processes and the cache has 4 references.

Images are read whole at the first `exec` (not page by page at faults), under the image's own `QLock`, so a slow file
server holds up only the `exec`s of its own programs; the list is guarded by a spin lock, since `commit` may drop
images while its caller holds a segment's lock. An image whose file couldn't be read goes with its last `exec`.
This is what makes static linking cheap ([design.md](design.md), D6) and what Torch on Flare's three `wm` windows ran
out of memory for want of.

### TLB maintenance

A process's page tables are its own even if it shares segments, and x86 flushes on a switch (PCID, and ARM's ASIDs,
are a later saving), so a user mapping is only ever cached by the CPU its process is running on. What changes for
others is a segment held by several processes (a page made copy-on-write by `rfork`, copied by a fault, given back by
`brk` or `segfree`): `procflushseg` marks each other holder (`newtlb`) and **shoots down** (`tlbshoot`) the CPUs running them: an
interrupt, at which each cuts its process's tables off at the root and reloads them, and says so; the sender waits.
Pages are given back only after that, with the segment's lock held throughout, so nobody has them again meanwhile. A CPU leaving a process goes to the kernel's own tables at
once, since the process may end elsewhere and its tables with it.

The kernel's own mappings change only in the vmap region, where what's unmapped is not used again until every CPU has
flushed: addresses given back wait on a list, and when there are 4 MB of them one shootdown of everybody makes them all good.

A CPU asked to flush may have its interrupts off, spinning for a lock. So nobody sends a shootdown holding an `ilock` (it
panics), a CPU waiting for the big lock or for another's shootdown looks for requests to itself as it spins
(`tlbpoll`), and one spinning for an `ilock` gets it soon, its holder waiting for nobody.

## Processes

`struct Proc` holds: pid, state, the parent and the child list, the address space (segments), the file descriptor
group (`Fgrp`), the namespace (`Pgrp`), the environment (`Egrp`), the note group, the rendezvous group, the notes
waiting and the handler, the current directory, the error string (`ERRMAX` 256 bytes), priority and accounting,
the kernel stack and saved context, limits, the device mask, the `nomount` flag, and the `Rendez` it sleeps on with
why (`ps` shows it: `Read`, `Pipe`, `Await`, `Sleep`, `Rendez`, `Semacquire`...).

| Operation | Behaviour |
|-|-|
| `rfork(flags)` | Plan 9's flags ([abi.md](abi.md)). `RFPROC` makes a child; without it, the flags change the caller. `RFMEM` shares the data, BSS and heap (not the stack): that's how threads are made. `RFREND` gives a new rendezvous group. Fails cleanly on the commit limit or on the parent's tree process limit |
| `exec(path, argv)` | Checks the ELF header and segments, checks commit, then releases the old image, maps the new one, builds the stack (strings at the top, `argv`, `Tos`), and returns into the entry point. `#!` scripts run their interpreter with the script as the first argument. Notes' handler is cleared |
| `exits(msg)` | Closes files, releases memory, the namespace and the environment if last, leaves `pid msg` for the parent's `await`; orphans have no parent and are freed as they end |
| `await(buf, n)` | The next child's `pid utime stime realtime 'msg'` (Plan 9's format), sleeping until one ends |

**Rendezvous and semaphores** are what programs wait for each other with (Plan 9's). `rendezvous(tag, value)`
meets another process of the same rendezvous group (`rfork(RFREND)` starts one; children share their parent's) that
comes with the same tag: the first waits on its group's chain, the second takes its value and gives it its own.
A semaphore is a `long` in the program's memory that it takes and gives back with atomic instructions of its own;
the kernel is asked only to wait (`semacquire`, `tsemacquire`) while it's 0 and to wake waiters (`semrelease`), which
it finds by the segment holding the word, so processes sharing memory find each other. libc's `Lock` is built on
them and costs no call when nobody else holds it.

**Killing and notes** follow Torch on Flare ([original kernel.md](../original%20docs/kernel.md), "Killing", "Notes")
with Plan 9's limits raised:

- A note is a string up to 128 bytes (a longer one is cut to 127); up to 32 wait per process. One more isn't
  posted: a write to `/proc/n/note` fails with `note not posted`. `kill` is never queued (it marks the process), so
  a full queue can't stop it; a killed process can't sleep, and doesn't run another instruction in user mode. A note
  the kernel posts (a fault's, an alarm, `notepg`'s to each member) to a full queue is dropped.
- A note makes the process's current or next interruptible sleep return with the error `interrupted`, and is taken on
  the way back to user mode: to the handler set by `notify`, with a `Ureg` and the note on the user stack; or,
  with no handler, the process exits with the note as its status. `noted(NCONT)` resumes at the (possibly changed)
  `Ureg`; `noted(NDFLT)` exits.
- Faults are notes (`sys: trap: fault write addr=0x... pc=0x...`, `sys: trap: divide error`, `sys: trap: illegal
  instruction`). A fault while in the handler kills the process.
- `/proc/n/ctl` takes `kill` (the process), `killgrp` (its note group), and `killtree` (it and every descendant, the
  answer to Flare's fork bombs). An orphan stays in the tree: each process knows its nearest living ancestor, which
  passes to its children when it ends, so a bomb whose processes fork and end is still one tree. A process made
  while a `killtree` runs inherits its parent's kill.
- Process 1 can't be killed and ignores notes other than its own faults. A `sys:` note written to its `note` file
  does reach it, and `/bin/init`'s handler continues past it (a wait it interrupts is waited again).
- **Interrupting from the console** (Ctrl+C, or Delete, when not in raw mode): the note `interrupt` goes to the
  console's note group as the key is typed, whether or not anyone is reading. That group is the note group of the
  process that last opened `/dev/cons` for reading (init's child that runs rc). The key also keeps its place in
  what was typed, and the line discipline acts on it there: the line being edited is dropped and the read ends with
  `interrupted`. A Ctrl+C typed while nobody reads is still there for the next read, which it ends; rc, which takes
  the note while it waits for the command, expects that read. Deciding at the moment of typing whether a key
  "belonged" to the read in progress was tried and dropped: it races with the prompt being printed, and transcripts
  stopped repeating.

**Limits** per process tree, written to `/proc/n/ctl` and inherited (and lowerable, never raisable, by a child):
`limit procs N` (descendants alive at once), `limit fds N` (open files), `limit mem N` (committed bytes). The
defaults: 1,024 processes, 1,024 files, no memory limit beyond the machine's. Each reached limit fails the call that
would pass it, with an error naming the limit (`limit procs 16 reached`); a write that would raise one fails too
(`limit procs is 16: it can be lowered, not raised`), and writing back what `ctl` reads changes nothing.

- **The process tree** of `limit procs` and `limit mem` is the process that set either and its descendants (one tree
  holds both limits). Writing one gives the process a tree of its own inside the one it was in (or lowers the one it
  already has), and the descendants alive then join it, with any trees they made; a child made in it is counted in
  it and in every tree around it, until it ends. So a shell's `limit procs 64` holds a fork bomb to 64, even one
  already going, without counting anything outside it, and the first process's 1,024 still holds everything. A
  limit below what's alive stops new children until enough have ended.
- **`limit fds`** is the caller's own: a process sharing a file table with another (`rfork` without `RFFDG`) is held
  by its own limit when it opens.
- **`limit mem`** is the most the tree's segments may commit ("Commit", above), in bytes: `none`, or a number, which
  may end in `k`, `m` or `g` for 2^10, 2^20 or 2^30 of them (`limit mem 64m` reads back `limit mem 67108864`). A
  segment is counted in the tree of the process that made it (`exec`'s, `brk`'s, `rfork`'s copies,
  `segattach`'s, and a `#g` segment's in the tree of whoever wrote its `size`), in every tree around that one, and
  in the machine's commit; it stays counted there until it goes, whoever holds it by then. When a process takes a
  tree of its own, the segments it and its descendants hold that were counted in its old tree move into the new one,
  so a shell's `limit mem 64m` holds what it already has too; a segment one of them shares with a process outside
  (a `#g` segment, an `RFMEM` sibling's data) moves with them. The image cache's text and data aren't counted in any
  tree: they're the machine's, shared by every tree that runs the program, and given back when nobody does. Kernel
  stacks and pipe buffers count only in the machine's commit (`limit procs` and `limit fds` bound them). The commit
  that would pass a tree's limit fails with `limit mem 4194304 reached`; a stack that can't grow for it posts
  `sys: limit mem reached: stack`. A limit below what the tree already holds stops it committing more until enough
  has gone. `exec` commits the new program's segments before it lets the old ones go, so it needs room for both.
- `ctl` reads `pri N`, then the three limits, then `devmask` (the devices taken away, `-` for none) and `nomount`
  when it is set, a line each ([files.md](files.md), "Confining a program"). Both are inherited and never undone;
  `rfork(RFNOMNT)` sets `nomount` too.

## Scheduling

- **Per-CPU run queues** with 16 priorities. User processes start at 8. A process that uses its whole slice (two ticks found it running and it has not waited) drops a
  level (to 4 at most); one that waits (for I/O, a lock, a child) rises back to its base. Kernel processes
  (`kproc`s, below) run at 13. `/proc/n/ctl` takes `pri N`, from 0 to 11 (12 to 15 are the kernel's), the base; children
  inherit it.
- **Starvation**: processes that always wait before their slice is out (two passing a pipe's bytes back and forth) would keep one
  that has sunk below them from ever running. So one that has been ready for a second goes to the end of its base priority's queue.
- **A user process is switched out** only on its way back to user mode: at a tick, if another of its
  priority is ready and it has had at least half a slice (the tick may come soon after it began), or for a better one (below); a kernel process runs until it waits.
- **The slice** is 10 ms. The tick is 100 Hz on every CPU at first (as Flare's timer 0); a tickless idle
  (programming the timer for the next event only) is a later saving, mostly for the laptop's battery.
- **Wakeup preemption**: a process woken at a higher priority than the one running preempts it only if that one has
  run at least 1 ms since it was switched in. Torch on Flare learned this when a process that rang the other CPU as fast
  as it could starved everything else (`cat /dev/random > /dev/null &`, M12). Any path that wakes and preempts must
  respect the minimum.
- **Where a process runs**: on the CPU it was last on, for its caches, unless that one is busy and another is idle.
- **Balancing**: a CPU with nothing to run takes the oldest ready process of the best priority from the CPU with the longest queue,
  and looks again at each tick. A process stays on its CPU otherwise.
- **Wired**: `wired N` written to `/proc/n/ctl` keeps a process, and the children it makes after, on CPU N; `wired none`
  undoes it. It's Plan 9's, for tests and measurement.
- **Idle** is `hlt` (x86) or `wfi` (ARM) with interrupts enabled atomically (`sti; hlt` on x86; on ARM, `wfi` with
  interrupts masked wakes on a pending one), which closes the lost-wakeup window Torch on Flare patched by moving
  the pc past `wait`.

## Many CPUs

`struct Mach` is per CPU (Plan 9's `m`): its number, the process running (`up` is `m->proc`), its run queue, its
idle stack, its counters for `/dev/sysstat`, its page cache, its TLB state. x86 reaches it through `GS` (swapped on
entry from user mode), ARM through `TPIDR_EL1`. Up to 64 CPUs (`MAXMACH`), so a CPU set fits a 64-bit mask.

**Inter-processor interrupts**: reschedule (there's a process for that CPU to run, or a note for the one it's running),
TLB shootdown, and stop, an NMI, for a panic and the machine's end: each CPU halts where it is, and a panic says where that was.
On AArch64 they're the GIC's software-generated interrupts, and ARM has no NMI: a CPU spinning with its interrupts off
isn't stopped, and a panic says so.

### Locks

| Kind | Use |
|-|-|
| `Lock` | Spin lock, short critical sections, never held across a sleep. `ilock` also disables interrupts, for data an interrupt handler touches |
| `QLock` | Sleeping lock, for anything held across I/O (a channel's state during a 9P exchange, a Hearth inode) |
| `RWlock` | Many readers or one writer, for the image cache. The namespace has none: lookups take a `Lock` on the mount table, `bind` and `unmount` a `QLock`, and a union, once made, is never changed but replaced, so a walk holds it without a lock |
| `Ref` | An atomic reference count |
| `Rendez` | `sleep(r, cond, arg)` sleeps until `cond(arg)` is true and `wakeup(r)` wakes the sleeper; `tsleep` adds a timeout. Checking the condition under the rendez's lock is what makes a lost wakeup impossible |

**Stage 1 (D8): one big lock.** A process in the kernel holds `biglock` (`up->big`); the scheduler lets it go as the process
leaves its CPU and takes it again before the process carries on; interrupt handlers don't take it (they use `ilock`s and
`wakeup`). That gives a correct SMP
kernel immediately: processes run in user mode on all CPUs, the kernel runs on one at a time. It's the general form of
Torch on Flare's second-CPU design, where CPU 2 ran user mode only. What the big lock does not cover is user memory: another process
sharing it, on another CPU, may change it between two looks. So a name is copied as it's checked (`validname`), a stat record before
it's checked, and nothing of the user's is touched with an `ilock` held (a fault then panics). And touching user memory may wait: the fault
wants its segment's lock, which a process sharing the segment may have, and the big lock goes while it waits. So nothing the big lock alone
keeps good (a `Proc` from `pidproc`, a variable in `#e`, a directory entry's name in a device's buffer) is held across it: what comes from the
user is copied in before the thing is looked for, and what goes out is made in the kernel's memory first (`dirout`).

A `Rendez` may go as soon as its sleeper returns (it may be on the sleeper's stack), so `sleep`, woken, takes and lets go its lock once more: by then whoever
woke it has let it go. Work in the kernel that lasts as long as a program asks (a long write to the console, a long read of
`random`) lets others have the big lock as it goes (`bigbreathe`).

A CPU whose process makes one call after another would take the lock again before another saw it free, so letting it go
with others waiting it stands aside for a moment until one has it.

**Stage 2: finer locks**, in the order measurement says (`biglock`'s waits in `/dev/sysstat`, and `#k/prof`). Out of the big lock
so far (N6): the scheduler's queues, the page allocator and the heap, timers and the console, which have their own locks; **page faults** (a process's
list of segments only it changes; a segment's pages have its lock); **reading and writing pipes** (`Dev.nobig`: `pread` and
`pwrite` take the big lock for any other device); the network, `#l` and `#I`, whose stack has one lock of its own ([network.md](network.md)); `semacquire`, `tsemacquire`, `semrelease`, `rendezvous`, `sleep`, `alarm`, `nsec` and
`errstr`. What such a path comes to need of the rest, it takes the big lock for: a stack's commit (which may empty the caches), and the close
of a file whose last reference it finds it has. Next, as measurement says: the
system calls that only read (`read` on Hearth through the block cache, `stat`). `biglock` stays around what hasn't been converted. Lock order is documented in
`port.h`, at `Lock`; checks of it in debug builds (a rank for each lock) are to come. Checked now: a process leaving its CPU with an `ilock`
held, a shootdown sent or user memory touched with one, and a lock waited for half a minute, each a panic.

## Traps, system calls and interrupts

**Entry.** Every way into the kernel from user mode saves the full register set as a `Ureg` at the top of the
process's kernel stack (as Torch on Flare's trapframe), switches to the kernel's stack, and (stage 1) takes
`biglock`, unless it's an interrupt, a page fault or a call that does without. The return path, `uret`, is the one way back to user mode: it delivers notes, enacts a kill, reschedules
if asked, lets `biglock` go, and restores the `Ureg`. It looks for anything due until there's nothing, with interrupts off, and they stay off until the process is in user
mode: a note posted after the last look is followed by an interrupt from the CPU that posted it.

| | x86-64 | AArch64 |
|-|-|-|
| System call | `syscall` (number in `rax`, arguments in `rdi rsi rdx r10 r8 r9`, result in `rax`) | `svc #0` (number in `x8`, arguments `x0`–`x5`, result in `x0`) |
| Fault | IDT vectors 0–31; page faults give the address in `cr2` | Synchronous exception; `ESR_EL1` says why, `FAR_EL1` where |
| Interrupt | IDT vectors 32–255 from the local APIC (IOAPIC lines and MSIs routed there) | IRQ exception; the GIC's acknowledge register says which |

**System calls** dispatch through a table indexed by number ([abi.md](abi.md)); each checks its user pointers with
`validaddr` (the range is in a segment, and writable if written) before touching them, and copies strings in with a
length limit. A call returns a value or, after `error()`, -1 with the process's error string set.

**Floating point and SIMD** state is saved eagerly: a user process's registers are saved (`fxsave` on x86) when it
leaves the CPU and restored when it comes back; kernel processes have none. A new process and every `exec` start from
the default state (all exceptions masked, round to nearest); `rfork`'s child starts with the parent's registers;
a note handler's use of them is undone by `noted`. Lazy saving (trap on first use after a switch, as Plan 9 did) is
for when measurement says it's worth it. The kernel itself uses no FPU or SIMD except in marked sections
(`fpukenter`/`fpukexit`) for `memmove` and checksum loops.

**Interrupts.** A driver calls `intrenable(irq, handler, arg, name)` for a line (an IOAPIC line, a GIC interrupt
number), or `pciintrenable(pcidev, handler, arg, name)` for a PCI function: that one is by MSI-X if the function has
it, otherwise MSI, with a vector of its own, which the architecture's `intrmsi` gives with the address and data the
device is to write (on x86-64, vectors 64 to 239 to this CPU's local APIC; on AArch64, an LPI by the GICv3's ITS,
which knows the function by its requester ID through the device tree's `msi-map`, or an SPI of a GICv2m frame's; all
to the first CPU). Handlers run with interrupts off on the
CPU that took them, do the least they can (read the status, acknowledge, `wakeup` a `Rendez`), and leave the rest to
a **kproc**, a kernel process the driver started (`kproc("ether0", etherproc, ctlr)`). PCI devices use MSI or MSI-X wherever they
have it. A driver of one that may not asks then for `pcilineenable`, its INTx pin: ACPI's `_PRT` says which line of the IOAPIC's that's wired to
([platforms.md](platforms.md), "ACPI"). A line is shared by whatever is wired to it, so such a handler looks whether its device
interrupted, and has it let go of the line; functions with no driver have their INTx turned off, and a line
that won't stop is masked. A device whose line isn't known is polled: by what waits on it (a virtio request, every millisecond), or by its kproc
on the tick. A wait for a device that holds a buffer (`tsleepkeep`) isn't cut short by a note or kill, which are
kept for after, since the next request would reuse what the device still has.

## Errors in the kernel

Plan 9's: a function that can fail calls `error(Enonexist)` (or `error("text")`), which unwinds to the nearest
`waserror()` in this process's kernel stack, like a `longjmp`:

```c
if(waserror()){         /* taken when something below calls error() */
    cclose(c);
    nexterror();        /* pass it on to the next waserror up */
}
c = namec(path, Aopen, mode, 0);
...
poperror();             /* done: forget this handler */
```

The system call entry has the outermost `waserror()`, which sets the error string and returns -1. Error strings are
constants in `error.h` (`Enonexist "file does not exist"`, `Eperm "permission denied"`, `Enomem "out of memory"`,
`Einuse "file in use"`, `Eintr "interrupted"`, `Ehungup "i/o on hungup channel"`...), or formatted for context
(`"limit procs 1024 reached"`). Torch on Flare returned codes to save bytes; this is the form both parents used.

## Time

- **The cycle counter**: TSC on x86 (calibrated at boot against the HPET, or the PIT if there's no HPET; invariant
  TSC is required for SMP-consistent time, otherwise the HPET is the clock), `CNTVCT_EL0` on ARM (its frequency is in
  `CNTFRQ_EL0`). Calibration takes seven windows of 10 ms and the middle rate of them, for the TSC and for the local
  APIC's timer alike: in a virtual machine single windows are wrong in both directions. The TSC is the clock only
  if the CPU calls it invariant, the windows agreed to within a hundredth, and CPUID doesn't say the machine is
  virtual; and while it is the clock it is compared with the HPET once a second, which takes over if the two part
  by more than a hundredth (VirtualBox calls its TSC invariant, and it has run at a seventh of its rate).
  `clock=tsc` and `clock=hpet` on the command line choose, for testing. `nsec()` is nanoseconds since 1970, from the counter plus the boot time read from the real-time clock
  (CMOS on PCs, the device tree's RTC or the network on phones) and adjusted by writes to `#c/time`. The real-time
  clock counts whole seconds and is read once, so the time of day starts up to a second behind it.
- **More than one CPU**: the first looks after the clock. If the TSC is to be it, each CPU's is compared with the first's as it starts, and
  if either is ever seen to be behind what the other has read, the HPET is the clock.
- **Timers**: each CPU keeps a sorted list of `Timer`s (sleep timeouts, alarms, driver timeouts) set on it; its tick runs the
  ones due. Taking one out waits for it, if another CPU is running it. `alarm(ms)` posts the note `alarm`.
- **The tick** (100 Hz) also does accounting and the slice.

## kprocs

Kernel processes have no user address space and run kernel functions: per-driver workers, the Hearth journal
committer, the block cache writer, TCP's timers, the reaper of orphans. They're in `/proc` like any process (their
names in `ps` start with `k`), can sleep, and are killed only at shutdown.

## Debugging the kernel

| Tool | What it gives |
|-|-|
| `kmesg` | A ring of 64 KB of everything printed; `/dev/kmesg` reads it |
| `lastlog` | The previous boot's `kmesg`, from a reserved range of RAM that survives a warm reset (pstore's idea); `/dev/kmesg.last`. `kmesg` itself lives in that range: the lowest usable memory above 1 MB, which is the same address on every boot of a machine whatever the kernel's size. A mark and a count say whether what's found there at boot is a log; firmware may have written on it, and a machine that clears memory on reset (VirtualBox) has none. On real hardware without a serial port this is how a panic is read after rebooting ([bringup.md](bringup.md)) |
| `panic` | Stops the other CPUs (and says where each was), prints the registers, a backtrace with function names (the kernel carries its own symbol table, made by `tools/mksyms.py` and linked in as its last section, as Flare's `.flr` carried its `FSY1` trailer), and the last lines of `kmesg`, on the screen and the serial line; then waits, or reboots if `panic=reboot` is on the command line |
| UBSan | The kernel is built with `-fsanitize=undefined` in debug builds (`DEBUG=1`, the default); each report is two `kmesg` lines, `ubsan: what` and `torch:   file:line:column`, and the kernel carries on. After 32 reports it says so and stops reporting |
| `#k/prof` | Sampling profiler: the pc on each tick on every CPU, by function in the kernel and by program outside it, read as `count function` lines, most first; `prof start`, `prof stop` written to `#k/profctl` (Flare's `--profile`, inside the machine; kernel(3)) |
| `#k/trace` | Tracepoints in the scheduler, system calls and drivers, streamed as text lines while open |
| `/dev/sysstat` | Per CPU: context switches, interrupts, system calls, faults, TLB shootdowns, ticks and idle ticks, `biglock` waits and the milliseconds they took; plus memory, commit, image-cache and block-cache lines. Writing zeroes the counts |
| `/proc/n/` | `status`, `ns`, `segment`, `regs` (the user registers of a stopped process), `mem`, `text`, `ctl` (`stop`, `start`, `kill`...), `note`, `noteid`, `fd` |
| QEMU's GDB stub | Source-level debugging of the kernel in QEMU ([build.md](build.md)) |

## Tables and limits

Nothing is a fixed array sized at compile time unless it's per CPU. Everything else grows, and what a runaway
program could exhaust has a limit that fails cleanly:

| | Limit |
|-|-|
| Processes | Per tree, `limit procs` (default 1,024); system-wide only memory |
| Open files | Per process, `limit fds` (default 1,024) |
| Path length | 1,023 bytes; each element 255 |
| Error string | 255 bytes |
| Arguments to `exec` | 1 MB together |
| Notes waiting | 32 |
| Children's ends waiting for `await` | 128; more are dropped, as Plan 9's |
| Mount table | Grows; per namespace 4,096 entries |
| Union members | Unlimited (each is a mount entry) |
| Posts in `#s` | 1,024, for the machine |
| Segments in `#g` | 64, for the machine; each is committed whole |
| Network conversations | 1,024 a protocol, for the machine (TCP's in Time_wait give way); 16 an Ethernet interface in `#l` |
| Network interfaces, routes | 1,024, 256 |
| Requests outstanding on one 9P connection | 1,024, abandoned ones (a client killed while it waited) included |
| Mounts nested (a connection that is a file in a mounted tree) | 4 deep |
| CPUs | 64 |
| Physical memory | What the direct map holds: 64 TB on x86-64's 48-bit layout |
