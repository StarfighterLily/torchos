Prioritized list of remaining objectives.

## What's there (2026-11-05)

- The whole machine in LPC (`src/`): CPU (`cpu.c`), video with two tile layers, a bitmap mode, 64 sprites and per-line
  drawing (`video.c`), four-channel sound with ADSR (`audio.c`), DMA, pads, keyboard, cartridge and disk (`devices.c`),
  put together by inheritance in `machine.c`. `docs/hardware.md` is the reference.
- An assembler (`asm.c`): two passes, local labels, expressions, macros, conditionals, `.include`, `.incbin`, a ROM
  section. A disassembler (`disasm.c`).
- **Ember** (`ember.c`), a small C-like language compiled to Flare assembly: functions, recursion, locals on a frame,
  int and byte arrays, pointers, strings, `peek`/`poke` for I/O, inline `asm`. Constants (`const`, and folding), `switch`,
  `++`/`--`, conditions as compare-and-branch, immediates and a peephole pass: 29% less code than the first version
  on `carts/tests/ember.em`, 27% fewer instructions run. `--fuzz-ember` checks expressions as values and as `if`,
  `while` and `switch` conditions. `carts/ember/snake.em` is a game in it.
- **The monitor** (`monitor.c`, `--debug`), on `/lib/ui`: the screen at 2x beside registers (changes highlighted),
  a disassembly that follows pc and names labels, breakpoints (click a line, or give a label or address), step,
  step over a call, run to the end of the frame, reset; tabs for memory, the palette, the tile sheet, sprites and the
  debug console. The CPU stops between instructions, part way through a line, and the frame carries on from there.
  Tests drive it headless with `--debug-keys` (keys, clicks, waits) and compare the window and the final registers.
- `flare.c`: a window, or headless with `--frames`/`--shot`/`--wav`. `--fuzz` checks the CPU against `refcpu.c`, a second
  CPU written in a different style, instruction by instruction; `--fuzz-ember` checks random Ember expressions, compiled
  and run, against an evaluator.
- `bash tests/run.sh`: the carts in `carts/tests` (CPU, hello, demo, video and keyboard, Ember) against recorded output
  and pictures, and both fuzzers. Clean under `LPC_GC_STRESS=200` and with the IR built at -O0 and -O3.

## Peripherals (2026-11-07)

- **A clock for devices.** The CPU's cycle count now runs while it sleeps in `wait` (before, it only counted
  instructions, so the monitor's "cycles" ran slow). A device asks for `device_due()` at a cycle with `set_event()`,
  and the CPU calls it after the instruction that gets there: one compare an instruction, no slower in benchmarks.
  Devices are lazy: a timer's count, the tape's position while winding, are worked out from the clock when read.
- **Timers** (`timers.c`): two, 1/16/256/4096-cycle ticks, repeating or one-shot, interrupts 3 and 4.
- **Serial** (`serial.c`): a UART with 16-byte FIFOs, a rate, carrier, hold (flow control) and interrupt 5. The other
  end is the console, `--serial-in`/`--serial-file`, or a TCP client (`--serial tcp:port`, telnet commands stripped).
- **Tape** (`tape.c`, `tapetool.c`, `boot.c`): play, record, rewind, fast forward, blank cells, a counter, the
  signal in the speaker, `.tap` files; `--mktape`, and a loader that boots a tape with no cartridge, with stripes,
  and picks a program by a name typed.
- **Mouse** and a **real-time clock** (`devices.c`); `--mouse`, `--clock` for tests.
- **The monitor**: a Devices tab (timers, the serial line both ways, the tape, mouse, clock), and serial output in
  `--debug` mode. Its Sound tab built its text with `"\\n"`, a backslash and an n, so it ran on one line: fixed.
- `carts/ember/shell.em`: a shell on the serial port. Its first version lost input: the other end sends as fast as
  the line goes, and the shell held it off only after clearing the screen. Hold first, let a byte through when idle.
- Tests: `timers`, `serial`, `tape`, `mouse_rtc`, `shell`, `tape_loading`, `tape_boot`, `tape_choose`,
  `monitor_devices`. Clean under GC stress and at -O0 and -O3. No compiler bugs turned up this time; the LPC that
  needed care was text: `perl -pe` and `sed` replacements turning `\\n` into line breaks in the source.
- **The mouse broke real windows** (fixed): `on_frame` clamped with `max(0, min(mx, ...))`, but this runtime's `max()`
  and `min()` take an array. A first argument of 0 is let through, and the mouse reads 0 until the pointer enters the
  window, so headless tests passed. `--mouse` in a window now sends GUI events, read back through `window_info()`
  (the `mouse_window` case), and a window run with `--frames` closes even after the program halts.

## The monitor as a debugger, and sound (2026-11-07)

