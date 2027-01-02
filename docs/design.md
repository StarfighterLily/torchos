# Torch: design

Why Torch is shaped the way it is. [pitch.md](pitch.md) says what it's like to use; this says what it believes, where
each part comes from, and the decisions made so far, with what was given up for each. The technical documents
([kernel.md](kernel.md) onwards) refer back to the decisions here by number (D1, D2...).

## 1. What Torch believes

**1. A personal computer has one owner.** Unix's users and groups, and its `root`, were made for a machine shared
by many people who didn't trust each other. A laptop or a phone has one person. Torch has one owner per machine,
no superuser, and no logins at the console (a passphrase can unlock the machine's keys at boot). Programs are
still kept apart, but by namespace, not by user (principle 2).

**2. What you can name is what you can touch.** Each process has its own namespace: a table that says which device
or file server appears at which path. A process can reach nothing it can't name. So a sandbox is a namespace with
less in it, plus a mask of the kernel devices (`#x` names) it may still attach. There is one mechanism for both
organising files and confining programs, and it is the one Plan 9 built everything on.

**3. Everything is a file, and every file can travel.** Devices, processes, network connections, windows, the
battery: all of them are file trees served by the kernel or by ordinary programs, and all of them speak 9P. 9P goes
over a pipe on one machine and over TCP between machines, so any tree can be exported to another of your machines.
Links between machines are sealed with keys the machines exchanged when you paired them.

**4. State reads as the commands that make it.** Every control file, read, gives back the text that, written to
it, recreates the current state. `/proc/n/ns` reads as `bind` commands; `/net/ipifc/0/ctl` reads as the `bind` and
`add` lines that configured it; `/dev/audioctl` as `rate 44100` and `volume 70`. Saving a configuration is `cat`;
restoring it is `cat` the other way. Torch on Flare's `ns` worked like this already. Torch makes it a rule for
every `ctl` file ([files.md](files.md), "The ctl grammar").

**5. Failure is an answer, not a surprise.** The system says no at the moment you ask, in words, rather than
failing later somewhere else. Memory is never overcommitted, so there is no out-of-memory killer. Every call that
fails sets a text error (`errstr`). Every fixed resource has a limit that fails cleanly when reached, and each
limit is tested ([build.md](build.md), "torture"). Disks are journaled, and Ash keeps every day's files.

**6. Small enough to read.** The portable kernel has a line budget (§6), as Torch on Flare's had a byte budget.
There is one way to do each thing: no `ioctl` next to `ctl` files, no signals next to notes, no symbolic links
next to `bind`, no dynamic libraries next to static ones. Each feature is a file tree or a program before it is a
new system call. There are 38 system calls, and new ones need a reason recorded here.

## 2. Where each part comes from

Torch is a blend. The rule for choosing which parent to follow: take Plan 9's **interfaces** (namespaces, 9P,
devices as file trees, notes, `rfork`, `errstr`, UTF-8) and V6's **plainness** (one simple kernel, a buffer cache, a
text table, inodes, `/etc/rc`-style startup, the manual), and add Torch's own where neither had an answer for a
personal machine with several boxes.

### From Sixth Edition Unix

| V6 | In Torch |
|-|-|
| A kernel you can read in full (about 9,000 lines) | The line budget (§6) |
| `fork`, `exec`, `wait`, `exit` | Kept as library calls on `rfork`, `exec`, `await`, `exits` |
| The `u` area: per-process kernel state and stack | `up`, the current process, and a kernel stack per process; Plan 9's `up` is V6's `u` grown up |
| `sleep(chan)` / `wakeup(chan)` | `sleep(rendez, cond, arg)` / `wakeup(rendez)`, Plan 9's form, which can't lose a wakeup |
| The buffer cache (`bread`, `bwrite`, `brelse`) | Hearth's block cache, the same shape |
| The text table: processes running the same program share its code | The image cache ([kernel.md](kernel.md), "Images"): on Flare this was always "Later"; now it's from the start |
| Inodes, i-numbers, directories as files of entries | Hearth's layout ([storage.md](storage.md)): the inode table is itself a file |
| `/etc/rc` run by `init` at boot | `/lib/startup`, an rc script run by `init` |
| The manual in sections, `man` | Kept: `man 1 ls`, sections 1 (commands), 2 (library), 3 (devices), 4 (file servers), 6 (formats), 8 (administration) |
| `ed` | Kept, as on Torch on Flare |

### From Plan 9

