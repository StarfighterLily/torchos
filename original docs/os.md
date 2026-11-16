# Torch, an operating system for Flare

A plan, agreed 2026-11-08: a small Unix in the shape of V6, with the Plan 9 ideas that are cheap on a 16-bit machine,
on a Flare with an MMU. It's called Torch. This file says what's being built and in what order; `hardware.md` is the reference for the
MMU itself, and each part gets its own reference as it's written.

## The machine it needs

Flare as it was has no user mode, so any program can take the machine, and code can't be moved once assembled, so
only one program could be in memory at a time. The MMU (`hardware.md`, "Memory management") adds:

- **512 KB of RAM** in 128 frames of 4 KB. The CPU still sees 64 KB, through a map of 16 pages.
- **Two maps**, the kernel's and the user's, each page present or not, writable or not.
- **A user mode** (flag U), where `halt`, `wait`, `ei`, `di` and `reti` fault and the I/O page isn't there (so a
  user program has all 64 KB), and a second stack pointer: an interrupt, `sys` or fault from user mode switches to the
  kernel's stack, and `reti` back.
- **Precise faults**: a page not present, a write to a read-only page, a privileged or illegal instruction or a
  `brk` in user mode go to `FAULTVEC` with the faulting instruction's address pushed and nothing it did kept, so
  the kernel can fix the page and run it again.
- **DMA and the disk use physical addresses**, 24 bits, so the kernel moves memory between processes, and reads a
  program from disk straight into its pages, without mapping anything.

At reset the kernel map is the identity on the first 64 KB and the CPU is in kernel mode, so everything written for
Flare before runs as it did.

## Memory

**The kernel** has its own 64 KB: frames 0 to 15, the identity, so a kernel address is also a physical one and its
buffers can be given to DMA and the disk as they are.

| Kernel page | |
|------|--|
| 0–12 | Kernel code and data, buffers (the disk cache, a few sectors) |
| 13 | A window: any frame mapped here to look at it |
| 14 | The **u area** of the running process: its kernel stack, open files, namespace, saved registers, error string. Each process has a frame for it, and switching processes maps the next one's here (V6's trick) |
| 15 | The process table and other globals; the I/O page above `$FF00` |

**A process** has 16 pages of its own:

| User page | |
|------|--|
| 0 | Not mapped: a null pointer faults |
| 1… | Text, read-only, shared with the children a process forks (a program `exec`'d again is read again) |
| … | Data and BSS, then the break (heap), growing up |
| …15 | The stack, growing down from `$FFFF`; argv and the environment above it |

Frames 16 to 127 (448 KB) are for processes. Programs are 2 to 30 KB, so dozens fit before anything has to go to
disk. `fork` shares pages until one is written (copy-on-write, M11); swapping (to spare VRAM, then a swap file)
comes later, if needed: the precise faults are there for it.

## Processes

- `rfork(flags)` as in Plan 9: a new process (`RFPROC`), with a copy of the namespace (`RFNAMEG`) or of the open
  files (`RFFDG`), or without the parent waiting (`RFNOWAIT`). `fork()` is `rfork(RFPROC|RFFDG)`, sharing every page
  and copying a writable one (by DMA, about a thousand cycles for 4 KB) only when one of the two first writes it.
- `exec(path, argv)` reads the program header, maps text, data, BSS and stack, and starts it. `exits(msg)` ends with a
  string, as in Plan 9; `await()` gets a child's.
- Scheduling: round robin on timer 0, preempting user mode; a process in a system call runs until it sleeps.
- Errors: a call that fails returns -1, and `errstr()` gives the text (Plan 9).
- Notes (Plan 9's signals, as strings: "interrupt", "sys: trap: fault read addr=$0000 pc=$1050"), with handlers,
  note groups and an interrupt key. Done, see M7.

## System calls

`sys 0` with the call's number in r0 and its arguments in r1–r4, Ember's own calling convention, so a library stub
is two instructions. The result comes back in r1.

| | |
|-|-|
| Files | `open`, `create`, `close`, `read`, `write`, `seek`, `remove`, `stat`, `fstat`, `wstat`, `dup`, `pipe`, `chdir` |
| Processes | `rfork`, `exec`, `exits`, `await`, `sleep`, `brk`, `errstr`, `notify`, `noted` |
| Names | `bind`, `mount`, `unmount` |

## Files and names

**Everything is a file.** Devices are kernel file servers named with `#`, as in Plan 9, and controlled by writing text to them:

| | |
|-|-|
| `#c` | `cons` (the console screen and keyboard), `time`, `random`, `sysname`, `kmesg` |
| `#d` | The disk's file system |
| `#R` | The cartridge as a read-only file system, so the whole system (kernel and `/bin`) can ship on one cartridge |
| `#t` | The serial line: `eia0`, `eia0ctl` (`b9600`, `hold`) |
| `#T` | The tape: `tape`, `tapectl` (`rewind`, `seek 1200`) |
| `#m` | The mouse |
| `#p` | `/proc`: `n/status`, `n/ctl` (`echo kill > /proc/3/ctl`), `n/ns`, `n/mem`, `n/note`, `n/notepg` |
| `#\|` | Pipes |
| `#s` | `/srv`: open files posted under names, for other processes to open and mount |

**Each process has its own namespace**: a mount table of a few entries in its u area, changed by `bind` and `mount`
(before, after, or replacing), copied or shared by `rfork`. `/bin` is a union of directories. `init` builds the
usual tree: `#d` on `/`, `#c` on `/dev`, `#p` on `/proc`, `#R/bin` after `/bin` (the kernel binds `#R` itself, `kernel.md`).

**Single user**, as a Plan 9 terminal is: the machine belongs to whoever's at it. Files are read-only or not, and
nothing checks owners. A serial login is another terminal for the same user.

**The disk** keeps the file system it has (`hardware.md`, "The file system") and gains directories: an entry of type 3
is a directory, a file of 32-byte entries like the root's. Old disks, the loaders and `--disk-tool` keep working;
`--disk-tool` learns `mkdir` and paths.

## Programs

A program file starts with a header: a magic number, the sizes of text, data and BSS, the entry point. Programs
are linked at `$1000` (page 1, since page 0 stays unmapped). They're Ember compiled for the OS: start-up code that
gets argc and argv from the stack, calls `main`, then `exits`; the kernel zeroes BSS; `memcpy` and `memset`
are loops, since DMA belongs to the kernel; a libc of system-call stubs, `stdio` on file descriptors, `string`.

The first programs: `init`, `rc` (a shell after Plan 9's: pipes, `<` `>` `>>`, `&`, `;`, `{ }`, `if`, `for`, `fn`), `cat`,
`echo`, `ls`, `wc`, `mkdir`, `rm`, `mv`, `cp`, `ps`, `kill`, `date`, `ed`, `tar` (to tape).

Programs are compiled on the PC. Ember is written in LPC and stays there, and `flare --mkfs` (or `--disk-tool`)
builds a bootable disk from a directory tree. `ed` and an assembler, `as`, run on Torch itself (M5, M9), so a
program can be written and built there in assembly; a compiler running on Flare is a project of its own.

## What Ember needs

1. **A target for the OS** (`--target os`): load at `$1000`, the program header, the start-up code above, no DMA
   in the prelude.
2. **`long`**, 32 bits in register pairs with `adc`/`sbc`: file offsets and sizes, times. Already on Ember's list.
3. **Assembly at the top level**, or functions with no prologue or epilogue (`naked`), for the trap entries and the
   context switch, which have to save every register and change stacks. Ember's `interrupt` functions save only what
   they use.

## Order of work

| | |
|-|-|
| **M0** | The MMU in the CPU, the reference CPU and the fuzzer; DMA and disk physical; `hardware.md`; tests. Done, see below |
| **M1** | Ember: `--target os`, `long`, top-level `asm`. File system directories in `--disk-tool` and `disk.em`. Done, see below |
| **M2** | Kernel skeleton: boot, console, the trap entries, one process: `/bin/init` printing in user mode through `write` on `/dev/cons`. Read-only file system. Done, see below |
| **M3** | `rfork`, `exec`, `await`, pipes, `rc`, the small programs; preemption on timer 0. Done, see below; `ps`, `kill`, `date` and `rc`'s `if`/`for`/`fn` came with M4 |
| **M4** | Namespaces: `bind`, `mount`, the `#` devices, `/proc`; a login on the serial line. Done but `mount`, `#R` and `#T`, see below |
| **M5** | Writing the disk (`create`, `remove`, `wstat`), `ed`, `tar` to tape. Done, see below; `brk` came after |
| **M6** | `brk` and `malloc`; `mount` with file servers in user mode over a pipe, `ramfs`. Done, see below; `#R` waits |
| **M7** | Notes: handlers, note groups, `^C` at the terminals, faults as notes. Done, see below |
| **M8** | `#R`, the whole system on one cartridge; `/srv`. Done, see below |
| **M9** | `/bin/as`, the assembler on Torch: programs written and built on the machine. Done, see below |
| **M10** | Windows: `/bin/wm`, a window system in user mode after Plan 9's rio; what the kernel needed for it. Done, see below |
| **M11** | Copy-on-write `fork`; text tools: `grep`, `sed`, `sort`, `uniq`, `tail`, `tee`, `seq`, a regular expression library, rc's `` `{cmd} ``. Done, see below |
| **M12** | Both CPUs: processes run in user mode on the second, their calls and faults done by the first. Done, see below |
| **Later** | Swapping; sharing text between processes that `exec` the same program |

Tests, as for the rest of Flare: headless runs with `--disk`, `--keys` and `--frames`, comparing what's on the console and
the screen; the kernel logs to `DEBUG_OUT`.

## M0, the MMU (2026-11-08)

- **`cpu.c`**: RAM is 512 KB. Each access goes through `rd_off`/`wr_off`, 16 numbers worked out from the map in
  use whenever it changes, so a page's physical address is one addition, and a missing or read-only page makes the
  sum negative and takes the slow path, which faults. A fault `throw`s out of the instruction; `cpu_run()` catches it
  and enters the kernel. Instructions were reordered so nothing changes before their memory accesses are done:
  `[r]+` moves r after the access, `push` writes before moving sp, `reti` reads both words first, a word store
  checks both bytes' pages before writing either. Cost: about 3% (7.4 to 7.1 MIPS on `busy.s`), near the noise.
- **`refcpu.c`** has an MMU of its own done another way: writes go to a journal that's committed at the end of
  the instruction, or thrown away with the registers put back. **The fuzzer** runs half its programs in user
  mode: a random user map with pages absent or read-only, privileged and illegal instructions, `brk` and `sys`
  among the rest, words across a page boundary, and a little kernel that maps a page in when it faults or steps
  over what it won't run. After each fault it compares the program's data pages, since a byte written before a
  fault would be rewritten, the same, when the instruction runs again. Mutation-tested: `[r]+` moved before the
  access, `setf` changing I in user mode, `push` moving sp first, the user bit in `FAULT`, `ei` allowed in user mode,
  read-only ignored, a word store not checking its second byte. All are caught; the last one only after the
  per-fault page comparison was added.
- **Devices**: DMA's RAM space and the disk are physical (`DISK_ADDR_HI`, `RAM_PAGES`); sound's registers end at
  `$FFE1`. **The monitor** shows `U` in the flags and reads memory and code through the map in use
  (`memory_view()`, `peek_byte()`).
- **Tests**: `mmu` (a small kernel taking a user program through each fault, system calls, the I/O page given
  and taken away, timer interrupts in user mode; DMA and the disk past 64 KB; a fault with no handler), `mmu_double`,
  `monitor_mmu`. Everything already in the suite gives the same results.
- Names for assembly in `include/flare.inc`, for Ember in `lib/flare.h`.

## M1, Ember and the disk (2026-11-08)

- **`--target os`** (`docs/ember.md`, "Programs for the OS"): programs at `$1000` with the `FX` header, start-up
  code calling `main(argc, argv)` then `exits()`, and an OS half of the prelude (`lib/os_prelude.em`) with loop
  `memcpy`/`memset`. `lib/sys.h` numbers the system calls. Test `os_target` (its assembly: there's no kernel to
  run it on yet).
- **`naked` functions and `asm` outside functions**, for trap entries and system-call stubs.
- **`long` and `ulong`**, lowered in their own pass (`src/ember_long.h`) to calls on memory, so the code generator
  is untouched and every program without longs compiles to the same bytes as before (all 16 checked). Longs
  are slow (a call per operation, a frame slot per temporary) but right: `ember_long` checks them against
  folded constants, and the Ember fuzzer now has long and ulong variables, constants, casts, calls and compound
  assignments. Mutation-tested: 8 of 10 changes to the helpers caught (the other two change nothing), and 3 of
  3 to the compiler, one only on a longer run. The fuzzer found a bug on the way: `(int)(byte)x` for a long `x`
  lost the byte, as `retype` copied the narrowing node with a new type; it now wraps it as it does loads.
- **Directories** (`hardware.md`, "The file system"): type 3, a chain of sectors of entries, growing as it
  fills; paths with `/`, `.` and `..` taken from the text. In `--disk-tool` (`mkdir`, `ls DIR`, paths everywhere,
  `check` over the tree) and `lib/disk.em` (`fs_mkdir`, `fs_opendir`, `fs_readdir`; paths everywhere). Each
  reads what the other writes. Tests `disk_dirs` and the `disktool` transcript.
- Seen then: Ember never used the `[r]+` addressing mode, and longs reuse no temporaries. The first is done (M2,
  below).

## M2, the kernel skeleton (2026-11-08)

`docs/kernel.md` describes it; `carts/os/` is the kernel, `carts/os/bin/` its programs.

- **Ember first**: `*p++` uses the `[r]+` mode when p is in a register and steps by the size of the access, and
  `while (n--)` is `sub n, 1; jhs` (no borrow means n wasn't 0). A byte copy loop went from 10 instructions to 4.
  Every cart is a little shorter; `ember3` checks the edge cases (a load into the pointer itself, `sbyte`, a
  `byte` counter, `!n--`).
- **The assembler** now settles a constant that names a label further on (`.equ e_kernel_end, _bss_end`) once
  pass 1 is over, so pass 2 knows it everywhere.
- **The kernel**: boots as a cartridge, an 80 × 50 console in hires, traps saving a full frame, the scheduler and
  `swtch()` with the u area at page 14, `exec` from the disk, faults that grow the stack or kill the process, `#c`
  and `#d` (read-only), `open`, `close`, `read`, `write`, `errstr`, `exec`, `exits`. 24 KB.
- **The trap met**: DMA and the disk are physical, the window and u area aren't the identity, so the kernel has
  its own `memcpy`/`memset` and disk I/O (`lib/disk.em` takes `DISK_OWN_IO`). The first boot failed on exactly
  that: `fs_mount()` reads into a buffer on the stack.
- **A flaw found by a test**: a stack run down to the data page wrote over it before dying on the code; a guard
  page now stays unmapped between them.
- **Programs**: `flare --target os -o` writes the program file itself; `carts/os/make.sh` builds the disk; the OS
  prelude has every system call; `stdio.em` writes to fd 1 under `__OS__`. `init` reads a line and `exec`s it
  until there's a shell.
- **Tests**: `os_boot` and `os_fault_*`; `ONLY=prefix bash tests/run.sh` runs a subset. Same output under
  `LPC_GC_STRESS=200`.

## M3, processes and the shell (2026-11-08)

- **Kernel**: `rfork` (code pages shared, the rest copied by DMA), `await` and zombies, orphans freed as they end,
  `sleep`, preemption on timer 0 at 100 Hz, pipes (`#|`), `dup`, `chdir` and relative names, `stat`, `fstat`,
  directories read as `struct dir`s (`lib/sys.h`). A read or write checks the whole user buffer first.
- **Programs**: `init` now runs `rc` and waits; `rc` has pipelines, `;`, `&`, redirections, quotes, comments,
  variables, `$status`, `cd`, `exit`; `echo`, `cat`, `ls`, `wc`, `sleep`; `calls` and `count` for the tests.
  `stdio.em` gained `vprintf` and, for the OS, `fprint(fd, ...)`; the OS prelude `fork()` and `wait()`.
- **The keyboard**: the console takes keys only for a reader, a line at a time, so typed-ahead input is echoed when
  read. The emulator's queue holds 64 keys, and `--keys` used to lose the rest; now they wait and go in as it
  empties (`hardware.md`, Input).
- **Found on the way**: an Ember bug from M1, `&x` for a long local crashing the compiler (`lower()` took the long
  under `&` for a truth value); fixed, with checks in `ember_long`. In my own code: a read into a bad buffer used
  to take a line of input before failing, and `rc` first expanded `$x` when the line was read, so `x=1; echo $x`
  saw the old value.
- **Tests**: `os_boot`, `os_calls`, `os_faults`, `os_rc`, each a session typed at `rc`.
- **Not yet**: `ps` and `kill` wait for `/proc` (M4), `date` for a `#c/time`, `rc`'s `if`, `for`, `fn` and `{ }`;
  `seek`, `brk` and writing the disk (M5).

## M4, namespaces and devices (2026-11-08)

The OS is called Torch from here on (the banner, `sysname`, the motd).

- **Namespaces** (`ns.em`): a mount table per process, the entries of all of them in one kernel table; names
  looked up by the longest mount point that covers them, element by element; unions of up to four directories,
  tried in order and read one after another. `bind` (`-a`, `-b`, `-c`) and `unmount`; `rfork` shares, copies
  (`RFNAMEG`) or cleans (`RFCNAMEG`). The kernel gives process 1 only the disk at `/`; `init` binds the rest
  from `/lib/namespace`, as Plan 9's `newns`. The mount table is matched as text, as is `..`, so no walking
  device by device is needed. `ns` and `/proc/n/ns` print a namespace as the bind commands that rebuild it.
- **Devices**: `#p` (`/proc`: `status`, `ctl`, `ns`, `mem`), `#t` (the serial line as a terminal, its rate and
  status), `#m` (the mouse, blocking until it moves, as Plan 9's), and `#c` gained `time` and `pid`. A line
  discipline (`tty.em`) is shared by the console and the serial line.
- **kill**: `sleep()` became interruptible (it says why, for `ps`), and a killed process ends on its way back to
  user mode. Tested on a process asleep, one waiting on a pipe and one CPU-bound, preempted.
- **A login on the serial line**: `init` starts `login` on `#t/eia0`, which runs `rc` there when Enter comes.
- **More calls**: `seek` (and `fs_seek` in `disk.em`, along the FAT chain), `getwd`. **Programs**: `ps`, `kill`,
  `date`, `bind`, `unmount`, `ns`, `pwd`, `login`; `wc -lwc`; `ls` headings only for directories.
- **rc** was rewritten as a parser and a tree walker: `if`, `if not`, `while`, `for`, `fn`, `{ }`, `!`, `~`,
  globbing along whole paths, lines that go on, `rc file` and `rc -c`. Functions run in the shell; their
  bodies are kept as text and read again when called, above the tokens of the line that called them.
- **Emulator**: `--serial-in` takes `\xHH`; `--serial-out file` keeps the serial line's output apart, and `run.sh`
  adds it to a case's output. Ember: a struct may start as a copy of another (`struct s t = u;`); it said "a
  struct's value goes in { }" before. Found writing `ps`.
- **Tests**: `os_ns`, `os_proc`, `os_rc2`, `os_serial`; `os_calls` covers seek, bind's refusals, unions and the
  three namespaces `rfork` can give.
- **Not yet**: `mount` waits for file servers in user mode (9P over a pipe), `#R` (the cartridge as a file
  system) for a format in the ROM, `#T` (the tape) for `tar` in M5. The kernel is at 44 KB of the 52 below the
  window; M5's writing will want room, and the disk's eight 512-byte file buffers are the first place to look.

## M5, writing the disk, ed and tar (2026-11-08)

- **The disk**: `create`, `remove`, `wstat`, and files opened to write. `lib/disk.em` gained `FS_UPDATE` (a file
  read, written over, seeked in and added to, one sector held and written back as it moves on) and
  `fs_truncate`. `create` on a file that's there opens it emptied, as Plan 9's does; in a union it goes to the
  `bind -c` directory. With no cache shared between open files, a file being written can't be opened again ("file
  in use"). The kernel writes a file's sector through after each `write`: a first version kept it until close,
  and a write on a write-protected disk "worked" with its error lost in a close that can't report one. Opening
  only to stat no longer takes one of the disk's buffers, so six are enough (were eight).
- **Programs**: `mkdir`, `rm [-rf]`, `cp`, `mv`, `chmod`, `touch`, `cmp`, `ed`, `tar`, `fcalls` (the test).
  `rc`'s `>` is `create` and `>>` seeks to the end (it used to start at the beginning). `echo` writes its line in
  one `write`, as control files want, and says when that fails.
- **The tape** (`#T`, `kernel.md`): streams framed by blank tape, so each is one stretch in a `.tap` file. A cell
  passes every 3000 cycles and the kernel ran with interrupts off; a first version took cells at "poll points" in
  the kernel's long loops, and it still lost cells (an `open` or a `stat` walking the mount table, a directory
  search, the console echoing a line). To find them, **`flare --latency bits:cycles`** reports each interrupt
  request not taken in time and samples where the CPU is while one waits, as file:line. Each fix moved the worst
  place somewhere else, so the kernel now takes the tape's interrupt in its own code (and only that one), its
  handler touching nothing but the deck and its ring and leaving wakeups to the clock. The longest wait on `tar`
  of all of `/bin` went from 4390 cycles to about 1150. On the way: a reader is woken per 64 bytes, not per
  byte (each byte was costing a context switch), and `ns_members` collects a union in one pass where it ran a
  `strcmp` over the mount table once per member.
- **tar** writes ustar: the `os_tar` test gives the first stretch on its tape to the PC's own `tar`, which lists
  it and extracts files identical to the originals.
- **Ember** gained octal numbers (`0755`), as C has them: `tar` was the first program to want them, and `0755` was
  quietly 755.
- **Not yet**: `brk` (`ed` kept 12 KB of text in a fixed buffer; done in M6), `mount`, `#R`.

## M6, the heap (2026-11-08)

- **`brk`** in the kernel (`mem.em`, about 300 bytes): the break moved up a page at a time with pages of zeros, or
  down with pages freed, between the program's BSS (kept in `struct proc`, as the break is) and a page short of
  the stack. The guard page under the stack is the one after the break, so it moves too: a heap grown up to the
  stack and then a deep call faults rather than writing on the heap. `fork` copies the heap as it does the data.
  `sbrk()` in the prelude.
- **`lib/malloc.em`**: K&R's ring of free blocks in address order, but first fit from the bottom, carved from the
  start, and a `realloc` that grows a block where it is (into the free block after it, the break, or the free
  block before it, sliding the bytes down) before moving it. K&R's own choices (each search starting where the
  last ended, blocks carved from the end, `realloc` always moving) left `ed` unable to take a 26 KB text into a
  40 KB heap: a small table that moved went to the top and boxed the text in, and moving the text needed the
  old and new copies both.
- **`ed`** keeps its text, line table and undo copy on the heap and grows them, so it holds about 29 KB where it held
  12 KB. When the room's needed, the undo copy goes and the line tables move down into the lowest hole that
  fits, out of the text's way, since a table between the text and the undo copy's old place kept the text from
  growing into it (without that, 16 KB was the most). The undo copy is made to its size, without the slack
  the text gets. `t` and `m` copy lines straight from the text instead of
  through a 3 KB buffer, and on the way `2,3m3` (lines moved after themselves) is now nothing, as it should be: it
  used to move them down a line.
- **Tests**: `os_heap` runs `heap` (`brk`'s limits, a write to a freed page, a heap copied by `fork`, the stack
  kept off the heap, then 20 rounds of random `malloc`, `realloc` and `free` on 40 blocks, the free ring checked in
  order and unjoined blocks absent after each, and running out and getting it all back), then grows a text in `ed`
  to 19 KB, with undo, and uses `t` and `m`. Mutation-tested: `free` not joining, `realloc` not copying down, dropping the
  piece left over, preferring the block below, and `malloc` losing the remainder are all caught.

## M6, mount and file servers (2026-11-08)

- **Pipes go both ways**, as Plan 9's (`fd[1]` to `fd[0]` still works as in Unix), with 2 KB each way in a frame of
  their own outside the kernel's 64 KB, copied by DMA. That was for `mount`, which needs one channel both ways,
  and it gave the kernel back the 2 KB its pipe buffers took (1.3 KB left now) and pipes eight times the room.
- **`mount(fd, old, flags)`** and the mount device, `#0` to `#3` (`kernel.md`, "Mounting"): the kernel's own device
  calls as messages over the fd, `struct fcall` in `lib/sys.h`. Not 9P2000: Torch's devices take whole paths, so
  open is by path and there are no walks, and the fids are the server's, given by open. 2.3 KB of kernel. What's
  Plan 9's is the shape: a server is an ordinary process, a mount is a namespace entry like a bind (unions,
  `bind -c` for creating, `ns` and `/proc/n/ns` show it), unmounting it ends the server, a dead server's files
  are hung up, and a process killed while waiting is no trouble for the next.
- **`lib/fsrv.em`**, a server's side; **`ramfs`**, a file system on its heap at `/tmp`, as Plan 9's. Run against
  `fcalls`, the disk's test, it answers the same except where it lets a file be open twice (the disk can't) and an
  open file be removed; that comparison found four places where it first differed from the disk (a `/` in a new
  name, a file made a directory by `wstat`, a new directory opened to write, a read-only file removed), each fixed.
- **`lib/date.em`**: the disk's dates and `/dev/time`, which `touch` and `tar` each had a copy of and `ramfs` wanted.
- **The serial line** lost the echo of what was typed after a long output (`ps`): echoes go into the output ring
  in an interrupt and were dropped with the ring full. A change in the kernel's timing showed it; writers now
  leave the last quarter of the ring to echoes.
- **Tests**: `os_mount` runs `mcalls` (its own server: errors, reads in pieces, seeks, a client killed mid-request,
  unmount, a dead server, a union) and then two `ramfs`es with the usual programs, `ed`, `tar`, `mv`, `chmod` and
  `touch` among them, unmounted at the end with `ps` showing the servers gone.
- **Not yet**: `#R`, notes. A server can't yet be posted for others to mount (Plan 9's `/srv`), so whoever starts
  it mounts it.

