# Torch: the system interface

The interface between programs and the kernel: how a system call is made, the 38 calls, the constants they take, the
executable format, and what a program finds when it starts. This is the contract the C library implements and every
other language's runtime must follow. Semantics are Plan 9's unless this says otherwise; where it does, the reason is
in [design.md](design.md).

## Making a call

| | x86-64 | AArch64 |
|-|-|-|
| Instruction | `syscall` | `svc #0` |
| Call number | `rax` | `x8` |
| Arguments | `rdi rsi rdx r10 r8 r9` | `x0`–`x5` |
| Result | `rax` | `x0` |
| Destroyed | `rcx`, `r11` (by the instruction), and the result register | the result register |
| Preserved | everything else, including the FPU and SIMD registers | everything else |

A call that fails returns -1 (or nil for `segattach`, `brk` returns -1) and sets the process's **error string**,
which `errstr` retrieves. There's no `errno`. Each library stub is the instruction and a return; the library adds
`read(fd, buf, n)` as `pread(fd, buf, n, -1)` and so on.

## The calls

| # | Call | C prototype (the library's) | Notes |
|-|-|-|-|
| 1 | open | `int open(char *name, int mode)` | |
| 2 | create | `int create(char *name, int mode, ulong perm)` | On an existing file, truncates it (Plan 9's) |
| 3 | close | `int close(int fd)` | |
| 4 | pread | `long pread(int fd, void *buf, long n, vlong off)` | `off` -1 uses and advances the file's offset |
| 5 | pwrite | `long pwrite(int fd, void *buf, long n, vlong off)` | Same |
| 6 | seek | `vlong seek(int fd, vlong n, int type)` | 0 from the start, 1 from here, 2 from the end |
| 7 | remove | `int remove(char *name)` | |
| 8 | stat | `int stat(char *name, uchar *edir, int nedir)` | 9P stat format, below |
| 9 | fstat | `int fstat(int fd, uchar *edir, int nedir)` | |
| 10 | wstat | `int wstat(char *name, uchar *edir, int nedir)` | |
| 11 | fwstat | `int fwstat(int fd, uchar *edir, int nedir)` | |
| 12 | dup | `int dup(int oldfd, int newfd)` | `newfd` -1 takes the lowest free |
| 13 | pipe | `int pipe(int fd[2])` | Both ends read and write |
| 14 | chdir | `int chdir(char *dir)` | |
| 15 | fd2path | `int fd2path(int fd, char *buf, int n)` | The name the file was opened by |
| 16 | bind | `int bind(char *new, char *old, int flag)` | |
| 17 | mount | `int mount(int fd, int afd, char *old, int flag, char *aname)` | `afd` -1 for no authentication |
| 18 | unmount | `int unmount(char *new, char *old)` | `new` nil for everything at `old` |
| 19 | fversion | `int fversion(int fd, int bufsize, char *version, int nversion)` | Agrees a 9P connection's version (`9P2000`, returned in `version`) and message size before `mount`; kept while something is mounted from it |
| 20 | fauth | `int fauth(int fd, char *aname)` | An authentication file for a 9P connection (not yet: `mount` with an `afd` fails with `not in this kernel yet`) |
| 21 | rfork | `int rfork(int flags)` | |
| 22 | exec | `void *exec(char *name, char *argv[])` | No environment argument: the environment is `/env` |
| 23 | exits | `void exits(char *msg)` | nil or `""` is success |
| 24 | await | `int await(char *buf, int n)` | `pid utime stime realtime 'msg'`: the times in milliseconds, the first two with those of the children it had itself waited for, as Plan 9's |
| 25 | errstr | `int errstr(char *buf, uint n)` | Swaps `buf` with the process's error string (Plan 9's) |
| 26 | notify | `int notify(void (*fn)(void*, char*))` | nil removes the handler |
| 27 | noted | `int noted(int v)` | `NCONT` or `NDFLT`; only inside a handler |
| 28 | sleep | `int sleep(long ms)` | 0 yields |
| 29 | alarm | `long alarm(ulong ms)` | Posts the note `alarm`; 0 cancels; returns what was left |
| 30 | nsec | `vlong nsec(void)` | Nanoseconds since 1970 |
| 31 | brk | `int brk(void *addr)` | Moves the end of BSS; `sbrk` is the library's |
| 32 | segattach | `void *segattach(int attr, char *class, void *va, usize len)` | Classes: `shared` (anonymous memory), or a `#g` name (the whole segment, at its own address: `va` nil or that address, `len` 0 or no more than its size); or `fb`, the screen ([graphics.md](graphics.md)). `attr` 0. `va` nil places it below the segments already under `0x7000_0000_0000`. At most 24 attached; `exec` detaches them |
| 33 | segdetach | `int segdetach(void *va)` | |
| 34 | segfree | `int segfree(void *va, usize len)` | Gives the whole pages in the range back; they read as zeros if touched again. Their commit stays |
| 35 | rendezvous | `void *rendezvous(void *tag, void *value)` | Plan 9's: two processes in one rendezvous group (`RFREND`) meet on a tag and swap values; `(void*)-1` if a note interrupts |
| 36 | semacquire | `int semacquire(long *addr, int block)` | Plan 9's user semaphores: takes one from `*addr` (aligned, writable), waiting while it's 0 if `block`. 1 if taken, 0 if not; -1 if a note interrupts |
| 37 | tsemacquire | `int tsemacquire(long *addr, long ms)` | Waits `ms` at most: 0 if they pass first |
| 38 | semrelease | `long semrelease(long *addr, long count)` | Adds `count` (not negative) and wakes as many waiters; the value after |

