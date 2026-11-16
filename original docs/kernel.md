# Torch, the kernel

How Torch, the OS described in `os.md`, is built: the kernel in `carts/os/`, its programs in `carts/os/bin/`, and
the library they use. `os.md` is the plan and says what's done; this is the reference for what's there.

```
bash carts/os/make.sh                                  # build/os.dsk: /bin and /lib; build/torch.flr
build/flare.exe carts/os/kernel.em --disk build/os.dsk # boot it
build/flare.exe build/torch.flr                        # or the cartridge alone: its own /bin and /lib
```

The kernel is an Ember cartridge. It starts as every cartridge does, at `$0100` in kernel mode on the identity
map, with `sp` at `$FF00`, so it needs no loader of its own.

## Files

| | |
|-|-|
| `kernel.em` | `main()`: the console, the serial line, the traps, process 1, then the scheduler. `panic()`, `shutdown()` |
| `k.h` | Limits, the structures (`trapframe`, `proc`, `chan`, `user`, `dev`, `fxhdr`), the error strings |
| `mem.em` | Frames, the kernel map, `memcpy`/`memset` that reach the right frames, copies in and out of processes |
| `proc.em` | The process table, `swtch()`, the scheduler, `sleep()`/`wakeup()`, kill, `exec`, `exits`, `rfork`, process 1 |
| `trap.em` | The trap entries, system call dispatch, faults, interrupts |
| `cpu2.em` | The second CPU: its side (user mode only) in assembly, and CPU 1's, which hands processes over and does their calls |
| `chan.em` | Open files, file descriptors, names, the system calls on files |
| `ns.em` | Namespaces: the mount table, looking names up, unions, `bind` and `unmount` |
| `tty.em` | The line discipline the console and the serial line share |
| `devcons.em` | `#c`: the console and the keyboard, `null`, `random`, `sysname`, `time`, `pid`, `sysstat` |
| `devdisk.em` | `#d`: the disk's file system, through `lib/disk.em`; the disk's side of `create`, `remove`, `wstat` |
| `devtape.em` | `#T`: the tape deck |
| `devpipe.em` | `#\|`: pipes |
| `devmnt.em` | `#0`–`#3`: file servers in user mode, and `mount` |
| `devsrv.em` | `#s`: `/srv`, open files posted for others to open |
| `devrom.em` | `#R`: the cartridge's files |
| `devproc.em` | `#p`: `/proc` |
| `devuart.em` | `#t`: the serial line; `#m`: the mouse |
| `bin/*.em` | The programs (below) |
| `root/` | Files for the disk as they are: `lib/motd`, `lib/namespace` |
| `make.sh` | The system's disk from `bin/*.em` and `root/` |

## Memory

The kernel map is the identity on frames 0–15 except two pages:

| Kernel page | |
|------|--|
| 0–12 | The kernel: code, data, BSS, which must end below `$D000` (`main()` checks). About 51.3 KB of the 52 so far: a 43 KB image and 8 KB of BSS, 3 KB of which is the disk's six open-file buffers |
| 13 | The **window**: any frame mapped here to read or write it (`kmap_set(PG_WIN, f)`) |
| 14 | The running process's **u area** (`struct user`, at `$E000`), and its kernel stack, down from `$F000` |
| 15 | Tables of a fixed size at fixed places (`P15_*` in `k.h`): the mount table's names, `/srv`'s posts, the tape's and the serial line's rings, the disk's bounce buffer, the CPUs' handover block, the pipes and mount connections, `fref[]`, the unions and the namespace counts. Then the scheduler's stack (the boot stack), from `$FF00` down to `$FE3C`, 196 bytes for a stack that reached 96 at most (measured by filling it first, under `torture`, `wm`, the serial login and ^C). The I/O page |

**The trap.** DMA and the disk use physical addresses, and the window and the u area aren't where their addresses
say. So the kernel replaces the prelude's `memcpy`, `memmove`, `memset` and `__memcpy` (which struct copies use)
with ones that look each page up in `kmap[]` and split at page boundaries, and gives `lib/disk.em` its own
`disk_read`/`disk_write` (`DISK_OWN_IO`) that do the same, through a bounce buffer for the rare buffer whose pages
aren't next to each other in RAM. A buffer on the kernel stack (in the u area) is fine for any of these; only
`disk.em`'s own buffers, which it hands to the disk directly, have to be kernel globals.