## M7, notes (2026-11-09)

- **Room first.** The kernel had 1.3 KB left, and the mount table kept two 40-byte names in each of its 40
  entries (3.4 KB). The names now live once each in a pool of 32 (`names[]` in `ns.em`), counted, so a namespace
  copied by `rfork` costs no names; 1.4 KB came back. Filling the table with a bind on every file in `/bin`
  (`calls`) gets "mount table full" after 21, both times, so the names go back when a namespace ends; every bind
  there has a name of its own, the worst case, and with 48 names it would be the table that filled, after 28.
- **Notes** (`kernel.md`, "Notes"), as Plan 9 has them: strings posted through `/proc/n/note` and `notepg`
  (`postnote()`), at most 4 waiting, taken on the way back to user mode. A note stops the process's next sleep,
  as a kill does. `notify(fn)` and `noted(NCONT | NDFLT)`: the handler gets a `struct ureg` on the user stack,
  and whatever it changes there (the pc, say) is where the process goes on. Faults are notes too, so a handler
  can catch one and carry on elsewhere; a fault in the handler is the end. Note groups: `rfork(RFNOTEG)`.
- **The interrupt key**: `^C` (and Delete on the console) at either terminal echoes `^C`, drops what was typed
  and not read, and posts `interrupt` to the group of the process that last read there. So that it's seen while
  nothing reads, the line discipline takes 16 keys ahead from the hardware (unechoed: transcripts read as before),
  and the serial line holds the other end off only once those are taken. **rc** typed at catches interrupts:
  the command running ends, rc waits on for it, drops the rest of the line and prompts again; `&` jobs get a
  group of their own. `init` gives its `rc` and `login` groups of their own, and `login` passes over a `^C` at
  its prompt, so an interrupt never reaches init.
