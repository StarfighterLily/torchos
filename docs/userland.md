# Torch: the userland

The libraries, the shell, the programs, how the system starts, and the path to building Torch on Torch. Programs are
C (D2), statically linked (D6), built on the host until Ember's native compiler exists (D14).

## Startup

1. **The kernel** starts process 1 with `#R` at `/` and runs `/bin/init` ([kernel.md](kernel.md)).
2. **`init`** reads the kernel's command line from `#c/bootargs`, finds and attaches the root
   ([storage.md](storage.md), "Choosing the root at boot"), binds it at `/` with `#R` behind it, builds the namespace from
   `/lib/namespace`, opens `/dev/cons` as fds 0, 1 and 2, and runs `/lib/startup` with rc.
3. **`/lib/startup`** (V6's `/etc/rc`) is an rc script that starts the services. Each step can be disabled by a word
   on the command line (`nonet`, `notime`, `nolantern`):

```
#!/bin/rc
# /lib/startup: run once by init, before the first shell.
ramfs -s tmp; mount -c /srv/tmp /tmp         # /tmp; startup shares init's namespace, so every shell has it
if(test -e /dev/usb) usb/start                # USB keyboards, mice, disks, Ethernet adapters, as they come (usb(4))
if(! ~ $#rootdisk 0 && ~ esp `{ls -p /dev/$rootdisk}) fatfs /dev/$rootdisk/esp /n/boot   # the EFI partition
if(! ~ $nonet 1 && test -e /net/ether0){
    dns; cs
    { for(e in /net/ether*) ipconfig $e; import -d; if(! ~ $notime 1) timesync } &
    if(! ~ $#rootdisk 0){                     # where there's a disk to keep keys on
        tinderbox                             # the keys (tinderbox(4))
        listen -b tcp!*!torch seal -s         # sealed calls from paired machines only (seal(8))
    }
}
if(test -e /adm/ash) ash serve
cron &                                        # /lib/cron and /adm/cron, UTC; the day's snapshot at 03:00 (cron(8))
if(test -e /adm/serial) sed -n '/^[a-z]/s/.*/login & \&/p' /adm/serial | rc     # shells on serial lines (login(8))
cat /lib/motd
```

4. **`init`** sets `$home` (before `/lib/startup`: `/home`, if the root has one), then runs `rc -i` on the console (or Lantern, if `/adm/lantern` says so, which runs rc in its first
   window). As on Flare, a shell that dies of a note
   (killed, a fault) is replaced; one that ends of itself (`exit`, Ctrl+D) shuts the system down cleanly (Hearth
   synced, disks flushed, the machine turned off). init can't be killed and ignores notes. As built,
   init just ends: the kernel's shutdown puts Hearth on the disk, flushes the disks, and turns the machine off if it can ([platforms.md](platforms.md), "ACPI").

`login eia1` is a shell on a serial line that isn't the console's: it waits for Enter there, without a word before it
(the other end may be another machine's `login`), and runs `rc -i` with the line's terminal as `/dev/cons` ([files.md](files.md),
"Serial lines") in a namespace, an environment and a note group of its own. When that ends, however it ends, it waits
again: only the console's shell ends the machine. `/lib/startup` runs one for each line `/adm/serial` names
(`eia1 b9600`), and there are none without that file, since whoever reaches the line has the machine.

There's no password there, nor any login at the console (one owner, [design.md](design.md) principle 1). If `/adm/keys/machine` is encrypted,
`tinderbox` asks for the passphrase on the console at startup; without it, the machine runs but can't make sealed
links.

## Libraries

| Library | What | From |
|-|-|-|
| `libc` | System call stubs; `print`, `fprint`, `sprint`, `smprint` with Plan 9's verbs (`%r` the error string, `%q` rc-quoted); strings; `utf`/rune functions; `malloc` and `msize` (first fit on one arena, a free ring in address order, now; size classes per process, an arena per thread later), with `brk` and `sbrk` beside it so the break it knows is the break; `exits`, `sysfatal`, `werrstr`; `dirstat` and friends; `dial`, `announce`, `listen`; `nsec`, `tm` (time and timezones from `/adm/timezone`); `getenv`/`putenv` on `/env`; `fork`, `wait`, `postnote`, `privalloc`, `stackcommit`; `Lock` (`lock`, `unlock`, `canlock`, on semaphores, which `malloc` takes for processes sharing memory) and `ainc`, `adec`, `cas`; `qsort`, `strtol`, `atof`... | Plan 9's libc, rewritten; Flare's `stdio.em`, `malloc.em`, `date.em` behaviour |
| `libbio` | Buffered I/O: `Bopen`, `Brdline`, `Brdstr`, `Bprint`, `Bgetrune` | Plan 9's bio; Flare's `bio.em` |
| `libregexp` | `regcomp`, `regexec`, `regsub`: Plan 9's syntax, with UTF-8. Every way through the pattern is followed at once (Pike's method), so no pattern takes more than its length times the string's, where Flare's backtracked and gave up. regcomp returns nil with the error string, rather than calling `regerror` | Flare's `regexp.em` semantics (leftmost, then the first way of each `\|` and as many turns as fit), checked against Python's `re` by `retest` on the host. Python's answers but for loops round what can match nothing: an empty turn isn't taken after another, so a group in one holds the turn before, and `(\|a)+` may take turns Python's wouldn't (RE2's difference too) |
| `libfat` | FAT12, FAT16 and FAT32 with long names: reading, changing and making them, for `fatfs` and `mkfat` ([storage.md](storage.md), "FAT") | Torch's |
| `libthread` | CSP: `proccreate`, `threadcreate` (coroutines within a process), `Channel`, `send`, `recv`, `alt` | Plan 9's libthread |
| `libhearth` | Hearth's own code (`kernel/port/hearth/`) for programs, with a block cache over a file descriptor and `hfill` for `mkhearth -r` ([storage.md](storage.md), "In the kernel: #H") | Torch's: the kernel's, shared |
| `lib9p` | Writing 9P file servers: a `Srv` of operations, fids and tags handled, requests answered later, or by a process of their own (`srvwork`), flush | Plan 9's lib9p; Flare's `fsrv.em` |
| `libgfx` | Images, drawing, blits, text, fonts, PNG, a graphical program's window ([graphics.md](graphics.md)) | Torch's |
| `libip` | Address parsing and formatting, checksums, `ndb` lookups, DNS's and DHCP's messages | Plan 9's libip and libndb |
| `libusb` | USB devices through `#u`: descriptors (the kernel's code), control transfers, HID report descriptors, NCM blocks | Torch's |
| `libsec` | Hashes, AEAD, X25519, Argon2 (Monocypher); TLS client (BearSSL); Noise handshakes for `seal` | Ports (D10) |
| `libdisk` | A disk's size and partition table, read and written, for `disk/part` and `inst` | Torch's, checked against a table's reader in Python |
| `libflate` | Deflate and inflate, and gzip's CRC, for `gzip`, PNG and `tar z` | Torch's, checked against Python's `zlib` (the same size within 0.1% at `-6`) |
| `ape` | A POSIX subset over libc for ports (D17; "ape" below): its own headers, `unistd.h` calls that set `errno` from the error string, `stdio` with `popen`, `printf` and `strtod` with floating point (dtoa.c), `environ` from `/env`, `wait` statuses, signals on notes, `dirent`, `time.h` (UTC), `getopt`, the C locale and UTF-8; no `mmap`, no `scanf` | Plan 9's APE, smaller; David Gay's dtoa.c |
| `libm` | `math.h` and `fenv.h`, double and float, for ports (D17) | musl's |