| Plan 9 | In Torch |
|-|-|
| Per-process namespaces, `bind`, `mount`, unions | Kept as they are; the only permission mechanism for programs (principle 2) |
| Kernel devices named `#x`, each a small file system | Kept; the catalogue is in [files.md](files.md) |
| 9P2000 | Kept exactly, so Torch talks to Plan 9, 9front, plan9port and Linux's v9fs |
| `rfork` with flags; `exits(msg)`; text exit status | Kept |
| Notes instead of signals | Kept |
| `errstr`, `waserror()`/`poperror()` in the kernel | Kept |
| UTF-8 everywhere, runes | Kept |
| `/proc`, `/srv`, `/env`, `/net` with clone files and dial strings | Kept |
| rio: windows as file servers | Lantern ([graphics.md](graphics.md)) |
| `cpu`, `import`, `exportfs` | `carry`, `import`, `export`, over sealed links |
| Venti and fossil's daily dump, `yesterday` | Ash ([storage.md](storage.md)): a content-addressed archive of daily snapshots |
| factotum (the key agent) | Tinderbox, simpler: keys between your own machines only |
| `hostowner`, terminals as single-user machines | One owner, no other users at all |
| Segments, `segattach`, `rendezvous`, semaphores, libthread | Kept |
| rc | Kept, Torch's dialect ([userland.md](userland.md)) |
| Static linking only | Kept |

### From Torch on Flare

Native Torch is a rewrite, not a port: Flare's kernel and programs are Ember for a 16-bit machine, and their sizes,
addresses and tricks don't carry over. What does carry over is the behaviour, which was tested in detail.

| Torch on Flare | In Torch |
|-|-|
| The design: V6 shape with Plan 9's ideas, single user | Kept, and the single user made a principle |
| `#R`: the whole system on a cartridge, no disk needed | `#R` is the boot image, a tar archive the boot loader loads; boot with no disk at all |
| Memory never overcommitted (hardening, 2026-11-14) | Principle 5 |
| `ns` printing the commands that rebuild a namespace | Principle 4, for every `ctl` file |
| Text control files, `kill` through `/proc/n/ctl` | Kept |
| init respawning a shell that was killed; init unkillable | Kept |
| The interrupt key posting `interrupt` to the reader's note group | Kept |
| `rc` refusing recursion that would overrun its stack, once-only "too many arguments" | Kept as limits that fail cleanly |
| A union stopping at a busy file instead of serving the next directory's (the `/lib/motd` bug) | Kept as the rule for unions |
| Minimum slice before a wakeup preempts (the `cat /dev/random` freeze on two CPUs) | The scheduler's rule ([kernel.md](kernel.md), "Scheduling") |
| Tests as typed sessions compared with recorded transcripts | The test method ([build.md](build.md)) |
| `torture`: every table filled, every limit reached, a system-call fuzzer | Ported first, kept running |
| `wm` as a file server with per-window namespaces | Lantern |
| `ramfs`, `/srv`, `mount` over a pipe | Kept, but speaking 9P2000 (D5) |
| The programs: `rc ed tar grep sed sort as lisp...` and their tests | Their behaviour and test transcripts are the specification for the native versions |

### What Flare couldn't afford, and Torch now has

Each of Torch on Flare's "Not yet" lists, and what happens to it:

| On Flare | In Torch |
|-|-|
| Swapping | Not planned (D11): today's smallest targets have 1 GB or more; commit accounting covers the rest |
| Sharing text between processes that `exec` the same program | The image cache, from the first process milestone |
| A fork bomb filled the process table until it burned out; no way to kill a tree of note groups | `/proc/n/ctl` takes `killtree`; each process tree can have a process limit (`limit procs 256`) |
| 16 processes, 48 channels, 40 mount entries, 8 posts, 4 mounted servers, unions of 4 | Tables grow as needed, with limits per process for what a runaway could exhaust |
| `#R` flat, 23-character paths; disk names 16 characters, case folded | Paths up to 1,023 bytes, names up to 255, UTF-8, case kept |
| No error redirection in rc (`2>`) | rc has `>[2]` and `>[2=1]` |
| No `$PATH`, no `export` | Still no `$PATH` (`/bin` is a union); environment variables are `/env`, shared or copied by `rfork` |
| Path-based mount protocol, not 9P | 9P2000 |
| No networking | TCP/IP in the kernel, `/net`, sealed 9P between machines |
| A kernel in one 52 KB space with no locks | Many cores, locks, a kernel of any size within the line budget |
| No history or line editing | The console's line discipline has both, for every program that reads lines |

## 3. Torch's own ideas

These are what makes Torch more than a blend:

1. **No root.** One owner; confinement by namespace and device mask; nothing on the machine can become more
   powerful than the process that started it. (Plan 9 had `hostowner` and users; Torch drops users entirely.)
2. **Replayable state** (principle 4), as a rule for every control file, checked by a test that reads each one and
   writes it back ([build.md](build.md)).
3. **Never overcommit** (principle 5), with commit accounting that covers copy-on-write, stacks and shared
   segments ([kernel.md](kernel.md), "Commit").
4. **Your machines as one system.** Pairing gives each pair of your machines shared keys; `import`, `export` and
   `carry` use them; Ash can archive one machine's files on another ([network.md](network.md)).
5. **Hearth and Ash together.** A plain journaled file system for today, and a deduplicated archive for every day
   before, with `yesterday` and `/n/ash/YYYY/MMDD/` as the way back.
6. **Line editing in the terminal, not the program.** The console and Lantern's windows edit lines and keep
   history for every program that reads lines, so no program needs a readline of its own.
7. **Disks are read-only until told otherwise.** A storage device refuses writes until its `ctl` is written
   `writable`, which only the boot configuration and the installer do. A Torch test boot on a laptop with Windows on
   it can't damage Windows by accident ([storage.md](storage.md), "Write protection").

## 4. Decisions

Each decision gives what was chosen, what else was considered, and why. Changing one means editing it here first.

**D1. 64-bit only: x86-64 and AArch64.** Not i386, not 32-bit ARM. Every phone from 2015 on and every PC from
about 2006 on is 64-bit, and a single pointer size keeps the kernel simple. RISC-V 64 is a candidate third
architecture, in QEMU only, once two are done, since a third port is cheap when two exist. *Open*: if the old laptop
turns out to be 32-bit only (a Core Duo, an Atom N270), it can't run Torch ([bringup.md](bringup.md) says how to
check).

**D2. The kernel and the system are written in C (C17, freestanding), compiled by clang.** Considered: Rust (safer,
but its abstractions fight a Plan 9-shaped kernel, and the build is heavier on a Windows host), Zig (young), Ember
(no native compiler exists). C is what V6 and Plan 9 were written in, so their designs translate directly; clang
cross-compiles to both architectures from one install, on Windows too; and C's small size matches principle 6.
Style is Plan 9's: short functions, few macros, no clever preprocessor tricks, `waserror()` for errors in the
kernel. Sanitisers (UBSan in the kernel, ASan on the host for libraries) make up some of what Rust would have given.
Ember returns as Torch's own language with a native compiler (D14).

**D3. Boot through Limine first; a native loader later, if ever.** Limine boots x86-64 by BIOS and UEFI, and AArch64
by UEFI, with one protocol: it hands over a memory map, a direct map of physical memory, the framebuffer, the ACPI
or device tree pointer, started CPUs, and loaded modules. Writing that ourselves for two firmware types and two
architectures would be months before the first line of kernel. Phones don't have UEFI, so the kernel also accepts
the **Linux arm64 boot protocol** (an Image header, the device tree in `x0`), which Android boot loaders use. Both
entries fill one `struct Bootinfo` before anything else runs ([platforms.md](platforms.md), "Boot").

**D4. A monolithic kernel with file servers in user mode, as Plan 9.** Device drivers, the IP stack and Hearth are in
the kernel; Ash, Lantern, FAT, USB class drivers, DNS, the key agent and anything else that can be a file server is
a program. Considered: a microkernel (every driver a process), which would cost a context switch per disk block
and a lot of protocol for no gain on a single-owner machine.

**D5. 9P2000 is the only file protocol.** Torch on Flare used its own path-based protocol to save kernel bytes.
Native Torch speaks 9P2000 for every mount, local or remote, so a Torch file server works with Plan 9 tools and the
reverse. Internally the kernel uses Plan 9's model too: channels walked a name element at a time, identified by
`qid`s, which is also what makes mount points exact rather than textual.

**D6. Static executables in ELF64; no dynamic linking.** The toolchain (clang, lld) makes ELF; static linking keeps
`exec` simple and programs self-contained; the image cache shares the code of programs run many times, which was
dynamic linking's main gain. Programs are linked at a fixed address; no ASLR in the first versions, so tests are
repeatable (later: position-independent executables and randomised placement, as a hardening step).

**D7. One owner, no users.** Files keep 9P's owner fields for compatibility, filled with the owner's name; only the
owner's permission bits mean anything locally (`chmod +w`). Confinement is by namespace (principle 2).