- **The emulator**: the runtime's window drops control characters from text events, so `^D` could never have been
  typed at Torch in a window; Ctrl and a letter now give 1–26, and Delete `$7F`. For tests, `--keys` and
  `--serial-in` take `\wN;`, a wait of N frames before the rest, so a `^C` can come while a command runs.
- **Found by the first runs**: the flag check at the top of `rfork` didn't know `RFNOTEG`, so every new group
  failed and `init` died of the first group interrupt; a note already handled still made the process's next
  sleep give up (the wait after a `postnote` to its own group failed at once); keys typed just after a `^C` were
  echoed for the reader it had ended, before rc's prompt.
- **Cost**: 1.4 KB of kernel, 1.2 KB left. **Tests**: `os_notes` (the `notes` program, then `^C` at rc on a
  command, a pipeline, a loop, `cat` reading, a half-typed line and an empty one, with a background job left
  alone; on the serial line, at `login` and at rc). `os_calls` fills the mount table. `os_ns`, `os_proc` show the
  two new `/proc` files, `os_boot` and `os_ns` `notes` in `/bin`; `os_serial`'s pids changed order (the serial
  line's input comes sooner). Not run under `LPC_GC_STRESS=200`: with 512 KB of RAM, 60 frames took over 8 minutes.
- **Not yet**: `#R`, `/srv` (done in M8).