- **Watchpoints, fixed.** An earlier pass had one: it stopped the CPU as an error (`halted = 2`), so the program
  couldn't go on; it saw only a write to exactly its address; the monitor's own byte editor set it off; and the
  `watch` case never set one, so it recorded nothing. Now a range (`--watch $1000-$10FF`, or a label) stops the CPU
  after any instruction that writes a byte in it, word stores that overlap it and DMA included, like a breakpoint
  (`break_hit` 2), and the status says what was written, where, and by which instruction or DMA. It costs nothing a
  plain run doesn't already pay: the halt test after each instruction became a `stop_now` test that both share.
- **A command line** under the registers: `r3 = 1F`, `pc = label`, `flags = ZC`, `$1000 = 12 34`, `watch`,
  `unwatch`, `break`, `unbreak`, `mem`. A click on a register, the flags or a byte of memory fills it in. Values are
  hex, `#decimal` or labels. F5, F6, F8, F10 and F11 still work while it has the keyboard. The old byte editor,
  whose input was given `""` each frame and so couldn't hold what was typed, is gone. `/lib/ui` gained
  `ui_focus_on()` for this.
- **Line records and a source view.** The assembler keeps, for each source line, where its code starts; Ember
  passes its own as `.line n, "file"` (statements, loop tests, function entries). The Source tab shows the line pc
  is on, marks lines with code, and a click sets a breakpoint; F6 steps a line, running calls through. The peephole
  looks past the records: every cart compiles to the same bytes with them as without (checked on all twelve).
- **Sound.** The runtime has `sound_open()`, `sound_write()`, `sound_queued()` and `sound_close()` now: waveOut
  through GetProcAddress, a block a write, freed as the device finishes it; nothing headless or off Windows. Flare
  plays through them whenever there's a window (`--mute` not), keeping about three frames ahead: a frame is left
  out when it's too far ahead, silence goes first when it runs dry. The Sound tab draws each channel's last frame
  as a scope; its panning labels had left and right swapped, and called both bits "off".
- Tests: `watch` (runs clean without the monitor), `monitor_watch`, `monitor_edit`, `monitor_source`,
  `monitor_sound`; `--debug-keys` gained `text:` (with `~` for a space) and `print` (the status line).
- Test trap: `test_gui_event()` delivers on the next window frame, and `print` runs before that frame's drawing,
  so a `print` straight after `Enter` shows the command before. Put `wait:1` between.
- Not a bug after all: `max(1)` saying "Bad argument 1 to sizeof()" is what the reference says, word for word
  (`tests/conformance/cases/bad_arguments`). `max()` takes an array, and its second argument asks for the index.

## Ember as a systems language (2026-11-07)

- **The language** (`docs/ember.md`): `uint`, `byte`/`char`, `sbyte`, typed pointers with scaled arithmetic,
  multi-dimensional arrays, `struct`/`union`, `enum`, `typedef`, C declarators (function pointers, pointers to
  arrays), casts, `sizeof`, `?:`, the comma, `do`, `goto`, `static` locals, `extern`, prototypes, brace
  initializers for globals and locals, variadic functions with `va_start()`, `interrupt` handlers, intrinsics for
  `min max abs fmul mulh rol ror swpb sxb ei di`, `asm` with `{var}`, and a preprocessor (`#include`, `#define`,
  `#if` and friends). Literals above $7FFF are uint, and C's conversions decide signedness. Everything old Ember
  took still compiles and does the same.
- **The compiler** is five parts now (`ember.c` and `ember_*.h`): lexer and preprocessor, parser, semantics (types,
  folding, lowering `a[i]`, `s.f`, `p->f` to loads through addresses), code generator, peephole.
- **Code**: locals and parameters in registers, a liveness pass deciding which are live across calls (r7–r13) and
  which can sit in r1–r6 for nothing; arguments in r1–r4 by a parallel move; `[reg+offset]` addressing with labels
  folded in; `getf` for `==`, `!=` and unsigned `<` as values; loops tested at the bottom; jump tables; strength
  reduction; tail calls, jump threading, short epilogues copied; functions and prelude never reached left out;
  forwarding functions turned into a jump; BSS zeroed by DMA instead of zeros in the image. Against the first
  Ember: `ember.em` 83,083 → 50,172 cycles, `ember2.em` 15,222 → 7,814; images `space_shooter.em` 11,330 → 4,114
  bytes, `conway_fast.em` 13,808 → 892. The empty-loop benchmark in the shell went from 22 to 4 cycles a pass.
- **Library** (`lib/`): `builtin.em` (the prelude: the old drawing builtins in Ember, `memcpy`/`memset` by DMA),
  `flare.h`, `stdio.em` (`printf` through a `putchar_hook`), `string.em`, `serial.em`, `text.em`.