**D8. A big kernel lock first, then finer locks.** The first SMP kernel holds one lock while in the kernel, released
while a process sleeps: correct from day one, as Torch on Flare's single-kernel-CPU design was. Then the scheduler,
memory, and the busiest paths (pipes, Hearth reads, the network) get their own locks, measured with
`/dev/sysstat` and `#k/prof` ([kernel.md](kernel.md), "Locks").

**D9. TCP/IP in the kernel, written for Torch.** The `/net` interface is Plan 9's, and ARP, IPv4, ICMP and UDP are
small. TCP is the large part. The alternative was lwIP's TCP behind Torch's `/net` interface, which is mature and
BSD-licensed but brings its own threading model. The owner chose Torch's own (2026-11-30), since TCP is well specified. It's
an engine that knows nothing of IP, processes or locks, so that the host can run two of them against each other over
a wire that loses, repeats and reorders ([network.md](network.md)); as built it's a thousand lines.

**D10. Crypto from small audited libraries.** Monocypher (X25519, ChaCha20-Poly1305, BLAKE2b, Argon2) for pairing,
sealed links, Ash's hashes and the key store; BearSSL for TLS to the outside world. Both are small, C, permissively
licensed, and need no allocator. No crypto of our own invention beyond putting these together (and that, as the
Noise protocol's patterns, not new ones). The roots TLS trusts are Mozilla's, as curl publishes them (MPL 2.0): the
owner chose to follow curl's lead (2026-12-14) rather than keep a list of our own or ship none.

**D11. No swapping.** The smallest target has far more memory than Torch needs; with no overcommit, a full machine
says `out of memory` rather than thrashing. Reconsider only if a target proves too small.

**D12. A framebuffer and software drawing; no GPU drivers.** UEFI's GOP, the BIOS's VESA modes through Limine, the
phone's boot splash buffer, and virtio-gpu in QEMU all give a linear framebuffer. Lantern draws in software. GPU
drivers are each larger than the kernel.

**D13. Hearth is a journaled inode file system, not copy-on-write.** A copy-on-write tree (as ZFS, btrfs, fossil,
gefs) gives snapshots for free but is several times the code and hard to make crash-safe. Hearth is ext2's shape with
a metadata journal, and Ash gives the history ([storage.md](storage.md)). Snapshots are per file consistent, not
instant across the tree, in the first version.

**D14. Ember comes back as Torch's native language.** Ember was Flare's C-like systems language. On Torch, the system
is written in C (D2) and Ember gets a native compiler later (roadmap N14), built on QBE as its back end, to make Torch
self-hosting. Until then Torch's programs are built on the host.

**D15. No Wi-Fi, Bluetooth or GPU acceleration in scope.** Each is a project the size of Torch itself (firmware
blobs, 802.11 state machines, vendor GPUs). Wired Ethernet, including USB Ethernet adapters, is the network.

**D16. QEMU is the main development machine; VirtualBox the second.** QEMU runs on Windows, is scriptable, has a GDB
stub, virtio devices and an exit device for tests, and emulates AArch64. VirtualBox behaves more like a real PC (AHCI,
Intel Ethernet, HDA, its own firmware), so every milestone that touches hardware is checked there too before real
hardware ([build.md](build.md)).

**D17. Ports go through `ape`; numbers come from musl and David Gay.** Programs written elsewhere (awk, Lua, and
cproc and QBE in N14) are built unchanged (cproc but for D18's changes) against `ape`, a POSIX subset over libc ([userland.md](userland.md),
"Libraries"), rather than libc being made POSIX. Its headers give each name whose meaning differs from libc's
(`open`, `stat`, `dup`, `wait`, `sleep`, `gmtime`), and each call that can fail, since POSIX's set `errno` where
libc's leave only the error string (`read`, `close`, `remove`), another symbol by an asm label, so a port's `open` is
ape's and libc's own callers keep theirs, and the two link into one program. Floating point is ape's and libm's alone: libc's
`print` stays integer, as every program but the ports needs. The math library is musl's (1.2.6, MIT: its double and
float functions and `fenv`), not written here, because getting the last bit right is a project of its own;
`printf`'s `%e %f %g` and `strtod` are David Gay's `dtoa.c` (netlib, permissive), which rounds correctly both ways,
as Plan 9, the BSDs and Python use it. awk's grammar is made at build time by Berkeley yacc (byacc, public domain),
built for the host by the build itself. All the owner's choices (2026-12-14) over FreeBSD's msun, musl's own conversions
and code of our own.

