# Using Torch

Torch is the operating system that runs on Flare: a small Unix in the shape of the 1975 Sixth Edition, with the
best ideas of Plan 9 (Bell Labs' successor to Unix) added. This guide is for using it. You don't need to have
used Unix or Plan 9 before: it starts with typing your first command and works up to building your own programs
and reading another process's memory.

If you *have* used Unix, skim sections 1 to 4 and read section 5 (the shell is not `sh`) and section 9
(namespaces, the big idea from Plan 9). `os.md` is the design and its history; `kernel.md` is the reference for
how each part works. This guide links to them rather than repeating them.

In the examples, a line starting with `% ` is what you type (the `%` is Torch's prompt, so don't type that);
the other lines are what Torch prints. Every example was run on Torch, and the output shown is what it printed.

**Contents**

1. [Starting and stopping](#1-starting-and-stopping)
2. [A first look around](#2-a-first-look-around)
3. [The keyboard](#3-the-keyboard)
4. [Files](#4-files)
5. [The shell, rc](#5-the-shell-rc)
6. [Working with text](#6-working-with-text)
7. [Editing with ed](#7-editing-with-ed)
8. [Processes](#8-processes)
9. [Namespaces: everything is a file](#9-namespaces-everything-is-a-file)
10. [File servers: ramfs, /srv and mount](#10-file-servers-ramfs-srv-and-mount)
11. [Windows](#11-windows)
12. [The machine, through files](#12-the-machine-through-files)
13. [Writing programs](#13-writing-programs)
14. [From outside the machine](#14-from-outside-the-machine)
15. [Limits, and how Torch differs](#15-limits-and-how-torch-differs)
16. [Quick reference](#16-quick-reference)

## 1. Starting and stopping

Commands on the PC side are run from `projects/flare`, as everywhere in Flare's docs. If `build/flare.exe` isn't
there yet, `bash build.sh` makes it.

```bash
bash carts/os/make.sh                              # builds build/os.dsk and build/torch.flr
cp build/os.dsk build/my.dsk                       # your own copy of the disk (see the warning below)
./build/flare.exe carts/os/kernel.em --disk build/my.dsk
```

A window opens, Torch boots, and you get a prompt:

```
Torch on Flare: 512 KB, 448 KB for processes
Welcome to Torch. This is /lib/motd, read from the disk or the
cartridge by /bin/init through open and read, in user mode.
% _
```

> **Warning.** `make.sh` deletes `build/os.dsk` and builds it again from scratch every time it runs. Anything
> you saved on that disk from inside Torch is lost. Boot your own copy (`build/my.dsk` above) for anything you
> want to keep.

There are three ways to boot, depending on where you want your files:

| Command | What you get |
|-|-|
| `flare.exe carts/os/kernel.em --disk build/my.dsk` | The usual: the system and your files on a 720 KB floppy disk image, which is written as you go |
| `flare.exe build/torch.flr` | The whole system on one cartridge, no disk. Everything is read-only; run `ramfs` (section 10) for a `/tmp` you can write in memory |
| `flare.exe build/torch.flr --disk build/my.dsk` | The disk is `/`, and anything the disk hasn't got (a program, say) comes from the cartridge |

**Stopping.** Type `exit` (or press Ctrl+D at an empty prompt). The shell ends, then `init`, the first process,
ends with it, and the machine stops with `init exited: ok`. Then close the window. Every write goes to the disk
as it happens, so there's nothing to "save" before you stop. Just don't close the window while a program is
still writing a file.

A shell that doesn't end of itself (one you `kill`, or one that dies of a fault) doesn't stop the machine:
`init` says so (`init: rc: killed: another rc`) and starts a new one a second later. `init` itself can't be
killed, and ignores notes sent to it.

**The clock.** `date` shows your PC's local time. To start the machine at a fixed time (handy for tests, so file
dates come out the same), add `--clock SECONDS` (seconds since 1970).

## 2. A first look around

Commands are a program's name followed by its arguments, separated by spaces:

```
% echo hello world
hello world
% ls /
bin/
dev/
proc/
srv/
n/
lib/
src/
% cat /lib/motd
Welcome to Torch. This is /lib/motd, read from the disk or the
cartridge by /bin/init through open and read, in user mode.
```

`ls` lists a directory (names ending in `/` are directories themselves); `cat` prints files. Files are found by
**paths**: `/lib/motd` is the file `motd` in the directory `lib` in the top directory, `/` (the "root").

You always have a **current directory**. A path that doesn't start with `/` is taken from there:

```
% pwd
/
% cd /lib
% ls
motd
namespace
os.s
% cat motd | wc
      2      22     123
% cd ..
% pwd
/
```

`..` means "the directory above"; `cd` alone goes back to `/`. `wc` counts lines, words and bytes.

What's where:

| Directory | What's in it |
|-|-|
| `/bin` | The programs. Typing `ls` runs `/bin/ls` |
| `/lib` | System files: `motd` (the welcome message), `namespace` (section 9), `os.s` (for writing programs, section 13) |
| `/src` | Source code: `greet.s`, an example program |
| `/dev` | Devices as files: the screen and keyboard, the clock, the mouse, the tape, the serial line (section 12) |
| `/proc` | A directory for each running process (section 8) |
| `/srv` | Connections posted by servers for others to use (section 10) |
| `/n` | Empty directories to attach things to; the window system uses `/n/wm` |
| `/tmp` | Not on a new disk: `mkdir /tmp` to make one, or run `ramfs` for one in memory |

The programs in `/bin` that you'll use:

| | |
|-|-|
| Looking | `ls [-l]`, `cat`, `pwd`, `wc [-lwc]`, `xd` (bytes in hex), `cmp` (are two files the same?) |
| Files | `mkdir`, `cp`, `mv`, `rm [-rf]`, `chmod`, `touch` |
| Text | `grep`, `sed`, `sort`, `uniq`, `tail`, `tee`, `seq`, `echo`, `ed` (the editor) |
| Processes | `ps`, `kill`, `sleep`, `date`, `spin` (keeps the CPUs busy), `torture` (tries to break the system: `torture all`, `torture disk`, `torture fuzz [rounds [seed]]`; a line starting `BAD` is a bug) |
| Names | `bind`, `unmount`, `ns`, `mount`, `ramfs` |
| Other | `rc` (the shell), `tar` (archives and tape), `as` (the assembler), `lisp`, `wm` (windows) |

A few programs in `/bin` are there for the test suite and do nothing useful for you: `calls`, `fcalls`,
`mcalls`, `heap`, `notes`, `fault`, `hello`, `count`, `retest`. `init` and `login` start the system; you don't
run them yourself.

## 3. The keyboard

Torch reads what you type **a line at a time**: nothing reaches a program until you press Enter.

| Key | What it does |
|-|-|
| Enter | Ends the line and hands it to the program |
| Backspace | Takes back the last character |
| Ctrl+C | **Interrupt**: stops the command running and throws away what was typed and not yet read. Prints `^C` |
| Delete | The same as Ctrl+C (as in Plan 9), *not* "delete a character" |
| Ctrl+D | **End of input**, on an empty line. A program reading the keyboard (`cat` with no file, say) takes it as the end. At the shell's prompt it ends the shell, and so the whole system |

There's no command history, no arrow-key editing and no Tab completion. A line holds 255 characters at most.

You can type while a command is still running. What you type waits and is shown when the next program reads
it, so the screen stays in order.

## 4. Files

### Reading `ls -l`

```
% ls -l /lib /dev/cons
-rw- c        0                  /dev/cons
/lib:
-rw- d      123 2025-12-31 23:59 motd
-rw- d      221 2025-12-31 23:59 namespace
-rw- d     2214 2025-12-31 23:59 os.s
```

| Column | Meaning |
|-|-|
| `-rw-` | `d` for a directory or `-` for a file, then `r` readable, `w` writable, `x` executable. There's one user, so there's one set, not Unix's three |
| `d` | Which device the file is on: `d` the disk, `R` the cartridge, `c` the console's devices, `p` `/proc`, `s` `/srv`, `T` the tape, `t` the serial line, `m` the mouse; `ramfs`'s files show `r` |
| `123` | The size in bytes (devices show 0) |
| date | When it was last written |

### Making and changing files

```
% mkdir /tmp
% echo hello > /tmp/a                # > sends a command's output into a file, making it
% echo more >> /tmp/a                # >> adds to the end
% cat /tmp/a
hello
more
% cp /tmp/a /tmp/b
% mv /tmp/b /tmp/c                   # rename (or move to another directory)
% ls /tmp
a
c
% chmod -w /tmp/c                    # read-only
% echo x > /tmp/c
/tmp/c: permission denied
% rm /tmp/c
rm: /tmp/c: permission denied
% chmod +w /tmp/c
% rm /tmp/c
% rm /tmp
rm: /tmp: directory not empty
% rm -r /tmp                         # the directory and everything in it
```

`touch file` makes an empty file (or updates the date of one), and `cmp a b` says nothing if two files are the
same and where they first differ if not.

**Things to know about the disk:**

- A name on the disk is 1 to 16 characters, and **upper and lower case are the same name** (`Notes` and `notes`
  are one file). A whole path can be 79 characters.
- The disk holds about 712 KB. A directory grows as it fills.
- A file being written can't be opened by anything else at the same time, and a file being read can't be
  opened to write: you get `file in use`. Close it first (end the program that has it open). Files in `ramfs`
  (section 10) don't have this limit.
- When you boot from the cartridge alone, `/` is read-only (`file system is read-only`).

## 5. The shell, rc

The program that prints `%` and runs your commands is **rc**, the shell from Plan 9. It's smaller and more
regular than the Unix `sh`/`bash` you may know, and some things work differently. If you've used `bash`, read
"Differences from bash" at the end of this section.

### Running things

```
% ls /lib; echo done                 # ; runs one command after another
% ls /bin | wc -l                    # | sends one command's output into the next ("a pipe")
% wc < /lib/motd                     # < reads a file as the command's input
% sleep 10 &                         # & runs a command in the background: the prompt comes back at once
% echo $apid                         # the pid of the last background command
```

A name without `/` runs the program of that name in `/bin`. To run a program somewhere else, give a path:
`./hi` for `hi` in the current directory, `/tmp/hi` for one in `/tmp`.

### Quoting

Spaces split words. Put anything with spaces or special characters in **single quotes**; a quote inside quotes
is written twice:

```
% x=hi; echo $x' there''s' # comment
hi there's
```

`#` at the start of a word starts a **comment**: the rest of the line is ignored. This matters because device
names start with `#` (section 9), so they must always be quoted: `ls '#c'`, not `ls #c`.

### Variables and status

```
% x=hello                            # no spaces around =
% echo $x
hello
% ls /nothing; echo $status
ls: /nothing: file does not exist
errors
```

Every command ends with a **status**, kept in `$status`. Unlike Unix, where it's a number and 0 means success,
here it's text: **empty means success**, and anything else is the reason it failed (`errors`, `interrupt`,
`no matches`, `sys: trap: fault read addr=$0000 pc=$1050`...).

A variable holds one piece of text, up to 127 characters. Variables belong to the shell: programs it runs don't
see them (there's no `export`), and neither does `rc -c`.

In a script or function, `$*` is all the arguments and `$1` to `$9` each one.

### Patterns (globs)

`*` matches any characters in a file name, `?` any one character, `[a-z]` one of a range, `[^a]` any but those:

```
% echo /lib/* /bin/[e-k]*
/lib/motd /lib/namespace /lib/os.s /bin/echo /bin/ed /bin/fault /bin/fcalls /bin/grep /bin/heap /bin/hello /bin/init /bin/kill
% echo /nothing/* 'quoted*'
/nothing/* quoted*
```

A pattern that matches nothing is left as it is, and a quoted one is never expanded. Names starting with `.`
match only a pattern that starts with `.` too.

### A command's output as words: `` `{cmd} ``

```
% echo `{seq 5}
1 2 3 4 5
% n=`{ls /bin | wc -l}; echo $n programs
45 programs
% for(i in `{seq 3}) echo item $i
item 1
item 2
item 3
```

At most 512 bytes of output are taken. In `x=`{cmd}` the words become one piece of text with spaces between. To
loop over the words of a variable later, use `` for(w in `{echo $x}) ``; a plain `for(w in $x)` sees one word.

### Conditions and loops

A condition is a command: it's true if its status is empty (success).

```
% if(ls /nothing) echo yes
ls: /nothing: file does not exist
% if not echo no
no
% if(~ abc a*) echo matched              # ~ text patterns...: does the text match a pattern?
matched
% ! ~ abc x*; echo status is $status     # ! turns success into failure and back
status is
% for(f in /lib/*) echo file $f
file /lib/motd
file /lib/namespace
file /lib/os.s
% x=0; while(! ~ $x 3) { echo x is $x; if(~ $x 0) x=1
  if not if(~ $x 1) x=2
  if not x=3 }
x is 0
x is 1
x is 2
```

`if not` goes on its own line (or after `;`) and runs if the last `if` didn't. `{ ... }` groups commands into one,
which can then be redirected or piped as a whole: `{ echo one; echo two } | wc -l`. A line that ends inside
`{ }` or `( )`, or after `|`, goes on to the next (the prompt becomes two spaces).

### Functions and scripts

```
% fn ll { ls -l $* }
% ll /lib
-rw- d      123 2025-12-31 23:59 motd
-rw- d      221 2025-12-31 23:59 namespace
-rw- d     2214 2025-12-31 23:59 os.s
% fn ll                                  # fn name alone forgets it
```

A **script** is a file of commands. Run it with `rc file args...`:

```
% echo 'echo hello $1, all $*' > /s.rc
% rc /s.rc world wide
hello world, all world wide
% rc -c 'echo from rc -c; for(w in a b) echo $w'
from rc -c
a
b
```

Functions and variables last until the shell ends; there's no start-up file, so they're gone at the next boot.
Keep the ones you like in a script and run it.

### Differences from bash

| bash | rc on Torch |
|-|-|
| `"double quotes"`, `$x` expanded inside | Only `'single quotes'`, and nothing is expanded inside them |
| `$?` is a number, 0 is success | `$status` is text, empty is success |
| `if [ ... ]; then ...; fi` | `if(cmd) cmd`, `if not cmd` |
| `$(cmd)` | `` `{cmd} `` |
| `case` | `~ subject pattern...` inside an `if` |
| `cmd 2> file`, `2>&1` | Not available: error messages always go to the screen |
| `export x` | Not available: programs don't see the shell's variables |
| `~/`, `$HOME`, `$PATH` | Not there: one user, and programs come from `/bin` (which you can change with `bind`, section 9) |
| Variables can be lists | A variable is one piece of text |

## 6. Working with text

Torch's text tools each do one thing, and you join them with pipes. They read the files you name, or their
input if you name none.

| | |
|-|-|
| `grep [-chilnsv] pattern [files]` | Lines matching a pattern. `-v` the lines that don't, `-c` count them, `-i` ignore case, `-n` line numbers, `-l` just the file names |
| `sed [-n] 'script' [files]` | Edit lines as they pass: `s/old/new/` replaces, `5q` stops after line 5, `/re/d` deletes matching lines, `-n` with `p` prints only what you ask for |
| `sort [-fnru]` | Lines in order: `-n` by number, `-r` reversed, `-f` ignoring case, `-u` dropping repeats |
| `uniq [-c\|-d\|-u]` | Drops repeated lines next to each other (sort first); `-c` counts them |
| `tail [-N\|+N] [-f]` | The last N lines (or from line N on); `-f` keeps waiting for more |
| `tee [-a] files` | Copies its input to files and to its output |
| `seq [-w] [first [step]] last` | Numbers, one a line |
| `wc [-lwc]` | Counts lines, words, bytes |

```
% seq 5 | sort -r | tee /tmp/a | wc -l
      5
% ls /bin | grep '^(c|e)'
calls
cat
chmod
cmp
count
cp
echo
ed
% grep -n -i TORCH /lib/motd
1:Welcome to Torch. This is /lib/motd, read from the disk or the
% {echo b; echo a; echo B; echo a; echo a} | sort -f | uniq -c
   3 a
   1 b
   1 B
% echo hello world | sed 's/o/0/2'
hello w0rld
% echo one two three | sed -n 's/[a-z]+/<&>/gp'
<one> <two> <three>
```

A longer one: the system calls' numbers, highest first, from the assembler's include file:

```
% grep '^SYS_' /lib/os.s | sed 's/^SYS_([A-Z]+) *= ([0-9]+).*/\2 \1/' | sort -n -r | sed 4q
26 NOTED
25 NOTIFY
24 GETWD
23 UNMOUNT
```

### Regular expressions

`grep` and `sed` use Plan 9's patterns ("regular expressions"). Quote them, since they're full of characters the
shell cares about.

| | Matches |
|-|-|
| `abc` | The text `abc` anywhere in the line |
| `.` | Any one character |
| `[abc]`, `[a-z]`, `[^0-9]` | One of these, one in the range, one *not* in it |
| `x*`, `x+`, `x?` | Zero or more x's, one or more, zero or one |
| `^`, `$` | The start of the line, the end |
| `a\|b` | `a` or `b` |
| `( )` | A group: `(ab)+`; in `sed`'s replacement, `\1` to `\9` are what the groups matched, `&` the whole match |
| `\.` | A `.` itself (a backslash takes away any special meaning) |

The editor `ed` is older and different: groups are written `\(` and `\)`, and there's no `+`, `?` or `|`.

## 7. Editing with ed

Torch's text editor is `ed`, the original Unix editor. It doesn't show the file on the screen; you give it
commands, and it prints lines when you ask. It takes some getting used to, but it's small and works anywhere,
even over the serial line.

`ed` works on **lines**. Most commands take an address in front: a line number, `.` (the current line), `$` (the
last), `/text/` (the next line containing text), or a range like `1,5` or `,` (the whole file).

A session (lines after `ed` with no `%` are typed to ed; ed's answers are mixed in):

```
% ed /tmp/notes.txt
?/tmp/notes.txt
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
q
%
```

- `ed file` opens a file. `?` means "something's wrong": here `?/tmp/notes.txt` says the file couldn't be
  read, because it doesn't exist yet, which is fine. `H` turns on full error messages from then on; `h`
  explains the last `?`.
- `a` **adds** lines after the current one, until a line holding only `.`. `i` inserts before, `c` replaces.
- `,n` prints everything with line numbers; `,p` without.
- `s/old/new/` substitutes on the line (`g` at the end: every match on the line; `p`: print it after).
- `w` writes the file (ed prints the bytes written); `w name` writes to another file.
- `q` quits. If there are changes not written, it says `?` once; `q` again, or `Q`, quits anyway.

More commands, all in the same shape:

| | |
|-|-|
| `5` | Go to line 5 and print it |
| `/text/` | Find the next line with text and print it |
| `3,7d` | Delete lines 3 to 7 |
| `1,2j` | Join lines 1 and 2 into one |
| `2,3m0` | Move lines 2–3 to after line 0 (the top); `t` copies instead |
| `g/re/cmd` | Do cmd on every line matching re: `g/o/s/[aeiou]/_/`; `v` for lines not matching |
| `u` | Undo the last change |
| `=` | Print how many lines there are |
| `1ka` then `'a` | Mark line 1 as `a`, then use `'a` as an address |
| `r file` | Read a file in after the current line |
| `e file` | Edit another file instead |
| `!cmd` | Run a shell command |

`ed -p 'ed: ' file` gives ed a prompt so you can tell when it's waiting for you. A file of up to about 29 KB
fits.

## 8. Processes

Every running program is a **process** with a number, its **pid**. `ps` lists them:

```
% ps
  pid  ppid   mem  state     name
    1     0    8K  Await     init
    2     0    8K  Read      login
    3     1   36K  Await     rc
    4     3   12K  Running   ps
```

`ppid` is the parent (the process that started it), `mem` the memory it has, and `state` what it's doing:
`Running` (on a CPU now), `Ready` (waiting its turn), or why it's waiting: `Read` (for input), `Write`,
`Pipe`, `Await` (for a child to end), `Sleep`, `Mouse`, `Tape`, `Mount` (for a file server). Here `init`
started the shell `rc`, which is waiting for `ps` to finish. `login` is waiting on the serial line (section 14).

The CPU is shared: a timer switches between the processes that are ready 100 times a second, so two loops run
at once.

### Two CPUs

Flare has a second CPU, and Torch runs programs on it when there's more to do than one CPU can. A program that
has used up its turn while another is waiting moves to CPU 2 and carries on there, and the two run side by side,
both shown `Running` in `ps`. A program that runs alone stays on CPU 1. `spin` is a program for keeping the CPUs
busy: `spin n` does `n` rounds of work and prints a checksum, and `spin -f 2 n` has two children do the same.
`/dev/sysstat` says what each CPU has been doing, a line each: its number, then context switches, system calls,
faults, and clock ticks (hundredths of a second) busy and idle.

```
% echo > /dev/sysstat; spin -f 2 12; cat /dev/sysstat
spin 12: DEA0
child 1: 3DE8
child 2: 7D0E
1    190     23     28    117      1
2     39     32      2     76     42
% echo cpus 1 > /dev/sysstat; echo > /dev/sysstat; spin -f 2 12; cat /dev/sysstat
spin 12: DEA0
child 1: 3DE8
child 2: 7D0E
1    225     55     30    183      0
2      0      0      0      0      0
% echo cpus 2 > /dev/sysstat
```

Writing anything to `/dev/sysstat` zeroes the counts; `cpus 1` keeps programs off CPU 2, to compare, and
`cpus 2` lets them back.

Three programs took 118 ticks on two CPUs and 183 on one. CPU 2 can't reach the disk, the screen or any other
device, so whenever a program on it makes a system call, the call goes back to CPU 1 to be done (that's the
second column of the CPU 2 line). A program that mostly computes gains the most.

### Stopping things

- **Ctrl+C** (or Delete) stops what the shell is running in front of you. The shell's `$status` becomes
  `interrupt`. In a loop or function, the rest of it is dropped too. Commands started with `&` aren't
  affected.
- **kill** stops any process, by pid or by name:

```
% sleep 100 &
% kill sleep
% kill 999
kill: 999: file does not exist
```

### /proc

Each process has a directory in `/proc`, named by its pid. Its files tell you about it and control it:

| `/proc/N/` | |
|-|-|
| `status` | Name, state, parent, memory |
| `ns` | Its namespace (section 9) |
| `ctl` | Write `kill` to kill it: `echo kill > /proc/7/ctl` is what `kill` does |
| `note`, `notepg` | Write a **note** to the process, or to its whole group (below) |
| `mem` | Its memory (section 12) |

```
% for(f in /proc/*/status) cat $f
init            Await        0     8
login           Read         0     8
rc              Await        1    36
```

### Notes

Plan 9's version of Unix signals is **notes**: text messages sent to a process. Ctrl+C sends the note
`interrupt`. A program can catch notes and carry on; one that doesn't is ended by the first note it gets, which
becomes its exit status. You can send any note you like:

```
% sleep 100 &
% echo alarm > /proc/$apid/note
```

`notepg` sends the note to the process's whole **note group** (a program and the processes it started, such as
the commands of a pipeline).

### When a program crashes

A program that does something illegal (reads memory it doesn't have, runs a privileged instruction) is stopped by
the hardware, and the message says exactly what and where:

```
% fault read
fault: read
fault 4: suicide: sys: trap: fault read addr=$0000 pc=$1050
% echo $status
sys: trap: fault read addr=$0000 pc=$1050
```

It read address $0000 (a null pointer) at instruction address $1050. Nothing else is harmed: each process has
its own memory, protected from the others by the MMU.

## 9. Namespaces: everything is a file

This is Plan 9's big idea, and the thing that makes Torch different from an ordinary small Unix.

**Everything is a file.** The keyboard and screen, the clock, the mouse, the tape, other processes: all of them
are files you read and write with `cat`, `echo` and the rest. A **device** is a little file system inside the
kernel, with a name starting with `#`:

| Device | Usually at | Holds |
|-|-|-|
| `#c` | `/dev` | `cons` (screen and keyboard), `consctl`, `null`, `random`, `sysname`, `time`, `pid`, `vram` |
| `#d` | `/` | The disk |
| `#R` | `/`, after the disk | The cartridge's files (read-only) |
| `#t` | `/dev` | The serial line: `eia0`, `eia0ctl`, `eia0status` |
| `#m` | `/dev` | `mouse` |
| `#T` | `/dev` | The tape: `tape`, `tapectl` |
| `#p` | `/proc` | The processes |
| `#s` | `/srv` | Posted connections |
| `#0`–`#3` | where you mount them | File servers (section 10) |

You can always reach a device by its `#` name (quoted, remember): `ls '#c'`, `cat '#c/sysname'`.

**A namespace** is the table that says which device appears at which name. `/dev` isn't a real directory full of
device files, as in Unix; it's where `#c` has been **bound**. `ns` shows your namespace as the commands that
would build it:

```
% ns
bind '#d' /
bind '#c' /dev
bind -a '#t' /dev
bind -a '#m' /dev
bind -a '#T' /dev
bind '#p' /proc
bind '#s' /srv
```

And **each process has its own**, which its children share or copy. Changing your namespace changes what *your*
programs see, and nobody else's. That's what the window system uses to give each window its own `/dev/cons`
(section 11).

### bind and unmount

`bind new old` makes `new` appear at `old`. With `-a` it's added *after* what's at `old`, with `-b` *before*:
the directory becomes a **union** of both, searched in order. `-c` allows new files to be made there.

```
% bind '#c' /lib                         # replace /lib with the console device...
% ls /lib
cons
null
random
sysname
time
pid
consctl
vram
% cat /lib/sysname; echo
torch
% unmount /lib                           # ...and back
```

A personal `bin` is the classic use: programs you add are found as if they were in `/bin`.

```
% mkdir /mybin; cp /bin/ls /mybin/dir
% bind -a /mybin /bin
% dir /lib
motd
namespace
os.s
```

`unmount new old` takes away one thing bound at `old`; `unmount old` takes away all of them. A union holds up
to four directories.

`init` builds the starting namespace from `/lib/namespace`, a file of `bind` lines you can edit (with `ed`) to
change what every boot gets. Its comments explain the quoting. Bindings you make at the prompt last until the
shell ends.

## 10. File servers: ramfs, /srv and mount

A **file server** is an ordinary program that serves files: the kernel passes it every open, read and write on
its files, and it answers. Mounting one puts its files in your namespace, like a device.

`ramfs` is the one Torch has: a file system kept in memory, as fast as the machine can go, gone when the
machine stops. It mounts itself at `/tmp` (or `-m dir`):

```
% mkdir /tmp
% ramfs
% echo one > /tmp/a
% cp /lib/motd /tmp/motd
% ls -l /tmp
-rw- r        4 2026-01-01 00:00 a
-rw- r      123 2026-01-01 00:00 motd
% unmount /tmp                         # ends the server; its files are gone
```

When booted from the cartridge alone, `/tmp` already exists, so just run `ramfs`.

**Sharing a server.** Normally only the process that started a server (and its children) see it. To let others
mount it, the server **posts** its connection in `/srv`, and anyone can `mount` it from there:

```
% ramfs -s ram                         # post as /srv/ram, don't mount
% mount /srv/ram /tmp
% echo one > /tmp/a
% mount -c /srv/ram /n                 # the same server, at a second place
% cat /n/a
one
% rm /srv/ram                          # unpost; the server ends when nothing uses it
```

`ps` shows a server as a process waiting on a pipe (`Pipe`). The connection is one of `#0` to `#3`, so four
mounted servers at most.

## 11. Windows

`wm` is a window system, after Plan 9's rio. Type `wm` and the screen becomes a desktop with one window running
a shell. Everything you can do at the console works in a window.

| | |
|-|-|
| Right mouse button | The menu: **New**, **Resize**, **Move**, **Delete**, **Exit** |
| After New | Drag out the window's size with any button (a click alone gives 60 × 20 characters). Escape gives up |
| After Resize, Move, Delete | Click on the window to change |
| Left button | Makes a window current and brings it to the top. Drag the title bar to move it; drag the bottom right corner to resize it |
| F1 | A new window |
| F2 | Brings the bottom window to the top |
| Keys | Go to the current window |

A window closes when its shell ends (`exit`), and `wm` ends with its last window (or Exit), giving you the
console back.

**Windows are files too.** `wm` is a file server, mounted at `/n/wm`. Inside a window, `/n/wm/win` is that
window's own directory, and `/dev/cons` is bound to it, which is how every program writes in its own window
without knowing about windows.

| `/n/wm/` | |
|-|-|
| `wctl` | Write `new` for a window, or `new cmd args` for one running a command |
| `N/label` | The window's title, read or written |
| `N/text` | Everything the window shows |
| `N/wctl` | Write `move x y`, `size w h` (in characters), `current` or `delete`; read it for `x y w h` |
| `N/cons` | The window's screen and keyboard |

```
% echo hello > /n/wm/win/label              # retitle this window
% echo size 40 12 > /n/wm/win/wctl          # and shrink it
% echo 'new tail -f /tmp/log' > /n/wm/wctl  # a window watching a file
% cat /n/wm/2/text                          # what window 2 shows
```

Each window costs a few processes, and the machine has 16 processes in all, so a handful of windows is the
practical limit.

## 12. The machine, through files

Since devices are files, you can reach most of the hardware from the shell.

### The console's other files

```
% cat /dev/sysname; echo
torch
% cat /dev/time                         # seconds since 1970
1794330373
% cat /dev/pid                          # the pid of whoever reads it: here, cat
12
% cat /dev/mouse                        # a line each time the mouse moves or a button changes
m     0     0     0
^C
```

`/dev/random` is an endless stream of random bytes (`peek /dev/random 0 8 | xd` for a few, with the `peek` from
section 13). `/dev/null` swallows whatever is written to it and reads as empty. `/dev/sysstat` counts what
each CPU has been doing (section 8, "Two CPUs").

### The screen: /dev/vram

`/dev/vram` is all 128 KB of the video memory: tile maps, palette, sprites and the tile sheet (the layout is in
`hardware.md`, "Video"). Reading it is harmless. **Opening it to write takes the screen**: the console stops
drawing, the screen is cleared, and whatever you write appears. When the file is closed, the console comes back
on a clear screen.

That gives you a clear-screen command and a screenshot:

```
% echo -n > /dev/vram                   # take the screen and give it back: clears it
% cat /dev/vram > /screen               # save the whole screen to a file (128 KB)
% {cat /screen; sleep 30} > /dev/vram   # show it again for 30 seconds
```

The last one works because the block holds `/dev/vram` open until `sleep` ends. One program can have the screen
to write at a time (another gets `file in use`). `wm` draws its windows this way.

`/dev/consctl` switches the keyboard to raw mode (every key at once, unechoed) while a program holds it open
with `rawon` written; it's for programs, like `wm`, rather than the shell.

### The serial line

`/dev/eia0` is the serial port as a terminal: Torch runs a second shell there (section 14). `eia0status` says the
speed and whether something's connected; write a speed to `eia0ctl` to change it:

```
% echo b4800 > /dev/eia0ctl; cat /dev/eia0status
b4800 carrier
% echo hello from the console > /dev/eia0     # appears on the serial terminal
```

### The tape: backups with tar

Start Flare with a tape in the deck: add `--tape build/backup.tap` (made blank if it isn't there). The tape is
`/dev/tape`; each time you write to it, a new recording starts where the head is, and each time you read, you
get the next recording.

```
% tar cv /lib /src > /dev/tape          # record an archive
a lib/
a lib/motd
...
% echo rewind > /dev/tapectl
% tar tv < /dev/tape                     # list it
% echo rewind > /dev/tapectl
% mkdir /restore; cd /restore
% tar xv < /dev/tape                     # extract it here
```

`cat /dev/tapectl` says where the head is and what the deck is doing. To skip a recording, read it:
`cat /dev/tape > /dev/null`. Writing in the middle of a tape records over what was there. The tape plays at 1000
bytes a second, so `tar` of all of `/bin` takes a few minutes, as on a real cassette. `tar` writes the standard
ustar format: the PC's own `tar` can read the recording out of the `.tap` file (`tests/tapecheck.sh` shows how).

`tar` also works with ordinary files: `tar c /lib > /tmp/lib.tar`, `tar t < /tmp/lib.tar`, `tar xf /tmp/lib.tar`.

### Another process's memory: /proc/N/mem

`/proc/N/mem` is process N's memory as a file, where **the position in the file is the address**. Reading from
the start fails, because address 0 is deliberately never mapped (that's what catches null pointers), so you need
a program that can seek: the `peek` in section 13. With it:

```
% peek /proc/3/mem 0x1000 16 | xd       # process 3 is your shell, rc
0000000  46 58 01 00 10 10 9E 40  F6 42 50 84 00 00 00 00  FX.....@.BP.....
0000010
```

Every program starts at address $1000 with its header: `FX`, version 1, then (as little-endian words) the entry
point $1010, the end of its code $409E, the end of its data $42F6, and the end of its zeroed memory $8450. The
top of memory holds its arguments:

```
% peek /proc/3/mem 0xFFE0 32 | xd
0000000  00 00 00 00 00 00 00 00  00 00 00 00 00 00 00 00  ................
0000010  00 00 00 00 00 00 14 10  FC FF 00 00 72 63 00 00  ............rc..
0000020
```

A read across a page the process doesn't have stops with `bad address in system call`. Memory can be read
this way, not written. (`xd` counts from 0, not from the address you peeked at.)

One trap when using it: in rc, `$1000` means "variable `$1`, then `000`", so a `$` address must be quoted:

```
% peek /proc/3/mem '$1000' 4 | xd
0000000  46 58 01 00                                       FX..
0000004
% peek /proc/3/mem $1000 4
peek: read: bad address in system call
```

`0x1000` needs no quotes.

## 13. Writing programs

You can write programs two ways: in assembly language on Torch itself, or in Ember (Flare's C-like language)
on the PC.

### In assembly, on Torch

`as` is a two-pass assembler for Flare's instruction set (`hardware.md` lists the instructions). `/lib/os.s`
gives a program its header, its start-up code and the system call numbers. Here's a complete program typed in
with `ed`:

```
% mkdir /tmp; cd /tmp
% ed
a
        .include "/lib/os.s"
main:   mov r1, 1           ; write(1, msg, 3)
        mov r2, msg
        mov r3, 3
        mov r0, SYS_WRITE
        sys 0
        ret
_text_end:
msg:    .ascii "hi"
        .byte 10
_data_end:
_bss_end = _data_end
.
w hi.s
246
q
% as hi.s
% ./hi
hi
% xd hi
0000000  46 58 01 00 10 10 2A 10  2D 10 2D 10 00 00 00 00  FX....*.-.-.....
0000010  01 20 1C 10 42 40 06 40  02 38 00 00 46 40 81 40  . ..B@.@.8..F@.@
0000020  2A 10 CE 40 1E 40 02 38  00 1C 68 69 0A           *..@.@.8..hi.
000002D
```

The rules, from the top of `/lib/os.s`:

- `main` is called with the argument count in r1 and the address of the argument list in r2. Returning from it
  ends the program successfully.
- A **system call**: its number in r0 (`SYS_WRITE` and the rest are named in `os.s`), arguments in r1 to r4,
  then `sys 0`. The result comes back in r1, -1 for an error.
- Mark the end of the code with `_text_end:` (code is read-only, and shared between processes running the same
  program), the end of initialised data with `_data_end:`, and set `_bss_end` to leave room for zeroed memory
  after it.

`as -o name file.s` names the output (otherwise it's the source's name without `.s`, in the current
directory). `/src/greet.s` is a longer example, with a macro and its arguments: `as /src/greet.s; ./greet there you`.
To run your program by name from anywhere, copy it into `/bin` (`cp hi /bin`), or keep your own directory
bound after `/bin` (section 9).

### In Lisp, on Torch

`lisp` is a small Lisp. With no arguments it reads expressions from the keyboard and prints each one's value;
`lisp file.l` runs a file and exits, and `lisp -i file.l` runs it and then reads from the keyboard.

```
% lisp
> (+ 1 2)
3
> (define (fact n) (if (< n 2) 1 (* n (fact (- n 1)))))
fact
> (fact 7)
5040
> (mapcar fact (iota 8))
(1 1 2 6 24 120 720 5040)
> (define short (filter (lambda (f) (< (length f) 3)) (ls "/bin")))
short
> (sort short string<)
("as" "cp" "ed" "ls" "mv" "ns" "ps" "rc" "rm" "wc" "wm" "xd")
> (run "wc" "/lib/motd")
      2      22     123 /lib/motd
t
> (defmacro unless2 (c . body) `(if ,c nil ,@body))
unless2
> (unless2 (> 1 2) (princ "1 is not more than 2") (newline))
1 is not more than 2
nil
> (fact 8)
7552
> (car 5)
lisp: car: not a list: 5
> (gc)
1688
```

Ctrl+D leaves. Ctrl+C stops whatever is running and goes back to the `>` prompt, as does an error (the rest
of that line is dropped). `/src/queens.l` and `/src/words.l` are two longer programs: `lisp /src/words.l`
counts the words in `/lib/motd`, reading it with `cat` and cutting it up with `split`.

It's one namespace for functions and variables, like Scheme, with `nil` as the empty list and as false, and
`t` as true. What there is:

| | |
|-|-|
| Special forms | `quote` (`'x`), `quasiquote` (`` `x ``, with `,x` and `,@x`), `if` (`(if c then else...)`), `cond`, `and`, `or`, `define` (`(define x v)` or `(define (f args) body...)`), `setq`, `lambda` (`(a b . rest)` for more arguments), `defmacro`, `progn`, `let`, `let*`, `while` |
| Lists | `car`, `cdr`, `cons`, `list`, `length`, `append`, `reverse`, `rplaca`, `rplacd`; from the prelude `caar` `cadr` `cdar` `cddr` `caddr`, `nth`, `last`, `member`, `assoc`, `iota`, `mapcar`, `filter`, `reduce`, `for-each`, `sort` |
| Tests | `eq`, `equal`, `atom`, `null` (and `not`), `consp`, `symbolp`, `numberp`, `stringp`, `functionp` |
| Numbers | `+ - * / mod`, `< > <= >= =` (any number of arguments), `abs`, `min`, `max` |
| Strings | `concat` (strings, symbols and numbers into one string), `substring s from [to]`, `string-length`, `string<`, `string->number`, `split s [separators]`, `symbol-name`, `intern` |
| Macros | `defun`, `when`, `unless`, `push`, `incf`, `decf`, `dolist`, `dotimes`, and `gensym` for your own |
| Torch | `cat path` (the file as a string), `write-file path text`, `ls [dir]` (the names), `cd`, `pwd`, `run prog args...` (`t`, or the program's exit message), `sleep ms`, `exit [msg]` |
| Itself | `print` and `princ` (as it reads, or plain), `newline`, `read`, `load`, `eval`, `apply`, `error`, `gc` (collect, and say how many cells are free) |

The limits come from 64 KB, shared by the interpreter, your data and the stack:

- **Numbers are whole, from -16384 to 16383**, and wrap: `(fact 8)` above is 40320 wrapped.
- **About 2600 cells** (a cell is one pair of a list), of which the builtins and the prelude use about 850.
  `(gc)` says how many are free; past that is `out of cells`.
- **About 300 calls deep** for calls that aren't the last thing a function does (`too deep`). A call in tail
  position doesn't use any stack, so a loop written as recursion runs as long as you like.
- **A macro is expanded once**, where it's used: the expansion replaces the call. Redefining a macro doesn't change
  code that has already run.

### In Ember, on the PC

Ember programs are compiled on the PC with `--target os` and copied onto the disk. Ember is the language all
of Torch is written in; `ember.md` describes it, and `carts/os/bin/*.em` are many examples (`echo.em` is a good
short one). The OS library gives each system call as a function, `printf`-style output and, with
`#include <malloc.em>`, a heap.

Here is `peek`, the tool used in section 12. Save it as `peek.em`:

```c
// peek file offset [count]: count bytes (16 if not given) of file from offset, to standard
// output. Numbers are decimal, or hex after $ or 0x. Made for /proc/N/mem, where the offset
// is the address, and /dev/vram: pipe it to xd.

#include <stdio.em>

ulong number(byte *s) {
    ulong v = 0;
    int base = 10;
    if (*s == '$') { base = 16; s++; }
    else if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
    for (; *s; s++) {
        int d;
        if (*s >= '0' && *s <= '9') d = *s - '0';
        else if (base == 16 && *s >= 'a' && *s <= 'f') d = *s - 'a' + 10;
        else if (base == 16 && *s >= 'A' && *s <= 'F') d = *s - 'A' + 10;
        else {
            fprint(2, "peek: %s: not a number\n", s);
            exits("usage");
        }
        v = v * base + d;
    }
    return v;
}

void fail(byte *what) {
    byte err[64];
    errstr(err, sizeof(err));
    fprint(2, "peek: %s: %s\n", what, err);
    exits(err);
}

byte buf[512];

void main(int argc, byte **argv) {
    if (argc < 3 || argc > 4) {
        fprint(2, "usage: peek file offset [count]\n");
        exits("usage");
    }
    int fd = open(argv[1], OREAD);
    if (fd < 0) fail(argv[1]);
    long off = number(argv[2]);
    ulong left = argc > 3 ? number(argv[3]) : 16;
    if (seek(fd, &off, 0) < 0) fail("seek");
    while (left) {
        uint n = left > sizeof(buf) ? sizeof(buf) : left;
        int r = read(fd, buf, n);
        if (r < 0) fail("read");
        if (!r) break;
        write(1, buf, r);
        left -= r;
    }
}
```

The Torch way of doing things shows here: errors come from `errstr()` as text, and a program ends with
`exits()` and a message (empty or none for success), which becomes `$status`.

Compile it and put it on your disk (with Flare *not* running on that disk):

```bash
./build/flare.exe --target os -o build/peek peek.em
./build/flare.exe --disk-tool build/my.dsk put-data build/peek bin/peek
```

`put-data`, not `put`: `put` would make it a cartridge program for Flare's own disk loader. To have a program
on every disk `make.sh` builds, put its source in `carts/os/bin/` instead.

### What a program gets

Each program has its own 64 KB of address space: code from $1000, then data, then a heap that grows up (`brk`,
`sbrk`, `malloc`: about 40 KB at most), and a stack growing down from $FFFF. Address 0 to $0FFF is never mapped.
A child made by `fork` shares the parent's memory until one of them writes a page, which then gets copied
(copy-on-write). `kernel.md` has the system calls, and how `fork`, `exec`, notes and file servers work, in
full.

## 14. From outside the machine

### Files in and out: --disk-tool

With Flare not running on the disk, `--disk-tool` reads and changes it from the PC:

```bash
./build/flare.exe --disk-tool build/my.dsk ls bin                 # list a directory
./build/flare.exe --disk-tool build/my.dsk get tmp/notes.txt out.txt   # copy a file out
./build/flare.exe --disk-tool build/my.dsk put-data README.md doc/readme   # copy a file in
./build/flare.exe --disk-tool build/my.dsk mkdir doc
./build/flare.exe --disk-tool build/my.dsk check                  # look for damage
./build/flare.exe --disk-tool build/my.dsk                        # every command
```

### A second terminal: the serial line

Torch runs `login` on the serial line, so a second person (or a second window on your PC) can use the machine
at the same time. Press Enter there and you get your own shell.

- **The terminal you started Flare from** is the serial line, when Flare runs in a window without `--serial`.
  Press Enter in it:

  ```
  Torch on #t/eia0
  Welcome to Torch. ...
  % ps
  ```

- **Over the network**: start Flare with `--serial tcp:2323` and connect with `telnet localhost 2323` (or any raw
  TCP client).

Both terminals share one machine and one disk: `echo hello > /dev/cons` on the serial line appears on the
screen. The terminal you're at is `/dev/cons` wherever you are, so programs work the same on both. `exit` on the
serial line ends that shell, and `login` waits for Enter again.

### The monitor

Flare's monitor shows the machine itself while Torch runs: registers, the disassembly, memory, the devices,
breakpoints. Start with `--debug`:

```bash
./build/flare.exe --debug carts/os/kernel.em --disk build/my.dsk
./build/flare.exe --debug --break e_syscall carts/os/kernel.em --disk build/my.dsk   # stop at each system call
```

F5 runs or pauses, F11 steps an instruction, F6 steps a source line. The kernel's functions are labels named
`e_` and the Ember name (`e_syscall`, `e_fault`, `e_sys_exec`), and the Source tab shows the kernel's Ember
source as it runs. The flags show `U` while a user program runs (in user mode). The README's "The monitor"
section has every key and command. Memory is shown through the map in use, so in user mode you see the
running process's memory.

### Measuring and scripting

- `--profile 200` samples where time goes, by kernel function; add `--profile-user carts/os/bin/X.em` to see
  inside one program.
- `--frames N --keys '...'` runs headless and types for you (`\n` is Enter, `\x03` Ctrl+C, `\wN;` waits N
  frames); the console's text goes to standard output. That's how the tests in `tests/cases.txt` drive Torch,
  and a quick way to try a command list without opening a window. Add `--disk-ro` to leave the disk untouched.
- `--mcp` makes Flare an MCP server that an assistant can drive: type, take screenshots, set breakpoints.

## 15. Limits, and how Torch differs

Torch runs on a 16-bit machine with 512 KB, so everything is small. The numbers worth knowing:

| | |
|-|-|
| Processes | 16 in the whole system; two run at once, one on each CPU |
| Open files | 16 per process, 48 in the whole system, 6 open on the disk at once |
| Program size | 64 KB each: code, data, heap (up to about 40 KB) and stack |
| A path | 79 characters; a name on the disk 16 (case doesn't matter) |
| Arguments | About 30 per command, 512 bytes together |
| A typed line | 254 characters: the rest of a longer one is dropped, but Enter still ends it |
| Shell variables | 32, each up to 127 characters; 12 functions, nested about 20 deep (then `functions nested too deep`) |
| Memory | 448 KB for processes, never overcommitted: when it's used up, `fork` and `exec` fail with `out of memory`, and nothing already running dies for it |
| `` `{cmd} `` | 512 bytes of output |
| Namespaces | 40 bind/mount entries in all namespaces together; unions of 4 |
| Mounted servers | 4; posts in `/srv`: 8, names up to 15 characters |
| Notes | 4 waiting per process; more are lost |
| The disk | 712 KB |

And the differences from Unix that catch people:

- **One user.** There are no logins, passwords, owners or groups. A file is writable or not (`chmod +w`/`-w`).
- **Status is text**, empty for success (section 5).
- **No error redirection**: `2>` doesn't exist, and error messages always go to the terminal.
- **Delete interrupts**, Backspace erases, and Ctrl+D at the prompt shuts the system down.
- **`#` starts a comment**, so device names are quoted.
- **`/dev` is a binding, not a directory**: what's in it depends on the namespace (section 9).
- **`file in use`**: a disk file open for writing can't be opened again.
- **No `$PATH`**: programs come from `/bin`, which you change with `bind`.
- **No `export`**: programs don't inherit the shell's variables.

## 16. Quick reference

```
ls [-l] [dir]          list            cd [dir]         change directory   pwd     where am I
cat files              print           cp a b           copy               mv a b  rename/move
mkdir dir              make dir        rm [-rf] f       remove             touch f make empty / redate
chmod +w|-w f          writable or not cmp a b          compare            wc      count
grep re [files]        find lines      sed 's/a/b/'     edit a stream      sort    order lines
uniq   tail [-f]   tee   seq           xd f             hex dump           ed f    edit a file
ps                     processes       kill pid|name    stop one           sleep n wait n seconds (nms: ms)
date                   the time        echo text        print              exit    leave the shell
ns                     show namespace  bind [-abc] n o  attach n at o      unmount detach
ramfs [-s name]        memory files    mount srv dir    attach a server    wm      windows
tar c|t|x[v][f file]   archives        as file.s        assemble           rc file run a script
lisp [-i] [file.l]     Lisp

a | b   pipe        a; b   sequence      a &   background ($apid)      < f   > f   >> f   redirect
'..'    quote       $x     variable      $status (empty = ok)            `{cmd}  output as words
if(c) x   if not y      for(v in words) x      while(c) x      ~ text pattern      ! cmd
fn name { ... }     # comment     * ? [a-z]  file patterns

Enter: send line   Backspace: erase   Ctrl+C / Delete: interrupt   Ctrl+D: end of input
```