- **Tests**: `ember3` (86 self-checks), `ember_errors` (the messages), `ember_lib` (screen, serial, printf). The
  Ember fuzzer now has uint, casts, `?:`, compound assignments, bytes, jump tables, calls inside expressions to a
  function that clobbers r0–r6, and small functions where every local has a register. Clean at -O0, -O3 and
  under `LPC_GC_STRESS=200`.
- Lessons, not compiler bugs: `ref` and `in` are reserved words in this LPC; `strsrch()`'s third argument is a
  direction, not a place to start; a liveness check must follow the code generator's order (`n + f(n - 1)` reads
  `n` after the call), and a fuzzer only catches a clobbered register if something really clobbers it.
- [ ] Ember next: ~~`long`~~ (done, 2026-11-08); ~~structs by value~~ (done, 2026-11-09); a register allocator
  that splits ranges instead of the all-or-nothing choice per local; inlining small functions.

## Disks (2026-11-08)

- **A file system** (`docs/hardware.md`): sector 0 a boot sector, 1 the volume (`FFS1`, label, a program to boot),
  2–7 a FAT of words, 8–15 a directory of 128 entries (16-character names matched ignoring case, program or
  data, read-only, size, load address and entry, FAT-style date and time), files from sector 16.
- **From outside**: `--mkdisk out.dsk file...` (programs assembled, anything else as data), and
  `--disk-tool image` with `format`, `ls`, `put`, `put-data`, `get` (a program to `.flr` is a cartridge again),
  `cat`, `rm`, `rename`, `protect`/`unprotect`, `label`, `boot`, `bootsector`, `check [fix]` (chains that run
  off, cross, loop or don't match the size; sectors no file owns) and `sector n`. `--clock` stamps the dates.
  `src/disktool.c` holds an image as 1440 sector strings, with the FAT and directory taken apart.
- **The disk loader** (`src/diskboot.c`, at `$F000`), for a disk and no cartridge: a boot sector starting `FB`
  runs at `$EE00`; else the volume's boot program, unless a key is waiting; else a list of the programs (keys,
  pad 1, or a name typed). It reads a program's chain from the FAT before loading, so programs can load up to
  `$F000` over its FAT and directory.
- **Ember**: `lib/disk.em` (`fs_open/read/write/close`, `fs_load`/`fs_save`, `fs_entry`, `fs_delete`,
  `fs_rename`, `fs_set_program`...), one cached sector each of FAT and directory. `printf` got `%-16s`. The
  shell has `dir`, `type`, `save`, `load`, `del`, `ren`, and takes its register names from `flare.h` now.
- **The drive**: `--disk-ro`; reads, writes and the last sector in the monitor's Devices tab. Writing a sector
  to a new or short image file did nothing (`write_bytes()` won't start past a file's end), so a fresh
  `--disk new.dsk` kept only writes to its first sector: the whole image is written then.
- Found in the library by the write-protected run: after a write failed, the FAT and directory sectors held
  in memory kept the change the disk refused, and later calls saw files that weren't there. Now a failed
  write drops both.
- Tests: `disk`, `disk_tiny` (a program `disk` wrote, booted), `disk_ro`, `disk_menu`, `disk_choose`,
  `disk_autoboot`, `disk_automenu`, `disk_bootsec`, `shell_disk`, and `tests/disktool.sh`, a transcript of every
  tool command with images damaged by hand. No compiler bugs this time. `monitor_devices`'s picture had gone
  stale before this (shell.em had gained a line), and was re-recorded with the disk in it.
- [ ] Next: a file a program writes is written through to the image file a sector at a time, each a
  `write_bytes()` that reads and writes the whole 720 KB file; fine for saves, slow for a program filling the
  disk. Directories inside directories; files over 64 KB from Ember (sizes are 32-bit on disk, but `fs_load()`
  and the loader stop at 64 KB); XMODEM over serial onto disk.

## The tape library (2026-11-08)

- **`lib/tape.em`**: named files on tape in the loader's format: `tape_save` (data, header `FD`, which the
  loader passes over) and `tape_save_program` (`FH`, which it boots); `tape_find` (by name ignoring case, or the
  next file) stops after the header so a program can look before `tape_load`; `tape_tell`/`tape_seek` on a
  two-word counter; `tape_hook` for each byte and while waiting (loading screens, Escape to stop) and
  `tape_stripes`; `tape_quiet` frames of blank tape before giving up, timed by `FRAME` because blank cells raise
  no interrupt while playing. It polls `TAPE_STATUS` (`TS_READY` to record, `TAPE_POS` to count a gap) and
  leaves `IF` alone. `flare.h` gained the `TAPE_` modes and `TS_` bits, which only `flare.inc` had.