Call 0, and any number past the table, fails with `bad system call` and posts the note `sys: bad sys call`.

**What's not a call** and where it went: process control, priorities, limits, the device mask, `nomount`, debugging
(`/proc/n/ctl`, `regs`, `mem`); time setting (`/dev/time`); the machine's name (`/dev/sysname`); rebooting
(`/dev/power`); everything about devices (their `ctl` files). New calls need a decision in [design.md](design.md).

## Constants

| Open modes (`open`, `create`) | | rfork flags | | bind and mount flags | |
|-|-|-|-|-|-|
| `OREAD` | 0 | `RFNAMEG` | 1 | `MREPL` | 0 |
| `OWRITE` | 1 | `RFENVG` | 2 | `MBEFORE` | 1 |
| `ORDWR` | 2 | `RFFDG` | 4 | `MAFTER` | 2 |
| `OEXEC` | 3 | `RFNOTEG` | 8 | `MCREATE` | 4 |
| `OTRUNC` | 0x10 | `RFPROC` | 16 | `MCACHE` | 16 |
| `OCEXEC` | 0x20 | `RFMEM` | 32 | | |
| `ORCLOSE` | 0x40 | `RFNOWAIT` | 64 | Notes | |
| `OEXCL` | 0x1000 | `RFCNAMEG` | 1024 | `NCONT` | 0 |
| | | `RFCENVG` | 2048 | `NDFLT` | 1 |
| | | `RFCFDG` | 4096 | | |
| | | `RFREND` | 8192 | | |
| | | `RFNOMNT` | 16384 | | |

Permission bits (`create`, `wstat`): 9P's `0777` bits (only the owner's three mean anything locally) and `DMDIR`
(`0x80000000`), `DMAPPEND` (`0x40000000`), `DMEXCL` (`0x20000000`), `DMTMP` (`0x04000000`).

Limits: a path is at most 1,023 bytes, a name element 255, an error string 255, a note 127, `exec`'s arguments 1 MB
together.

**Stat format**: `stat` and `wstat` use 9P2000's machine-independent stat record (size, type, dev, qid, mode, atime,
mtime, length, name, uid, gid, muid), so the same bytes pass through 9P unchanged. The library's `dirstat`,
`dirfstat`, `dirwstat` and `dirread` convert to and from `struct Dir`; `nulldir` makes a `Dir` that changes nothing.

## Executables

ELF64, little-endian, statically linked (D6):

- `e_type` `ET_EXEC`; `e_machine` `EM_X86_64` (62) or `EM_AARCH64` (183).
- `PT_LOAD` segments only (plus an optional `PT_NOTE`, and `PT_PHDR` and `PT_GNU_STACK`, which say nothing exec
  needs): one readable and executable (text and read-only data), at most one readable and writable (data, with BSS as
  its `p_memsz` past `p_filesz`), the data above the text. Each at a file offset equal to its address modulo the page
  size, above `0x400000`, below `0x7000_0000_0000`. `lib/libc/x86_64/user.ld` lays programs out so.