## M8, the cartridge and /srv (2026-11-09)

- **Room first, again.** The kernel had 1.2 KB left. Page 15 held only the scheduler's stack, from `$FF00` down,
  and a probe (the page filled with a pattern at boot, read back at shutdown in every OS case) showed it never
  used 256 bytes. So the tables of a fixed size moved there, to fixed addresses (`P15_*` in `k.h`, each array
  now a cast constant, which compiles to the same addressing as a label): the mount table's names, the disk's
  bounce buffer, the tape's and serial line's rings, and `/srv`'s posts. 3.5 KB came back for 14 bytes of code
  (zeroing them at boot), and the name pool grew from 32 to 48, so filling the mount table (`calls`) now stops at
  the table, after 26 binds, not at the names.
- **`/srv`** (`#s`, `kernel.md`, "Posting"): a server posts an open file under a name, and an open of the name is
  that file. `mount` given an open file that's already a connection uses it, so a post mounted by several
  processes is one server for all of them. `ramfs -s name` posts instead of mounting; `bin/mount` mounts a post.
  1.2 KB of kernel.
- **`#R`** (`kernel.md`, "The cartridge's files"): `flare --romfs dir` appends a tree to any cartridge, and
  `make.sh` builds `build/torch.flr`, the kernel with `/bin` and `/lib` in its ROM: 192 KB, the whole system on
  one cartridge, no disk needed. With a disk too, the disk is `/` and the cartridge's files are found where the
  disk hasn't got them. 1.5 KB of kernel, 820 bytes left.
- **Found by the first boot from the cartridge**: `exec` read its program with `devread()` and never moved the
  chan's offset on; the disk keeps a position of its own, so it never mattered, but `#R` (and a file server's
  files, which no one had run a program from) read the header again in place of the code, and init died at a
  `brk`. `devread()` moves the offset now, for every caller.
- **Found next**: with the disk and `#R` in a union at `/`, nothing could be made at `/`: the disk's entry in the
  union needed `MCREATE`, which only a bind with `-c` gives. `init_start()` binds the disk with it.
- **The tests' knife edge**: `/lib/namespace` grew by a line (`bind '#s' /srv`), and `os_heap`'s doubled text
  went from 648 lines to 712, past the room for `ed`'s undo copy, so `u` said "nothing to undo". Not a bug: the
  case now doubles once fewer and stays well inside. `os_serial`'s pids changed order once and then back,
  timing only. The motd says it may come from the cartridge.