**D18. Torch's C compiler is cproc, QBE and Plan 9's cpp.** N14's compiler is three programs, as C compilers were
before they were one: `cpp`, the preprocessor; `cproc-qbe`, cproc's compiler proper (C11 and some of C23, ISC),
which writes QBE's intermediate language; and `qbe` (QBE 1.3, MIT), which writes assembly for x86-64 and AArch64
alike (`-t`). cproc's driver runs them. QBE is built on `ape` (D17) with one change (`ports/qbe/torch.diff`, below), cproc with Torch's changes (`ports/cproc/torch.diff`, below). cproc has no preprocessor
of its own that works (its `pp.c` stops at `#include` and `#if`), and its README asks for the system's, so Torch's is
Plan 9's: Dennis Ritchie's `cpp`, under the Plan 9 Foundation's MIT licence since 2021, about 3,000 lines, with C99's
variadic macros. It's built on Torch's own libc, which is near enough to Plan 9's that the difference is a page of
glue in `ports/cpp` (its stdio's messages, `ctime`, `getwd`, `strncpy`, `strtok`, `atol`, and a `dirfstat` that
allocates), and changed only where the kernel's uACPI needs what GCC's and clang's preprocessors do (below). The owner's choice (2026-12-15) over writing a preprocessor, porting mcpp or ucpp,
or finishing cproc's own. A program's headers are where Plan 9 kept them, which is where Plan 9's `cpp` already
looks: Torch's own (`u.h`, `libc.h`, `fcall.h` and the libraries') in `/sys/include`, a machine's own in
`/$objtype/include` (every image has both machines', as Plan 9's tree had every machine's), and ape's in `/sys/include/ape`, which the driver (`cproc`, its `config.h` in `ports/cproc`)
puts first, so that a program from elsewhere compiles as it is; Torch has no compiler's headers, so ape has its own
`stddef.h`, `stdarg.h`, `stdint.h`, `limits.h` and `float.h`, each type the one clang's give, which the host's builds
use too. The assembler, `as`, is Torch's own (userland.md), one program for both machines, and its
objects are the same bytes as LLVM's assembler makes of the same source, so that what's built on Torch can be checked
against the host's build one object at a time; porting GNU's (GPL, and far larger) or writing objects of another
format (Plan 9's, which no tool on the host reads) were the alternatives. The linker, `ld`, is Torch's own for the
same reason: a static program's ELF executable the same, byte for byte, as LLVM's `ld.lld` makes of the same objects
with `lib/libc/MACHINE/user.ld` and `--gc-sections`, as the build links them (lld's order of archive members,
sections and symbols, its merging of strings and constants, its relaxations), checked for every program the build
makes (`tools/ldcheck.py`); the layout is built in (the script's sections, `etext`, `edata`, `end`), not read from a
script, and what Torch's programs never have (shared objects, thread-local storage, COMMON, section groups) is refused
by name. The libraries and `start.o` are in the machine's own `/$objtype/lib`, without their debug information as
`/bin`'s programs are (2 MB instead of 7.5: two images must fit a small ESP), so a program linked on Torch is the host's
build of it less its DWARF until the libraries are built on Torch too. `cproc` links a C program as the ports are
linked, `start.o`, its objects, then `--wrap=main` and ape, libm and libc: C's `main` returns its status and `exit`
flushes stdio, as C wants, and a program in Torch's style (`void main`, `exits`) links the same way and never returns
to ape's wrapper, so one driver serves both without a flag; the alternative, plain libc unless asked, would make every
program from elsewhere need one. That Plan 9's `cpp` takes no `-o`
and no `-` for its input, as the driver gives them, is a few lines in `ports/cpp`'s glue, not a change to the driver.

cproc stops at what QBE hasn't: `long double`, `volatile` stores, and the compiler's own builtins that headers lean
on. N14's proof (the userland rebuilt on Torch the same as the host's build of it with the same compiler) needs all
of the userland through cproc, musl's mathematics, Lua and Monocypher included, and those can't be changed (they're
not ours), so cproc is (the owner's choice, 2026-12-24, over leaving what cproc can't compile out of the proof): a
patch, `ports/cproc/torch.diff`, which `tools/patch.py` applies to a copy of `third_party/cproc`, built for Torch
and for the host alike, every change marked `Torch:` and cproc's own tests still giving their authors' answers.
`long double` is `double`, which QBE has: the driver says so with `__SIZEOF_LONG_DOUBLE__` 8, and ape's `float.h`
goes by it, as musl's code then goes by `float.h` (clang's own was the alternative's ABI, which QBE can't make). A
`volatile` store is a store, and a volatile object's slot is first given its own address to hold, which QBE takes as
the address escaping: the slot is never made a register (`promote`), never shared (`coalesce`), and read again after
every call (`loadopt`), which is what `setjmp`'s caller needs; QBE has no volatile of its own, so a volatile read in
a loop with no call may still be read once, which nothing in the userland does. clang's floating-point builtins
(`__builtin_isnan` and the classifications, from the value's bits; the ordered comparisons; `HUGE_VAL`'s) and
`__builtin_trap` (QBE's `hlt`) are added, so ape's `math.h` stays one definition for both compilers. What cproc
still can't is ours to change: libc's `ainc`, `adec` and `cas` are assembly (`atom.S`, as Plan 9's are), and
`ARGBEGIN` sets `_argt`, which QBE refuses to read unset. A static function or object named as an AArch64 register is (monocypher's `x16`)
is named as a block's static is (`.Lx16.1`), since QBE writes a symbol as it's named and `bl x16` is a branch to
the register. And the driver gives cproc-qbe `-s`, Torch's, under which no symbol is
`extern` to QBE: upstream's cproc names every symbol of external linkage so, for QBE to reach it through a GOT as a
position-independent program must, but a Torch program is static, as clang's `-fno-pic` builds the image's, and QBE
1.3 can't add an offset to a GOT's address on AArch64 (`end + 4095` was `:got:end+4095`, a load from beside the
entry; QBE fixed it after the release). Without `-s` cproc-qbe is upstream's, so cproc's tests keep their answers. The image's libraries stay clang's (cproc is the proof's,
not the build's), so a program cproc compiles on Torch meets a wider `long double` in them: ape's headers make
`strtold` and `nexttoward` their `double` twins under cproc and leave `nexttowardf` out, but `printf`'s `%L` can't
be mended from a header.

The proof's build is a second build of the userland, not the image's (the owner's choice, 2026-12-24, over making the
image cproc's): `tools/ccbuild.py` reads the build's own commands (`make -n -B`) and does each again on the host with
cproc's passes built for the host (Plan 9's `cpp` on a page of host glue in `tools/hostlib/cpp`, cproc-qbe, QBE with
Torch's `qsort`) and LLVM's assembler, `llvm-ar` and `ld.lld`, and writes the same build as an rc script, which
Torch runs with its own (the owner's choice, over a `make` for Torch or a build script kept by hand). So the archiver, `ar`, is Torch's own as `as` and `ld` are: the archive `llvm-ar rcs` makes, byte
for byte (its GNU symbol table, its long names, its zero dates), checked for every library on the host. Each source
is compiled with the options its line gives, the driver's definitions, and ape's headers searched last, where clang
finds its own; what cproc can't compile stays out of it: the programs whose point is one instruction
(`calls`, `fault`, `spin`: inline assembly), musl's assembly in C for a machine (the generic C file it stands for is
compiled, as for a machine musl has none for), and musl's `nexttoward` (ape's `math.h` makes it `nextafter` under
cproc). Plan 9's `cpp` takes C99's `//` comments only with `-+`, so the driver gives it; QBE aligns data to 64 bytes
at most, so a page in a program's data is found in a buffer a page larger (`torture`).

The kernel is the proof's second part, and the cproc kernel must not only be the same bytes on Torch as on the host
but boot (the owner's choices, 2026-12-24, over comparing it unrun or running every case on it). cproc has no inline
assembly, so the kernel has none: each `__asm__` becomes a call to a function in its architecture's assembly, for
clang's kernel too, as Plan 9's kernels are written (the owner's choice, until cproc is taught inline assembly). GCC's
`__atomic` builtins, which the kernel's locks and scheduler use and uACPI's headers use unasked, cproc lowers to calls
of libatomic's sized functions (`__atomic_load_8`, `__atomic_compare_exchange_4`...), as GCC itself does where it
can't inline one, and each architecture's kernel defines those in assembly: the kernel's sources keep their atomics,
and clang's kernel keeps them inline (the owner's choice, over a kernel of calls for both compilers). The kernel is
linked by `ld -k`, a second layout built in beside the programs' (the owner's choice, over teaching `ld` to read
linker scripts): what `ld.lld` makes of the same objects with `kernel/ARCH/kernel.ld`, byte for byte, which
`tools/ldcheck.py` checks for clang's kernel's own objects as well as cproc's.

What else the kernel needed, its own sources changed where they're ours and the compiler where they aren't (uACPI's,
in `third_party/`): cproc's patch has GCC's bit counts too (`__builtin_clz`, `ctz`, `popcount`, `ffs`), calls of
libgcc's `__clzdi2` and the rest, which `kernel/port/rt.c` defines in C; `__attribute__((section))` on an object
(Limine's requests, the symbol table); `packed` and `aligned` after a struct's closing brace, where uACPI and the
kernel put them, laid out again with no padding and refused where cproc's layout can't be redone (a bit-field, a
member aligned beyond its type); and `__FUNCTION__`. QBE's amd64 instruction selection folded a constant beyond 32
bits into an address's displacement (`p - 0xffff800000000000`, the direct map's), which no assembler takes:
`ports/qbe/torch.diff` leaves such an add alone (the owner's choice, 2026-12-24;
upstream has it still), and QBE's tests keep their answers. Plan 9's `cpp` is given `#pragma once`, GNU's
`, ## __VA_ARGS__` (with a variadic macro's `...` allowed to be left out of a call, as C23 has it), a macro's own
`##` pasted inside another's argument, and `_` in a pp-number (`ports/cpp/torch.diff`, the owner's choice,
2026-12-24); the userland's cproc build is the same bytes with and without them. uACPI asks the compiler how
wide a pointer is, and only GCC and clang say, so the build tells it (`UACPI_POINTER_SIZE`). A `__int128` product
became `mulshr32`, a 64-by-64 multiply's top half from 32-bit pieces; `_Alignas` stands where QBE won't align data
beyond 64 bytes for a type (the FP save areas), and a page-aligned array is a page larger, its start rounded up
(the early page tables). QBE's variadic functions store the FP argument registers (`xmm0`-`xmm7`, `q0`-`q7`) whatever
the call, where clang's `-mgeneral-regs-only` kernel never touches them: harmless, the stores changing no register
and FP never being trapped in the kernel, but FP must be usable before the first C, so each CPU's entry calls
`fpuon` (each `cpu.S`) first.

On Torch the kernel is built as the host's build has it, by the same script as the userland: its objects, `ld -k`,
the table of its functions for a panic's backtrace (`tools/mksyms.py` on the host, from `llvm-nm -n`), then `ld -k`
again with it. The table is made by Torch's own `nm` (`cmd/nm.c`, llvm-nm's output for what Torch's tools make,
which the host's test checks) and `tools/mksyms.awk`, rather than a C program of its own, since an `nm` is
something a system that builds itself has anyway. `as` reads the kernel's assembly as clang does, so it has the
directives that assembly uses (`.rept`, `.macro`, `.if`, assignments) and AArch64's literal pools (`ldr x0, =n`) with
LLVM's rules for where each entry goes and which it reuses.

**D19. `ec` is Ember's own front end, in C, writing QBE's intermediate language.** Native Ember
([ember.md](ember.md)) is Flare's language at 64 bits, and `ec` compiles it the way `cproc` compiles C: Plan 9's
`cpp` first, then `ec`'s own parser, types and code, written for Torch (`cmd/ec/`), whose output QBE compiles to
assembly for either machine, which `as` and `ld` make a program of (the owner's choice, 2026-12-25, over changing
cproc's front end into Ember's: a smaller patch on code already tested, but Ember would be cproc's C11 underneath, not
a language of Torch's own). Since QBE makes each machine's C calling convention, Ember and C call each other with no
glue, and an Ember program is linked with Torch's own libraries as C's are. It reads Torch's C headers for their
declarations rather than Ember copies of them (the owner's choice, over a second set of headers in Ember's spelling
and Flare's own preprocessor, which would have to be kept in step with the C): so `ec` accepts the C spellings the
headers use (`long long`, `_Noreturn`, `__attribute__`, `__builtin_va_list`), and a `typedef` of one of Ember's own
names to the same type changes nothing. QBE has no inline assembly, so Ember keeps of Flare's `asm` what needs none:
`naked` functions and `asm` outside a function, written after QBE's assembly (the owner's choice, over leaving
`asm` out, or keeping `asm` anywhere, which would mean `ec` writing such functions itself). Division by zero and
shifts past the width do what the CPU does, as in C, where Flare's Ember defined them (the owner's choice, over a
comparison before each divide and shift for the same answers on both machines). Variadic functions are C's, since
Flare's word-at-a-time `va_start()` can't be made where the extra arguments arrive in registers. No floating point,
as on Flare. The proof of it is N14's last: a program written in Ember on Torch, in Lantern, Conway's Life (the
owner's choice).

**D20. rc's start-up file is `$home/lib/profile`, and every shell someone types at runs it.** The name is Plan 9's, but
there a login runs it once and everything after inherits what it set. Torch has no such login: Lantern starts each window's
rc itself, `login` one on a serial line, and `carry` one on another machine, so each interactive rc runs the file, as bash runs `.bashrc`.
Scripts, `rc -c` and `rc file` don't; they have what it set through `/env`, functions included. Considered: running
it from `init` before `/lib/startup` (one run, as Plan 9, but then a change to it waits for a reboot, and a mistake in
it is the machine's, not the shell's). An error or `^C` in it ends the file and not the shell, since the shell that
ends of itself stops the machine. `$home` is `/home`, set by `init`: one owner, one home.

**D21. Torch's `make` reads the Makefile the host's does.** Building Torch on Torch without a script the host wrote (D18
chose one for N14's proof, which stays) wants a program that knows what depends on what. It's a `make` of Torch's own,
`cmd/make/`, that reads GNU make's language as far as Torch's Makefile uses it, so what's built is listed once (the
owner's choice, 2026-12-31). Considered: a Sixth or Seventh Edition `make`, a tenth of the size, and Plan 9's `mk`;
either wants a second list of everything built, which would drift from the first. What GNU make has and this hasn't
(`define`, `eval`, `vpath`, `::` rules and the rest) is an error that names the line, never passed over. Recipes are
run by rc, a line at a time.

What differs between the two machines is in one file each: `mk/host.mk` (LLVM, and Python's tools) and `mk/torch.mk`
(`cproc`, `as`, `ld`, `ar`), chosen by `$(OS)`, which Torch's `make` says is `torch`; what only the host makes (images,
tests, its own programs) is in `mk/hostrules.mk`. On Torch it builds the
libraries, the programs and the kernel; images stay the host's. The compiler is `cproc`, which is taught what a makefile
asks of one (`-MMD`, `-MP`, `-isystem`, `-idirafter`, `-include`, by `ports/cpp`'s glue and the two patches), so a
program written on Torch has its headers followed too. The source isn't in the image, which is held in memory and would
be twice the size: the build makes `build/ARCH/src.tar`, with what only Python or byacc can make already made in it
(the changed cproc, QBE and cpp, the kernel's font, awk's grammar). The proof is `make_torch`: what `make` builds on
Torch from it is the host's cproc build, byte for byte.

## 5. Left out on purpose

| Not in Torch | Instead |
|-|-|
| Users, groups, `root`, `sudo`, setuid | One owner; namespaces and device masks |
| `ioctl` | Text written to `ctl` files |
| Signals | Notes |
| Symbolic and hard links | `bind` |
| Dynamic linking | Static executables, shared text through the image cache |
| `mmap` of files | Segments (`segattach`) for shared memory and device memory; files are read |
| An out-of-memory killer | No overcommit |
| `$PATH` | `/bin` is a union directory |
| `fork` copying everything at once | Copy-on-write `rfork` |
| POSIX as the native interface | A small compatibility library for ports (`ape`, [userland.md](userland.md)) |
| Swap | Not needed (D11) |
| Terminals as serial-line emulations with escape codes | `cons` is text; programs that want a screen use Lantern's files |

## 6. Budgets

Torch on Flare lived inside a byte budget; the 4 bytes left at the end of hardening were a measurement, not a
joke. Native Torch's budget is in lines of C (counted without comments or blank lines), checked by `make
budget`:

| Part | Budget |
|-|-|
| `kernel/port/` (portable kernel: processes, memory, namespaces, channels, 9P client, pipes, `/proc`, Hearth, IP) | 30,000 |
| `kernel/x86_64/`, `kernel/arm64/` (each) | 8,000 |
| `kernel/drivers/` | No budget, but each driver is one file where it can be, and a driver over 3,000 lines needs a note here |
| `third_party/` | Not counted, but each library is listed with its version and licence in `third_party/README`, and `tools/licences.py` puts what its licence wants said in every image |

Exceeding a budget means taking something out or recording here why the budget changed.

## 7. Open questions

These need the owner's answer; the docs carry a default for each meanwhile. (Which laptop: answered, [hw/laptop.md](hw/laptop.md).)

| | Default meanwhile |
|-|-|
| Which phone? Does its boot loader unlock? Is it supported by mainline Linux (postmarketOS)? | The three on hand were surveyed 2026-12-04 and none will do ([hw/phones.md](hw/phones.md)): no unlock, or an AArch32-only chain under signed ATF. N12 waits for a phone that unlocks and enters AArch64; assume a Qualcomm phone with fastboot and a mainline device tree |
| C (D2) or another language? | C17 |
| Licence for Torch's code | MIT or ISC, compatible with every library listed |
| How early does self-hosting (D14) matter? | Last (N14) |