- `docs/storage.md`: cartridges, tapes and disks for a newcomer, as a user and from Ember.
- Tests: `tape_lib` (on a `--mktape` tape: find and load what the tool put there, save a file and a program,
  find by name, the next, one not there, seek to a mark, a hook stopping a load, bad names), `tape_lib_boot` (the
  loader booting the program `tape_lib` saved), `tape_lib_ro`, `tape_lib_none`. No compiler bugs.
- [ ] Next: tape commands in the shell; ~~`--mktape` taking data files~~ (done, below); a header's own checksum
  failing is skipped silently, as in the loader, so a damaged header looks like no file at all.

## Wildgrass, an RPG on disk and tape (2026-11-08)

- `carts/rpg`: a turn-based RPG in Ember (`wildgrass.em`, about 2400 lines), asked for to exercise data on disks
  and tapes. One hero (Fighter, Mage or Thief), a grass field where each step may start a battle, and the Fight,
  Item, Flee menu; chests, a shop, a healing spring, levels, a boss, music. The program is only rules: the
  palette, every picture, the classes, items, monsters, tunes and the map are seven text files it reads and
  checks at start-up (a mistake stops it with the file and line), from the disk or from the tape after the
  program. It saves to whichever it read from: `fs_save()`, or `tape_seek()` back to a mark `tape_tell()` took
  after the data. `carts/rpg/README.md` has the rest.
- Tools: `--mktape` takes any file that isn't a program as a data file (an `FD` header, loaded at 0), in the order
  given, so a program and its data share a tape. `--keys` takes `\xHH`, so a test can press arrows and Escape.