- Refused: `PT_INTERP`, `PT_DYNAMIC`, `PT_TLS`, a writable and executable segment, an entry point outside the text.
- The optional note, type `TORCH` (owner `"Torch"`), can ask for a stack commit larger than the default 256 KB (not
  read yet: `exec` skips notes).

A file starting with `#!` is a script: the rest of the line (up to 127 bytes) is the interpreter's path and at most one
argument, and the interpreter is run with the script's name before the original arguments.

## What a program starts with

`exec` builds the top of the stack: the argument strings, then the `argv` array (nil-terminated), then a `Tos`
(Plan 9's top-of-stack structure: the pid, and the process's user and kernel cycle counts and the counter's
frequency, kept up to date by the kernel so `cputime()` needs no call). Then it enters the program at `e_entry`:

| | x86-64 | AArch64 |
|-|-|-|
| `argc` | `rdi` | `x0` |
| `argv` | `rsi` | `x1` |
| `Tos *` | `rdx` | `x2` |
| Stack pointer | 16-byte aligned, below `argv` | 16-byte aligned, below `argv` |
| Other registers | zero | zero |
| FPU/SIMD | default state | default state |

The library's `_start` saves `Tos` in `_tos`, sets up `privalloc`'s area for the process, and calls
`main(argc, argv)`; when `main` returns, `exits(nil)`.

File descriptors 0, 1 and 2 are whatever the parent left open (rc gives `/dev/cons` or a pipe). Environment
variables are files in `/env`. There is no thread-local storage in ELF's sense: per-process private data is
`privalloc()`, as Plan 9's, and threads are processes sharing memory (`RFMEM`).

## Notes

A process with a handler (set by `notify`) gets a note on its way back to user mode: the kernel pushes the `Ureg`
(the registers at the moment of interruption) and the note's text onto the user stack, and calls
`handler(Ureg *u, char *note)` with a return address of 0 (returning instead of calling `noted` faults). The handler
may change the `Ureg`; `noted(NCONT)` resumes with it, `noted(NDFLT)` exits with the note as the status.

| `Ureg`, x86-64 | `Ureg`, AArch64 |
|-|-|
| `ax bx cx dx si di bp r8`–`r15`, `type`, `error`, `pc`, `cs`, `flags`, `sp`, `ss` (64-bit each) | `r0`–`r30`, `sp`, `pc`, `psr`, `type`, `esr` (64-bit each: 36, so the stack stays 16-byte aligned below it) |

A handler may change general registers, `pc`, `sp`, and the condition flags; any change to privilege or interrupt bits is
ignored. FPU and SIMD state isn't in the `Ureg`: the kernel saves it around the handler.

Notes the system sends:

| Note | When |
|-|-|
| `interrupt` | Ctrl+C or Delete at a terminal whose note group the process is in |
| `hangup` | Its window was deleted, or its connection's other end went |
| `alarm` | Its `alarm` expired |
| `kill` | Sent by `/proc/n/ctl`'s `kill`, `killgrp` or `killtree`; can't be caught |
| `sys: trap: fault read addr=0x0 pc=0x401234` | A fault (also `fault write`, `fault exec`) |
| `sys: trap: divide error`, `sys: trap: illegal instruction`, `sys: trap: breakpoint`... | Other traps (AArch64's division by zero doesn't trap: the quotient is 0) |
| `sys: out of memory: stack` | The stack couldn't grow (see [kernel.md](kernel.md), "Commit") |
| `sys: limit mem reached: stack` | The stack couldn't grow for its process tree's `limit mem` (see [kernel.md](kernel.md), "Limits") |
| `sys: out of memory: fault addr=0x... pc=0x...` | No frame for a page already committed: the kernel has used more than its floor |
| `sys: bad sys call` | Call number out of range |

## Compatibility

The ABI is versioned by the call table: numbers are never reused, a call that changes meaning gets a new number, and
the kernel keeps old numbers working for at least one release. `#c/drivers` and `/dev/sysname` let a program find out
what it's running on; there's no `uname`-style call.