- **Tests**: `os_srv`, `os_rom` (`torch.flr` alone), `os_romdisk` (`torch.flr` with a disk missing `/bin/wc`;
  the cartridge's files compared with the disk's by `cmp`, which reads past 64 KB of ROM). Every other OS case's
  output changed only by the motd, `/srv` in the namespace and listings, and the file sizes that follow.
- **Not yet**: swapping; `/srv` posts are 8 and can't be renamed; `#R` is flat, 23 characters of
  path at most.

## M9, the assembler (2026-11-09)

- **`/bin/as`** (`carts/os/bin/as.em`, 1,300 lines of Ember, a 16 KB program): `as [-o out] file.s`. The language
  is flare's own (`src/asm.c`): labels and `.local` ones, `=`/`.equ`/`.set`, expressions with every operator and
  `lo()`, `hi()`, `defined()`, character literals, `.org .word .byte .ascii .asciz .space .align .include .incbin`,
  `.if`/`.ifdef`/`.else`/`.endif`, `.macro` with `\param` and `\@`, `inc`/`dec`/`clr`/`jsr`. It works as flare's
  does, two passes, the first choosing each instruction's size (the short form only for a value it already knows),
  constants naming later labels settled between the passes, so the same source gives the same bytes. What it
  writes is a program as `flare --target os -o` writes one: the bytes from the lowest address written to the
  highest. Without `-o`, the output is the source's name without `.s`, in the current directory.