- Tests: `rpg_boot` (the disk boots it), `rpg_new` and `rpg_continue` (a Mage's game played, saved and carried on),
  `rpg_thief` (items, a critical hit, running away, a save refused by a protected disk), `rpg_tape`,
  `rpg_tape_continue` (saved on and continued from a data tape), `rpg_tape_boot` (the whole game from tape, 4300
  frames), `rpg_boss` and `rpg_gameover` (from saves `tests/rpg_saves.sh` writes). Each logs what happened: files
  read, battles turn by turn, saves.
- Ember compiled the whole program right the first time, and nothing in it turned up a compiler or emulator bug.
  The traps were mine: the disk loader takes a key typed at boot as a request for its menu, and the tape loader
  takes one as a name to look for, so scripted runs give the `.em` as a cartridge with the disk or tape in.
- [ ] Next: loading from disk takes about 90 frames, mostly drawing the monsters into the sheet a pixel at a time
  through `VDATA`; a row at a time by DMA from RAM would be faster. Equipment, more fields (the map format allows
  up to 32 x 24; another file could be another field).

## An MMU, for an operating system (2026-11-08)

- The plan is `docs/os.md`: a V6-shaped Unix with Plan 9's cheap ideas. Its first step, the MMU, is done: 512 KB,
  two maps of 16 4 KB pages, user mode, two stack pointers, precise faults, DMA and the disk by physical address
  (`hardware.md`, "Memory management"; what was done and how it's tested is in `os.md`, M0).
- No compiler bugs this time. LPC's `catch`/`throw` carries a fault out of the middle of an instruction cleanly and
  costs nothing measurable once per `cpu_run()`.
- M1 done the same day (`os.md`): `--target os`, `naked`, top-level `asm`, `long`, directories. The Ember fuzzer,
  given longs, found one bug in the new code (a byte cast of a long lost the byte); no LPC compiler bugs.
- [x] M2 and M3 (`os.md`, `kernel.md`): the kernel, processes, pipes, preemption, `rc`.
- [x] M4, the same day: the OS is now **Torch**. Namespaces, unions, `/proc`, kill, the serial line as a terminal
  with a login, the mouse, `seek`; `ps`, `kill`, `date`, `bind`, `ns`; `rc` with `if`, `for`, `while`, `fn`, blocks
  and globbing. One Ember gap: a struct couldn't start as a copy of another (`struct s t = u;`). Fixed.
- [x] M5, the same day: writing the disk, `ed`, `tar` to tape (`#T`), and `mkdir rm cp mv chmod touch cmp`. The tape's
  3000-cycle deadline made the kernel take that one interrupt in its own code; `flare --latency` (new) found what
  was holding it up. One Ember gap: no octal numbers. Added. No LPC compiler bugs.
- [x] M6's first half (`os.md`): `brk`, `lib/malloc.em`, `ed` on the heap (about 29 KB, 12 KB before). No compiler
  bugs; the allocator's layout policy was the finding (K&R's next fit from the end fragments a 40 KB heap).
- [x] M6, the rest: `mount` and the mount device, two-way pipes in frames of their own, `lib/fsrv.em`, `ramfs`.
  No compiler bugs; one kernel bug shown by the timing change (serial echoes lost behind long output).
- [x] M7 (`os.md`): notes, with handlers, note groups and `^C` at both terminals; the mount table's names pooled
  for room. No compiler bugs; three of my own, found by the first runs. The emulator's window couldn't type
  control keys at all (the runtime drops them from text events): Ctrl+letter and Delete now map.
- [x] M8 (`os.md`): `#R`, the whole system on one cartridge (`flare --romfs`, `build/torch.flr`); `/srv`. Room came
  from moving fixed tables to page 15. Found: `exec` never moved a chan's offset (only `#R` noticed).
- [x] M9 (`os.md`): `/bin/as`, flare's assembler in Ember on Torch, giving the same bytes as flare's: Ember's
  assembly for `echo` and `ed` assembles there to `/bin`'s programs exactly. `/lib/os.s` and `/src/greet.s` for
  programs written by hand. New: `flare --profile n` (with `--profile-user prog.em`), which halved `as`'s time.
  Found in flare, not the compiler: `-o` and `--wav` wrote over a longer file without shortening it, and
  `os_rom`'s expected output had recorded a stale `/bin/ed` size because of it.
- [x] M10 (`os.md`): `/bin/wm`, windows after Plan 9's rio, a file server in user mode giving each window's
  namespace its own `/dev/cons`. For it the mount device takes many requests at once (tags, `F_FLUSH`), copied
  namespaces share mount entries (a mask each), and `#c` has `vram` and `consctl`. `--keys` scripts the mouse
  (`\mX,Y,B;`). Tests `os_wm`, `os_wm2`. No compiler bugs.
- [ ] Next for the OS: copy-on-write `fork` (starting a process is most of what's slow in a window now),
  swapping. The kernel has 736 bytes left below the window. For wm: text selection and a snarf buffer, scrolling
  back, a window's own `/dev/mouse`. For `as`: a listing (`-l`), and linking several files (it has no object
  format: one source, `.include`s).

## Speed in a window (2026-11-09)

The user's `--profile 1` runs of `conway_fast` and the space shooter felt slow. Headless, both ran at 350+ frames a
second; what cost was everything round the emulation. `--bench` now says where the host's time goes each frame
(the CPU, drawing lines, sound, and putting the frame in the window), which is how these were found. Host CPU time
a frame, in a window:

| | before | after |
|-|-|-|
| `conway_fast` | 9.5 ms | 4.1 ms, doing 22 times the work (below) |
| `space_shooter` | 9.8 ms | 2.6 ms |

- **Scaling the frame up to the window** was 5.7 ms of it: the runtime's `draw_image()` took any scaled draw
  through its rotating path, doubles and a blend for every pixel. Scaled to the nearest pixel and not turned, it
  now works out which source column and row each destination column and row reads once, by the same sums:
  0.95 ms. (Checked against the rotating path on 3000 random sizes, offsets, flips, clips and alphas: no pixel
  differs.)
- **`frame_image()`** sliced the 640x400 frame array down to 320x200 every frame. Lores and hires frames are now
  arrays of their own size. A state saved before still loads (it slices what it has).
- **Drawing**: the tile layers pass over tile rows that are blank, cached per 8-pixel row of the sheet and
  forgotten when VRAM there is written (by the port, by DMA, on reset or loading a state); bitmap mode draws a line
  in one pass instead of the background and then the bitmap. The shooter's lines from 2.1 to 1.0 ms a frame.
- **`--profile` cost** more than what it measured: every instruction ran every device's `device_due()` and a
  mapping update, and the CPU asleep in `wait` crept forward a cycle at a time. Sampling now lives in the CPU
  (`clock_due()`), with counts in flat arrays, and a sleep counts its samples in one go. `--profile 1` on the
  shooter (asleep 87% of the time) went from 3.3 to 1.05 times the plain run's time. Its reports are byte for
  byte what they were, kernel and user mode (checked on both carts and Torch).
- **`conway_fast.em` rewritten**: a border round the board instead of `%` for wrapping, column sums slid along each
  row, a second board cleared by DMA and swapped, and only the cells that changed drawn, after the frame ends. A
  generation went from about 6,000,000 cycles to 230,000: 11 generations a second, where it was one every two
  seconds. The boards are the same as the old version's, generation by generation (checked 20 generations, two
  seeds).
- **Ember**: at most 10 locals got registers, keeping 3 for temporaries, though it already retries with fewer
  when an expression runs out. Now 12: Conway's inner loop had its end pointer in the frame with r8 and r9 free.
  Most programs lose a load or two from a loop and gain a push and pop of r8/r9.
- Not done: the CPU itself, about 9 MIPS (2 ms of a busy frame). `w`, `src` and the rest in `cpu_loop()` are still
  boxed, for the reason given below.

## Ember: what Nova-16's Astrid had (2026-11-09)

Astrid, the C-like language of the Nova-16 (`c:\Code\projects\Nova\astrid`), was read for what Ember lacked. Taken:

- **Macros with arguments** (`ember_lex.h`): `#x`, `a ## b`, `...` and `__VA_ARGS__`, arguments expanded first,
  uses over several lines. A macro's text is now kept as written and expanded where it's used (it was expanded
  where it was defined).
- **`static_assert`** (and `_Static_assert`), at the top and in a function, the message optional.
- **Bit-fields**: word units for int/uint, byte units for byte/sbyte, `:0`, unnamed padding, signed fields,
  initializers (constant and not), `=`, `op=`, `++`/`--` with the address worked out once.
- **Structs by value**, in and out, by the machinery longs already had: an argument is the address of the caller's
  copy, a result goes through a hidden first parameter. `f().x`, `g(f())`, function pointers and structs bigger
  than 8 bytes (by `__memcpy`) all work.
- `strstr` and `strncat` in `string.em`.
- Tests: `ember4` (82 checks), `ember_errors2` (read-time errors), `ember_errors3` (the rest). The Ember fuzzer
  now has a random bit-field struct in every program; two mutations of the new code (the `++` bug below, a wrong
  neighbour mask) were both caught within 100 programs. Every existing cart compiles to the same assembly.
- Found on the way: a number past 16 bits from a macro lost its `long` (`#define BIG 100000` gave -31072, and
  `sizeof(BIG)` 2): the macro's tokens were copied without the flag. And in the new code, `++s.f` first gave
  the value after the store plus one again (the value was worked out twice): caught by `ember4`.
