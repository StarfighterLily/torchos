# Using Torch

Torch is a small operating system for 64-bit PCs and ARM machines: Sixth Edition Unix's plainness with Plan 9's ideas,
for a computer that has one owner. This guide is for using it. It starts with booting Torch and typing your first
command, and works up to windows, the network, daily snapshots of your files, and running commands on another of your
machines.

It is the native Torch's version of [the guide Torch on Flare had](../../original%20docs/torch-guide.md), and follows
it section by section, so someone who knew that one will find their way here.

**Two ways to read it.**

- **If you're new to computers used by typing**, read straight through. Sections 1 to 8 are the everyday things:
  starting and stopping, finding your way around, the keyboard, files, the shell, text, editing, and programs. Each
  is explained from the beginning; nothing assumes you've used Unix. Boxes marked **New to this?** say more about an
  idea that might be unfamiliar.
- **If you know Linux well**, skim sections 1 to 4, then read section 5 (the shell is not `bash`), section 9
  (namespaces, the idea everything else rests on) and section 17 (a table from Linux's way of doing things to
  Torch's). Boxes marked **From Linux** point out where your habits will mislead you.

**Torch is being built.** This guide describes it as it is today (milestones N0 to N14 of
[the roadmap](../roadmap.md), December 2026), not as the design documents say it will be. Where the design promises
something that isn't there yet, the guide says *not yet*. [The log](../log.md) says what has been
built and what was learned.

**The examples are real.** A line starting with `% ` is what you type (`% ` is the prompt, so don't type that); the
lines after it are what Torch printed. Each session was typed at Torch by the test harness and recorded, and
`tools/guidecheck.py` checks that every one still matches what Torch prints today (section 19 says how). The few that
can't be recorded that way (two machines on a real network, numbers that change every run) are marked as such where
they appear. The sessions are from a PC (x86-64) in QEMU; on an ARM machine the disks' names, the PCI devices and
the screen differ, and dividing by zero isn't a fault.

**Contents**

1. [Getting Torch, starting and stopping](#1-getting-torch-starting-and-stopping)
2. [A first look around](#2-a-first-look-around)
3. [The keyboard and the screen](#3-the-keyboard-and-the-screen)
4. [Files](#4-files)
5. [The shell, rc](#5-the-shell-rc)
6. [Working with text](#6-working-with-text)
7. [Editing with ed](#7-editing-with-ed)
8. [Processes](#8-processes)
9. [Namespaces: everything is a file](#9-namespaces-everything-is-a-file)
10. [File servers: ramfs, /srv, mount and sandbox](#10-file-servers-ramfs-srv-mount-and-sandbox)
11. [Disks, archives and yesterday's files](#11-disks-archives-and-yesterdays-files)
12. [Windows: Lantern](#12-windows-lantern)
13. [The machine, through files](#13-the-machine-through-files)
14. [The network](#14-the-network)
15. [Your other machines](#15-your-other-machines)
16. [Writing programs](#16-writing-programs)
17. [How Torch differs, for Linux users](#17-how-torch-differs-for-linux-users)
18. [Quick reference](#18-quick-reference)
19. [About this guide](#19-about-this-guide)

## 1. Getting Torch, starting and stopping

There is no download yet: Torch is built from its source, on another computer (the *host*), and then run in a virtual
machine or written to a USB stick. The project's own host is a Windows PC; [build.md](../build.md) lists the tools
(LLVM's clang, GNU make, Python, QEMU) and says the build works on Linux too, though Windows is where it's tested
every day. On Windows `make` is `mingw32-make`; the commands below are run from the top of the source tree.

> **New to this?** A *virtual machine* is a program on your computer that pretends to be a whole second computer,
> with its own screen, keyboard and disk. QEMU and VirtualBox are two. Running Torch in one is the safe way to try
> it: nothing Torch does can touch your real disk.

```
mingw32-make                 # builds everything: the kernel, the boot image, torch.img and disk.img
mingw32-make run             # Torch in QEMU, live (below), in a window, with its serial line in this terminal
mingw32-make run-disk        # Torch installed on a disk (disk.img): what you write is kept between runs
mingw32-make vbox            # the same in VirtualBox
mingw32-make iso             # build/x86_64/torch.iso, for a USB stick
```

### Live, or installed

Torch runs two ways, and which one you're in decides where you can save files:

| | How you get it | What you can change |
|-|-|-|
| **Live** | `run`, or a USB stick made from `torch.iso` | Only `/tmp`, which is kept in memory and gone when the machine stops. The system itself is the *boot image*, which is read-only. Nothing on any disk is touched |
| **Installed** | `run-disk`, or a disk `inst` has installed Torch on (below) | Everything: the files are on Torch's own file system, Hearth, on the disk, and stay there |

What you write to `disk.img` is kept from one `run-disk` to the next, but `mingw32-make` makes it again, empty,
whenever the system itself has changed (and when it's missing: delete it to start again from a clean install).

### On a real computer

`torch.iso` boots on PCs by BIOS and by UEFI. Write it to a USB stick whole (on Windows with Rufus in "DD image" mode;
on Linux `dd if=build/x86_64/torch.iso of=/dev/sdX bs=4M`; everything on the stick is lost). In the computer's
firmware setup, turn Secure Boot off, then choose the stick from its boot menu (often F12, F9, Esc or F2 as it
starts). It boots the live system, which leaves the computer's own disks alone ([bringup.md](../bringup.md) has the
details, and [hw/laptop.md](../hw/laptop.md) the record of a 2011 laptop running it).

What works on real hardware is what has drivers: SATA disks (AHCI), USB keyboards, mice, disks, hubs and Ethernet
adapters (xHCI, EHCI, OHCI), PS/2 keyboards and mice, Intel and Realtek (RTL8168) Ethernet, Intel HD
Audio and AC'97 sound, the firmware's screen, and ACPI's power button, battery and backlight. There is no Wi-Fi, no
Bluetooth, no NVMe disk driver and no accelerated graphics.

### Installing

From the live system, `inst` installs Torch on a disk. Alone, it lists the disks; in a virtual machine started by
`mingw32-make run`, the only one is the disk Torch booted from:

<!-- transcript: guide_machine -->
```
% inst
sdC0	QEMU HARDDISK, 64 MB, an MBR
```

Given a disk's name, it makes a GPT with an EFI system partition and a Hearth partition, copies the running system
there, and makes the disk bootable by BIOS and UEFI. **Everything on that disk is lost**, so it asks you to type the
name back first. This is the example from its manual page, on a laptop with a USB stick in it:

<!-- unchecked: a real laptop's disks (inst(8)'s example); the test inst_disk installs to a virtual one -->
```
% inst
sdC0	ST98823AS, 74 GB, an MBR
sdU0	SanDisk Ultra, 28 GB, an MBR
sdU1	USB DISK, 7 GB, empty
% inst sdU1
inst: everything on sdU1 (USB DISK, 7 GB) will be lost.
Type its name to go on: sdU1
```

`inst sdU1 free` installs into the free space of a disk instead, keeping the partitions already there. Disk names
are the kind of controller and a number: `sdC0` is the first SATA disk, `sdU0` the first USB one, `sdV0` a virtio
disk in a virtual machine.

### Stopping

Type `exit` at the prompt, or press Ctrl+D on an empty line. The shell ends, and with it the machine: Hearth is
written out, the disks are told to flush what they hold, and the machine turns itself off where it can (in QEMU, the
window closes). `power off` and `power reboot` do the same from anywhere. There's nothing to save first; just don't
cut the power while a program is writing a file, and even then Hearth's journal keeps the disk whole (section 11).

A shell that is killed, or dies of a fault, doesn't stop the machine: `init`, the first process, starts another.

### The boot command line

The kernel takes words at boot that change how it starts. They're in Limine's configuration (on an installed system,
`/n/boot/boot/limine/limine.conf`), or given to QEMU with `python tools/qemu.py --cmdline "..."`:

| Word | |
|-|-|
| `root=rom` | The live system, from the boot image alone |
| `root=hearth:UUID`, `root=hearth:sdC0/hearth` | An installed system: the Hearth file system with that UUID, or that partition |
| `root=ask` | List the Hearth file systems found, and ask |
| `nonet`, `notime` | Don't start the network; don't set the clock from it |
| `nolantern` | The console, even where `/adm/lantern` asks for windows (section 12) |
| `debug=step` | Wait for a key before each step of the boot, to see where a machine stops |

## 2. A first look around

A command is a program's name, then its arguments, with spaces between:

<!-- transcript: guide_look -->
```
% echo hello world
hello world
% ls /
adm/
arm64/
bin/
dev/
env/
fd/
home/
lib/
mnt/
n/
net/
proc/
srv/
sys/
tmp/
x86_64/
% cat /lib/motd
Torch: light it and see.
```

`ls` lists a directory (a name ending in `/` is a directory itself), and `cat` prints files. Files are found by
**paths**: `/lib/motd` is the file `motd` in the directory `lib` in the top directory, `/` (the *root*).

You always have a **current directory**, and a path that doesn't start with `/` is taken from there. `cd` changes
it, `pwd` says where you are, and `..` is the directory above:

<!-- transcript: guide_look -->
```
% pwd
/
% cd /lib
% ls
cron
export/
font/
lantern/
limine/
motd
namespace
ndb/
sound/
startup
tls/
usbdb
usbdb.root
usbether
% cd ..
% pwd
/
```

`cd` alone goes to `$home`, which is `/home`.

### What's where

| Directory | What's in it |
|-|-|
| `/bin` | The programs. Typing `ls` runs `/bin/ls` |
| `/lib` | The system's files: `startup` (run at boot), `namespace` (section 9), `cron` (section 11), `motd` (the welcome), fonts, sounds, the network's tables (`ndb`), TLS's roots |
| `/adm` | **Your** settings, on an installed system: `ash` and `cron` (section 11), `keys` (section 15), `lantern` (section 12) |
| `/home` | Your files, on an installed system. Empty to begin with. `$home` in the shell |
| `/tmp` | Scratch space, kept in memory, gone when the machine stops |
| `/dev` | Devices as files: the console, the screen, the mouse, the disks, sound (section 13) |
| `/proc` | A directory for each running process (section 8) |
| `/net` | The network, as files (section 14) |
| `/env` | The shell's variables and functions, a file each (section 5) |
| `/fd` | The files a program has open, by number (section 5) |
| `/srv` | Connections to file servers, posted for others to use (section 10) |
| `/n` | Places to attach things: `/n/boot` (the boot partition), `/n/ash` (snapshots), `/n/lantern` (windows) |
| `/mnt` | Used by `carry` (section 15) |
| `/sys` | `man` (the manual), `include` (C's headers, section 16) and `licence` (the licences of the parts Torch didn't write) |
| `/arm64`, `/x86_64` | The C headers that differ by machine, a directory for each kind of machine Torch runs on |

On the live system, everything but `/tmp` is part of the read-only boot image:

<!-- transcript: guide_look -->
```
% echo hi >/lib/hello
rc: /lib/hello: file system read-only
% echo hi >/tmp/hello; cat /tmp/hello
hi
```

### The programs

`whatis` says what a name is: a program in `/bin`, or something the shell does itself.

<!-- transcript: guide_look -->
```
% whatis ls cd
/bin/ls
builtin cd
```

The ones you'll use, by what they're for:

| | |
|-|-|
| Looking | `ls`, `cat`, `pwd`, `wc` (count), `cmp` and `diff` (compare), `walk` (find), `du`, `df`, `test`, `read` |
| Files | `mkdir`, `cp`, `mv`, `rm`, `chmod`, `touch`, `mtime`, `tar`, `gzip`, `gunzip` |
| Text | `echo`, `grep`, `sed`, `sort`, `head`, `tail` and the others of section 6, `awk`, `lua`, `ed` (the editor) |
| Processes | `ps`, `kill`, `slay`, `time`, `sleep`, `date`, `cal`, `cron`, `sandbox` |
| Names | `bind`, `unmount`, `mount`, `ns`, `newns`, `ramfs`, `rofs`, `srv` |
| Disks | `inst`, `disk/part` (partitions), `disk/sd` (their health), `fatfs`, `mkfat`, `mkhearth`, `hearthck`, `ash`, `yesterday` |
| Network | `ipconfig`, `ping`, `ndbq`, `hget`, `dial`, `call`, `listen`, `netstat`, `snoopy`, `tlsclient` |
| Your machines | `pair`, `import`, `export`, `carry`, `seal`, `tinderbox` |
| Screen and sound | `lantern` (windows), `window`, `bar`, `tile`, `clock`, `img`, `screenshot`, `play` |
| The machine | `sysinfo`, `cpuinfo`, `pci`, `power`, `usb/probe` |
| C (section 16) | `cproc`, which runs the compiler's passes `cpp`, `cproc-qbe` and `qbe`, then `as`, the assembler, and `ld`, the linker; `ar` makes a library, `nm` lists symbols; `make` makes again what's out of date |
| Ember (section 16) | `ec`, Ember's compiler, with `cpp`, `qbe`, `as` and `ld` |

The rest are started by the system (`init`, `cs`, `dns`, `timesync`, the `usb/` drivers) or are there for the tests
(`calls`, `fcalls`, `mcalls`, `count`, `fault`, `heap`, `notes`, `threads`, `spin`, `torture`, `replay`, `keys`,
`hello`, `nettest`, `tcptest`, `wintest`, `sectest`, `crashfs`, `script`). `torture all` is worth knowing about: it
fills every table and reaches every limit the system has, to see that nothing breaks; a line starting `BAD` is a bug.

### The manual

Every program, library, device and file server has a manual page, in `/sys/man`, in sections as Unix's were: 1
commands, 2 the library, 3 kernel devices, 4 file servers, 6 file formats, 8 administration. `man` formats a page
for the terminal:

<!-- transcript: guide_look -->
```
% ls /sys/man
1/
2/
3/
4/
6/
8/
% man 1 sleep
SLEEP(1)

NAME
    sleep - wait a while

SYNOPSIS
    sleep seconds

DESCRIPTION
    Sleep waits that many seconds, which may have a fraction (sleep 0.25), to
    the millisecond. A note ends it early.
```

Some pages are for several names (gzip(1) is for `gunzip` too), and `man` finds them by any of those.

The guide refers to pages as *name(section)*: rc(1) is `/sys/man/1/rc`. They're also in the source tree, under
[root/sys/man](../../root/sys/man).

**From Linux:** `man ls` searches the standard sections and opens the command page; `man 1 ls` asks for section 1
explicitly. `man -w ls` prints the page's path instead of formatting it.

## 3. The keyboard and the screen

Torch reads what you type **a line at a time**, and the line can be edited before Enter hands it over. The editing
happens in the console itself, so every program that reads lines gets it, not only the shell:

| Key | What it does |
|-|-|
| Enter | Ends the line and hands it to the program |
| Backspace, Ctrl+H | Erases a character |
| Ctrl+W | Erases a word |
| Ctrl+U | Erases the line |
| Left, Right, Home, End | Move within the line |
| Up, Down | **History**: the lines typed before (500 are kept) |
| Ctrl+R | Finds the newest earlier line containing what you've typed; again for the one before. Then edit it as usual |
| Ctrl+C, Delete | **Interrupt**: stops the command running, and throws away what was typed (section 8) |
| Ctrl+D | **End of input**, on an empty line: a program reading the keyboard takes it as the end. At the shell's prompt, it ends the shell, and so the machine |
| Shift+Page Up, Shift+Page Down | Look back through what has scrolled off the screen (2,000 lines are kept), and forward again |

Tab is just a character: there's no completion. A line holds up to 1,023 characters.

> **New to this?** *Delete* interrupts in Torch, as it did in Plan 9: it doesn't erase. Backspace erases.

You can type while a command is still running. What you type waits, and is shown when the next program reads it, so
the screen stays in order.

**The keyboard is a US one.** Loading other layouts (`/dev/kbmap`) is designed but not built yet.

**The screen** is a text console drawn in a bitmap font (Spleen, with GNU Unifont behind it for every other
alphabet), in UTF-8. It understands newline, tab, backspace and carriage return, and **no escape sequences**: nothing
moves the cursor around the screen, so there are no full-screen programs at the console. Programs that want the
screen use windows (section 12).

**The serial line** (QEMU's terminal, when you start it with `mingw32-make run`) shows everything the console does,
and what you type there goes to the same shell.

### A second terminal

A machine with another serial port can have a second shell on it: someone at a terminal there, or another computer
running a terminal program through a cable, uses the machine at the same time as you. `login` gives them one:

<!-- transcript: guide_serial -->
```
% ls /dev | grep eia1
eia1
eia1cons
eia1consctl
eia1ctl
eia1status
% cat /dev/eia1ctl
b115200
l8
pn
s1
% login eia1 b9600 &
```

`eia0` is the console's line, and `eia1` the other (COM2, on a PC). `b9600` is the speed, which both ends have to agree on;
`l8`, `pn` and `s1` are 8 bits, no parity and one stop bit, which is what nearly everything uses. At the other end, press Enter:

<!-- transcript: guide_serial -->
```
Torch on eia1
Torch: light it and see.
% echo the second shell >/tmp/note
% exit
```

It's the same machine with the same files, but the rest is that shell's own: its history, its variables, what's bound
where, and Ctrl+C. `exit` there ends that shell alone, and Enter starts another. Nobody is asked for a name or a
password, so put a login only on a port you'd let anyone at.

To have it every time Torch starts, name the line in `/adm/serial`, on an installed system:
`echo eia1 b9600 >/adm/serial`. To talk to a device rather than a person, leave `login` out and use the line's bytes,
`/dev/eia1` (uart(3)).

In QEMU, `python tools/qemu.py --serial2 2323` gives the machine a second port, which a terminal program reaches at
127.0.0.1, port 2323, as a raw TCP connection (PuTTY's *Raw*, or `nc 127.0.0.1 2323`).

> **From Linux.** The console is a plain stream, not a VT100: no `clear`, no `less`, no `top`. Editing and history
> are the terminal's, not readline's, so they work the same in `ed`, `awk`, `lua -` and anything else that reads lines.

## 4. Files

These examples are on an installed system, in `/home`, where files stay. On the live system, do the same in `/tmp`.

<!-- transcript: guide_files -->
```
% cd /home
% mkdir notes
% cd notes
% echo milk >list
% echo bread >>list
% cat list
milk
bread
% cp list old
% echo eggs >>list
% ls
list
old
```

`>` sends a command's output into a file, making it or emptying it first; `>>` adds to its end. `cp` copies, `mv`
moves or renames, `mkdir` makes a directory.

### Reading `ls -l`

<!-- transcript: guide_files -->
```
% ls -l
-rw- H       16 2026-12-15 09:00 list
-rw- H       11 2026-12-15 09:00 old
```

| Column | Meaning |
|-|-|
| `-rw-` | `d` for a directory or `-` for a file (`a` for append-only, `l` for one that only one program may have open at a time), then `r` readable, `w` writable, `x` executable. There's one owner, so there's one set, not Unix's three |
| `H` | Which device the file is on: `H` Hearth (a disk), `R` the boot image, `M` a file server (such as `/tmp` or a USB stick), `c` the console's devices, `p` `/proc` |
| `16` | The size in bytes |
| date | When it was last written, in UTC |

All times in Torch are UTC: there are no time zones yet. `mtime` prints a file's time as a number, for a script to
compare or `sort -n` to put in order: ``mtime `{walk -f /home} | sort -n -r | sed 5q`` is the five files written last.
`date` is the time now, and `cal` a calendar, of this month, a month you name, or a whole year (`cal 2028`):

<!-- transcript: guide_files -->
```
% cal feb 2028
   February 2028
Su Mo Tu We Th Fr Sa
       1  2  3  4  5
 6  7  8  9 10 11 12
13 14 15 16 17 18 19
20 21 22 23 24 25 26
27 28 29
```

### Comparing, finding, counting

<!-- transcript: guide_files -->
```
% cmp list old
cmp: EOF on old
% diff old list
2a3
> eggs
```

`cmp` says nothing if two files are the same, and where they first differ if not; `diff` says which lines to change
to make the first file the second: here, after line 2 add (`a`) line 3, `eggs`.

<!-- transcript: guide_files -->
```
% walk /home
/home
/home/notes
/home/notes/list
% du -a /home
1	/home/notes/list
1	/home/notes
1	/home
```

`walk` prints every name under a directory (Unix's `find`; `walk -f` only files, `walk -d` only directories, `-e`
chooses what to print of each); `du` says how much is in them, in KB. `test` asks a question, for the shell's `if`
(section 5): `test -e list` is "is there such a file?", `-d` a directory, `-nt` newer than.

### Permissions, and removing

<!-- transcript: guide_files -->
```
% mv old previous
% ls
list
previous
% chmod -w previous
% echo tea >>previous
rc: previous: permission denied
% ls -l previous
-r-- H       11 2026-12-15 09:00 previous
% rm previous
% ls
list
```

`chmod -w` stops a file being written, but not being removed: as on Unix, removing a name is a change to the
directory, so it's the directory's `w` that matters. `chmod +x` makes a file a program (section 5); `chmod +a` makes
one that can only be added to, and `chmod +l` one that only one program may have open at once. `rm -r` removes a
directory and everything in it:

<!-- transcript: guide_files -->
```
% mkdir -p a/b/c
% rm a
rm: a: directory not empty
% rm -r a
```

**There is no undo and no wastebasket**: a removed file is gone, unless Ash kept yesterday's copy (section 11).

**Names** can be up to 255 bytes, any UTF-8 but `/`, and upper and lower case are different names. A path can be
1,023 bytes. There are **no links**, symbolic or hard: what a link would do, `bind` does (section 9).

> **From Linux.** One owner means no `chown`, no groups, no `sudo`, and no permission denied because a file is
> someone else's. The `r w x` you set are checked; Unix's other six bits are kept but mean nothing. `ls -l` has no
> owner column and no link count. A program is confined by what its namespace holds (section 10), not by a user ID.

### Hearth, and what happens if the power goes

On an installed system your files are on **Hearth**, Torch's disk file system. What's written is committed to the
disk within 5 seconds, through a journal, so a machine that loses its power comes back with each file as it was
before or after a change, never half of each; at worst the last few seconds are lost. A program that needs something
on the disk *now* calls `fsync`. `df` says how full the disk is (section 11).

## 5. The shell, rc

The program that prints `% ` and runs your commands is **rc**, Plan 9's shell. It's smaller and more regular than
`sh` or `bash`, and some things are done differently; the table at the end of this section lists them. rc(1) is its
manual.

### Running things

<!-- transcript: guide_rc -->
```
% ls /lib/ndb; echo done
common
local
done
% ls /lib/ndb | wc -l
      2
% echo hello >greeting
% wc -c <greeting
      6
% echo again >>greeting; cat greeting
hello
again
```

`;` runs one command after another. `|` (a *pipe*) sends one command's output into the next. `<` reads a file as a
command's input, `>` writes its output to one, `>>` adds to one. `&` at the end runs a command in the background:
the prompt comes back at once, and `$apid` is the new process's number (section 8).

A name without `/` runs the program of that name from `/bin`. To run one somewhere else, give its path: `./hi` for
`hi` in the current directory.

### Quoting

Spaces split words. Anything with spaces or special characters goes in **single quotes**, and a quote inside quotes
is written twice. `#` at the start of a word begins a **comment**, and `$` a variable, so both need quoting when you
mean them:

<!-- transcript: guide_rc -->
```
% echo 'Hello, it''s me'
Hello, it's me
% echo #this is a comment

% echo it costs $5
it costs
```

`$5` was the shell's fifth argument, which it hasn't got. Device names start with `#` (section 9), so they're
always quoted: `ls '#c'`.

### Variables, and lists

<!-- transcript: guide_rc -->
```
% x=hello
% echo $x
hello
% echo $x' world'
hello world
% fruit=(apples pears plums)
% echo $#fruit $fruit(2)
3 pears
% echo $fruit(2-)
pears plums
% echo big^$fruit
bigapples bigpears bigplums
% echo $fruit.txt
apples.txt pears.txt plums.txt
```

No spaces around `=`. Every variable is a **list** of words: `$#x` is how many, `$x(2)` the second, `$x(2-)` the
second on. `^` joins words, to each of a list; two things written together with nothing between are joined the same
way. `$"x` is the list as one word with spaces between.

Variables are kept in `/env`, a file each, and every program the shell runs gets a copy: there's no `export`.
`name=value command` sets one for that command alone:

<!-- transcript: guide_rc -->
```
% name=Torch rc -c 'echo hello, $name'
hello, Torch
% echo $#name
0
```

### Status

Every command ends with a **status**, kept in `$status`. It's text, not a number: **empty means success**, and
anything else is what went wrong.

<!-- transcript: guide_rc -->
```
% ls /nothing; echo $status
ls: /nothing: file does not exist
errors
% echo $status

% ls /nothing >[2]/dev/null; echo status is $status
status is errors
% ls /nothing >[2=1] | wc -l
      1
```

Error messages go to file descriptor 2, the *standard error*, which is the screen unless you send it elsewhere:
`>[2]file` sends it to a file, and `>[2=1]` into the same place as the output, here the pipe.

### Patterns

`*` matches any characters in a file name, `?` any one character, `[a-z]` one of a range, `[^a-z]` one not in it. A
pattern that matches nothing is left as it is, and a quoted one is never a pattern:

<!-- transcript: guide_rc -->
```
% echo /lib/m* /lib/s*
/lib/motd /lib/sound /lib/startup
% echo /lib/x*
/lib/x*
% echo '/lib/m*'
/lib/m*
```

### A command's output as words: `` `{...} ``

<!-- transcript: guide_rc -->
```
% files=`{ls /lib/ndb}; echo $#files files: $files
2 files: common local
```

### Commands where files go: `<{...}`

Some programs want the names of files, not their contents on a pipe. `<{commands}` stands for the name of a file that
has what the commands print, so two outputs can be compared without keeping either:

<!-- transcript: guide_rc -->
```
% diff <{echo tea; echo milk} <{echo tea; echo lemon}
2c2
< milk
---
> lemon
% ls /lib | tee >{wc -l >count} | head -1; cat count
cron
     14
```

`>{commands}` is the other way round, a file to write that the commands read. The file is a pipe the shell holds open
(its name is `/fd/64` or the like: `/fd` has the files a process has open), good until the command ends.

### Text in the middle of commands: `<<`

`<<` and a word, a *here document*, gives a command the lines that follow as its input, up to a line that is that
word alone:

<!-- transcript: guide_rc -->
```
% who=reader
% cat <<end
  Dear $who,
  It costs $$5.
  end
Dear reader,
It costs $5.
```

Variables in the lines are filled in, and `$$` is a `$`; quote the word (`<<'end'`) and nothing is. A `^` ends a
variable's name where a letter follows: `$who^s`.

### Conditions and loops

A condition is a command, true if its status is empty.

<!-- transcript: guide_rc -->
```
% if(test -d /tmp) echo /tmp is a directory
/tmp is a directory
% if(ls /nothing >[2]/dev/null) echo found it
% if not echo no such file
no such file
% ls /nothing >[2]/dev/null || echo it failed
it failed
% test -e /lib/motd && echo there is a motd
there is a motd
% ! test -e /nothing && echo nothing is not there
nothing is not there
% for(f in a b c) echo file $f
file a
file b
file c
% n=(); while(! ~ $#n 3){ n=($n x); echo $n }
x
x x
x x x
% switch(fruit.txt){ case *.c; echo C; case *.txt; echo text; case *; echo something else }
text
% ~ fruit.txt *.txt && echo it matches
it matches
```

`if not` runs if the `if` before it didn't. `&&` runs the second command if the first succeeded, `||` if it failed,
and `!` turns success into failure and back. `~ text patterns...` asks whether some text matches a pattern, and
`switch` chooses by it. `{ ... }` makes several commands one, to loop over, redirect or pipe. A line that ends inside
`{ }` or after `|`, `&&` or `||` goes on to the next (the prompt becomes two spaces).

There are no `true` and `false` programs: `test` and `~` are what conditions are made of.

### Functions and scripts

<!-- transcript: guide_rc -->
```
% fn greet { echo hello, $1, and $#* in all }
% greet world and others
hello, world, and 3 in all
% whatis greet
fn greet {
	echo hello, $1^, and $#* in all
}
% rc -c 'greet a script'
hello, a, and 2 in all
% fn greet
% greet
greet: file does not exist
```

`$1`, `$2`... are the arguments, and `$*` all of them; `fn name` alone forgets a function, and `whatis` shows it.
Like variables, functions are given to the shells and scripts this one runs, through `/env`; so one with the name
of a program is what those scripts get too. A **script** is a file of
commands; run it with `rc file`, or start it with a `#!/bin/rc` line and make it executable:

<!-- transcript: guide_rc -->
```
% echo 'echo my arguments: $*' >hi.rc
% rc hi.rc one two
my arguments: one two
% echo '#!/bin/rc' >hi; echo 'echo hi from $0' >>hi; chmod +x hi
% ./hi
hi from ./hi
```

`. file` runs a file's commands in this shell, where `rc file` runs them in a new one.

### Your start-up file

What you define at the prompt is gone when that shell ends. To have it always, put it in **`/home/lib/profile`**
(on an installed system), which every shell you type at runs as it starts, the console's and each window's:

<!-- transcript: os_profile -->
```
% mkdir /home/lib
% cat >lib/profile <<'E'
  fn ll { ls -p $* }
  greeting='good day'
...
```

A mistake in it is reported and the rest of the file is skipped, but you still get your prompt. An `exit` in it does
end the shell, and the console's shell ending stops the machine; if you've done that, start with the live system
(section 1) and mend the file from there. Scripts don't run it, but have what it set.

### A shell of its own: `@{ }`

<!-- transcript: guide_rc -->
```
% @{ cd /lib/ndb; pwd }; pwd
/lib/ndb
/tmp
```

`@{ ... }` runs the commands in a copy of the shell, so a `cd`, or a change to the namespace (section 9), inside it
doesn't last.

### Differences from bash

| bash | rc on Torch |
|-|-|
| `"double quotes"`, with `$x` expanded inside | Only `'single quotes'`, with nothing expanded inside; `$x` outside quotes is never split again |
| `$?` is a number, 0 is success | `$status` is text, empty is success |
| `if [ ... ]; then ...; fi` | `if(test ...) cmd`, then `if not cmd` |
| `case $x in ... esac` | `switch($x){ case pattern; ... }`, or `~ $x pattern` |
| `$(cmd)` | `` `{cmd} `` |
| `2>file`, `2>&1`, `2>/dev/null` | `>[2]file`, `>[2=1]`, `>[2]/dev/null` |
| `export x`, `env` | Every variable is given to programs (through `/env`); `ls /env` |
| `arr=(a b); ${arr[1]}; ${#arr[@]}` | `arr=(a b); $arr(2); $#arr`: every variable is a list, counted from 1 |
| `${x}.c` | `$x.c`, or `$x^.c` |
| `~/`, `$HOME`, `~/.bashrc` | `$home/`, `$home`, `/home/lib/profile` |
| `$PATH` | Not there: programs come from `/bin`, a union you change with `bind` (section 9) |
| `<(cmd)`, `>(cmd)` | `<{cmd}`, `>{cmd}`, and the shell waits for `cmd` |
| `<<EOF`, `<<"EOF"`; `<<-`, `<<<` | `<<EOF`, `<<'EOF'`; the other two aren't there: `echo $x \| cmd` |
| `export -f f`, `declare -f f` | Nothing to do; `whatis f` |
| `true`, `false` | Not there: `test` and `~` |
| Tab completion, `!!` | Not there; Up and Ctrl+R give earlier lines (section 3) |
| `subshell ( ... )` | `@{ ... }` |
| `source file` | `. file` |

## 6. Working with text

Torch's text tools each do one thing, joined with pipes. They read the files you name, or their input if you name
none.

| | |
|-|-|
| `grep [-chilnsv] pattern` | Lines that match a pattern: `-v` those that don't, `-c` how many, `-i` in either case, `-n` with their numbers, `-l` only the files' names |
| `sed [-n] 'script'` | Lines edited as they pass: `s/old/new/` replaces, `5q` stops after line 5, `/re/d` deletes; with `-n` only what `p` prints |
| `sort [-fnru]` | Lines in order: `-n` by number, `-r` reversed, `-f` ignoring case, `-u` one of each; `-k 2` by the second field |
| `uniq [-c]` | Repeated lines next to each other once (sort first); `-c` counts them |
| `head [-N]`, `tail [-N]` | The first or last N lines, or 10; `tail +N` from line N on, `tail -f` waits for more |
| `cut -f 1,3 -d :` | Some fields of each line; `-c 1-8` characters |
| `tr a-z A-Z` | Characters changed to others; `-d` taken out |
| `tee file` | Its input to a file, and on |
| `seq 10` | Numbers, a line each |
| `wc` | Lines, words and bytes counted (`-l`, `-w`, `-c` for one of them) |
| `fmt`, `join`, `xd` | Paragraphs filled, two sorted files joined by a field, bytes in hexadecimal |

<!-- transcript: guide_text -->
```
% cd /tmp
% for(f in apples pears apples plums apples pears) echo $f >>fruit
% wc fruit
      6       6      39 fruit
% grep pl fruit
apples
apples
plums
apples
% grep -v -n apple fruit
2:pears
4:plums
6:pears
% sort fruit | uniq -c | sort -n -r
   3 apples
   2 pears
   1 plums
```

`sort` brings the same lines together, `uniq -c` counts each, and a second `sort` puts the most common first. Joined
so, small programs do what would otherwise be a program of its own.

<!-- transcript: guide_text -->
```
% sed 's/s$//' fruit | head -2
apple
pear
% grep '^udp' /lib/ndb/common | cut -d ' ' -f 1 | sort -u | tee names | wc -l
      7
% head -2 names | tr a-z A-Z
UDP=BOOTPC
UDP=BOOTPS
% for(i in `{seq 3}) echo line $i
line 1
line 2
line 3
% echo Torch | xd
0000000  54 6F 72 63 68 0A                                 Torch.
0000006
```

The script and the pattern are in quotes because `$`, `*`, `(` and the rest mean something to rc too. `` `{ ... } `` puts
a command's output into another's arguments (section 5), so this searches every file below a directory:

<!-- transcript: guide_text -->
```
% grep -l pears `{walk -f /tmp}
/tmp/fruit
```

> **From Linux**: these are Torch's own, and smaller than GNU's. `grep` and `sed` have one kind of regular
> expression, `grep -E`'s: `(a|b)+` needs no backslashes, and there's no `\d` or `\w`. There's no `grep -r` (use `walk`, as
> above), no `sed -i` (write to another file, then `mv`), and `sort -k 2` counts fields as awk does, without the
> blanks before them. `man grep` and the others say what there is.

### awk

awk reads a file a line at a time, splits each line into fields (`$1`, `$2`... and `$0` the whole line), and runs
the program you give it on each. `/pattern/` alone prints the lines that match, as `grep` does:

<!-- transcript: guide_text -->
```
% awk '/pear/' fruit
pears
pears
% awk 'NR <= 2' fruit
apples
pears
% awk '{ print NR ": " $0 }' fruit
1: apples
2: pears
3: apples
4: plums
5: apples
6: pears
% awk '{ n[$1]++ } END { for(f in n) print n[f], f }' fruit
2 pears
1 plums
3 apples
% awk 'BEGIN { print 2^10, 22/7 }'
1024 3.14286
```

The last but one counts each kind of line, in no particular order. Torch's awk is *the one true awk*, Aho,
Weinberger and Kernighan's own, with nothing changed; awk(1) is its manual.

### Lua

Lua 5.4 is a small scripting language, there in full (`lua` alone reads a program from the keyboard; `lua -e` runs
one given as an argument; `lua file` runs a file). It's for what's too long for a line of awk:

<!-- transcript: guide_text -->
```
% lua -e 'print(2^10, 22/7, math.pi)'
1024.0	3.1428571428571	3.1415926535898
% lua -e 'local t = {} for l in io.lines() do t[#t+1] = l:upper() end print(#t, table.concat(t, " "))' <fruit
6	APPLES PEARS APPLES PLUMS APPLES PEARS
```

### One line at a time: read

`read` copies one line of its input and stops, leaving the rest for the next program:

<!-- transcript: guide_text -->
```
% { echo one; echo two; echo three } | { read; echo and then; cat }
one
and then
two
three
```

### Regular expressions

`grep`, `sed`, `ed` (section 7) and awk all search for regular expressions; regexp(6) is the whole of Torch's:

| | Matches |
|-|-|
| `abc` | The text `abc` anywhere in the line |
| `.` | Any one character |
| `[abc]`, `[a-z]`, `[^0-9]` | One of these, one in the range, one *not* in it |
| `x*`, `x+`, `x?` | Zero or more x's, one or more, zero or one |
| `^`, `$` | The start of the line, the end |
| `a\|b` | `a` or `b` |
| `( )` | A group: `(ab)+`; in `sed`'s and `ed`'s replacement, `\1` to `\9` are what the groups matched, `&` the whole match |
| `\.` | A `.` itself: a backslash takes away any special meaning |

Quote them, since they're full of characters the shell cares about.

## 7. Editing with ed

Torch's text editor at the console is `ed`, the original Unix editor. It doesn't show the file on the screen; you
give it commands, and it prints lines when you ask. It takes getting used to, but it's small and works anywhere. (A
mouse-driven editor for windows is planned. In Lantern's windows, the text itself can be selected, changed and sent
back, section 12.)

`ed` works on **lines**. Most commands take an address in front: a line number, `.` (the current line), `$` (the
last), `/text/` (the next line containing text), or a range like `1,5`, or `,` for the whole file.

A session (the lines after `ed notes` are typed to ed, and its answers are mixed in):

<!-- transcript: guide_ed -->
```
% ed notes
?notes
H
a
first line
second line
.
,n
1	first line
2	second line
2s/second/2nd/p
2nd line
w
20
$a
third line
.
/first/
first line
,p
first line
2nd line
third line
u
,n
1	first line
2	2nd line
zzz
?
unknown command
w
20
q
% cat notes
first line
2nd line
```

- `ed file` starts editing a file. `?notes` says it couldn't be read (it doesn't exist yet, which is fine). `?` is
  ed's only complaint; `h` explains the last one, and `H` turns the explanations on from then on.
- `a` **adds** lines after the current one, until a line holding only `.`. `i` inserts before, `c` replaces.
- `,n` prints everything with line numbers; `,p` without.
- `s/old/new/` substitutes on the line (`g` at the end: every match on it; `p`: print it after).
- `w` writes the file (ed says how many bytes); `w name` writes another file.
- `u` undoes the last change: here, the third line added.
- `q` quits. With changes not written, it says `?` once, and quits if you say `q` again; `Q` quits at once.

`ed -p '* '` gives ed a prompt, so you can see when it's waiting for you:

<!-- transcript: guide_ed -->
```
% ed -p '* ' notes
20
* 1d
* ,p
2nd line
* q
?
* Q
```

More commands, all of the same shape:

| | |
|-|-|
| `5` | Go to line 5 and print it |
| `/text/`, `?text?` | Find the next line with text, or the one before, and print it |
| `3,7d` | Delete lines 3 to 7 |
| `1,2j` | Join lines 1 and 2 into one |
| `2,3m0` | Move lines 2–3 to after line 0 (the top); `t` copies instead |
| `g/re/cmd` | Do cmd on every line matching re: `g/o/s/o/0/g`; `v` for lines not matching |
| `=` | How many lines there are |
| `1ka` then `'a` | Mark line 1 as `a`, then use `'a` as an address |
| `r file` | Read a file in after the current line |
| `W file` | Add the lines to the end of a file |
| `e file` | Edit another file instead |
| `!cmd` | Run a shell command |
| `l` | Print lines with what can't be seen shown: `\t` for a tab, `$` at the end |

Lines can be any length, and a file as large as memory. ed(1) has the rest.

## 8. Processes

Every running program is a **process**, with a number, its **pid**. `ps` lists them:

<!-- unchecked: pids and sizes differ from run to run and build to build -->
```
% ps
  pid  ppid    mem  state     name
    1     0    56K  Await     init
    2     0     0K  Wakeme    acpi
    5     4    60K  Pipe      ramfs
   10     3    48K  Sleep     cron
   12     1    80K  Await     rc
   15    12    56K  Running   ps
```

`ppid` is the parent (the process that started it), `mem` the memory it has, and `state` what it's doing: `Running`
(on a CPU now), `Ready` (waiting its turn), or why it's waiting: `Await` (for a child to end), `Read` (for input),
`Pipe`, `Sleep`, and others. Here `init`, process 1, started the shell `rc`, which is waiting for `ps`. `ramfs` serves
`/tmp`, and `cron` runs commands at their times (section 11). Torch runs processes on every CPU the machine has.

### Stopping things

- **Ctrl+C** (or Delete) stops what the shell is running in front of you, and the shell's `$status` becomes
  `interrupt`. Commands started with `&` aren't touched.
- **kill** ends any process, by name or by pid. It can't be caught or refused.

<!-- transcript: guide_proc -->
```
% sleep 100 &
% kill sleep
% wait; echo $status
kill
% sleep 100 &
% echo alarm >/proc/$apid/note
% wait; echo $status
alarm
% kill 9999
kill: 9999: file does not exist
% kill nonesuch
kill: nonesuch: no such process
% sleep 100
% 
% echo $status
interrupt
```

`wait` waits for the background commands to end. The empty prompt is where Ctrl+C was pressed.

`kill lua` ends every process called `lua`. To see which those are first, `slay` prints the commands that would do it
and does nothing; give the lines you want to `rc`:

<!-- unchecked: pids differ from build to build -->
```
% sleep 100 & sleep 100 &
% slay sleep
kill 20	# sleep Sleep
kill 21	# sleep Sleep
% slay sleep | sed 1q | rc
```

### How long something takes

`time` runs a command, then says how long it had a CPU in its own code (`u`), in the kernel (`s`), and how long
passed (`r`), in seconds. What the programs it ran had is counted too:

<!-- unchecked: times differ from run to run -->
```
% time rc -c 'walk / | wc -l'
    760
0.00u 0.07s 0.08r  rc -c walk / | wc -l
```

### Notes

Plan 9's version of Unix's signals is **notes**: text messages sent to a process, by writing them to its
`/proc/N/note` file. Ctrl+C sends the note `interrupt`. A program can catch notes and carry on; one that doesn't is
ended by the first it gets, and the note becomes its status, as `alarm` did above. `/proc/N/notepg` sends a note to
the process's whole *note group*: a command and every process it started.

### When a program crashes

A program that does something illegal (reads memory it hasn't got, divides by zero) is stopped by the processor, and
its status says what and where. Nothing else is harmed: each process has its own memory.

<!-- transcript: guide_proc -->
```
% fault divide; echo $status
sys: trap: divide error
% fault read; echo $status | awk '{ print $1, $2, $3, $4, $5 }'
sys: trap: fault read addr=0x0
```

(`fault` is a test program that does what it's told. The status of the second also says the address of the
instruction, `pc=...`, which changes with each build, so it's cut off here.)

### /proc

Each process has a directory in `/proc`, named by its pid:

<!-- transcript: guide_proc -->
```
% ls /proc/1
ctl
note
noteid
notepg
ns
segment
status
% cat /proc/1/status | awk '{ print $1, $2 }'
init Await
```

| `/proc/N/` | |
|-|-|
| `status` | Its name, state, parent, memory |
| `ctl` | Read: its priority, its CPU, its limits. Written: `kill`, `killtree` (it and everything it started), `killgrp` (its note group), `pri n`, `wired n` (only CPU n), and limits |
| `note`, `notepg` | A note to it, or to its group |
| `ns` | Its namespace (section 9) |
| `segment` | Its memory's parts |

### Limits, and running out

Torch never promises memory it hasn't got. When memory runs out, the program that asked for more is told so, at the
moment it asks; nothing already running is killed to make room. You can also set limits on a process and everything
it starts, by writing to its `ctl` (`$pid` is the shell's own pid):

<!-- transcript: guide_proc -->
```
% cat /proc/$pid/ctl
pri 8
wired none
limit procs 1024
limit fds 1024
limit mem none
devmask -
% rc -c 'echo limit procs 2 >/proc/$pid/ctl; sleep 1 & sleep 1 & sleep 1 & wait'
rc: fork: limit procs 2 reached
% rc -c 'echo limit mem 4m >/proc/$pid/ctl; lua -e ''x = string.rep("x", 8000000)'''
lua: not enough memory
```

A limit can be lowered but not raised, and children inherit it, so a runaway program (or a fork bomb) is held where
you put it. Reading a `ctl` file gives back the commands that would set what it shows, as every control file in
Torch does (section 13).

> **From Linux.** No signals (`kill -9`, `SIGTERM`, `trap`): notes are text, and `kill` is always final. No OOM
> killer, since nothing is overcommitted. `ulimit` is `/proc/N/ctl`'s `limit` lines, and it covers a whole tree of
> processes, not one.

## 9. Namespaces: everything is a file

This is Plan 9's big idea, and the thing that makes Torch different from an ordinary small Unix.

**Everything is a file.** The keyboard and screen, the clock, the disks, the network, other processes, windows: all
of them are files you read and write with `cat`, `echo` and the rest. A **device** is a little file system inside the
kernel, with a name starting with `#`:

<!-- transcript: guide_ns -->
```
% ls '#c'
bootargs
cons
consctl
drivers
kbd
kbdin
kmesg
kmesg.last
nsec
null
owner
pid
ppid
random
sysname
sysstat
time
zero
% cat '#c/sysname'; echo
torch
```

**A namespace** is the table that says which device, or which file server, appears at which name. `/dev` isn't a
real directory full of device files, as in Unix; it's where `#c` and others have been **bound**. `ns` shows your
namespace as the commands that would build it again:

<!-- transcript: guide_ns -->
```
% ns
bind '#c' /dev
bind -a '#m' /dev
bind -a '#v' /dev
bind -a '#A' /dev
bind -a '#P' /dev
bind -a '#S' /dev
bind -a '#u' /dev
bind -a '#t' /dev
bind '#p' /proc
bind -c '#e' /env
bind '#d' /fd
bind -c '#s' /srv
bind -c '#g' /n/seg
bind '#I' /net
bind -a '#l' /net
mount -c '#s/tmp' /tmp
```

| Device | Usually at | Holds |
|-|-|-|
| `#c` | `/dev` | The console and facts about the machine (section 13) |
| `#m`, `#v` | `/dev` | The mouse; the screen |
| `#A` | `/dev` | Sound |
| `#P` | `/dev` | The platform: PCI, power, CPUs, the boot files |
| `#S` | `/dev` | The disks: `sdC0/` and the like, a file per partition |
| `#u` | `/dev` | USB |
| `#t` | `/dev` | The serial lines (section 3, "A second terminal") |
| `#p` | `/proc` | The processes |
| `#e` | `/env` | The environment's variables |
| `#s` | `/srv` | Posted connections (section 10) |
| `#g` | `/n/seg` | Shared memory |
| `#I`, `#l` | `/net` | IP, and the Ethernet cards |
| `#H` | `/`, on an installed system | Hearth |
| `#R` | `/`, behind what's there | The boot image |

`cat /dev/drivers` lists every device the kernel has. And **each process has its own namespace**, which its children
share or copy. Changing yours changes what *your* programs see, and nobody else's. That's how each window has its
own `/dev/cons` (section 12), and how `sandbox` confines a program (section 10).

### bind and unmount

`bind new old` makes `new` appear at `old`. With `-a` it's added *after* what's at `old`, and with `-b` *before*, and
the directory becomes a **union** of both, searched in order. `-c` lets new files be made there.

<!-- transcript: guide_ns -->
```
% bind '#c' /n
% ls /n | awk 'NR <= 3'
bootargs
cons
consctl
% unmount /n
% ls /n
ash/
boot/
host/
keys/
lantern/
seg/
```

A personal `bin` is the classic use: programs you put there are found as if they were in `/bin`, which is how Torch
does without `$PATH`.

<!-- transcript: guide_ns -->
```
% mkdir /tmp/bin
% echo '#!/bin/rc' >/tmp/bin/hi; echo 'echo hi, $*' >>/tmp/bin/hi; chmod +x /tmp/bin/hi
% hi there
hi: file does not exist
% bind -a /tmp/bin /bin
% hi there
hi, there
```

`newns` runs a command (or, alone, a shell) in a fresh namespace, made from `/lib/namespace` as `init` made the first
one, so without your binds, and without `/tmp`, which was mounted later:

<!-- transcript: guide_ns -->
```
% newns hi there
newns: hi: file does not exist
```

`newns -n file` makes it from a file of your own, and `ns >file` writes one: the namespace you're in, to be made again.

A bind lasts until it's undone with `unmount`, or the shell ends. Inside `@{ }` (section 5) it lasts only there:

<!-- transcript: guide_ns -->
```
% @{ bind /lib/ndb /n; ls /n }; ls /n
common
local
ash/
boot/
host/
keys/
lantern/
seg/
```

`init` builds the namespace every process starts with from `/lib/namespace`, a file of `bind` lines. On an installed
system you can edit it to change what every boot gets.

> **From Linux.** This is `mount --bind`, union mounts and `unshare -m` in one plain mechanism, and every process
> has it, with no privileges needed. It also replaces symbolic links and `$PATH`. `/dev` is a binding, not a
> directory of device nodes; there are no major and minor numbers and no `ioctl`: a device is controlled by writing
> text to its `ctl` file.

## 10. File servers: ramfs, /srv, mount and sandbox

A **file server** is an ordinary program that serves files: the kernel passes it every open, read and write of its
files, in Plan 9's protocol 9P, and it answers. Mounting one puts its files in your namespace, as a device's are.
Torch's own include `ramfs` (files in memory: `/tmp` is one), `fatfs` (FAT disks and USB sticks), `rofs` (a
read-only view of another tree), `ash serve` (snapshots), `lantern` (windows), `dns` and `cs` (the network's names),
and `tinderbox` (keys).

**Sharing a server.** A server *posts* its connection in `/srv`, and anyone can `mount` it from there:

<!-- transcript: guide_ns -->
```
% ramfs -s scratch
% ls /srv
scratch
tmp
% mount -c /srv/scratch /n
% echo kept in memory >/n/note
% cat /n/note
kept in memory
% ns | awk '/scratch/'
mount -c '#s/scratch' /n
% unmount /n
% mount -c /srv/scratch /n
% cat /n/note
kept in memory
% unmount /n
% rm /srv/scratch
```

The files lasted while the server did. Removing the post, with nothing mounted from it, ends the server. Because
9P is a protocol, the same server can be mounted from another machine (section 15). For a 9P server that isn't Torch's,
`srv 10.0.2.2!5640 pc /n/host` calls it, posts the connection as `/srv/pc` and mounts it; nothing seals that call, so keep
it to a network you trust.

**A read-only view**: `rofs -m where tree` mounts a view of a tree in which nothing can be changed:

<!-- transcript: guide_ns -->
```
% rofs -m /n /tmp
% ls /n
bin/
% echo x >/n/x
rc: /n/x: file system read-only
% unmount /n
```

### sandbox: running a program confined

A program can only reach what it can name, so a smaller namespace is a confinement. `sandbox` runs a command in a
copy of yours with less in it: no disks, USB or other processes, no network with `-nonet`, read-only views with
`-ro`, and only the writable directories you give it with `-bind`. Then it forbids any more mounts:

<!-- transcript: guide_ns -->
```
% sandbox -nonet -ro / rc -c 'ls /net /proc; echo hi >/tmp/x'
/net:
/proc:
rc: /tmp/x: file system read-only
% sandbox -ro / -bind /tmp/bin /tmp rc -c 'echo made >/tmp/new; ls /tmp'
hi
new
% cat /tmp/bin/new
made
```

The second program could write only in what it saw as `/tmp`, which was really `/tmp/bin`. A download you don't
trust can be fetched so: `sandbox -ro / -bind /home/downloads /tmp hget -o /tmp/file https://...`.

### USB sticks and other FAT disks

`fatfs` serves a FAT file system, as USB sticks and cameras have. A disk must be made writable first: Torch writes
no disk it wasn't told to. From fatfs(4):

<!-- unchecked: a real USB stick (fatfs(4)'s example); the fat_files and usb_disk cases test the same on virtual ones -->
```
% echo writable > /dev/sdU0/ctl
% fatfs /dev/sdU0/p1 /n/stick
% cat /n/stick/notes.txt
% unmount /n/stick
% rm /srv/fat.sdU0p1
```

On an installed system, `/n/boot` is the disk's own boot partition, served this way: the kernel, the boot image and
Limine's configuration are there.

## 11. Disks, archives and yesterday's files

### What's on the disk

On an installed system, `df` says how full Hearth is, and `#H/ctl` which partition it's on; `/n/boot` is the boot
partition:

<!-- unchecked: the sizes change with every build of the boot image -->
```
% df
file system             KB       used       free used
main                 88064      14356      73708  16%
```

<!-- transcript: guide_storage -->
```
% ls /n/boot
EFI/
boot/
% cat '#H/ctl'
attach main #S/sdC0/hearth
```

### Dividing up a disk

`disk/part` prints a disk's partition table, and changes it. A disk is read-only until its `ctl` is told otherwise, so
that comes first. Here `sdC1` is a second disk, of 32 MB, with something on it already:

<!-- transcript: disk_part -->
```
% disk/part sdC1 new
disk/part: sdC1: isn't empty: -f makes a new table all the same, and what's there is lost
% disk/part -f sdC1 new
disk/part: sdC1: writing sector 65503: disk is read-only
% echo writable >/dev/sdC1/ctl
% disk/part -f sdC1 new
```

**`new -f` loses what was on the disk**, and doesn't ask again. Then `add` makes partitions: a name, and a size, or all of the
largest free space if you give none:

<!-- transcript: disk_part -->
```
% disk/part sdC1 add esp 3000K
% disk/part sdC1 add main 16M
% disk/part -t data sdC1 add photos
% disk/part sdC1 | sed 1d
esp            3 MB         2048         8191  esp
main          16 MB         8192        40959  linux
photos        11 MB        40960        63487  data
```

(`sed 1d` leaves out the first line, which says what the disk is.) Each line has the partition's file in `/dev/sdC1`, its size,
its first and last sectors, and its type, which other systems go by and Torch doesn't. A new partition is empty space: `mkhearth
/dev/sdC1/main` puts Torch's file system on it, and `mkfat` one that any system reads. `del` takes a partition out,
and `name` calls it something else.

The disk Torch is running from can be changed too, while it runs: the partitions you don't touch aren't disturbed, and
the one your files are on can't be deleted. So if you left room when you installed (`inst -s`), `disk/part $rootdisk add ash`
makes a place for the snapshots below.

> **From Linux.** There's no session to `w`rite at the end, as in `fdisk`: each command changes the disk, and the kernel
> has read the new table by the time it returns. There's nothing like `partprobe`, and no reboot.

### Is a disk failing?

Disks keep count of what goes wrong with them, and can say so (it's called SMART). `disk/sd` prints a line for each disk, with
its health; given a disk's name, it prints more:

<!-- transcript: disk_sd -->
```
% disk/sd sdC1
model        QEMU HARDDISK
serial       QM00003
firmware     2.5+
size         32 MB, 65536 sectors of 512 bytes
write cache  on
health       good
temperature  31 C
used         1 hour, turned on 0 times
bad sectors  0 replaced, 0 waiting, 0 lost
```

`FAILING` in place of `good` means the disk itself expects to fail soon: copy what's on it now. But a disk can fail without ever having said so,
and `bad sectors` is often the earlier sign: any that aren't 0, and above all any that go up, mean it's time for a second
copy. Ash's snapshots, below, are one if the arena is on another disk.

`disk/sd -a sdC1` adds every count the disk keeps. It's safe to run on any disk: it only asks, and writes nothing. A USB stick or a virtual
machine's virtio disk doesn't keep track, and says `not known`.

### tar and gzip

`tar` keeps many files in one archive, in the format every system's `tar` reads; `z` compresses it with `gzip`:

<!-- transcript: guide_storage -->
```
% cd /home
% mkdir work
% echo first draft >work/essay
% tar czf /tmp/work.tgz work
% tar tzvf /tmp/work.tgz
drwx        0 2026-12-15 09:00 work/
-rw-       12 2026-12-15 09:00 work/essay
% mkdir /tmp/back; @{ cd /tmp/back; tar xzf /tmp/work.tgz }; cat /tmp/back/work/essay
first draft
```

`c` creates, `t` lists, `x` extracts (into the current directory), `v` says more, `f` names the archive. `gzip file`
and `gunzip file.gz` compress and uncompress single files.

### Ash: a snapshot every day

**Ash** keeps a snapshot of your files each day, in an *arena*: a file, or a partition of its own. A block that
didn't change since the last snapshot isn't stored again, so a day costs only what changed. Every snapshot is a
directory, `/n/ash/YEAR/MMDD/`, holding your files as they were.

Setting it up is three lines in `/adm/ash` and one command. `arena` says where the snapshots go, `tree` what is kept,
and `keep` how long:

<!-- transcript: guide_storage -->
```
% echo arena /adm/arena >/adm/ash; echo tree /home >>/adm/ash; echo keep daily 30, monthly all >>/adm/ash
% ash format
% ash snap
2026/1215: 2 files, 1 read, 4 new blocks
% ash serve
% ls /n/ash/2026
1215/
```

From then on, the machine does it: `cron` runs `ash snap` every day at 03:00 UTC, and `/lib/startup` runs `ash
serve` at each boot, so `/n/ash` is always there. `ash prune` removes the snapshots that `keep` doesn't keep; here
it would keep one a day for 30 days and one a month for ever.

> **New to this?** A *snapshot* is a copy of your files as they were at one moment. Because Ash only stores what
> changed, keeping one every day costs little space, and you can go back to any of them.

A day later (the example sets the clock forward a day), with the essay changed, then spoiled by mistake:

<!-- transcript: guide_storage -->
```
% echo second draft >work/essay
% ash snap
2026/1216: 2 files, 1 read, 4 new blocks
% ls /n/ash/2026
1215/
1216/
% echo oops >work/essay
% yesterday work/essay
/n/ash/2026/1216/home/work/essay
% yesterday -d work/essay
diff /n/ash/2026/1216/home/work/essay /home/work/essay
1c1
< second draft
---
> oops
% yesterday -c work/essay
% cat work/essay
second draft
% cat `{yesterday -n 1 work/essay}
first draft
% ash roots
2026/1215 torch /home: 2 files, 1 read
2026/1216 torch /home: 2 files, 1 read
```

`yesterday file` names the file in the newest snapshot; `-d` shows what has changed since, `-c` copies it back, and
`-n 7` looks a week back. The snapshots are ordinary read-only files: `cp`, `diff` and `cat` work on them.

`ash snap -r laptop` keeps this machine's snapshot on another machine it's paired with (section 15), so a phone's
files can be kept on a laptop's disk. ash(8) and yesterday(1) have the rest, and
[storage.md](../storage.md) how it works.

### cron

`cron` runs commands at their times, from two tables: `/lib/cron`, the system's, and `/adm/cron`, yours. A line is the
minute, hour, day of the month, month and day of the week (0 is Sunday), each a number, a range (`1-5`), `*`, or
`*/15` for every fifteenth; then the command:

<!-- transcript: guide_storage -->
```
% cat /lib/cron
# /lib/cron: the system's times (cron(8)); the owner's own go in /adm/cron.
# minute hour day-of-month month day-of-week command, in UTC
# the day's snapshot, where an arena is configured (ash(8))
0 3 * * * if(test -e /adm/ash) ash snap
```

The times are UTC, and a command doesn't run for times the machine was off: if it's off at 03:00, that day has no
snapshot.

## 12. Windows: Lantern

**Lantern** is Torch's window system, after Plan 9's rio. Type `lantern` at the console and the screen becomes a
desktop: a bar across the top, and one window running a shell. Everything you can do at the console works in a
window. To have it every time the machine starts, make the file `/adm/lantern` (`touch /adm/lantern`; the word
`nolantern` at boot skips it).

![Lantern: the bar, a shell, a clock, and a window labelled notes](../../tests/expected/guide_lantern.desk.png)

*The screen as the `guide_lantern` test leaves it: the bar, the first window's shell, a clock, and a window whose
label was changed to "notes" through its files. The bar and the clock were told a time, so that the picture stays
the same.*

The **bar** has **New** at the left (a new window running a shell), a button for each window by its label, and the
time (UTC) at the right. The current window's button is in ember and a hidden one's is dimmed. A click on a button
makes that window current and shows it, and a click on the current one's hides it.

| | |
|-|-|
| Left button | Makes a window current (keys go to it) and brings it to the top. Drag its title to move it, an edge or corner to resize it. A double click on the title maximizes it, or puts it back |
| The **×** at the right of a title | Deletes the window (its programs get the note `hangup`) |
| Right button, in a window's text | Editing: **Cut**, **Paste**, **Copy**, and **Send** (type the selection at the end, and Enter) |
| Right button, anywhere else | The window menu: **New** (then sweep out the window with any button; a click alone gives the usual size), **Resize**, **Move**, **Delete**, **Hide**, and the hidden windows by name. Escape gives up |
| Middle button, in a window's text | Editing too, as in rio |
| Super+Enter | A new window |
| Super+Tab, Super+Shift+Tab | The next window, and the one before; a hidden one is shown when it's reached |
| Super+C, Super+X, Super+V | Copy, Cut and Paste in the current window |
| Super+Up | Maximize the current window, or put it back |
| Super+Left, Super+Right | The left or the right half of the screen |
| Super+Down | Put it back as it was; if it's there already, hide it |
| Super+H, Super+Q | Hide it; delete it |
| Page Up, Page Down, the wheel | Look back through a window's text, and forward |

Super (the Windows key) is Lantern's, and Ctrl is the program's: Ctrl+C is still an interrupt in every window. In a
text window, drag with the left button to select (a double click selects a word, or a line near its end). Text
anywhere in the window can be changed, and what you type before a program reads it can be edited until it does.
Line editing and history (section 3) work in every window, each with its own history. A window closes when its
programs end; Lantern ends with its last window (the bar goes with it), and the console comes back. On a screen
wider than 2,400 pixels everything is drawn twice the size, or ask for that with `lantern -s 2`.

**Windows are files too.** Lantern is a file server, mounted at `/n/lantern`, with a directory for each window; and
inside a window, `/dev/win` is that window's own, and `/dev/cons` is its text. That's how every program writes in
its own window without knowing about windows. The bar is window 1, docked at the top, and the shell is window 2. A
script can make windows, read them and move them:

<!-- transcript: guide_lantern -->
```
% ls /n/lantern
1/
2/
ctl
kbd
mouse
new
snarf
stat
wait
% cat /n/lantern/1/ctl
size 1024 24
move 0 0
label bar
shown
dock top
% echo new -r 708 40 290 290 clock -t 1797329400 >/n/lantern/new
% echo new -r 16 476 640 250 'echo hello from window 4; cat /dev/win/ctl; cat' >/n/lantern/new
```

`new` makes a window at `-r x y width height` running a command (`rc -i` if none is given). Window 3 is the clock
(told a time, so it stands still for the picture); window 4 prints its own `ctl`:

<!-- transcript: guide_lantern -->
```
% cat /n/lantern/4/text
hello from window 4
size 640 250
move 16 476
label 'echo hello from window 4; cat /dev/win/ctl; cat'
shown
current
% echo label notes >/n/lantern/4/ctl
% cat /n/lantern/4/label; echo
notes
```

| `/n/lantern/N/` | |
|-|-|
| `ctl` | Read: its size, place, label, whether it's shown, and whether it's current, maximized, docked or wants attention. Written: `size w h`, `move x y`, `label text`, `hidden`, `shown`, `current`, `top`, `bottom`, `max`, `left`, `right`, `restore`, `dock top`, `dock bottom` or `dock none`, `attention`, `delete` |
| `label` | Its title |
| `text` | Everything it has shown, what has scrolled away too |
| `wait` | A read waits for something to happen to it, and says what |

`/n/lantern/wait` is every window's `wait` at once, each line led by the window's number (`4 new`, `4 label notes`,
`4 deleted`): a script that reacts to windows coming and going reads it. `/n/lantern/ctl` says the screen's size and
the room the bar leaves. `/n/lantern/kbd` and `/n/lantern/mouse` take lines as if from the keyboard and mouse, so a
script can type and click.

**Programs for windows**: `window [-r x y w h] [-hide] [cmd ...]` makes a window (it's a line written to
`/n/lantern/new`), `bar` is the bar, and `tile &` keeps the windows side by side, one large on the left and the rest
stacked on the right (`tile -c`: in columns); a window you move by hand is left alone till Super+Up puts it back, and
`kill`ing `tile` leaves them where they are. When `/adm/lantern` has something in it, Lantern runs it instead of
`/lib/lantern/start` (the bar and a shell), so a start-up of your own looks like:

```
window -dock top bar
window -r 0 24 683 700
window -r 683 24 683 700 'cat /dev/kmesg'
tile &
```

`screenshot file.png` saves the screen, or one window of it with `-w N`. `img picture.png` shows a picture in a
window. lantern(1), window(1) and lantern(4) have the rest.

## 13. The machine, through files

Since devices are files, you reach most of the hardware from the shell.

<!-- transcript: guide_machine -->
```
% cat /dev/bootargs; echo
root=rom nonet
% cat /dev/sysname; echo
torch
% echo laptop >/dev/sysname
% cat /dev/sysname; echo
laptop
```

| `/dev/` | |
|-|-|
| `cons`, `consctl` | The console; `consctl` takes `rawon` (each key at once, unechoed), `echo off`, `history off` |
| `time`, `nsec` | The time, in seconds since 1970 (and more); writing seconds sets the clock |
| `sysname` | The machine's name: write one to change it (section 15 says why you'd want to) |
| `bootargs` | The kernel's command line |
| `random`, `null`, `zero` | Random bytes; nothing; zeros |
| `kmesg` | What the kernel has printed since it started: Linux's `dmesg` |
| `sysstat` | What each CPU has been doing, and memory |
| `drivers` | The devices and drivers |
| `fb`, `fbctl` | The screen's pixels and its mode |
| `mouse`, `kbd` | The mouse and the keys, as events |
| `audio`, `audioctl` | Sound |
| `pci`, `power`, `cputype`, `cpus` | The machine's PCI devices, its power, what its CPUs are and which of them run |
| `sdC0/`... | The disks: `ctl`, `data`, a file per partition, and `identify` and `smart`, what the disk says of itself |
| `usb/` | USB devices |

**Control files read back as commands.** Every `ctl` file, read, gives the text that, written back, makes things as
they are now; a line starting `#` is only information. So saving a setting is `cat ctl >file`, and restoring it is
`cat file >ctl`:

<!-- transcript: guide_machine -->
```
% cat /dev/consctl
rawoff
echo on
history on
% cat /dev/fbctl
mode 1280 800 32 x8r8g8b8
stride 5120
unblank
# driver bochs, which can change the mode
...
% cat /net/ipifc/0/ctl
bind loopback
add 127.0.0.1 255.0.0.0
mtu 16384
```

`echo mode 1024 768 32 >/dev/fbctl` changes the screen's mode where the driver can. And a control file that's
written something it doesn't know says so; `help` makes it list what it takes:

<!-- transcript: guide_machine -->
```
% echo frob >/dev/power
echo: write error: unknown control message: frob
% echo help >/dev/power; cat /dev/power
off
reboot
```

### Power and the battery

On a laptop, `power` (or `cat /dev/power`) says what the firmware knows of the adapter, the battery and the lid,
from platform(3):

<!-- unchecked: a laptop's battery; QEMU has none -->
```
% cat /dev/power
# ac on
# battery 64 charging 1h05m holds 13%
# capacity mWh design 55080 full 7398 now 4734 rate 9150
# lid open
```

The power button turns the machine off cleanly, as `exit` does. A laptop's backlight is `/dev/backlight`.

### Hardware

`sysinfo` says what there is in a few lines, and `cpuinfo` more of the CPUs:

<!-- unchecked: a machine's own; this is QEMU with 4 CPUs -->
```
% sysinfo
name     torch
up       0:00:00
cpu      4 of 4, QEMU Virtual CPU version 2.5+, 3393 MHz
memory   993 MB, 987 free, 7 promised of 869
root     the boot image, in memory
disk     sdC0, QEMU HARDDISK, 64 MB: p1
screen   1280x800, 32 bits
net      ether0, 10.0.2.15
% cpuinfo
QEMU Virtual CPU version 2.5+
type x86_64 AuthenticAMD family 15 model 107 stepping 1
mhz 3394
features sse3 cx16 nx svm virtual
cpu 0 id 0 busy 8%
cpu 1 id 1 busy 9%
cpu 2 id 2 busy 5%
cpu 3 id 3 busy 0%
```

`sysinfo` is a script (`cat /bin/sysinfo`): each line is made from a file you can read yourself. "Promised" is the
memory Torch has set aside for programs, whether they've used it yet or not, of what it may (section 8, "Limits, and
running out").

`pci` lists the PCI devices, and which driver has each; `usb/probe` what's plugged into USB:

<!-- transcript: guide_machine -->
```
% pci
0.0.0 06.00.00 8086/29c0  host bridge
0.1.0 03.00.00 1234/1111  vga  bochs
0.2.0 02.00.00 8086/10d3  ethernet
0.31.0 06.01.00 8086/2918  isa bridge
0.31.2 01.06.01 8086/2922  sata  irq msi  ahci
0.31.3 0c.05.00 8086/2930  smbus
```

USB keyboards, mice, disks and Ethernet adapters work as they're plugged in and out: `/lib/startup` starts their
drivers.

### Sound

`play` plays WAV files, through `/dev/audio`; `/dev/audioctl` has the rate and the volume (0 to 100). This is from
the `audio_hda` test, on QEMU's Intel HD Audio:

<!-- transcript: audio_hda -->
```
% {read; read} </dev/audioctl
rate 44100
volume 70
% echo volume 100 >/dev/audioctl
% play /lib/sound/bell.wav /lib/sound/bell.wav
```

## 14. The network

With a network card and a cable (or a virtual machine's network), `/lib/startup` starts the network by itself: it
asks the network for an address (DHCP), and starts `dns` and `cs`, which turn names into addresses, and `timesync`,
which sets the clock. The word `nonet` at boot stops it. There's no Wi-Fi.

The network is files in `/net`. What it was given reads as text:

<!-- transcript: guide_net -->
```
% ipconfig -w
% cat /net/ndb
ip=10.0.2.15 ipmask=255.255.255.0 ipgw=10.0.2.2
	dns=10.0.2.3
% cat /net/ipifc/1/ctl
bind ether /net/ether0
add 10.0.2.15 255.255.255.0
mtu 1500
% ping -n 2 -q 10.0.2.2
sent 2 received 2
% ndbq tcp!10.0.2.2!http
/net/tcp/clone 10.0.2.2!80
```

(`ipconfig -w` waits until the address has come. In QEMU, 10.0.2.2 is the host.)

An **address** in Torch is written `network!machine!service`: `tcp!example.com!http`, or `example.com!80`, since
`tcp` is assumed. `ndbq` shows what one becomes.

### Getting things

`hget` gets a web page, by HTTP or HTTPS. HTTPS checks the server's certificate against Mozilla's list of
authorities, in `/lib/tls/roots`. Torch speaks TLS 1.2 only: a server that speaks nothing older than 1.3 refuses it.

<!-- unchecked: the real internet; the net_http and net_https cases test hget against servers of their own -->
```
% hget https://example.com/ | wc -l
% hget -o /tmp/file.tar http://10.0.2.2:8000/file.tar
```

### Making a service

`listen` runs a command for each call to a port, with the call as its input and output; `dial` calls an address and
connects it to a command, or to your own input and output. Here Torch serves a web page to itself (`awk` writes the
`\r\n` that HTTP's lines end in), then a service that answers a line:

<!-- transcript: guide_net -->
```
% listen -b tcp!*!8080 awk 'BEGIN { printf "HTTP/1.0 200 OK\r\n\r\nhello from Torch\n" }'
% hget http://127.0.0.1:8080/
hello from Torch
% listen -b tcp!*!7000 rc -c 'l=`{read}; echo you said: $l'
% echo hello there | dial 127.0.0.1!7000
you said: hello there
% netstat | awk '/Listen/'
tcp  0    Listen        0.0.0.0!8080           0.0.0.0!0
tcp  1    Listen        0.0.0.0!7000           0.0.0.0!0
% kill listen
% hget http://127.0.0.1:8080/
hget: 127.0.0.1: connection refused
```

`call address` is a raw terminal on a connection (Unix's `telnet` or `nc`), `tlsclient` the same over TLS (`openssl
s_client`), `snoopy` shows packets as they pass (`tcpdump`), and `netstat -i` the interfaces. network.md has how it
all works; there's no IPv6 yet.

> **From Linux.** `ip addr` is `cat /net/ipifc/*/ctl`; `ip route` is `cat /net/iproute`; `/etc/resolv.conf` and
> `/etc/hosts` are `/net/ndb` and `/lib/ndb/local`. A program makes a connection by writing to `/net/tcp/clone`'s
> files, not with sockets; libc's `dial` does it for C programs.

## 15. Your other machines

Torch is meant for someone with several machines (a laptop, a phone, an old desktop) to use them as one: each can
mount another's files, and run commands on another with this one's keyboard and screen. Links between your
machines are encrypted and authenticated with keys they exchanged when you **paired** them, once.

| | |
|-|-|
| `tinderbox` | Holds this machine's key, and those of the machines it's paired with, in `/adm/keys`. Started at boot on an installed system with a network card; on the live system it works, but forgets everything at shutdown |
| `pair` | Introduces two of your machines, once |
| `import machine /path /n/where` | Mounts a tree of another machine's here |
| `carry machine [command]` | Runs a command, or a shell, on another machine, with this terminal |
| `seal`, `export` | The other end: started for you by `listen` at boot |

### Naming the machine

Each machine needs its own name, which the others will call it by: write it to `/dev/sysname` **before** `tinderbox`
starts. Nothing keeps the name between boots yet, so on an installed system add a line at the top of `/lib/startup`:
`echo laptop >/dev/sysname`.

### Pairing

Run `pair` on both machines: on one with nothing after it, and it waits; on the other with the first one's address.
Each shows six digits. If they're the same on both, no one in between has interfered: answer `yes` on each. From
pair(1):

<!-- unchecked: the digits differ every time; the pair_two and guide_pair cases pair two machines -->
```
% pair
waiting for the other machine's call
```
<!-- unchecked: the other machine, as pair(1) shows it -->
```
% pair 192.168.1.20
the other machine calls itself laptop
both must show the digits 284113
the same on both? yes
paired with laptop
```

### Using another machine

Here two virtual machines, named `laptop` and `phone`, are paired, and this is the laptop. Machines don't yet find
each other on the network by themselves, so `-h` gives the other's address:

<!-- transcript: guide_pair -->
```
% pair -l | awk '{ print $1, $3 }'
phone default
% mkdir /tmp/phone
% import -h 10.0.9.2 phone /dev /tmp/phone
% cat /tmp/phone/sysname; echo
phone
% unmount /tmp/phone
% carry -h 10.0.9.2 phone cat /dev/sysname; echo
phone
% carry -h 10.0.9.2 phone rc -c 'echo hello from $peer, at `{cat /dev/sysname}'
hello from laptop, at phone
% carry -h 10.0.9.2 phone
% echo typed at `{cat /mnt/term/dev/sysname}, run at `{cat /dev/sysname}
typed at laptop, run at phone
% exit
% pair -d phone
% import -h 10.0.9.2 phone /dev /tmp/phone
import: phone: not a paired machine
```

`import` mounted the phone's `/dev` on the laptop. `carry` ran a command on the phone, and then a shell, typed at
here: over there, the laptop's own files are at `/mnt/term`, and `$peer` is the machine that carried the command.
Ctrl+C typed here interrupts the command there. `pair -d` forgets a machine, and its calls are refused from then on.

**What a paired machine may see** is set by an *export profile*, `/lib/export/default` unless `pair -p` chose another:
a list of `bind` lines like `/lib/namespace`. It shares the devices and processes, and not your files: to share
`/home` too, take the `#` off its last line, `bind -c '#H/main/home' /home`. `/adm`, where the keys are, is never
shared. `/lib/export/backup` shares nothing of this machine, for one that only sends its snapshots here (`ash snap
-r`, section 11).

## 16. Writing programs

Torch has a C compiler of its own, the last milestone's (N14) first half. Its three passes are each a program:
`cpp` (Plan 9's preprocessor) follows the `#include`s and expands the macros, `cproc-qbe` (cproc's compiler) turns C
into QBE's intermediate language, and `qbe` turns that into assembly, for this machine or, with `-t arm64` or `-t
amd64_sysv`, for the other. They work in a pipe:

<!-- transcript: guide_cc -->
```
% echo '#define TWICE(x) (2 * (x))' >twice.c
% echo 'int twice(int x) { return TWICE(x); }' >>twice.c
% cpp -P twice.c

int twice(int x) { return(2 * (x)); }
% cpp twice.c | cproc-qbe
export
function w $twice(w %.1) {
@start.1
	%.2 =l alloc4 4
	storew %.1, %.2
@body.2
	%.3 =w loadw %.2
	%.4 =w mul 2, %.3
	ret %.4
}
% cpp twice.c | cproc-qbe | qbe
.text
.balign 16
.globl twice
twice:
	endbr64
	imull $2, %edi, %eax
	ret
...
```

A mistake is a message with the file, line and column. A pipe's `$status` is each program's, joined by `|`: here
`cpp`'s was empty (it succeeded) and `cproc-qbe`'s 1.

<!-- transcript: guide_cc -->
```
% echo 'int f(void) { return y; }' >bad.c
% cpp bad.c | cproc-qbe; echo $status
/tmp/bad.c:1:22: error: undeclared identifier: y
|1
```

`cproc` runs the passes for you, as `cc` does elsewhere. `-S` stops at assembly, in a file named after the C file
with `.s` in place of `.c`; `-E` stops after the preprocessor, and `-emit-qbe` after the compiler:

<!-- transcript: guide_cc -->
```
% cproc -S twice.c
% cat twice.s
.text
.balign 16
.globl twice
twice:
	endbr64
	imull $2, %edi, %eax
	ret
...
```

Its headers are in `/sys/include`: Torch's own, `u.h` and `libc.h` and the libraries', and in `/sys/include/ape`
C's and POSIX's (`stdio.h`, `string.h`, `stdint.h`...), which it looks in first, so a program written for another
system's C compiles as it is. `cproc -v` shows each pass it runs. cproc(1) says the rest.

The C is C11's and most of C23's, without inline assembly, atomic or complex types. `long double` is `double`,
since QBE has nothing wider; the libraries in `/$objtype/lib` were compiled by clang, whose is wider, so print a
`long double` as a `double` (`printf("%g", (double)x)`), not with `%Lg`. cproc-qbe(1) has the details.

`cproc -c` goes one step further, to an object file, `twice.o`: it runs `as`, Torch's assembler, on what `qbe`
wrote. `as` can be run by itself too, on a file or, given `-`, on what's piped to it:

<!-- transcript: guide_as -->
```
% cproc -c twice.c; ls twice.*
twice.c
twice.o
twice.s
% as -o t2.o twice.s; cmp t2.o twice.o && echo the same
the same
% echo 'addq %eax, %rbx' | as -t x86_64 -o bad.o -
as: -:1: addq: registers of 8 and 4 bytes
% echo 'add x0, x1, #4097' | as -t arm64 -o bad.o -
as: -:1: add: 4097 doesn't fit in 12 bits
```

It takes the syntax that GNU's and LLVM's assemblers take, AT&T's for x86-64 and Arm's for AArch64, and each
object it makes is the same, byte for byte, as LLVM's assembler makes of the same source; as(1) lists what it
knows. It assembles the machine's own instructions unless told another's: `-t x86_64` or `-t arm64` makes
either machine's objects on either machine.

`cproc -o` goes all the way, to a program: `ld`, Torch's linker, joins the objects with `start.o` (where a program
starts) and the libraries, from `/x86_64/lib` (`/arm64/lib` on an AArch64 machine; `$objtype` says which). Without
`-o` the program is `a.out`. A program written for C anywhere, with `main` and `printf`, is linked against ape,
the POSIX layer the ports use (the end of this section), so `main`'s return is its exit status:

<!-- transcript: guide_cc -->
```
% echo '#include <stdio.h>' >hello.c
% echo 'int main(int argc, char **argv) { printf("hello, %s\n", argc > 1 ? argv[1] : "world"); return 0; }' >>hello.c
% cproc -o hello hello.c
% ./hello; ./hello Torch
hello, world
hello, Torch
```

One in Torch's own style (`u.h`, `libc.h`, `void main` and `exits`, as below) is compiled and linked the same way:

<!-- transcript: guide_cc -->
```
% echo '#include <u.h>' >args.c
% echo '#include <libc.h>' >>args.c
% echo 'void main(int argc, char **argv) { print("%d arguments\n", argc - 1); exits(argc > 1 ? nil : "none"); }' >>args.c
% cproc -o args args.c
% ./args a b
2 arguments
% ./args; echo $status
0 arguments
none
```

Torch's other libraries (`bio`, `regexp`, `thread`, `ip`, `gfx`...: section 2 of the manual) are named with `-l`,
after the files that use them: `-l regexp` is `/x86_64/lib/libregexp.a`.

<!-- transcript: guide_cc -->
```
% echo '#include <u.h>' >match.c
% echo '#include <libc.h>' >>match.c
% echo '#include <regexp.h>' >>match.c
% echo 'void main(int argc, char **argv) { USED(argc); print("%s\n", regexec(regcomp(argv[1]), argv[2], nil, 0) ? "yes" : "no"); exits(nil); }' >>match.c
% cproc -o match match.c -l regexp
% ./match 'h.*o' hello
yes
% ./match '^o' hello
no
```

A symbol that no object or library defines is named with the object and the place that wants it, and no
program is made. `ld` can be run by itself too (`cproc -v` shows how cproc runs it); like `as`, it makes the same
program, byte for byte, as LLVM's linker does of the same objects. `cproc -s` (or `ld -s`) leaves out the symbol
table, and the debugging information of objects that have some. ld(1) says the rest.

A library of your own is an archive of objects, made by `ar rcs` (`ar t` lists one) and named to `cproc` or `ld`
like any other file; the linker takes from it only the objects something wants. ar(1) has the rest. `nm` lists the
symbols of an object, a program or a library: each one's address, a letter for what it is (`T` code, `D` data, `B`
data that starts as zeros, `U` wanted from elsewhere; a small letter if only its own file sees it), and its name.
`nm -u` shows only what an object wants from others, `nm -n` sorts by address; nm(1) has the letters.

<!-- transcript: guide_cc -->
```
% echo 'int twice(int x) { return 2 * x; }' >twice.c
% echo 'int half(int x) { return x / 2; }' >half.c
% cproc -c twice.c half.c
% ar rcs libsum.a twice.o half.o
% ar t libsum.a
twice.o
half.o
% nm libsum.a

twice.o:
0000000000000000 T twice

half.o:
0000000000000000 T half
% echo '#include <stdio.h>' >sum.c
% echo 'int twice(int); int half(int);' >>sum.c
% echo 'int main(void) { printf("%d %d\n", twice(21), half(21)); return 0; }' >>sum.c
% cproc -c sum.c
% nm -u sum.o
                 U half
                 U printf
                 U twice
% cproc -o sum sum.c libsum.a
% ./sum
42 10
```

> **From Linux**: there are no shared libraries, so every program is static and `-l` takes a library's archive;
> there's no `-lm` to remember, since `cproc` always links libm (and ape and libc). A missing library is said when
> linking, not when compiling: `-l` is the linker's.

Torch's own programs and libraries can be compiled on Torch with these tools: a test (`cc_rebuild`) builds all of
them again from their source, with a script the host writes from its build, and each comes out the same, byte for
byte, as the host's build of it with the same compiler (on an AArch64 machine, all but nine of libm's objects, where
a NaN QBE works out while compiling comes out positive, as AArch64 makes it, and the host's x86-64 makes it
negative). So does Torch's kernel: its objects compiled, linked by `ld -k` (the kernel's layout, where `ld` alone
makes a program's), its table of functions for a panic's backtrace made from that by `nm -n` and an awk program,
and linked again with it, the same bytes as the host's build with the same compiler on both machines; a second
test (`cc_kernel`) boots that kernel. `make` does the same with no script, below.

### make

`make` runs the compiler for you, and only on what has changed. A program that's one file needs nothing more than its
name:

<!-- transcript: guide_make -->
```
% echo '#include <stdio.h>' >hi.c
% echo 'int main(void) { printf("hi\n"); return 0; }' >>hi.c
% make hi
cproc    -o hi hi.c 
% ./hi
hi
```

For more than one file, a file called `makefile` says what's made from what. This one is for a program of two files
that share a header:

<!-- transcript: guide_make -->
```
% echo 'int twice(int);' >num.h
% echo '#include "num.h"' >twice.c
% echo 'int twice(int x) { return 2 * x; }' >>twice.c
% echo '#include <stdio.h>' >sum.c
% echo '#include "num.h"' >>sum.c
% echo 'int main(void) { printf("%d\n", twice(21)); return 0; }' >>sum.c
% echo 'CFLAGS = -MMD -MP' >makefile
% echo 'sum: sum.o twice.o' >>makefile
% echo 'clean: ; rm -f sum sum.o twice.o' >>makefile
% echo '-include sum.d twice.d' >>makefile
% make
cproc  -MMD -MP -c -o sum.o sum.c
cproc  -MMD -MP -c -o twice.o twice.c
cproc  -o sum sum.o twice.o 
% ./sum
42
% make
make: sum is up to date
```

`sum: sum.o twice.o` says the program is made from two objects, and `make` knows for itself how an object is made from
a C file, and a program from objects. Lines of your own go under such a line, each beginning with a tab, or after a
`;` as `clean`'s does. Everything had to be made the first time, and nothing the second.

`-MMD` has `cproc` write what it read beside each object, in `make`'s language, and the last line has `make` read
that. So when the header changes, what includes it is made again:

<!-- transcript: guide_make -->
```
% cat twice.d
twice.o: twice.c \
  num.h
num.h:
% sleep 2; echo 'int half(int);' >>num.h
% make
cproc  -MMD -MP -c -o sum.o sum.c
cproc  -MMD -MP -c -o twice.o twice.c
cproc  -o sum sum.o twice.o 
% make -n clean
rm -f sum sum.o twice.o
```

`-n` says what would be run and runs none of it. `-j` runs several commands at once, as many as there are CPUs, and
`-k` goes on past what can't be made. A command that fails, or that you stop with `^C`, has its target removed, so
that half a file is never taken for a whole one. make(1) has the rest.

> **From Linux**: it's GNU make's language, but each line of a recipe is run by rc, not `sh`, so quote with `'`.
> What GNU make has and this one hasn't (`define`, `eval`, `vpath`, `::` rules) is an error that says so. Dates are in
> whole seconds, so a file changed within the second its target was made in isn't seen to be newer.

Torch builds itself this way. Its source isn't in the system, but the build that made your Torch made it too, in one
file, `build/x86_64/src.tar`. Bring that over (by `/n/host`, below, or a USB stick) and:

<!-- unchecked: the source is the host's to give, and it takes a while -->
```
% cd /tmp
% tar xf /n/host/src.tar
% cd torch
% make -j
```

It needs a gigabyte or two of memory, since `/tmp` is memory. The kernel is then `build/x86_64/torch`, the programs are in
`build/x86_64/root/bin`, and each is what the host makes of the same source with the same compiler, byte for byte
(the test `make_torch`; on an AArch64 machine all but libm, as above). Making an image of them is still the host's work.

### Ember

Ember is the language of Flare, the 16-bit machine Torch was first written for, made again for these machines
([ember.md](../ember.md), and `/sys/doc/ember.md` on Torch, is the whole of it). It's C's grammar with less in it: integers and pointers but no floating point, structs, unions and
bit-fields laid out as C lays them out, and functions called as C calls them, so a program can be part C. `byte` is
C's `char`, and unsigned; `uint`, `ushort`, `sbyte` and `ulong` are names of their own; `min`, `max` and `abs` are
built in. A program includes Torch's headers as a C program does, and `ec` compiles it: it runs `cpp`, its own
compiler, `qbe`, `as` and `ld`, and the program is named after the file. Here's `twice.em`:

```c
#include <u.h>
#include <libc.h>
int twice(int n) { return 2*n; }
void main(int argc, byte **argv) {
    for(int i = 1; i < argc; i++)
        print("%s twice is %d\n", argv[i], twice(atoi(argv[i])));
    exits(nil);
}
```

<!-- transcript: guide_ember -->
```
% ec twice.em
% ./twice 4 21
4 twice is 8
21 twice is 42
```

A `byte` goes from 255 to 0, as an unsigned character does; `max` needs no header:

<!-- transcript: guide_ember -->
```
% echo 'int print(byte*, ...);' >bytes.em
% echo 'void main() { byte b = 255; b++; print("%d %d\n", b, max(-3, 2)); }' >>bytes.em
% ec bytes.em; ./bytes
0 2
```

A mistake is the file, the line and what's wrong; after ten, `ec` stops. Its status says how many it found, and
nothing is made. `ec -v` shows each pass it runs (`/tmp/ec.N...` are its files on the way, taken away after):

<!-- transcript: guide_ember -->
```
% echo 'int f(int n) { return n + m; }' >bad.em
% ec bad.em; echo $status
/tmp/bad.em:1: m isn't declared
1 error
% ec -v twice.em >[2=1] | awk '{ gsub(/ec\.[0-9]+\./, "ec.N."); print }'
cpp -+ -D__EMBER__=3 -D__torch__ -D__x86_64__ -D__amd64__ -D__LP64__ -I/x86_64/include -o /tmp/ec.N.0.i twice.em
qbe -t amd64_sysv -o /tmp/ec.N.3.s /tmp/ec.N.1.qbe
as -t x86_64 -o /tmp/ec.N.4.o /tmp/ec.N.3.s
ld -o twice /x86_64/lib/start.o /tmp/ec.N.4.o -l c
```

`-S`, `-c` and `-o` mean what they do to cproc; `-l gfx` links a library, here libgfx, for a window. What `ec` makes
goes in the current directory, so work in `/tmp` or your home: `/` on the live system can't be written.
`/sys/src/ember/life.em` is Conway's Life in a window of Lantern's (section 12): typed in a window's shell,
`cd /tmp; ec -l gfx /sys/src/ember/life.em && ./life` takes the window over. A click changes a cell, space runs it and
stops it, `n` is one generation, `c` clears it, and `q` or Delete ends it, printing the generation and how many cells
are alive; a cell's colour says how long it has lived. A test types the whole of it, key by key, into a window of
Lantern's, builds it there and plays two generations:

![Life after two generations, its blinker made a plus by two clicks](../../tests/expected/ec_life.life.png)

A function marked `naked` is nothing but its assembly, for system-call stubs and the like, and `asm("...")` outside
functions is assembly of its own; ember.md says how. The programs in `/sys/src/ember/test` each check a part of the
language. ec(1) says the rest.

> **From C**: `char` is unsigned, on both machines (write `byte`; `char` is there for C's headers); `const int N = 4;`
> is a name for the number, usable where a constant is wanted (an array's length, a `case`), and `const` means
> nothing anywhere else. There are no `float`s, `volatile`, `inline`, `register`, `restrict`, compound literals,
> designated initializers, variable-length arrays, old-style definitions or wide strings, and no struct passed to
> `...` or made by `?:`; `asm` goes only in a `naked` function or outside functions. There are no warnings, and only
> the first error on a line is said. Returning a number from `main` doesn't fail the program: `exits("why")` does.

Meanwhile:

**On Torch**, write scripts in rc (section 5), awk or Lua (section 6), or C or Ember as above. Lua is a complete language,
with files (`io.open`), other programs (`io.popen`, `os.execute`) and its whole standard library.

**On the host**, Torch's own programs are C, built with Torch's libraries. A program is a file `cmd/NAME.c` in the source tree
(or a directory `cmd/NAME/` of them), and `mingw32-make` builds it into the next image's `/bin`. Here's
`cmd/hello.c`, the first program Torch ran:

```c
#include <u.h>
#include <libc.h>

/* hello: the first program; it says so, with its arguments and pid as Tos has them */
void
main(int argc, char **argv)
{
	print("hello, world\n");
	for(int i = 0; i < argc; i++)
		print("argv[%d] %s\n", i, argv[i]);
	exits(nil);
}
```

<!-- transcript: guide_look -->
```
% hello one two
hello, world
argv[0] hello
argv[1] one
argv[2] two
```

It's Plan 9's style: `u.h` and `libc.h`, `print` for output, and `exits` to end, with `nil` for success or the
reason for failure, which becomes the shell's `$status`. Errors are text: `%r` in a `print` is the last one. The
libraries' manual pages are section 2 (`/sys/man/2`), and [userland.md](../userland.md) describes them.

**To try a program without making a new image**, `mingw32-make run DEVHOST=1` serves the host's `build/share/`
directory to Torch at `/n/host`: copy `build/x86_64/root/bin/NAME` there and run `/n/host/NAME`.

**Programs from elsewhere** are built against `ape`, a POSIX layer over Torch's library, with no changes to their
source: that's how awk, Lua, `qbe`, `cproc-qbe` and `cproc` came. ape(2) says what it has; it has no `mmap`, sockets or `select`
yet.

## 17. How Torch differs, for Linux users

Torch isn't Linux, and won't run Linux programs: a program must be built for Torch. What it keeps of Unix is the
shape (files, processes, a shell, pipes, small programs that do one thing); what it changes, it changes on purpose.
[design.md](../design.md) gives the reasons.

| On Linux | On Torch |
|-|-|
| Users, groups, `root`, `sudo` | One owner, no names or passwords, nothing to escalate to. `login` is only a shell on a serial line. Programs are confined by namespace: `sandbox` |
| `/etc` | `/lib` (the system's, from the boot image) and `/adm` (your settings) |
| systemd, `/etc/init.d` | `/lib/startup`, one rc script |
| `crontab -e` | Edit `/adm/cron` |
| `mount /dev/sdb1 /mnt` | `fatfs /dev/sdU0/p1 /n/stick` (FAT); `mount` is for 9P servers |
| `mount --bind`, overlayfs, `unshare`, containers | `bind`, unions, `@{ }`, `sandbox` |
| `ln -s` | `bind` |
| `$PATH` | `bind -a mybin /bin` |
| `export VAR` | Nothing to do: every variable is in `/env` |
| `~/.bashrc` | `/home/lib/profile` |
| `2>&1`, `$?` | `>[2=1]`, `$status` (text) |
| `kill -9`, signals, `trap` | `kill` (always final), notes (`/proc/N/note`), `killtree` |
| `ulimit`, cgroups | `/proc/N/ctl`: `limit procs`, `limit fds`, `limit mem`, for a whole tree |
| The OOM killer | None: memory is never overcommitted; the call that asks is refused |
| `ioctl` | `ctl` files, which read back as the commands that set them |
| `dmesg` | `cat /dev/kmesg` |
| `lspci`, `lsusb`, `lsblk` | `pci`, `usb/probe`, `inst` (no arguments) |
| `fdisk`, `parted` | `disk/part`: one change a command, made at once (section 11) |
| `smartctl`, `hdparm -I` | `disk/sd`: `disk/sd -a sdC0` for all of it (section 11) |
| `top`, `free` | `ps`, `sysinfo`, `cat /dev/sysstat` |
| `lscpu`, `uname -a`, `uptime` | `cpuinfo`, `sysinfo` |
| `pkill` | `kill name`; `slay name` to look first |
| `ip addr`, `ip route` | `cat /net/ipifc/*/ctl`, `cat /net/iproute` |
| `dhclient` | `ipconfig` |
| `nslookup`, `dig` | `ndbq -d name` |
| `curl`, `wget` | `hget` |
| `nc`, `telnet` | `dial`, `call`; `listen` for a server |
| `tcpdump` | `snoopy` |
| `ssh machine` | `carry machine` |
| `sshfs`, NFS, `scp` | `import machine /path /n/where`, then `cp` |
| `rsync` backups, btrfs or ZFS snapshots | Ash: `/adm/ash`, `/n/ash`, `yesterday` |
| `find` | `walk` |
| `grep -r word dir` | ``grep word `{walk -f dir}`` |
| `sed -i` | `sed ... f >t; mv t f` |
| `hexdump`, `xxd`, `od` | `xd` |
| `vi`, `nano` | `ed`; text in Lantern's windows can be edited in place |
| `man ls`, `man 1 ls` | The same (`man -w ls` for the page's file) |
| `python`, `perl` | `lua`, `awk` |
| `gcc`, `cc` | `cproc` (section 16): `cproc -o prog prog.c`, static programs, `-l` for Torch's libraries |
| `make` | `make` (section 16): GNU make's language, or most of it, with rc for the recipes |
| `shutdown -h now`, `reboot` | `exit` at the console, `power off`, `power reboot` |

### What Torch doesn't have, on purpose

- **Symbolic and hard links**: `bind` does what they did, per process.
- **Signals, `ioctl`, `setuid`, shared libraries**: notes, `ctl` files, nothing to be set to, and static programs.
- **Overcommitted memory**: a program that can't have memory is told so when it asks.
- **Users**: a machine is one person's. Two people have a Torch each, and `carry` between them.
- **Escape sequences on the console**: full-screen programs use Lantern's windows.

### What it doesn't have yet

Making an image of Torch on Torch (its programs and kernel it can make: section 16); time zones (everything is UTC); keyboard layouts other than
the US one; USB serial adapters; machines finding each other on the network; IPv6; TLS 1.3; NVMe disks;
Wi-Fi. [roadmap.md](../roadmap.md) and [the log](../log.md) say what's next.

## 18. Quick reference

```
ls [-lpd] [dir]        list               cd [dir]          change directory   pwd       where am I
cat files              print              cp [-r] a b       copy               mv a b    rename/move
mkdir [-p] dir         make dir           rm [-rf] f        remove             touch f   make empty / redate
chmod +w|-w|+x|+a f    permissions        cmp a b           compare            diff a b  differences
wc [-lwc]              count              walk [-df] dir    find names         du, df    space used
awk 'prog' [files]     text by pattern    lua [-e 'prog']   scripts            ed file   edit a file
echo text              print              read              one line           test ...  ask, for if
ps                     processes          kill pid|name     end one            sleep n   wait n seconds
date [-n]              the time (UTC)     whatis name       what is it         exit      leave (and stop)
cal [month] [year]     a calendar         time cmd          how long it took   slay n    print kills
sysinfo, cpuinfo       the machine        mtime files       times, as numbers  newns     a fresh namespace
ns                     show namespace     bind [-abc] n o   attach n at o      unmount   detach
ramfs [-s name]        memory files       mount srv dir     attach a server    sandbox   confine a command
tar c|t|x[vz][f a]     archives           gzip, gunzip      compress           inst      install
disk/part disk         partitions         disk/sd [disk]    is it failing?
ash snap, ash serve    snapshots          yesterday [-dc]   yesterday's file   lantern   windows
login eia1 [b9600]     a shell on a serial line
hget url               fetch a page       dial, listen      connect, serve     ping      is it there?
pair, import, carry    your other machines                  power off|reboot   stop or restart

a | b   pipe        a; b   sequence       a &   background ($apid)     < f   > f   >> f   redirect
'..'    quote       $x     variable       $#x   count    $x(2)   element         x=(a b c)   a list
$status (empty = ok)       `{cmd}  output as words        >[2] f   >[2=1]   errors elsewhere
<<end   the lines up to end, as input       <{cmd}   >{cmd}   a command as a file
if(c) x   if not y      for(v in words) x      while(c) x      switch(w){case p; ...}
~ text pattern      ! cmd      a && b      a || b      @{ cmds }      fn name { ... }     # comment

Enter: send line    Backspace: erase    Ctrl+W: word   Ctrl+U: line   Up/Down: history   Ctrl+R: search
Ctrl+C / Delete: interrupt     Ctrl+D: end of input     Shift+PgUp/PgDn: scroll back
```

## 19. About this guide

The guide changes as Torch grows, and is kept true by the test harness: each session in it is quoted from a
transcript test, `tests/cases/guide_*` (and a few of the other cases), which types the commands at Torch in QEMU and
records what it prints in `tests/expected/`. `tools/guidecheck.py` (run by `mingw32-make test`, or alone by
`mingw32-make guide`) checks that every quoted session is still in its transcript, that the pictures and links are
there, and that nothing unchecked goes unmarked. So when Torch changes what it prints, the test fails; when the
transcript is recorded again, the guide must follow.

A session in the guide is preceded by a comment a reader doesn't see: `<!-- transcript: CASE -->` for one quoted
from `tests/expected/CASE.out` (a line `...` stands for lines left out), or `<!-- unchecked: why -->` for one that
can't be (and the reason). CLAUDE.md and the `torch-milestone` skill say when the guide must be updated.