- **Fitting 140 KB of source in a 64 KB process**: the source is read again for pass 2, a 512-byte buffer at a time
  (and each `.include`'s with it), and the program is written out as pass 2 makes it, so neither is ever whole in
  memory. What is kept: the symbols (a hash table in memory taken from the break, 6 bytes and the name each), each
  instruction's size from pass 1 in 2 bits, and macro bodies. Because the output streams, code must go in address
  order: an `.org` back over what's been written is an error here, where flare's assembler allows it.
- **Arithmetic is 16-bit**, where flare's is 64: `>>`, `/` and `%` are unsigned (addresses are what get shifted),
  comparisons signed, and nothing is too big for a `.word`. No ROM section (`.rom`/`.ram`): that's for cartridges.
  `.entry`, `.stack`, `.title` and `.line` are taken and passed over.
- **Writing a program by hand**: `/lib/os.s` is the header and start-up code, and the system calls' numbers; a
  program `.include`s it, defines `main` (argc in r1, argv in r2, as Ember's), and ends its code with `_text_end:`,
  its data with `_data_end:`, and gives `_bss_end`. `/src/greet.s` is an example, with a macro. On Torch:
  `as /src/greet.s; ./greet there you` (rc looks in `/bin` for a name without a `/`). `xd file` (new, after
  Plan 9's) shows what was made, in hex.
- **Proof**: Ember's assembly for Torch's own programs (`flare --target os --frames 0 --asm`), assembled on Torch,
  is byte for byte the program in `/bin`: `echo`, `cat`, `wc`, `rc` and `ed` were checked, and the `os_as` case
  checks `echo` and `ed` (6,200 lines) each run. `tests/as/astest.s` uses every feature, and `os_as` compares what
  `as` makes of it with what flare's assembler made. Error messages are flare's, word for word but one ("can't
  open", with the reason).
- **Speed**: about 400 lines a second (`ed`'s 143 KB in 15 seconds of Flare's time). The first version took twice
  as long; the new `flare --profile` (below) showed it spent its time not assembling but handling text: each
  line's comment was stripped twice, directives were found by a chain of twenty `strcmp`s, and lines were read a
  byte at a time through a pointer to the file's state. Directives now share the instructions' hash table, and a
  line is read as a run.
- **`flare --profile n`** (new): pc sampled every n cycles, and at the end the time by function and by source line,
  kernel mode against the cartridge's labels and user mode against `--profile-user prog.em` (compiled for the OS
  for its labels; samples from every process land there, so profile one busy program at a time). Function names
  are the nearest label not starting with `_` (Ember's own) or holding a `.` (a local one).
- **Found on the way, in flare**: `-o` wrote over an existing file without shortening it (`write_bytes()` never
  does), so a program rebuilt smaller kept the end of the old one. `build/tests/os/bin/ed` had 98 bytes of an
  older `ed` on its end, `as`'s output and `/bin/ed` disagreed in length, and `os_rom`'s expected output had
  recorded the stale size (`wc /bin/ed` 13448, really 13350): it passed only because the stale file was still in
  `build/`. `--wav` had the same trap. Both now remove the file first, as the disk and tape writers already did.
- No compiler bugs: Ember compiled `as` correctly the first time; the only bug in it was mine (`.asciz` looked for
  its `z` one character too far).

## M10, windows (2026-11-10)

- **`/bin/wm`** (`carts/os/bin/wm.em`, 1,250 lines, an 18 KB program): windows on the hires screen, after Plan 9's
  rio. wm is a file server; each window runs `rc` in a namespace of its own where `/dev/cons` and
  `/dev/consctl` are the window's, so every program runs in a window unchanged. Overlapping windows with title
  bars, a mouse arrow, a menu on the right button (New, Resize, Move, Delete, Exit), windows swept out, dragged
  by the title, resized by the corner; F1 and F2 for the keyboard; `/n/wm/wctl` and each window's `wctl`, `label`,
  `text`. The last window gone, wm ends and the console comes back. `kernel.md`, "wm", says how it draws.
- **The kernel, for it.** Three things a window system needs and Torch hadn't:
  - *Many requests at once on a mount.* A window's `cons` read waits for a line, and the old mount device did one
    exchange at a time, so one waiting read would have held up every other window. Requests now carry a tag
    (the spare byte in `struct fcall`), replies are matched to them, and whoever reads a reply that isn't theirs
    hands it on. A waiter interrupted sends `F_FLUSH`. `lib/fsrv.em` lets a server answer later
    (`FSRV_LATER`, `fsrv_answer()`).
  - *Copies of namespaces that cost nothing.* A mount entry was in one namespace, so a copy duplicated every
    entry: about ten for each window, in a table of 40. An entry now holds a mask of the namespaces it's in, and
    a copy just sets its bit; `os_calls`'s full-table test fits 33 binds where it fitted 26.
  - *The screen and the keys for a program*: `#c/vram` (opening it to write takes the screen from the console,
    which takes it back at the close) and `#c/consctl` (`rawon`).
- **Room.** The kernel had 820 bytes left. Each process's 64-byte exit message moved from the process table to
  its u area, which a zombie keeps until it's awaited anyway (1 KB of BSS), and the mount device got shorter in
  the rewrite. 736 bytes left after all of it.
- **Speed.** The first wm scrolled a window 33 times slower than the console: it recomputed every cell of the
  window for every line. `flare --profile` with `--profile-user carts/os/bin/wm.em` showed it, and then showed the
  copies that replaced it. Now the text is a ring of lines, a scrolled window is redrawn once between requests
  (moved up as it was where nothing covers it), and runs of characters go on in one piece: about 70 lines a
  second against the console's 170. What's left is mostly one request per line (programs write a line at a
  time) and starting processes; copy-on-write `fork` would help the second.
- **Tests**: `os_wm` (rc in windows, typing ahead, `^C` at a read so `F_FLUSH` goes out, F1 and F2, the menu's New,
  a window swept and one dragged) and `os_wm2` (`wctl`: a window running a command, `size`, `move`; Delete from the
  menu; wm ending with its last window, and nothing of it left after). flare's `--keys` takes `\mX,Y,B;` now,
  the mouse moved and its buttons set at that point in the script, so the tests click and drag. Developed by
  driving Torch through the `flare --mcp` server: typing, clicking, screenshots, breakpoints on the kernel.
- No compiler bugs. One trap of my own: `16 * 2048` is an int in Ember, so `0x10000 + 16 * 2048` came out as
  `$8000` (the sign carried into the long), and the arrow's tiles went to the wrong place in VRAM; `2048u`.

## M11, copy-on-write and text tools (2026-11-10)

- **Copy-on-write `fork`** (`kernel.md`, "rfork"): `rfork` shares every page, the writable ones made read-only in
  both maps and marked with bit 13 of the entry (`PG_COW`; the MMU leaves bits 8–13 to the system). The first
  write to one, by either process or by the kernel on its behalf (`ucopy` writing a `read()`'s bytes), comes to
  `cow()`: a copy by DMA, or if the other has gone (exited, or `exec`'d), the page made writable again without one.
  `rfork` itself no longer allocates memory, so it can't fail for want of it, and got shorter. `exec` takes the
  frames it fills from the file without zeroing them first (`frame_take()`).
- **Measured** (30 `echo`s run by an rc loop, frames until done after boot): 42 before, 36 after. The first try
  saved nothing: DMA fell from 27% of the time to 11%, but `strlen` and `strcpy` rose to 11%. The fault handler
  wrote out its note's text (`sys: trap: fault write addr=...`) before looking at whether the fault was one it
  just fixes, a stack page to grow or now a page to copy, and with copy-on-write every fork takes a few of those.
  The text is made only for a note now. In `wm` the gain is smaller (80 frames to 75): there the time is wm's own
  drawing. The other gain is memory: each window's `rc` shares its pages with wm's until it writes them.
- **Tests**: `os_calls` checks that a child's writes, its own and the kernel's for its `read()`, don't reach the
  parent, nor the parent's the child, and runs 150 children that each write on what they were given (a frame
  leaked in each would run out at 112). Both checks fail on a `cow()` mutated to skip the copy or the count.
- **Text tools**: `grep`, `sed`, `sort`, `uniq`, `tail`, `tee`, `seq` (`kernel.md`, "Programs"), on two new
  libraries: `lib/bio.em`, buffered lines, and `lib/regexp.em`, Plan 9's regular expressions compiled to a little
  backtracking machine. Its groups follow Python's `re`, which backtracks the same way, so `tests/regexp_gen.py`
  makes random patterns and subjects with Python's answers and `/bin/retest` checks them on Torch: the first 400
  found four differences, all in groups of loops whose body can match nothing (Python keeps a last turn that took
  nothing, which mine threw away). With that changed, 3,000 cases agreed, groups and all; `os_text` runs 700.
- **rc's `` `{cmd} ``**: the command's output, as words (`for(i in `{seq 10})`), or one word in an assignment. The
  lexer keeps the command's text in the word between markers, as it does a `$name`; when the word is expanded,
  a child runs it with its standard output on a pipe. Copy-on-write makes that fork cheap, and the child is free
  to write over the shell's globals.
- **Found**: rc kept a function's body as its address in an `int`, and took a negative one to mean "forget the
  function". rc's data grew past `$8000` with the new code, and every `fn` forgot instead of defining (`os_rc2`).
- **Tests**: `os_text` (on a disk of its own, with `tests/regexp.txt` as `/lib/retest.txt`): every tool, pipelines
  over `/lib/os.s` (`grep '^SYS_' /lib/os.s | sed 's/^SYS_([A-Z]+) *= ([0-9]+).*/\2 \1/' | sort -n -r | sed 4q`), and
  `` `{cmd} `` nested, quoted, empty, in a `for` and too long. The kernel has 660 bytes left.
- **Not yet**: sharing text between processes that `exec` the same program (each `exec` reads it from the disk:
  `rc`'s 12 KB is about 24 sectors); `ed` keeps its own basic regular expressions.

## M12, both CPUs (2026-11-14)

- **The second CPU** (`hardware.md`, "The second CPU", added the same day) shares the RAM but has no devices and no
  DMA. Torch uses it as the dual VAXes' Unix did their second processor: it runs processes in user mode only, and
  every system call or fault there goes back to CPU 1, where the process's kernel thread has been waiting for it
  (`kernel.md`, "Two CPUs"; `carts/os/cpu2.em`). The kernel stays one kernel on one CPU, with no locks. The two hand
  a process over through a block in page 15 whose fields each have one writer at a time, and ring each other
  (interrupt 7). The hardware's own advice (`hardware.md`) was that Torch would need an atomic instruction or a
  test-and-set register. With only user code on CPU 2 it needs neither.
- **The policy**: a process goes to CPU 2 when it has used up its turn on CPU 1, another is waiting there, and CPU 2
  is free. After each call it's sent back while others still wait; with none left it stays on CPU 1. Three ticks
  on CPU 2 with others waiting, and it's called back, so three or more processes share both CPUs. A note or a kill
  calls it back at once. One busy process never moves.
- **Measured**: `spin -f 2 12` (three processes) takes 118 ticks with two CPUs and 183 with one, with the same
  checksums. Two `count` loops: 136 against 276 (twice as fast), and in a fixed 300 frames 375 lines against 232.
  A single busy process runs about 1% slower than before (231 lines against 234), from looking at the queue each
  tick. Tape latency on `tar c /bin` with two `spin`s busy: the longest wait 1090 cycles (it was about 1150).
- **`/dev/sysstat`** (Plan 9's): each CPU's switches, calls, faults, and ticks busy and idle; writing zeroes them,
  and `cpus 1` / `cpus 2` turns CPU 2's share off and on. **`/bin/spin`**: busy work with checksums, faults and
  yields, to keep both CPUs busy and show damage if a handover lost anything.
- **Room**: the kernel had 436 bytes left, and this needed about 1.1 KB. Found by replacing the system call
  `switch` with a table of functions (-422 bytes; the five aliases added in the last commit, `fork`, `wait`,
  `execl`, `dup2` and `exece`, are table entries for the calls they stand for), moving the pipes and mount
  connections into page 15 (-184), and building the kernel's `printf` with `PRINTF_SMALL` (`lib/stdio.em`; -318).
  134 bytes are left.
- **Found on the way**:
  - My own: the handover block is 98 bytes and I gave it 96, so CPU 2's idle-tick count landed on the first pipe's
    open count. Every tick with CPU 2 idle opened that pipe's end once more, so its reader never saw the end
    (`os_mount`'s server never ended). With `cpus 1` the count never moves and all was well, which pointed at the
    counters. `cpu2_init()` now panics if the block outgrows its room (a check the compiler folds away).
  - From the last commit: `fault()` had been rewritten to name a fault by its cause alone, so a write to a page
    not there (cause 1) said `fault read` (`os_faults`, `os_heap`). Put back: cause 1 is a read or a write as
    `FAULT_WRITE` says.
  - Reported by the user after M12: `cat /dev/random > /dev/null &` froze the system (in `wm` or not).
    A ring from CPU 2 took CPU 1 at once, and `cat` rings as fast as it makes calls, so the process it had
    preempted never got to run. A ring now takes CPU 1 only from a process that has had a quarter of a tick
    (`kernel.md`, "Two CPUs", which has the trade); `os_smp` runs it.
  - Eight more OS cases had gone stale with the last two commits (`/bin/peek`, a longer `/lib/os.s`, the new call
    numbers) and were re-recorded with the new files (`sysstat`, `spin`) in them.
- **Tests**: `os_smp`: the sums on one CPU and on two, sysstat, a process dying of a fault, ^C to `spin` and to
  lisp's handler, `kill`, four processes at once, all with others busy so that CPU 2 has some of them, and a
  `cat /dev/random` in the background with the shell still answering. `os_proc`
  now shows a background `count` as `Running`: on CPU 2.
- **Not yet**: the kernel itself on CPU 2 (it has no devices, so only calls that touch none could run there, and
  they would need locks); a CPU 2 that takes a process the moment it frees, rather than at the next tick.

## Hardening (2026-11-14)

The user asked for Torch to be stress-tested over the Flare MCP server, with tasks meant to break it or use up its
resources, and for what broke to be fixed. `/bin/torture` (`torture all`, `disk`, `fuzz`) does the systematic part:
each test uses up one table or resource, or does what a careless or hostile program might, then checks that a file
still opens, a pipe works and a child runs. The fuzzer gives children random system calls with arguments chosen to
hurt (0, `$FFFF`, its own code, the edge of its data, the stack page, real paths and devices), kills each after
150 ms and checks the system: 800 rounds over four seeds found nothing, so the kernel's address checks hold.

What broke, and what was done:

- **A fork bomb halted the machine.** `fn bomb { bomb & bomb }` ran rc's recursion into the page above its data,
  the console's shell died of the fault, and init ended with it. rc now refuses a function call once less than
  3 KB of stack is left above that page (`functions nested too deep`, and the whole line unwinds as an interrupt
  does); init starts a new shell when one dies (killed, or a `sys:` note) rather than ending, and stops the
  system only for one that ended of itself.
- **Copy-on-write overcommitted.** A fork shared pages and kept nothing for their copies, so once memory was used
  up, whichever process wrote first on a shared page died, whoever had used the memory. Frames are now kept for
  every copy that might be needed (`kernel.md`, "Memory isn't overcommitted"): `fork` fails cleanly instead, and
  `exec` checks for room before it throws the old program away, so its failure can be reported. Fork-heavy
  loops cost the same on one CPU; on two, the times move by ±5% with any change to the kernel's timing (HEAD with
  a do-nothing loop added moved the same way), so the two-CPU numbers are noise.
- **`pipe()` leaked.** Out of file descriptors halfway, it closed the wrong end: each such failure lost a channel
  and a pipe for good. One undo path now, and it's smaller.
- **A full channel table locked the user out**: `kill` opens `/proc/n/ctl`. The last 4 channels now go only to
  processes with at most 3 files open.
- **A union served the wrong file**: with the disk's open files used up, `/lib/motd` came from the cartridge.
  Now only "file does not exist" (and the like) moves on to the next directory.
- **A line longer than the tty's ring hung the console**: the Enter was dropped with the rest, so the line never
  ended. The last place in the ring is now an Enter's.
- **A note to init, or `kill init`, stopped the machine.** init ignores notes (all but its own faults), and the
  kernel won't kill process 1.
- **rc ran a command whose arguments overflowed**, after printing `too many arguments` once for each word past the
  limit. Now once, and the command doesn't run.
- **A `/lib/namespace` with DOS line ends** (`git archive` here makes them) left init binding on `/dev\r`, so there
  was no console. init and rc take `\r` as a blank.

Room: the kernel had 134 bytes left. `fref[]`, the unions and the namespace counts moved into page 15, taking
the scheduler's stack from 420 bytes to 196, after measuring that it never uses more than 96 (filled with a pattern,
then `torture`, `wm`, the serial login and ^C); `kexec`'s and `sys_pipe`'s error paths were merged; `frames_free()` became a counter. 4 bytes left.

- **Tests**: `os_torture` (`torture all`, `torture disk`, 20 fuzz rounds, on a disk of its own that the disk tool
  checks after) and `os_harden` (rc's recursion, argument and line limits, notes and kill aimed at init, a killed
  shell replaced, booted with a DOS-line-ended namespace). `os_rc`, `os_proc` and `os_smp` were re-recorded for
  timing alone (the order of two background jobs' lines, a `count` seen `Ready` rather than on CPU 2, the CPU
  counters), and four more for the new `/bin/torture`.
- **Not yet**: a fork bomb still fills the process table until it burns out (half a minute or so): there's no
  way to kill a whole tree of note groups, and `kill` needs a free process. Programs share no text across `exec`, so
  three `wm` windows and their shells use most of memory.