- Left: Astrid's `impl` blocks (methods; not C), `@ address` placement (a cast does it: `#define SPR ((struct
  sprite *)0xF000)`), const data in ROM (Flare's ROM is DMA-only), `volatile` (nothing in Ember caches memory in
  registers, and the peephole already leaves I/O alone), extended asm operands (`{name}` already finds any
  variable), inlining small functions (worth doing, but a pass of its own).

## ERRATA, a demo of the undocumented (2026-11-10)

`carts/errata/` (its README has the details): four parts, each built on emulator behaviour hardware.md doesn't
promise. The stack at `$FF26`, so interrupts push into `A_SCX` and `BGCOLOR`; palette and sprite table DMA'd
every line; DMA's direction test on unmasked addresses, so a source of `$20000` smears forwards; a caption in the RAM
under the I/O page, read through an MMU alias; 1920 Hz PCM through the wavetable, rewritten every frame. Cases
`errata_*` pin these down, so a change to any of them shows up there.

- [x] Assembler: a forward reference to a `.rom` label got its pass 1 value, which leaves out where the ROM section
      starts (`mov r1, text` before `.rom` / `text:` assembled `mov r1, 0`), and a constant built from a ROM label
      and used before its line was "undefined". The ROM labels are now moved once pass 1 knows the base, and the
      constants settled after that. No cart had used `.rom` from assembly before. Case `rom`.
- [x] Runtime: `restore_object()` read a saved array one append at a time, each a copy of the whole array, so
      O(n²). Once RAM became 512 KB (the MMU), `--load-state` never finished, so `run.sh`'s save-state check
      hung. The decoder now grows its array by doubling: a 1.4 MB state loads in under a second.

## What the Nova-16 had (2026-11-10)

The Nova-16 emulator (Python at `c:\Code\projects\Nova`, compiled in Star at `e:\Coding\Rust\star\projects\nova`)
was read for peripherals, features and optimizations Flare lacked. Its CPU, timers, UART, keyboard, mouse, debugger
and profilers Flare already matches or passes (an MMU, tape, disk, the monitor); its optimizations (a composite
cache, dirty flags, an opcode-fetch cache) are ones Flare has its own forms of, or doesn't need. Taken:

- **A blitter** (`src/blitter.c`, `BLIT` at `$FF56`), from Nova's `SLINE SRECT SCIRC SFLIP SPBLIT` and `SBLEND`'s
  modes: lines, rectangles, circles, discs, copies from RAM or VRAM with transparency, flips and a tint, set, xor,
  add and under, into the bitmap or the tile sheet. Commands are 20-byte blocks in RAM, chained, so one write
  draws a list. Every shape touches each pixel once (xor twice clears it: checked). `lib/blit.em`; case `blitter`
  prints small shapes back from VRAM as text.
- **A math unit** (`src/mathunit.c`, `$FF58`–`$FF5E`), from Nova's `SQRT SIN COS ATAN DIVH CLZ CTZ POPCNT`:
  square root of 32 bits, sin/cos times a radius, atan2 with the length, 32/16 division signed and unsigned,
  a×b/c, bit counts. `lib/math.em`; case `mathunit`.
- **Sound**: triangle, saw and sine on the pulse channels (Nova's waveforms), a pitch sweep per channel (its
  rising, falling and laser effects) that `FREQ` follows, and an echo (`ECHO`, `$FF7E`; its `SECHO`). Case
  `soundfx` checks the registers and the glide; the waves and the echo were checked by hand in a WAV (a triangle
  and sine at 441 Hz sample by sample, repeats every 200 ms at half each time).
- **Symbols in cartridge files**, from NOMF: `-o` keeps labels and line records after the image (`FSY1` trailer,
  `hardware.md`, "Cartridges"), so `--debug --break label` and `--profile` work on a `.flr`. Cases `monitor_flr`
  and `profile_flr` give exactly what the source does. `--strip` leaves them out.
- **An MCP server**, as Nova has: `flare --mcp` (`src/mcp.c`), JSON-RPC over stdio with tools to load, compile
  (asm or Ember text), reset, run (frames, or until an address), step (over calls too), see the state, set
  registers, read and write memory (CPU, physical RAM, VRAM), disassemble, screenshot (a PNG image), type keys,
  pads, mouse and serial input, breakpoints and the watchpoint, symbols (Ember's globals by name too), every I/O
  register, and save states. Machine output goes into the answers, never stdout. `tests/mcp_input.txt` is a
  conversation; `run.sh` compares the replies. Register it with `claude mcp add flare -- build/flare.exe --mcp`
  from this directory.
- Left: Nova's string and BCD instructions (Ember's library does strings; BCD has no use here), its 9 layers
  (Flare's two tile layers, bitmap and sprites cover it), memory-sample playback (Flare has the wavetable and,
  per ERRATA, PCM through it), UART framing (a protocol, for software), and its memory and GPU profilers (`--profile`
  covers time; a memory-access heat map would cost every load and store a count).
- Not used by the prelude: Ember's software long division and drawing could call the math unit and blitter, but
  Torch's user programs have no I/O page, so the prelude stays portable. A program includes `math.em`/`blit.em`.
- Found nothing in the compiler this time. Traps were mine: printf's arguments are all worked out before the call,
  so `printf("%lu r %u", udiv32(n, d, &r), r)` prints the old `r`; `trim()` isn't an efun in this runtime (the
  monitor has its own); `perl -pi` with `|` as the delimiter and `\|\|` in the pattern rewrote every line of
  `devices.c` (restored from git), and turned `\t` into a tab inside an LPC character literal.

## A second CPU (2026-11-14)

Asked: weigh a second processor, and add one if it's worth it for not much trouble. It was, because `cpu.c`
reaches the rest of the machine only through six prototypes (`io_read`, `io_write`, `irq_pending`, `irq_ack`,
`io_vector`, `device_due`): a program that inherits `/cpu` and defines those is a whole second CPU.

- **What it is** (`hardware.md`, "The second CPU"): `src/cpu2.c`, a clone inheriting `/cpu` and `/mathunit`, on
  the machine's RAM array by reference. Its own registers, MMU, math unit, `IE`/`IF`/`IVEC`/`LINE_CMP`; the sound
  chip, console, `FRAME`, `LINE` and `RANDOM` passed through to the machine; no video, DMA, disk or other devices,
  so it computes and plays sound and hands the rest to CPU 1 in RAM. `CPU2` at `$FFFE` (the last free word of
  the page): an even address boots it from a block (pc, sp, r1, r2), 1 stops it, 3 rings it; interrupt bit 7
  on both CPUs is "the other one rang". The two take turns a line (200 cycles) at a time, CPU 1 first.
- **What it gives**: twice the CPU for work that splits. `cpu2_mandel` draws the same Mandelbrot set in 534
  frames on CPU 1 and 271 with both (CPU 2 doing odd rows into an 8-row queue, CPU 1 copying them to VRAM by
  DMA). Also the classic console split, a sound CPU (music on its own vblank, untouched by game timing).
- **What it costs**: nothing until a program starts it (a flag test a line). Running, it is a second CPU's
  host time, about what CPU 1's is.
- **Ember**: `lib/cpu2.em`, `cpu2_start(f, stack_top, arg)`; the prelude is reentrant (no globals), so both CPUs
  can run any of it. Globals are shared, so queues with one writer at each end.
- **Save states** carry CPU 2: its own `save_object()` text (RAM left out, it's the machine's) in a string of
  the machine's. After loading, the machine's RAM is a new array, and CPU 2 is pointed at it again (it would
  otherwise go on writing the old one: the first thing to check if a resumed run differs).
- **The monitor and MCP** show a CPU 2 line (Devices tab; `state`) once it has been started; `io` names `CPU2`.
  Breakpoints, stepping, watchpoints and `--profile` are CPU 1's alone.
- Tests: `cpu2` (boot block, rings both ways, its own IVEC, MMU and math unit, shared sound/frame/line, stop by
  CPU 1, halting itself, `brk` reported, byte commands), `cpu2_mandel` (picture), `monitor_cpu2`, and a save state
  taken with CPU 2 half way through its rows. Clean at -O0, -O3 and under `LPC_GC_STRESS=200`. No compiler or
  runtime bugs: the first clone of a program that inherits the same code as the machine, and an array shared
  between two objects, worked first time.
- Busy carts that never start it run as fast as before (`busy.s`, the space shooter: within the noise).
- `run.sh` read `tests/cases.txt` raw, and a checkout with CRLF line ends put a `\r` on each line's last option
  (`--asm\r` unknown; `--disk-ro\r`...), failing a third of the cases. It strips CRs now.
- [x] Found, not caused by this: `os_boot os_faults os_ns os_tar os_heap os_mount os_rom os_romdisk os_as os_text`
  differ from their expected output with the committed source too (built from `git archive HEAD`). Both kinds:
  `os_faults` and `os_heap` were a real regression (`fault()` rewritten to name a fault by its cause alone, so a
  write to a missing page said `fault read`), fixed; the other eight were stale (`/bin/peek`, a longer
  `/lib/os.s`, five new call numbers) and re-recorded. See `os.md`, M12.
- [x] Torch on two CPUs (`os.md`, M12; `kernel.md`, "Two CPUs"). It needed no lock after all: CPU 2 runs only user
  mode, and the kernel stays on CPU 1.
- [ ] Next: the monitor stepping CPU 2 and showing its registers; Wildgrass or the space shooter with music on
  CPU 2.

## Compiler and runtime findings so far

- [x] `time_expression(expr)` didn't parse; the reference takes it as well as a block. Fixed in `lpc.y`.
- [x] A program couldn't see its command line. `main(int argc, string *argv)` now gets the arguments.
- [x] `x << n` and `x >> n` on values the compiler knew were ints masked the count to 63, so `1 << 64` was 1 and
      `12345 >> 64` 12345, where the same values in variables gave 0 and 0. Now one answer, the runtime's.
- [x] `& | ^ << >>` always called the runtime, and so did `arr[i]` and `str[i]`. Inline fast paths now: the CPU went
      from 2.56 to 6.87 MIPS, drawing a frame from 4.2 to about 2.5 ms.
- [x] `/lib/ui` had no way for a program to run something of its own every frame, as an emulator must: added
      `ui_on_frame()`. Closing the window from there made the toolkit draw on a window that was gone
      (`draw_clip()` on 0); it now checks. Also added for the monitor: `ui_hit()`/`ui_hovered()` for a program's own
      drawing, `ui_wheel_over()`, `ui_tabs()`, `ui_mono()`, `ui_typing()`, `ui_key_events()`. `tests/run/ui_toolkit.lpc`.
- [ ] A runtime error in a window event handler goes to stderr and the program still exits 0, so the run tests, which
      compare stdout, miss it. Right for a GUI program; awkward for tests.
- [x] Locals declared `int` were boxed in memory, and every `+` and compare checked tags. Now those only ever given
      known ints are `i64`s (repo `todo.md`): busy.s from 6.5 to 7.6 MIPS, the space shooter's frames from 3.1 to
      2.4 ms. Still boxed in `cpu_run`: `w`, `a`, `src`, `r`, `at`, which get values from `ram[]`, `reg[]`, `pc` and
      `read_word()`, any of which could hold a non-int as far as the compiler knows.
- [ ] Calls between sibling inherits (`io_read` from the CPU) go through the object's function table each time.
- [ ] `<<` past 63 bits: the reference has bignums (`1 << 64` is 18446744073709551616), this runtime wraps. Known
      (repo `todo.md`, Bignums).

## Next

1. **Monitor, next steps**: Ember's variables by name in the Source tab (the compiler knows each one's register or
   frame slot; it would need records of those too); a read watchpoint; VRAM in the memory view; a call stack.
2. **More Ember**: see above for what's left; and port `shell.em` and the games to the library and structs.
3. **Sound, next**: the runtime's sound efuns have only a Windows backend; Android could have one (AAudio). A
   game that falls behind its frames still drops a frame of sound to catch up.
4. **Gamepads** (XInput through GetProcAddress) for PAD1/PAD2; keyboard mapping only for now.
5. ~~**Disks.**~~ Done (above): a file system, `--mkdisk`, `--disk-tool`, a disk loader and boot sectors, `disk.em`.
6. **Faster drawing**: blank tile rows are skipped now (2026-11-09); sprites still read all 64 entries twice a line.
7. **Using the new devices**: ~~tape save and load in the Ember library~~ (done: `tape.em`, below); XMODEM over serial to move files; a music player on a timer interrupt; a paint program on the
   mouse; Ember programs that save their state to tape (a game using `tape.em`). Serial in headless runs could take a TCP connection too,
   if `--frames` ran from call_outs rather than a loop in main().