**Frames** 16–127 belong to processes; `fref[]` counts the maps holding each. `frame_alloc()` gives one of zeros, `frame_take()` one as it was left, for a caller that fills all of it (`exec`'s pages of code, a copy on write).

**A process's map** (`proc.map[]`, loaded into the MMU by `umap_load()`):

| User page | |
|------|--|
| 0 | Never mapped |
| 1… | The program from its file, then BSS. Pages that are all code are read-only |
| …the break | The heap: pages of zeros that `brk()` makes (below) |
| The page after the break | Never mapped: a guard, so a stack that runs down into it faults rather than writing on the heap or the data |
| …15 | The stack. Page 15 is given at `exec`; the others are made when first touched, no more than a page below the one `sp` is in |

**Copies.** `ucopy(p, uaddr, kaddr, n, out)` moves bytes between a process and the kernel by DMA, page by page,
failing on a page the process doesn't have or, writing, can't write; `ustring()` reads a string through the window.
Both grow the stack as a fault would (for the running process only), and writing, copy a page shared since a fork
(`cow()`, below), for any process.

## Traps

Every way into the kernel (`sys`, a fault, an interrupt) saves r14 to r0 and the user's sp (`USP`) under the pc
and flags the CPU pushed: a `struct trapframe`, 36 bytes, always at `TF` (`$EFDC`) for a trap from user mode, as
the kernel stack is empty while a process is in user mode. The handler gets its address; `trapret` restores it
and `reti`s.

- **System calls**: `sys 0`, the call in r0, arguments in r1–r4, the result in r1 (-1 for an error, whose text
  `errstr()` gives). `syscall()` dispatches. Written so far: `open`, `create`, `close`, `read`, `write`, `seek`,
  `remove`, `stat`, `fstat`, `wstat`, `errstr`, `dup`, `pipe`, `chdir`, `getwd`, `rfork`, `exec`, `exits`, `await`,
  `sleep`, `brk`, `bind`, `mount`, `unmount`, `notify`, `noted`: all of them.
- **brk(addr)** moves the break, the end of the process's data, as Plan 9's does: the pages up to it are made
  (zeros) or those above it freed. Not below the end of the program's BSS ("bad arg in system call"), and not so
  far up that no unmapped page is left between it and the lowest page of stack ("out of memory"); the guard page
  moves with it, so a stack that later runs down to the heap faults. A program can have about 40 KB of heap.
  `sbrk(n)` in the prelude keeps the break (starting at the header's BSS end) and returns the old one.
  A read or write first checks the whole buffer is the process's, so a bad one loses nothing.
- **Faults** from user mode: a page of stack is made if the process may grow into it, or a write to a page shared
  since a fork gets a copy (below), and the instruction runs again; the note's text is made only when neither is so. Otherwise the fault is a note, `sys: trap: fault read addr=$0000 pc=$1050`, for the process's handler
  (below) ahead of any notes waiting; with no handler, or one already handling a note, the process dies of it as
  a Plan 9 process does: the console says `name pid: suicide: sys: trap: ...` and that's its exit message. A
  fault in the kernel is a panic.
- **Interrupts** come in user mode and while the scheduler idles, all of them (`IRQ_USER`); in the kernel's own
  code only the tape's. `kernel_ints()` at each way in sets `IE` to `IRQ_TAPE` and `I`, and `user_ints()` on the way
  out puts `IE` back. The tape can't wait (a cell every 3000 cycles), and its handler touches nothing but the deck
  and its ring, leaving wakeups to the clock, so the rest of the kernel still needs no locks; switching (`swtch()`)
  and the tape's own changes to its ring run with interrupts off. `flare --latency 64:n` measures what's left: on
  `tar` of all of `/bin` the longest wait is about 1150 cycles, in the context switch. The others: the keyboard's,
  the serial line's, and **the clock**: timer 0 at 100 Hz (`HZ`), which wakes
  `sleep()`ers (and processes waiting for the mouse to move) and, if it came in user mode, sends the process back
  to the scheduler, so CPU-bound processes take turns.

## Processes

`struct proc`: state (free, running or ready, asleep, ended), whether it's been killed, pid, parent, the saved
kernel sp, the frame of its u area, its map, its break, what it sleeps on and why (what `ps` shows: `Read`,
`Pipe`, `Await`, `Sleep`...), its name, when a `sleep()` ends, its namespace, the tag of the reply it waits for
from a file server. `struct user`, in the u area: the process, its error string, its file descriptors, its
current directory. An ended process's exit message waits in its u area's error string (the frame is kept until
the parent has it), so the table doesn't hold 64 bytes for each process.

**Switching**, as xv6 does it: the scheduler runs on its own stack (page 15) and picks the next ready process in
turn; `swtch(from, to, uentry)` saves r7–r14 and sp, maps the next u area at page 14 if `uentry` says so, and
takes the other sp. Nothing touches the stack between the map changing and sp loading, since the stack is in that
page. `sched()` goes back to the scheduler; `sleep(chan, why)` and `wakeup(chan)` are V6's. With nothing ready the
scheduler runs `idle()`: `ei; wait; di`. An interrupt between the `ei` and the `wait` would leave it waiting for
the next one, so the interrupt handler moves a pc of `idle_wait` on past the `wait`.

**Killing** (`echo kill > /proc/n/ctl`) marks the process and, if it's asleep, makes it ready. `sleep()` returns
-1 for a killed process (at once, if it already was), and every caller gives up: its system call fails with
"interrupted", and the process ends with the message `killed` on its way back to user mode (after a system
call, a fault or an interrupt), so it never runs another instruction of its own. Nothing is left half done: a
process only sleeps where it holds nothing but its file descriptors, which `exits` closes.

**Notes** are Plan 9's signals: strings. `/proc/n/note` posts one to a process and `/proc/n/notepg` to each process
in its note group (`postnote()` in the prelude writes them), and the interrupt key posts `interrupt` to a
terminal's group (below). A process has 4 waiting at most (`NNOTE`, in its u area; more are lost, as in Plan 9).
A note makes the process's next `sleep()` give up, as a kill does, so a read or a wait fails with "interrupted",
and on its way back to user mode (`uret()`, where a kill takes effect too) the process takes the first note
waiting. With no handler it ends, the note its exit message. `notify(fn)` sets a handler: the kernel saves the
trapframe on the user stack as a `struct ureg` (`lib/sys.h`), the note above it, a return address of 0 below,
and goes to `fn(ureg, note)`. Notes that come meanwhile wait. `noted(NCONT)` goes back to the ureg, changes and
all (pc, registers; the flags only as far as Z N C V: user mode it stays), and the next note waiting is taken
at once; `noted(NDFLT)` ends the process with the note. A fault in a handler kills the process. `exec` takes the
handler away; `rfork` copies it. `rfork(RFNOTEG)` gives a new note group (the pid's); otherwise a child is in its
parent's.

**A new process** gets a u area whose kernel stack holds what `swtch()` pops, then a kernel function to return to,
then `trapret`, then a trapframe (`proc_kstack()`). Process 1 starts in `init_start()`, which `exec`s
`/bin/init`, with a clean namespace (the disk at `/` and nothing else).

**exec** checks the header before anything else: `FX`, version 1, the sizes in order, BSS below `$E000`, the entry
in the code. Then it checks there are frames enough for the new program and a stack (those free beyond the ones
kept for copies, below, and those the old program gives back), so that running out of memory is an error the caller
can report rather than the end of it. Then the old program goes, the new one's pages are filled from the file through
the window, page 15 gets the arguments (the strings at the top, `argv` under them), and the trapframe is set so the
return from the system call goes to the entry with `argc` in r1 and `argv` in r2. A failure after the old program has
gone (a file shorter than its header says) ends the process.

**rfork(RFPROC)** makes a child sharing every page (`fref[]` counts the maps holding each). The writable ones
become read-only in both maps, marked `PG_COW` (bit 13, one of the bits the MMU leaves to the system), and the
first write to one, by either process or by the kernel for it, faults into `cow()`: a copy for the writer by DMA
(about a thousand cycles), or if no one else has the page any more, just the page made writable again. A fork
followed at once by an `exec` copies only the pages one of the two writes before the `exec`, usually just the
stack's.

**Memory isn't overcommitted.** A data frame that n maps share may need n − 1 copies, and the kernel keeps that
many frames for them (`reserved` in `mem.em`): `rfork` counts the parent's data pages and fails with "out of memory"
unless there are frames for all of them and a u area beyond those already kept, and every allocation but `cow()`'s
(stack, `brk`, `exec`, pipes, u areas) leaves the kept ones alone. So a write to a shared page never fails: before
this, when a fork bomb or a few large processes had used memory up, whichever process next wrote on a page it shared
died of a fault, the shell as likely as the culprit. A page given up (exit, `exec`, `brk` down) while still shared
gives back its kept frame (`page_free()`). The free frames are counted as they change (`nfree`), not by a scan.

The rest of the child: the file descriptors copied (`RFFDG`, or with no flag: they're never shared) or
none (`RFCFDG`), the namespace shared, copied (`RFNAMEG`) or clean (`RFCNAMEG`), the error and current directory
copied, and a kernel stack that returns through `forkret()` to a copy of the parent's trapframe with r1 0.
`RFNOWAIT` gives it no parent. Without `RFPROC` the flags change the caller: `RFCFDG` closes its files, `RFNAMEG`
gives it a namespace of its own, `RFCNAMEG` a clean one.

**exits** closes the files, frees the memory and the namespace (if it was the last process using it), keeps the
message, and leaves a zombie for the parent's **await**, which gives `"pid message"` and frees it. Children of an
exiting process go on with no parent, and are freed as they end (by the scheduler, once off their own stack).
Process 1 ending stops the machine (`init exited: msg`), so it can't be killed (`proc_kill()` passes it by), and
`/bin/init` ignores notes other than its own faults. When the console's shell dies (killed, or of a fault) rather
than ending of itself (^D, `exit`), init starts another.

**Tables running out.** Each fixed table fails cleanly when full ("no free channels", "no free pipes", "too many
open files on the disk", "no free processes"...), and `/bin/torture` checks each, and that everything works again
after. Two rules keep a full table from locking the user out. The last 4 free channels (`NCKEEP`) only go to a
process with at most 3 files open, so `kill` and `ps` (and the `exec` that starts them) still work when other
processes have opened all the rest. And a union stops at a directory whose file is there but can't be had just now
("file in use", the disk's open files used up; `ebusy()` sets `busy`), rather than opening the next directory's file
of that name instead: with the disk at `/` and the cartridge after it, a busy disk used to give the cartridge's older
copy of `/lib/motd` without a word.

## Two CPUs

Flare's second CPU (`hardware.md`, "The second CPU") shares the RAM but has no devices and no DMA. Torch uses it
as the dual VAXes' Unix (Purdue's, the 11/782's) used their second processor: **CPU 2 runs processes in user mode
and nothing else** (`cpu2.em`). The kernel stays one kernel, run by CPU 1 alone, and still needs no locks.

- **CPU 2's side** is about 100 instructions of assembly. At boot (`cpu2_init()`) CPU 1 starts it at `c2main`, in
  kernel mode on the identity map, its stack in frame 14 (which CPU 1 never maps at page 14: that's the u area).
  It waits for a process; loads its map into its own MMU and its registers from a trapframe, and `reti`s to user
  mode. Any way back into its kernel (a `sys`, a fault, CPU 1's ring) saves the registers in that trapframe,
  notes why (and for a fault, its own `FAULT` and `FAULT_ADDR`), hands the process back and rings CPU 1.
- **The handover** is `struct cpu2` (`k.h`) in page 15, the identity on both CPUs: `state` (idle, go, back), the
  map, the trapframe, why it came back, and `recall`. No field has two writers at once: `state` is CPU 1's while
  idle or back and CPU 2's while go, and each side writes the rest only in its own states, so the line-by-line
  interleaving of the two CPUs can't tear anything. `recall` is CPU 1's: set, then a ring, makes CPU 2 give the
  process back at once (checked once more just before going to user mode, so a ring that came early isn't lost).
- **CPU 1's side**: the process's own kernel thread sends it (`cpu2_run()`) and then sleeps (`ps` says
  `Running`), waiting for it to come back. When it does, the thread does what CPU 2 couldn't, the system call
  (`syscall()`, the same code as for a call made on CPU 1) or the fault (`fault_at()`, with CPU 2's fault
  registers), and sends it again. A kill or a note wakes the thread, which recalls the process to take it here.
- **Which process goes**: at a clock tick, the process CPU 1 was running in user mode, if CPU 2 is free and
  another process is waiting to run on CPU 1: it has used up its turn, so it's the one that wants a CPU. After
  each call or fault it's sent back while that's still so; once nothing else wants CPU 1, it stays here,
  sparing it the trips (a call made from CPU 2 waits for CPU 1 to take it, and costs two copies of the
  registers and map and two rings more than one made here). A process that has had CPU 2 for three ticks is
  recalled if others are waiting, so three or more share both CPUs in turn. A single busy process never moves
  (it runs about 1% slower than before, for the look at the queue each tick).
- **CPU 2's ring** wakes the waiting thread, and takes CPU 1 from the process running there only if that one
  has had a quarter of a tick since it was switched to (`slice_t`, `slice_c`: the tick and timer 0's count when
  the scheduler switched to it). At first a ring took CPU 1 at once, and `cat /dev/random > /dev/null &` froze
  the system: `cat` makes calls as fast as it can, each mostly kernel time on CPU 1, so its next ring was
  already waiting whenever the process it had preempted got CPU 1 back, and that process never ran another
  instruction. Never taking CPU 1 at all left CPU 2 waiting up to a tick for each call (three `spin`s 120 ticks,
  four 103); a quarter of a tick costs a little of that (118 and 91) and guarantees the other process its share.
- **`/dev/sysstat`**, as Plan 9's: a line for each CPU, its number and then context switches (for CPU 2,
  processes handed to it), system calls, faults, clock ticks busy in user mode, and ticks idle. Writing to it
  zeroes the counts; `cpus 1` keeps processes off CPU 2 (the one it has comes back at its next call), and
  `cpus 2` lets them on again.
- **Measured** (`spin -f 2 12`, three processes each writing over 6 KB, recursing 6 KB deep and yielding once a
  round): 118 ticks with two CPUs, 183 with one, the sums the same. Two `count` loops: 136 ticks against 276.
  CPU 2 is idle where fewer than two processes are ready, and for up to a tick after it frees.
- **Room**: the kernel had 436 bytes left, and this takes about 1.1 KB. The system call `switch` became a table
  of functions (each takes what it needs of r1–r4, so the old names `fork`, `wait`, `execl`, `dup2` and `exece`
  are entries for the calls they stand for), the pipes and mount connections moved to page 15 (the scheduler's
  stack there has 420 bytes; it uses under 256), and the kernel's `printf` is built `PRINTF_SMALL`
  (`lib/stdio.em`: a sign goes before any padding). 134 bytes are left.
- **Page 15's layout is by hand** (`P15_*` in `k.h`): `struct cpu2` is 98 bytes, and when it had 96 the CPU 2
  idle count ran into the first pipe. `cpu2_init()` panics if it outgrows its room.

## Files and names

**Devices** are Plan 9's: a `struct dev` of `open`, `read`, `write`, `close` and `stat` on a `struct chan` (the
device, its file, the mode, the offset). `open` takes the path inside the device and the mode; a mode with `OSTAT`
(kernel only) opens a file just to stat it or see what it is, so a write-only file can be looked at.

| | |
|-|-|
| `#c` | `cons` (the console), `consctl` (write `rawon`, `rawoff`), `null`, `random`, `sysname` (`torch`), `time` (seconds since 1970, from the clock, as text), `pid` (the reader's), `vram` (the video memory, below) |
| `#d` | The disk's file system (below) |
| `#\|` | Pipes, made only by `pipe()`, both ends reading and writing as Plan 9's: what's written on one is read at the other, so writing `fd[1]` and reading `fd[0]` works as in Unix. 2 KB each way, in a frame of the pipe's own outside the kernel's 64 KB, copied by DMA. A reader waits for bytes or for the other end closing (the end); a writer waits for room, and gets "write on closed pipe" with the other end closed |
| `#0`–`#3` | The file servers mounted with `mount()`, each its server's files (below) |
| `#p` | A directory for each process, named by its pid: `status` (name, state, parent's pid, memory in KB), `ctl` (write `kill`), `ns` (its namespace as bind commands), `mem` (its memory, at the offset that's the address), `note` and `notepg` (write a note for it, or for its note group) |
| `#t` | `eia0`, the serial line as a terminal; `eia0ctl` (write `b9600` for the rate); `eia0status` (`b9600 carrier`) |
| `#m` | `mouse`: `m x y buttons`, at once on a chan's first read and then each time the mouse moves or a button changes, as Plan 9's |
| `#T` | `tape`: a stream of bytes read or recorded where the head is; `tapectl` (write `rewind`; read the position and what the deck is doing). Below |
| `#s` | Posts, as Plan 9's `/srv` (below) |
| `#R` | The cartridge's own files, read-only (below) |

**Directories** read as `struct dir`s (`lib/sys.h`: name, mode, length, date, device; 32 bytes), as many whole ones
as fit; `stat()` and `fstat()` give one. Modes are `DMDIR` and one set of read, write and execute bits, as there's
one user. **seek** moves a file's offset (from the start, from where it is, or from the end); a disk file seeks
along its FAT chain (`fs_seek` in `disk.em`), a directory only back to its start, a pipe not at all.

**Names**: `#x/path` is device x's file, whatever the namespace. Any other name is cleaned (Plan 9's `cleanname`: no
`//`, `.` or `..`), made absolute from the current directory (`chdir`, which may be a device's: `cd '#p'`), and
looked up in the process's **namespace** (`ns.em`): a mount table whose entries say that a name (`/dev`) is a
device's name (`#c/`). The longest entry that covers the name, element by element, wins, and the rest of the
name is looked for in the device. Several entries for one name make a **union**, tried in order for a file; the
union itself reads as each of its directories in turn (`DEV_UNION`, a chan holding one chan for each). Names are
matched as text, so `..` is taken back lexically, as `cleanname` does, which is what Plan 9 does too.

The entries of every namespace share one table of 40 (`NMOUNT`), their names one pool of 48 (`NNAME`), each
name kept once however many entries have it; either running out is "mount table full". An entry holds a mask of
the namespaces it's in, so a copied namespace (`rfork(RFNAMEG)`) is the copy's bit added to each of its
original's entries and costs nothing: entries are never changed, only added to one namespace or taken out of one
(and freed when they're in none), so the two change apart from then on. A window system that gives each window a
namespace of its own (`/bin/wm`) pays only for what each changes. A namespace is a number with a count of the
processes using it (16 at most, a bit each). `bind(new, old, flags)` resolves `new` to a device's name now (the first in a union
that has it), checks `old` exists and is a directory if `new` is, then replaces what's at `old` (`MREPL`) or joins
it, before (`MBEFORE`) or after (`MAFTER`): joining a name that had no entry of its own first adds one for what it
was until then, so the union is of the old and the new. A union has 4 directories at most. `unmount(new, old)`
takes out `new`'s entry, or all of `old`'s. `create` in a union makes the file in the
directory bound with `MCREATE` (`bind -c`), and fails without one, as in Plan 9.

**Mounting.** `mount(fd, old, flags)` puts the files of a server in user mode, talking on `fd` (one end of a
pipe), at `old`, as `bind` would with the same flags. The connection becomes a device, `#0` to `#3`, and the
mount table entry is `/tmp` → `#0/` (`ns` shows it as `bind -c '#0' /tmp`); a name under it reaches the mount
device (`devmnt.em`) as the path inside the server. Each device call on its files is a request written to the
server and a reply read back: `struct fcall` in `lib/sys.h`, a 14-byte header and data. The requests are the
kernel's own device calls rather than 9P2000's walks and fids for every element, since Torch's devices already
take whole paths: open (and create) by path giving a fid, read and write by fid at an offset, clunk, stat by fid,
and remove and wstat by path. A failed request's reply is its error's text, which becomes the caller's error.
The kernel talks to a server before anything else, so `mount` on a pipe nobody serves waits.

**Many requests at once.** Each request carries a tag (`fcall.tag`: the process's slot in the low four bits, a
count above, never 0), and the server gives it back in the reply, so requests from different processes can be
outstanding together and answered in any order: a read of a window's `cons` waiting for a line holds up nothing
else. Writing a request is one process at a time (header and data together). Reading replies is too: whoever
finds nobody reading reads the next reply's header; if it's someone else's, it puts the header in the
connection (`hdr`, with `hand` its tag) and hands the reading to that process, which reads its own data and lets
the next reader in; a reply nobody waits for any more is read and dropped. A process interrupted while it waits
(a note, `^C`) gives up and sends `F_FLUSH` with its tag, if it can without waiting, so the server can let that
request go (`flush()` in `fsrv`); a late reply to it is dropped. Clunks and flushes have no reply, so a closing
process never waits for the server, and a killed one doesn't even wait its turn (the server keeps that fid). A
reply that breaks off, or a server gone (its end of the pipe closed), hangs the connection up, and everyone
waiting on it is told: from then on its files give "i/o on hungup channel". When nothing names a connection any more (no mount table entry in any
namespace, no open file), it's closed, and the server reads the end of its input and can exit: unmounting ends
a server.

`lib/fsrv.em` is the server's side: a `struct fsrv` of functions (open, read, write, clunk, stat, remove,
wstat, flush, idle; 0 for one the server hasn't, which then fails) and `fsrv_serve(fd, &s)`, which answers
requests until its input ends. Each reply goes in one `write`, and the kernel doesn't preempt a `write`, so the
kernel only ever sees whole replies. A read or write that has to wait keeps a copy of `*fsrv_req` and returns
`FSRV_LATER`; `fsrv_answer(&req, data, r)` answers it whenever the server can, from any call. `idle()` runs
before each request is read: where `wm` puts what it's drawn on the screen.

**Posting.** `#s` (at `/srv` by `/lib/namespace`) is Plan 9's way for a server to be mounted by others than
whoever started it. The server creates `/srv/name` and writes the number of an fd to it (`ramfs -s name` posts
its end of the pipe); from then on, opening `/srv/name` gives that same open file, counted once more (`devopen()`
hands it over in place of `#s`'s own chan), and `mount /srv/name /n` mounts it. `mount` given an open file that's
already a connection uses that connection, so every process mounting a post shares one server and sees the same
files: two mounts of it are `#0` twice in the mount table, and `ps` shows one server. A post holds its file open
until it's removed (`rm /srv/name`), which, with nothing mounting it any more, ends the server. Up to 8 posts,
names up to 15 characters. Stat, `ls` and `remove` see `#s`'s own files (open just to look, `OSTAT`, isn't handed
over); a post can't be `wstat`ed, or written twice, and opening one not yet written fails.

**The cartridge's files** (`#R`, `devrom.em`). `flare --romfs dir` puts a directory tree in the cartridge's ROM
after its own image (`make.sh` builds `build/torch.flr`: the kernel, `/bin`, `/lib`, and empty `dev`, `proc`,
`srv`, `tmp` and `n` to bind and mount on). At the first 4 KB boundary of the ROM past the loaded part, `rom_init()`
looks for `TRFS`, a count, and the entries: 40 bytes each, the path from the top (23 characters at most), mode,
date, time, and the offset and length of its bytes, every directory before what's in it. Reading a file is DMA
from the ROM (space 2) straight to where the bytes go, so `#R` costs no memory for its files, and `exec` runs
programs from it as from the disk. A directory reads as the entries just inside it. Nothing in it can be written.

With `#R` there, `init_start()` (process 1, before `/bin/init`) builds the namespace's start around it: with no
disk, `#R` is the root; with one, the disk is the root with `bind -c` (so files are made there) and `#R` after
it, and the disk's `/bin` the same with `#R/bin` after it, so a program on the disk is found first, and the
cartridge's when the disk hasn't got it. `ls /` shows both directories' names, as a union does in Plan 9. A
disk with no `/bin` gets the cartridge's: binding a directory after itself is nothing.

**Writing the disk.** `create(name, mode, perm)` makes a file, or a directory with `DMDIR` in `perm`, read-only
from then on if `perm` has no `DMWRITE` (the open it returns can still write). On a file that's there it opens it
with `OTRUNC` instead, as Plan 9's does, so `rc`'s `>` is `create` and still works on `/dev/cons`. Only the disk,
file servers and `#s` make files. `remove(name)` takes a file, or an empty directory, that isn't read-only; `wstat(name, &dir)` changes
what `dir` asks to (`nulldir()` in the prelude fills one with "don't change"): the length (shorter only), the
write permission, the date, the name (in the same directory). Each open disk file has a sector of its own
(`FS_UPDATE` in `disk.em`), so reads, writes and seeks mix anywhere in it, and the kernel writes the sector
through after each `write`, so an error (a write-protected disk) is that write's. There's no cache shared between
open files, so a file open for writing can't be opened again, nor one open for reading be opened to write: "file
in use". `remove` and `wstat` refuse an open file too. Opening just to look (`OSTAT`) holds no sector.

**The tape** (`#T`, at `/dev/tape` by `/lib/namespace`): a stream on tape is a gap of 200 blank cells, its bytes and
100 blank cells, so each is one recorded stretch in the `.tap` file. A read skips blank tape to the first byte
(2 seconds of it at most) and ends at the first blank after; the next open reads the next stream. Writing records
a new stream where the head is. One open at a time. Bytes go through a 256-byte ring, and the motor is the flow
control: playing stops when it's full and recording when it's empty, which loses nothing, since the tape doesn't
move while stopped. Blank cells raise no interrupt, so the clock sees a stream end. A cell taken too late would be
an error, not wrong bytes: an overrun (the deck says so) or an underrun (the head moved two cells, so a blank went
into the stream).

**The console** is 80 × 50 characters in hires on layer A, scrolled by the hardware, with a sprite for the cursor.
Everything written to it goes to `DEBUG_OUT` too, which is what the tests compare.

**The screen for a program** (`#c/vram`): reading and writing it is the video memory, all 128 KB (maps,
palette, sprites, the sheet), at the file's offset, by DMA. Opening it to write takes the screen: one opener at a
time ("file in use" for a second), and while it's open the console draws nothing (what's written to it still
goes to `DEBUG_OUT`). The screen it gets is clear, hires, with layers A and B and sprites on and no scrolling;
the video registers are the kernel's, so a program draws with what's in VRAM alone. When it's closed, by the
program or by its end, the console starts again on a clear screen. `panic` takes the screen back first. The
palette and the sheet are left as the program left them: `wm` uses only its own colour banks and tiles past the
font. **Raw keys** (`#c/consctl`): `rawon` gives a reader every key as it comes, unechoed and unedited, `^C` and
Delete among them, until `rawoff` or the file that turned it on is closed, as in Plan 9.

**The line discipline** (`tty.em`), for the console and the serial line: what's typed is echoed, Backspace takes
back a character, Enter (`\r`, `\n`, or `\r\n` as one) ends the line, and `^D` on an empty line is the end of input.
A read gets at most a line. Keys are echoed and edited only while a process reads, and only to the end of one
line, so what's typed ahead is echoed when it's read, after the output before it: a session typed all at once
with `--keys` reads as it would typed by hand. Up to 16 keys more are taken from the hardware meanwhile, unechoed,
so that **`^C`** (and Delete on the console, as in Plan 9) is seen when it's typed: it echoes `^C`, throws away
what was typed and not yet read, and posts `interrupt` to the note group of the last process to read the
terminal. Keys after it wait for the next read, not the one it ended.

**The serial line** holds the other end off (`SER_HOLD`) once the line discipline has 16 bytes waiting, so it
sees a `^C` while nothing reads; bytes come in by interrupt. Output goes through a 256-byte ring that the "all
sent" interrupt empties into the FIFO, so echoing (in an interrupt) never waits. A writer waits for room, and
leaves the ring's last quarter to echoes: they used to be lost behind a long output (`ps`) when what was typed
next came in before the ring had drained. Typed input arrives no faster than the ring empties, so that quarter
is enough. Newlines go out as `\r\n`.

## Programs

`flare --target os -o FILE prog.em` writes a program file (`docs/ember.md`, "Programs for the OS"); `make.sh`
puts each of `carts/os/bin/*.em` in `/bin`. The library is the OS prelude (`lib/os_prelude.em`: every system call
as a two-instruction stub, `exits()` running `__atexit` first), `lib/sys.h` (call numbers, `OREAD`..., `RFPROC`...,
`MREPL`..., `struct dir`), and `stdio.em`, which for the OS writes to fd 1 a line at a time (`flush()` for a
prompt; `fprint(fd, ...)`; `sprint(buf, ...)` everywhere). The prelude has `fork()` (`rfork(RFPROC|RFFDG)`) and
`wait(msg, n)`, `await()` taken apart, and `sbrk(n)`.

**`lib/malloc.em`** is `malloc`, `free`, `calloc` and `realloc` on memory from `sbrk()`, after K&R's: free blocks
on a ring in address order with 4-byte headers, joined to their neighbours when freed. `malloc` takes the lowest
free block that's big enough, from its start, which keeps the top of the heap free for what grows; `realloc`
grows a block where it is into free blocks after it, then the break if they reach it, and only then slides it
down into a free block before it or moves it. The heap grows by a kilobyte at least and never gives memory back.
`mfree_bytes()` counts what's free.

**`lib/bio.em`** is buffered input after Plan 9's bio: `binit(&b, fd)`, `bgetc(&b)`, and `bgetline(&b, buf, n)`, a
line with its newline (a longer one in pieces), copied out of a 512-byte buffer a run at a time.

**`lib/regexp.em`** is regular expressions as Plan 9's regexp(6) has them: `regcomp(pattern, flags)` (`REG_ICASE`)
compiles to a little program of `CHAR ANY CLASS BOL EOL SPLIT JMP SAVE CHECK MATCH` in a block from `malloc`;
`regexec(re, s, len, from)` runs it by backtracking with a stack of its own (no recursion), the groups' ends in
`re->ms[]`/`re->me[]`. `e+` compiles as `e e*`. A loop around what can match nothing saves its position at each
turn's start and ends after a turn that took nothing, which is what keeps `(a*)*` from looping and makes the groups
come out as Python's `re` has them: `retest` checks 700 random patterns against Python's answers, groups included.
Leftmost-first, not Plan 9's leftmost-longest: they differ only for some `|`.

| | |
|-|-|
| `init` | Builds the namespace from `/lib/namespace` (lines of `bind` and `unmount`, as Plan 9's `newns`; just `#c` on `/dev` if there's no file), opens `/dev/cons` as fds 0, 1 and 2, prints `/lib/motd`, starts `login` on the serial line, runs `rc` and waits for it; when it ends, so does init. Each of `login` and `rc` has a note group of its own, so an interrupt never reaches init |
| `login [line]` | A terminal on another line (`#t/eia0`): Enter there starts `rc` on it, with the motd; when that rc ends, it waits for Enter again. One user, so no name or password. A `^C` at its own prompt is passed over; its `rc` is in a note group of its own |
| `rc [file \| -c cmd]` | The shell, after Plan 9's (below) |
| `echo`, `cat`, `ls [-l]`, `wc [-lwc]`, `pwd` | As in Unix |
| `ps` | Every process from `/proc`, in order of pid: pid, parent, memory, state, name |
| `kill pid\|name...` | `kill` to each one's `ctl`; a name kills every process of that name but `kill` itself |
| `date [-n]` | `/dev/time` as `Thu Jan  1 00:00:00 2026`, or with `-n` the seconds as they are |
| `bind [-abc] new old`, `unmount [new] old`, `ns [pid]` | The namespace: changed (rc's too, which its children share), and shown as bind commands |
| `sleep n` | Seconds, or `nms` milliseconds |
| `count name n` | Prints, works, prints: two in the background show the clock taking turns |
| `spin [-f k] [-d depth] n` | n rounds of work over 6 KB of data and `depth` (80) calls deep, yielding once a round, and a checksum; `-f` forks k children to do the same. Keeps both CPUs busy, with faults and calls coming back from CPU 2, and the sums show any damage; a deep enough `-d` runs the stack into the data |
| `mkdir`, `rm [-rf]`, `cp`, `mv`, `chmod +w|-w|mode`, `touch`, `cmp` | Files, as in Unix; `mv` within a directory is a `wstat`, to another a copy and a remove |
| `ed [-p prompt] [file]` | The line editor: addresses with `/re/` and marks, `a i c d p n = j m t k s g v u e r w f q`, `!`. The text is on the heap, up to about 29 KB; the undo copy goes when the text needs its room, and `u` then says there's nothing to undo |
| `tar c|t|x[v][f file] [names]` | Archives in the ustar format, to standard output or from standard input unless `f` names a file: `tar c /lib > /dev/tape` |
| `as [-o out] file.s` | The assembler: flare's language, two passes, the same bytes as `flare --target os -o` (`os.md`, M9). `/lib/os.s` starts a program written by hand; `/src/greet.s` is one |
| `xd [file...]` | The bytes in hex, 16 a line, with the text beside; a run of lines the same is a `*` |
| `lisp [-i] [files...]` | A Lisp (`torch-guide.md`, section 13): one namespace, tail calls, macros, a mark-and-sweep collector that finds roots by scanning the stack, `setjmp`/`longjmp` in asm for errors and ^C; builtins for files and `run`. `/src/queens.l` and `/src/words.l` are examples |
| `grep [-chilnsv] [-e] pattern [files...]` | Lines matching a regular expression (`lib/regexp.em`, Plan 9's syntax: `. [ ] * + ? ( ) \| ^ $`), or not (`-v`); counts, names, numbers; status `no matches` if none |
| `sed [-n] [-e script]... [files...]` | The stream editor: addresses `n`, `$`, `/re/`, ranges, `!`; `s/re/to/gpN` (`&`, `\1`…`\9`), `y`, `d p q =`, `a i c` text |
| `sort [-fnru] [files...]` | Lines in order: folded, by number, reversed, one of each; a stable merge sort, all in memory (about 40 KB) |
| `uniq [-c\|-d\|-u] [file]`, `tail [-N\|+N\|-n N] [-f] [file]`, `tee [-a] files...`, `seq [-w] [first [step]] last` | As in Unix and Plan 9 |
| `retest file` | `lib/regexp.em` against answers in the file (`tests/regexp_gen.py` makes them with Python's `re`) |
| `calls` | System calls that go wrong and what the kernel says; names, seek, namespaces, `/proc` |
| `fcalls dir` | The calls that write the disk, the refusals among them |
| `hello` | Its arguments, a stack grown three pages deep, a line read from the console |
| `fault` | Dies of the fault named: `read`, `write`, `jump`, `priv`, `illegal`, `brk`, `stack` |
| `mount [-abc] srvfile old` | The server posted at `srvfile` (`/srv/ram`) mounted at `old`, as `bind` would put it there |
| `ramfs [-m mtpt \| -s name]` | A file system in memory, mounted at `/tmp` (or `mtpt`) with `bind -c`'s creating, as Plan 9's, or with `-s` posted as `/srv/name` and not mounted: a server child that lives on after `ramfs` ends, until it's unmounted (and unposted). Files and directories, made, written, renamed, truncated, removed (an open file too: it goes at its last close), dated from `/dev/time`. Unlike the disk, a file can be open more than once |
| `mcalls` | `mount` and the mount device, with a small server of its own: its errors, long reads and seeks, a client killed waiting for a reply, unmount ending the server, a dead server, a union with the disk |
| `heap` | `brk`'s limits, pages made and freed, a heap copied by `fork`, the guard page below the stack; `malloc` and the rest on a random load, the free ring checked after each round |
| `wm [cmd...]` | Windows, after Plan 9's rio (below). The first window runs `rc`, or `rc -c cmd` |
| `notes` | Notes: a handler taking notes posted to itself, a fault caught and carried on from elsewhere, notes waiting while it's in the handler (the fifth lost), a sleep stopped by one, a process with no handler, one whose handler gives up, one `exec`'d, a fault in a handler, note groups |

**rc** reads a line at a time, and goes on to the next while a `{`, `(` or `|` is open. Words are split at blanks and
`; & | < > >> ( ) { }`; `'quotes'` (with `''` for a quote) keep anything together; `#` at the start of a word is a
comment, so device names are quoted (`'#c'`).

| | |
|-|-|
| `a \| b`, `a; b`, `a &` | Pipelines, sequences, the background (`$apid`) |
| `< f`, `> f`, `>> f` | On a command or a `{ }` block |
| `x=value`, `$x` | Variables, put in as the command runs; `$status` (the last exit message, `''` for success), `$*` (a function's or script's arguments, a word each), `$1`…`$9` |
| `*`, `?`, `[a-z]`, `[^a]` | Matched against the file names in each directory along the path (`/proc/*/status`), in order; a word that matches nothing stays as it is. Names starting with `.` match only a `.` |
| `` `{cmd} `` | `cmd`'s output, run in a child with a pipe for its standard output: a word for each of its words (`for(i in `{seq 10})`), or in `x=`{cmd}` one word, the words with a space between. 512 bytes of output at most |
| `{ list }` | A block: one command |
| `if(list) cmd`, `if not cmd` | `cmd` if the list's status is `''`; `if not` if the last `if`'s wasn't |
| `while(list) cmd`, `for(x in words) cmd`, `for(x) cmd` | Loops; `for(x)` goes over `$*` |
| `! cmd`, `~ subject patterns...` | Status inverted; `''` if the subject matches a pattern |
| `fn name { body }`, `fn name` | A function (run in the shell, `$*` its arguments), or forgetting one |
| `cd [dir]`, `exit [msg]` | Builtins |

A name without a `/` (and not starting with `#` or `.`) is run from `/bin`, which is a union if `bind` made it one.

Typed at a prompt, rc **catches interrupts**: `^C` ends the command running (which is in rc's note group, and
gets the note too; rc waits on for it, so `$status` is `interrupt`), and rc drops what's left of the line, a
loop or a function included, and prompts again. A command run with `&` gets a note group of its own, so an
interrupt passes it by. `rc file` and `rc -c` don't catch them: an interrupt ends the script.

**wm** (`bin/wm.em`) is a window system in user mode, made of what's above: it opens `#c/vram` (taking the
screen), turns the keyboard raw through `/dev/consctl`, and serves a file tree, mounted at `/n/wm` in a namespace
of its own, that its windows' processes use as their console. Each window runs `rc` in a copy of that namespace
(`RFNAMEG`), a note group of its own, and no files but its console: `/n/wm/N/cons` bound on `/dev/cons`,
`/n/wm/N/consctl` on `/dev/consctl`, and `/n/wm/N` on `/n/wm/win`, so a program in a window finds its own window
there. So everything that runs at the console runs in a window as it is.

| `/n/wm/` | |
|-|-|
| `kbd`, `mouse` | wm's own two helpers write here what they read from `/dev/cons` (raw) and `/dev/mouse`: a server has one input, so the keyboard and mouse come to it as requests like any other |
| `wctl` | `new` makes a window running `rc`; `new cmd args` one running `rc -c 'cmd args'` |
| `win/` | Empty, but in a window: that window's own directory |
| `N/cons` | The window: written, text at its cursor (scrolling at the bottom, wrapping at the edge, `\b`, `\t`, `\r`); read, a line typed, as the console's (echoed and edited only while a read waits for it, `^D` the end, `^C` or Delete an interrupt for the window's note group at once). Raw, each key as it comes |
| `N/consctl` | `rawon`, `rawoff`; raw ends when the file that turned it on is closed |
| `N/label` | The title, read and written |
| `N/text` | What the window shows, a line each, without the spaces at the ends |
| `N/wctl` | `delete` (the note `hangup` for its processes), `current`, `move x y`, `size w h` (cells, the frame included), `new...` as above; read, `x y w h` |
| `N/winid` | `N` |

A window goes when the last file open on its `cons` is closed (`rc` has ended) or when it's deleted, and wm ends
with its last window (or the menu's Exit), killing its helpers and closing `vram`, so the console comes back.
The **mouse**: the right button is a menu, New, Resize, Move, Delete, Exit; after New, sweep the window out with
any button (a click alone gives 60 × 20); after Resize, Move or Delete, press a button on a window. The left
button makes a window current and brings it to the top; dragged by the title bar it moves the window, by the
bottom right corner it resizes it. Four red corners show where it will go. **Keys** go to the current window;
F1 makes a window, F2 brings the bottom one to the top, Escape gives up a sweep.

**Drawing.** The screen is 80 × 50 cells. wm composes layer A in memory (`scr[]`, rows of 128 entries as VRAM has
them, and `owner[]`, the window on top in each cell) and writes the rows that changed in one `write` between
requests; layer B is the menu; sprites are the arrow, the text cursor (a bar, in the current window) and the
corners. Its tiles are made at the start from the font in the sheet: a copy dark on light for text, one light on
dark for titles, the borders, the arrow; and its colours are banks 12–15 of the palette (15 the current window,
14 the others, 13 and 12 the menu), so what the console uses is left alone. A window's text is a ring of lines,
so scrolling moves only where it starts; a window that has scrolled is drawn again between requests, moved up on
the screen as it was where nothing covers it and its new lines drawn, and a run of plain characters is put on
the screen in one piece. Programs write a line at a time, so each line is a request: in a window a long listing
shows at about 70 lines a second, where the console's hardware scrolling does 170.

**The transcript.** Each line a window finishes is written to wm's standard output as `N: text`, which at the
console (whose screen wm has) goes only to `DEBUG_OUT`: the tests read what every window showed there.

## Tests

`ONLY=os_ bash tests/run.sh` runs just these. Each boots the kernel on `build/tests/os.dsk` and types a session at
`rc` with `--keys`, ending with `^D` or `exit`: `os_boot` (and its screen), `os_calls`, `os_faults` (all seven),
`os_rc`, `os_rc2` (the language), `os_ns`, `os_proc`, `os_heap` (`heap`, then a 13 KB text in `ed`, with
undo, well inside what the heap has room for: a text near the limit loses its undo copy, and a case on that edge
changes with the size of `/lib/namespace`), `os_serial`, which types at the serial line too (`--serial-in`), and `os_notes` (`notes`, then `^C` typed
at `rc` while things run, and at `login` and `rc` on the serial line: `--keys` and `--serial-in` take `\wN;` to
wait N frames). The two on the serial line keep what it sends apart (`--serial-out build/tests/NAME.serial`,
which `run.sh` adds to the output after a `--- the serial line ---` line). The ones that write have a disk of their own, a fresh copy each
run, and `run.sh` adds `--disk-tool check` of it after `--- the disk ---`: `os_files` (`fcalls` and the file
programs), `os_ed`, `os_mount` (`mcalls`, then two `ramfs`es used by the usual programs, `ed` and `tar`
among them, and unmounted), `os_srv` (a `ramfs` posted, mounted twice and shared, the refusals, the post
removed and the server ending), `os_romdisk` (`build/tests/torch.flr` with a disk that has no `/bin/wc`: files
made on the disk through the union, the cartridge's `wc`, its files compared with the disk's), `os_as` (`as` on a program written by hand, on Ember's assembly for `echo` and `ed`, compared with `/bin`'s, on `tests/as/astest.s`, compared with flare's assembly of it, and on mistakes) and `os_tar`, which also records on a blank tape (`build/tests/os_tar.tap`): after `--- the
tape ---`, `tests/tapecheck.sh` lists its stretches and gives the first to the PC's own `tar`. In `cases.txt`, keys are written with anything bash would split or
glob as `\xHH` (a space is `\x20`, `*` is `\x2a`).

`os_rom` boots `torch.flr` with no disk at all: `#R` as the root, programs run from the ROM, writes refused,
and a `ramfs` for somewhere to write. A case whose cartridge is `NAME@torch` runs `build/tests/torch.flr`, which
`make.sh` builds each run.

`os_smp` runs `spin` on one CPU and on two (the sums must agree) and reads `/dev/sysstat`. With a `count` and a
`spin` busy in the background, so that CPU 2 has work, it sends a fault, a ^C (to `spin`, and to lisp's handler)
and a `kill` to processes that may be on CPU 2, then runs four at once, and last a `cat /dev/random` in the
background, which once froze the system, with `ls` still answering.