## rc

The shell is Plan 9's rc as Torch on Flare had it ([torch-guide.md](../original%20docs/torch-guide.md), section 5),
with what Flare couldn't fit:

| | |
|-|-|
| Lists | Every variable is a list: `x=(a b c)`, `$#x` its length, `$x(2)` an element, `$"x` joined by spaces |
| Concatenation | `^` joins words pairwise (`a^(b c)` is `ab ac`); free carets as Plan 9's |
| Redirection | `>`, `>>`, `<`, `>[2] file`, `>[2=1]` (fd 2 into fd 1), `>[2=]` (closed), `<>` (read and write) |
| Pipes | `|`, `|[2]` (pipe fd 2) |
| Here documents | `<<tag`: the lines up to one that is `tag` alone, as the command's input, `$name` in them replaced by the variable (`$$` a `$`; a `^` after the name is dropped), or nothing if the tag is quoted. Through a pipe, not a file |
| Process substitution | `<{cmd}` and `>{cmd}`: a pipe's name, `/fd/N` (`#d`, [files.md](files.md)), as an argument (`cmp <{ls a} <{ls b}`). rc waits for each `cmd` once the command is done, as it does for a pipeline's; `$status` is the command's own |
| Command output | `` `{cmd} ``, split on `$ifs`; no 512-byte limit |
| Control | `if`, `if not`, `while`, `for`, `switch`/`case`, `!`, `~` (pattern match), `&&`, `||` |
| Functions | `fn name { ... }`; `$*`, `$1`...; a child has them too, through `/env`: `fn#name` holds the text that defines it, which `whatis` prints. A shell parses that text when the function is first called, takes one definition from it, and never runs it |
| Start-up file | `$home/lib/profile` (Plan 9's name), run by every rc someone types at (D20) |
| Subshell | `@{ cmd }` runs in a forked rc, so `cd` and binds inside don't affect the caller |
| Interrupts | As on Flare: at a prompt, `^C` ends the command running, rc waits for it and reprompts; `&` jobs get their own note group |
| No `$PATH` | A name without `/` runs from `/bin`, and so does one like `usb/start` that isn't there from here; `/bin` is a union, and `bind -a $home/bin /bin` adds a personal one |

`rc -i` is interactive (the console's and each window's). Line editing and history come from the terminal
([graphics.md](graphics.md)), not from rc.

## Programs

The programs Torch on Flare had, with the same behaviour and its test transcripts as the specification, rewritten in
C; then what native Torch adds. Each has a manual page (`man 1 name`).

| Group | Programs |
|-|-|
| Files | `ls`, `cat`, `cp`, `mv`, `rm`, `mkdir`, `chmod`, `touch`, `cmp`, `diff`, `du`, `df`, `xd`, `tar`, `gzip`, `gunzip`, `walk` (find), `mtime`, `test` |
| Text | `echo`, `read`, `wc`, `grep`, `sed`, `sort`, `uniq`, `tail`, `head`, `tee`, `seq`, `tr`, `awk` (port of the one true awk), `fmt`, `cut`, `join`. As on Flare where it had them (`sort` is stable, `xd`'s layout); `sed` is whole (POSIX's commands, `^` and `$` at any line's ends in its pattern space); a field, for `sort` and `join`, is what's between blanks, as `awk`'s, not POSIX's with the blanks before it; `sort -n` and `seq` compute with decimal digits, exactly |
| Editing | `ed` (as on Flare, but that its expressions are `libregexp`'s, so a group is `( )`, not `\( \)`; with lines of any length and any bytes, `l`, `W`, `wq`, several commands after `g`, a newline in `s`'s replacement, and `^C`); a mouse-driven editor in the sam/acme tradition, under Lantern (later; name open) |
| Processes | `ps`, `kill`, `slay` (prints the kill commands, Plan 9's), `sleep`, `time` (with what the children it waited for had), `date`, `cal`, `cron`, `sandbox` |
| Names | `bind`, `unmount`, `mount`, `ns`, `ramfs`, `srv` (calls a 9P server and posts the connection), `rofs`, `newns` (a command in a namespace made from a file; the root is kept) |
| Storage | `fatfs`, `mkfat`, `mkhearth`, `hearthck`, `ash`, `yesterday`, `inst`, `disk/part` (a disk's GPT, printed and changed), `disk/sd` (what each disk says it is, and its health: IDENTIFY and SMART) |
| Network | `ipconfig`, `ping`, `cs`, `dns`, `ndbq` (asks them), `timesync`, `listen`, `dial`, `call` (a raw TCP terminal: Plan 9's `con`, which can't be a file's name on Windows), `hget` (HTTP and HTTPS client), `tlsclient` (`dial` over TLS), `netstat`, `snoopy` (packet capture as text) |
| Machines | `pair`, `import`, `export`, `carry`, `seal`, `tinderbox` |
| Screen | `lantern`, `play`, `screenshot` (writes the framebuffer as PNG, or a window of it), `img` (shows an image in a window), `clock` |
| Devices | `usb/start` and the USB class drivers (`usb/kb`, `usb/mouse`, `usb/disk`, `usb/ether`, `usb/hub`), `usb/probe` (what's plugged in), `pci`, `cpuinfo`, `power` |
| Programming | `cproc` (C: its passes `cpp`, `cproc-qbe`, `qbe`, D18), `as`, `ld`, `ar`, `nm`, `make` (D21), `lua`; `lisp` (from Flare), `man`, and later `ec` (Ember) (N14) |
| System | `init`, `login` (a shell on another serial line), `rc`, `inst`, `sysinfo` (the machine in a few lines: an rc script) |
| Tests | `torture` (every limit, every table, a system-call fuzzer: Flare's, extended), `tcptest`, `nettest`, `wintest` (what a program in a window can do, and how fast), `fstest`, `replay` (the ctl replay test), and the per-call checkers (`calls`, `fcalls`, `mcalls`, `heap`, `notes`) as on Flare; `keys` (raw keys, as hex) |

### Writing a program

```c
#include <u.h>
#include <libc.h>

void
main(int argc, char *argv[])
{
	int fd;

	ARGBEGIN{
	default:
		fprint(2, "usage: %s file\n", argv0);
		exits("usage");
	}ARGEND
	if(argc != 1)
		sysfatal("usage: %s file", argv0);
	if((fd = open(argv[0], OREAD)) < 0)
		sysfatal("open %s: %r", argv[0]);
	print("%s is open as %d\n", argv[0], fd);
	exits(nil);
}
```

That's Plan 9's style: `u.h` and `libc.h`, `ARGBEGIN` for options, `%r` for the error string, `exits(nil)` for success.
Built on the host with `make cmd/hello` (or by the `mkfile` in its directory), installed into the boot image or, while
developing, copied to `/n/host` and run from there ([build.md](build.md)).

## Ports

Third-party code is ported when it's small, permissively licensed, and fills a need better than writing it would.
Each lives in `third_party/` with its version and licence, and builds against `ape` or libc:

| | For |
|-|-|
| Monocypher | Crypto (D10) |
| BearSSL | TLS client |
| uACPI | ACPI's AML: power, battery, lid, PCI interrupt routing, sleep ([platforms.md](platforms.md)); in the kernel |
| Spleen, GNU Unifont, X.Org's font-adobe-75dpi | Fonts (data: what `mksubfont.py` makes of them) |
| musl (its mathematics) | `libm` |
| David Gay's dtoa.c | Numbers as text and back, correctly rounded, in `ape` |
| the one true awk | `awk`; its grammar made by byacc, on the host |
| Lua 5.4 | `lua`: a scripting language for those who want one |
| cproc, QBE and Plan 9's cpp | The C compiler on Torch (N14, D18): `cproc-qbe` and `qbe` on `ape`, `cpp` on libc with `ports/cpp`'s glue |

### ape

A port is built against `lib/ape/include` instead of libc's headers, and linked with `libape`, `libm` and `libc`, the
linker's `--wrap=main` putting ape's `main` before the port's: it makes `environ` from `/env`, and `exit` runs
`atexit`'s functions, flushes the streams and `exits` with the number as the string (nil for 0). A port's code is
unchanged; what doesn't fit is a flag in the Makefile (Lua's `-DLUA_USE_POSIX`), not an edit (but for cproc's, D18:
`ports/cproc/torch.diff`).

The names POSIX gives another meaning than libc's (`open`, `read`, `write`, `close`, `dup`, `stat`, `sleep`, `wait`,
`fork`, `remove`, `getenv`, `strtol`...) are ape's under symbols of their own (`_ape_open`, by an asm label in the
header), so a program's `open` and libc's are both in it and neither is hidden. Every call that fails sets `errno`
from Torch's error string ("file does not exist" is `ENOENT`), and `strerror` of that number gives the string Torch
said, so a port's message reads as the system's own. `O_APPEND` is remembered per descriptor and each `write` seeks to
the end first. `fork` is `rfork(RFFDG|RFPROC)`; `exec` of a name without a slash runs it from `/bin`, as rc does;
`system` and `popen` run `rc -c`. A child's exit string is its status: `""` is 0, a number of up to three digits that
number, a note it died of the signal of that name, anything else 1. Signals are notes: `signal` and `sigaction` catch
the ones with a name (`interrupt` is `SIGINT`, `alarm` `SIGALRM`, `sys: trap: divide error` `SIGFPE`...), `kill` posts
one. Local time is UTC; the locale is `C` or `C.UTF-8`, and the multibyte functions are always UTF-8.

`scanf` and its family read a number as the longest run of characters that begins one and give it to `strtoull` or
`strtod`; a run that doesn't end as a whole number (`1e+`) is a matching failure with the run read, since a stream
gives back one character. `FD_CLOEXEC` set by `fcntl` is remembered per descriptor, as `O_APPEND` is, and `exec`
closes those descriptors before it's tried (`O_CLOEXEC` at `open` is the kernel's own). `posix_spawn` is `fork`, the
file actions in order, and `exec`; a child whose action or `exec` fails ends with status 127.

Not there: `mmap`, `select`, sockets (a port dials with libc's `dial`), `WNOHANG`, users and groups beyond uid 0, wide
`printf` and `scanf`.

## Ember and building Torch on Torch

Torch on Flare could build programs on itself in assembly (`as`, M9) but not compile Ember, whose compiler is LPC on
the PC. Native Torch aims higher, last (roadmap N14):

1. **A C compiler on Torch** (D18): cproc (a C11 front end) with QBE (a small compiler back end that targets x86-64
   and AArch64), ported through `ape`, and Plan 9's `cpp`, since cproc's own preprocessor isn't finished. Built:
   the three passes, `cpp`, `cproc-qbe` and `qbe`, each run by hand; the last two write the same, byte for byte, as
   the host's builds of the same sources (QBE's with Torch's `qsort`, whose ties decide what it spills), and QBE's
   and cproc's own test suites pass on Torch (`cc_suites`). cproc has Torch's changes (`ports/cproc/torch.diff`,
   D18): `long double` as `double`, `volatile` kept in memory, and clang's floating-point builtins, so that all of
   the userland, its ports too, compiles with it (`cc_cproc`).
   cproc's driver, `cproc`, runs them for a C file as far as assembly (`-S`), with the headers in `/sys/include` and
   ape's in `/sys/include/ape` (D18). QBE writes assembly, so Torch also needs:
2. **`as`, `ld` and `ar`**: an assembler for the subset of GNU syntax QBE and Torch's own assembly use, and a static ELF
   linker. Torch on Flare's `as` is the model: two passes, streaming, the same bytes as the host's tools (checked byte
   for byte, as M9 checked `as` against `flare -o`). `as` (D18) is one program for both machines (`-t x86_64` or
   `-t arm64`, `$objtype`'s by default) and writes ELF relocatable objects the same, byte for byte, as LLVM's
   assembler (`clang -c`) writes for the same source: its section and symbol order, its string table, and its
   choice of encoding where an instruction has several. Each section's contents are kept as pieces (bytes with the
   places a value is still owed, jumps whose size isn't settled, alignments), laid out again until nothing changes,
   every jump short until it can't be, as LLVM's are (AArch64's instructions are all four bytes: nothing moves). Like
   LLVM's on AArch64, it marks where code and data start in each section (`$x`, `$d`). Built: x86-64 and AArch64,
   what QBE writes and libc's and the kernel's own assembly (with the directives that uses, `.rept`, `.macro`, `.if`
   and assignments, and AArch64's literal pools), checked against clang on the host for QBE's and cproc's tests,
   libc's and the kernel's `.S` files and every form of every instruction (`tools/ascheck.py`), and on Torch for
   both machines (`cc_as`).
   `ld` (D18) is one program for both machines too (it takes the first object's), and makes the executable
   `ld.lld` makes of the same objects with `user.ld`, byte for byte: archive members read as lld reads them (each
   the moment something wants a symbol it defines), sections laid out by the script's rules (built in), every
   section nothing reaches from `_start` left out, strings and constants merged into lld's 32 shards by xxh3,
   relocations settled with lld's relaxation of AArch64's `adrp` and `add` to `adr`, DWARF's references to what was
   left out made lld's tombstone, and the symbol table in lld's order. `-s` leaves out DWARF and the symbol table.
   Built: x86-64 and AArch64, checked against lld for every program the build links and cases of what none of them
   has (`tools/ldcheck.py`), and on Torch (`ld_link`); `cproc -o` makes a program with it, from
   `/$objtype/lib`'s `start.o` and libraries.
   `ar` (D18) makes the archive `llvm-ar rcs` makes of the same objects, byte for byte (its GNU symbol table, its
   long names, its dates and owners zero), and `ar t` lists one; checked for every library the build makes
   (`tools/ldcheck.py`). `nm` lists an object's, a program's or a library's symbols as `llvm-nm` does, line for
   line (checked by `ccbuild.py --check` for every library and the kernel); with `tools/mksyms.awk` it makes the
   kernel's table of its functions on Torch.
3. **`ec`, the Ember compiler** (D19): Ember's front end (types, structs by value, bit-fields, `naked`, `asm`, as
   Flare's [ember.md](../original%20docs/ember.md) describes) rewritten in C and emitting QBE's intermediate
   language, after Plan 9's `cpp`. Native Ember ([ember.md](ember.md)) drops Flare's 16-bit `int` and 32-bit
   `long`: `int` is 32 bits, `long` 64, pointers 64, as C on the same targets; it reads Torch's C headers and calls
   its C libraries as C does. Ember becomes the language of Torch's own new programs; the system can be moved to it
   piece by piece, or stay in C, as the owner prefers. Built (N14): `cmd/ec/`, ec(1); `/sys/src/ember/life.em`,
   Conway's Life in a window, was typed and built on Torch in Lantern (`ec_life`).
4. **The proof**: Torch's userland rebuilt on Torch, byte for byte the same as the host's build of it (with the same
   compiler), and then Torch's kernel. Built, for the userland (D18, `cc_rebuild`): `tools/ccbuild.py` builds it on
   the host with cproc's passes, LLVM's assembler, `llvm-ar` and `ld.lld`, and writes an rc script of the same
   build, which Torch runs with its own `cpp`, `cproc-qbe`, `qbe`, `as`, `ar` and `ld` (771 objects, 14 libraries,
   103 programs, in 11 minutes on QEMU's four x86-64 CPUs) and compares: on x86-64 every library and program is the
   host's; on AArch64 all but libm, nine of whose objects hold a NaN QBE folded from `0/0.0f` with the CPU it ran
   on, positive on AArch64 and negative on the host's x86-64. On the host, Torch's `as`, `ar` and `ld` make what
   LLVM's do of the whole build, both machines (`ccbuild.py --check`, in `hosttest`). Built, for the kernel too (D18):
   the same script compiles its objects (127 in a link on x86-64, 104 on AArch64, uACPI's among them), links them with
   `ld -k`, makes the table of their functions with `nm -n` and `tools/mksyms.awk` and links again; both links are
   the host's cproc build's, byte for byte, on both machines, and `cc_kernel` boots that kernel on four CPUs.
5. **`make`** (D21): the same build with no script from the host. Built: `cmd/make/`, make(1), reads the Makefile the
   host's build goes by, with `mk/torch.mk` for its tools, in the source the host's build puts in `build/ARCH/src.tar`
   (`tools/mksrc.py`), and `make_torch` has what it builds compared with the host's cproc build, byte for byte. On the
   host its `-n` prints what GNU make's does (`tools/makecheck.py`). `cproc -MMD` follows headers for it.

## Manual

`/sys/man/N/name`, plain text with a few markup lines (`.TH`, `.SH`, `.B`, `.I`), formatted by `man` for the terminal
or a window. Section 1 commands, 2 library, 3 kernel devices, 4 file servers, 6 file formats, 8 administration.
Every program, library function, device and file server has a page before its milestone is called done.
