# Torch: files, devices and namespaces

Everything in Torch is reached through a file name. This document covers how names become files (channels and
namespaces), the kernel's devices, file servers and 9P, the rule every control file follows, and how a namespace
confines a program. Disk file systems are in [storage.md](storage.md), `/net` in [network.md](network.md), the
screen and input in [graphics.md](graphics.md).

## Channels

An open file is a `Chan` (Plan 9's): which device it's on (`type`, `dev`), which file there (`qid`: a 64-bit `path`
unique within the device, a 32-bit `vers` changed on each write, and a `type` byte: directory, append-only,
exclusive, mount, auth), the open mode, the offset, and for mounted files, the 9P fid. File descriptors index a
process's `Fgrp`, an array of `Chan*`.

**Looking up a name** (`namec`), as Plan 9:

1. A name starting `#x` starts at device `x`'s root (`attach`), if the process's device mask allows `x`.
   Otherwise it starts at `/` (the namespace's root) or the current directory.
2. The name is cleaned (no `//`, `.`; `..` handled per step 3) and **walked** an element at a time. After each
   step, the channel is checked against the **mount table**: if a bind or mount covers this exact (device, qid), the
   walk continues in what's mounted there (or, for a union, in each member in turn until one has the next element).
3. `..` walks back up the path the walk actually took, so it leaves a mount point the way it came in. (Torch on Flare
   matched mount points as text, which meant `..` was lexical; matching by qid is exact, and is what 9P needs anyway.)
   A channel in a mounted tree keeps the member it came in through and the file that member covers, so `..` back at
   the member climbs out to the mount point even if the mount has gone since: `..` never reaches above what was
   bound. `..` arriving at `/` gives `/` with what is bound on it.
4. The last element is opened, created, removed or stat'ed as asked. Removing a mount point is refused (`is a mount
   point`), as Plan 9 does: it would remove the bound file, not the name.

## Devices

A device is a small file system in the kernel, a `Dev` of functions: `attach walk stat open create close read
write remove wstat`, plus `reset` and `init` at boot and `shutdown` at power-off. Each has a letter. Devices that
manage many units (disks, network interfaces, serial ports) list them as directories.

| Device | Usually bound at | Files |
|-|-|-|
| `#c` console | `/dev` | `cons`, `consctl`, `kbd` (raw keys), `kbdin` (keys from user-mode drivers: lines as `kbd`'s), `kbmap`, `null`, `zero`, `random`, `time`, `nsec`, `sysname`, `owner`, `bootargs`, `sysstat`, `kmesg`, `kmesg.last`, `drivers`, `pid`, `ppid` |
| `#e` environment | `/env` | One file per variable; shared or copied by `rfork(RFENVG)`. A value is bytes, as a file's are (rc keeps a list's elements apart with 0 bytes, and a function `f` as the text that defines it, in `fn#f`): a write goes at its offset, `OTRUNC` empties it, and one value holds at most 64 KB |
| `#d` open files | `/fd` | `N`, for each file descriptor `N` the process has open: opening it is `dup`, the same open file on a new descriptor (its offset too, nothing truncated), if it was opened for as much. So a program that takes a file's name can be given a pipe (rc's `<{cmd}`). Each process sees its own only, whoever bound it, so a sandbox keeps it; a server that opens names for others takes `/fd` out of its namespace first, or it would give them its own (`export`, `rofs`) (fd(3)) |
| `#p` processes | `/proc` | `N/`: `status ctl ns note notepg noteid segment regs mem text fd args wait` |
| `#s` posts | `/srv` | Open files posted under names (servers posting their end of a pipe) |
| `#\|` pipes | (by `pipe()` only) | `data`, `data1`: two-way, 64 KB each way. A byte stream: write boundaries aren't kept. Writing with the other end closed fails with `i/o on hungup channel` and posts `sys: write on closed pipe` |
| `#M` mount driver | (by `mount()` only) | A 9P client per connection |
| `#R` boot image | `/`, after the disk | The read-only files of the boot image ([storage.md](storage.md)) |
| `#H` Hearth | `/` | `ctl`; a directory per attached file system |
| `#S` storage | `/dev` | `sdctl` (a file made a disk: `attach name file`); `sdC0/` (AHCI controller C, port 0), `sdN0/` (NVMe), `sdV0/` (virtio), `sdU0/` (USB), `sdD0/` (IDE): `ctl`, `data`, one file per partition by GPT name (`esp`, `hearth`, `p3`...), and `identify` and `smart`, what the disk says of itself, where it can be asked |
| `#v` video | `/dev` | `fb` (the pixels), `fbctl`, `backlight` |
| `#m` pointer | `/dev` | `mouse`, `cursor`, `pointerctl`, `mousein` (movement from user-mode drivers); `touch` with the hardware for it |
| `#A` audio | `/dev` | `audio`, `audioctl`, `audiostat` |
| `#t` serial | `/dev` | `eia0`, `eia0ctl`, `eia0status`, `eia0cons`, `eia0consctl`, and the same for each other line ("Serial lines", below) |
| `#l` Ethernet | `/net` | `nic` (the card's side of an interface, for user-mode drivers); `ether0/`: `clone`, `addr`, `ctl`, `stats`, `ifstats`, `N/data`, `N/ctl`, `N/type` |
| `#I` IP | `/net` | `ipifc/`, `iproute`, `arp`, `tcp/`, `udp/`, `icmp/`, `ndb`, `ipselftab` ([network.md](network.md)) |
| `#u` USB | `/dev` | `usb/`, if there's a controller: `ctl`, `new` (a read waits for a device), and a directory a device, `N/`: `ctl desc wait ep0 ep1in`..., for the USB drivers in user mode ([platforms.md](platforms.md)) |
| `#P` platform | `/dev` | `cputype` (what the CPU is: its name, type, rate and features), `cpus` (a line for each: `cpu N id I`, or `parked id I`), `pci`, `irqs`, `power`, `boot/` (the kernel and modules as the loader found them), `acpi/` (raw tables), `platformctl` |
| `#g` segments | `/n/seg` | Named shared memory: `mkdir` makes `name/` with `ctl` and `data`; `size N` written to `ctl` gives it its memory, at an address of its own, the same in every process; `segattach` with the name attaches it there (seg(3)) |
| `#k` kernel | (opened as `#k/prof`) | `prof`, `profctl`; `trace`, `tracectl` to come |

`#c/drivers` lists every device letter and name, and the drivers attached under each.

## Serial lines

`#t` gives each serial line twice: `eia1` is its bytes, for a device at the other end, and `eia1cons` a terminal, for a
person, with the same line discipline the console has ([graphics.md](graphics.md)): a line, a history, settings
(`eia1consctl`) and a note group for `^C` of its own. `eia1ctl` has the speed and the format, `eia1status` the counts.

- **The two aren't open at once**: what came would go to one or the other by chance. Nor does the line the kernel's
  console is on give either, since the console reads and writes it: `file in use`, for both. Its
  `eia0consctl` is the console's `consctl`, so that every ctl file there is can be read back ("The ctl grammar").
- **A shell on a line is `login`'s work** ([userland.md](userland.md)): it binds `eia1cons` over `/dev/cons`, so every
  program has the terminal it was started at by the name it always had.
- **What's sent waits in a ring and goes by interrupt**, so a slow line holds up who writes to it and not the kernel. The
  console's own output is still polled, since the kernel prints with interrupts off. A line that sends nothing for
  five seconds fails the write with `the line has stopped`.
- **Why the editing is in the kernel, once for each terminal**, and not in `login`, as a file server over the bytes: that
  would be a third copy of it, after the kernel's and Lantern's, and a few hundred lines against a hundred. It would work over anything that
  carries bytes, a USB adapter or a connection, which this doesn't: if those are wanted, that's the way to them.

A sandbox has no `#t`, but if it was started at a serial line's terminal that stays its `/dev/cons`.

## The ctl grammar

Every control file follows the same rules, so programs and people only learn one. It's principle 4 in
[design.md](design.md).

1. **Writing** is one command per write: a verb and its arguments, separated by blanks, quoted with `'...'` as rc
   quotes (`''` inside quotes is a quote; a quote left open fails with `unbalanced quote`). A write may hold several
   lines, each a command, applied in order; the first that fails stops the rest and fails the write with its error.
   A write is at most 1,023 bytes, a command at most 16 words.
2. **Reading** gives the current state **as commands**: the lines that, written back to this file (or, where it
   says, a file it names), recreate it. Defaults are included, so the text is complete. Lines that can't be written
   back (counters, read-only facts) start with `#` and are ignored on writing, so the whole text can still be written
   back.
3. **Errors** are text: an unknown verb gives `unknown control message: foo` (the line as it was written), a bad
   argument says which.
4. **`help`**, written, makes the next read give the verbs this file takes, one per line with their arguments, then the
   state again on the read after. It's the file's, not the writer's (`echo help >ctl; cat ctl` is two processes):
   whoever reads it next gets the help, and the state again once a read has reached its end. The kernel remembers
   help asked of at most 8 files at once, forgetting the oldest.

The kernel's control files share one parser (`port/parse.c`: `ctlwrite` and `ctlread`), so the rules can't drift
between devices; a file server's control files follow them by convention.

So `cat ctl > saved` and `cat saved > ctl` save and restore any device's state. For example:

```
% cat /dev/sdC0/ctl
# model VBOX HARDDISK 1.0
# sectors 8388608 512
readonly
% cat /dev/eia0ctl
b115200
l8
pn
s1
% cat /dev/pointerctl
accel 2
swap off
touch mouse
% cat /proc/42/ctl                       # a sandboxed process
pri 8
limit procs 1024
limit fds 1024
limit mem none
devmask -IPSgklstu
nomount
```

(`devmask` lists the devices taken away, in the order of their letters' codes; a process with all of them reads
`devmask -`, which written back changes nothing. A mask only shrinks, so replaying a saved one can't widen it.)

A test boots Torch, reads every control file in the default namespace, writes each back unchanged, and reads it
again: the two reads must match ([build.md](build.md), "Replay test"). That's `replay` (replay(1)), in the case
`os_replay`: a control file is one whose name is or ends in `ctl`.

## Namespaces

A namespace (`Pgrp`) is a mount table: entries from a (channel's device, qid) to a list of channels, each with flags.
Processes share their parent's, copy it (`rfork(RFNAMEG)`), or start clean (`RFCNAMEG`, which leaves nothing bound:
`/` is still the process's root, with only what that device has, and `#` names). A namespace holds at most 4,096
members of unions in all; one more fails with `mount table full`.

| Call | Effect |
|-|-|
| `bind(new, old, flags)` | Makes the file or directory `new` appear at `old`. `MREPL` replaces; `MBEFORE` and `MAFTER` make `old` a union with `new` first or last; `MCREATE` lets files be created in `new` through the union |
| `mount(fd, afd, old, flags, aname)` | The same for the root of a 9P server talking on `fd` (authenticated with `afd`, or -1), with `aname` choosing which of its trees |
| `unmount(new, old)` | Takes `new` out of `old`'s union, or everything at `old` if `new` is nil |

**Unions**: a walk tries each member in order; a `create` goes to the first member with `MCREATE`, and a directory
something is bound on refuses creates (`mounted directory forbids creation`) if no member has it, as Plan 9's does;
reading the union directory reads each member's entries in turn, a name appearing once. `MBEFORE` or `MAFTER` at a
file nothing is bound on yet makes that file the union's other member, so `bind -a '#m' /dev` keeps `/dev`'s own
entries. Binding a union copies its members, each with its own `MCREATE`, and the first with the bind's flags too. A file can only be bound on a file, a directory on a directory
(`inconsistent mount`). The rule from Torch on Flare's hardening: a
member whose file exists but can't be opened right now (`file in use`, a server busy) stops the search with that error
rather than moving on to the next member's file of the same name.

`/proc/n/ns` and the `ns` command print a namespace as the `bind` and `mount` commands that rebuild it, as on Flare:
the mount points oldest first, each union's first member bound and the rest added after it (`bind -a`), so the order
comes out the same. `newns(user, file)` in the library builds a namespace from such a file, starting from a clean one
(`RFCNAMEG`); `addns` adds to the one there is. `newns` reads the file first: in the clean namespace `/` is the boot
image, whose file of that name is another. The command newns(1) runs a program in such a namespace, but binds what was
at `/` there again first, so that a system on a disk keeps its files.

### The default namespace

`init` builds it from `/lib/namespace`, after attaching the root file system ([userland.md](userland.md),
"Startup"):

```
# /lib/namespace: the namespace every process starts from.
# '#x' names are quoted, since # starts a comment in rc.
bind -a '#R' /                 # the boot image, behind the disk
bind -a '#R/bin' /bin
bind '#c' /dev
bind -a '#m' /dev
bind -a '#v' /dev
bind -a '#A' /dev
bind -a '#t' /dev
bind -a '#S' /dev
bind -a '#P' /dev
bind -a '#u' /dev
bind '#p' /proc
bind -c '#s' /srv
bind -c '#e' /env
bind '#d' /fd
bind '#I' /net
bind -a '#l' /net
bind -c '#g' /n/seg
```

The root itself (`bind -c '#H/main' /`, or `#R` alone for a live boot) is bound by `init` before it reads this file,
since the file is on it. The servers are mounted by `/lib/startup`, which starts them after this file is read and
shares `init`'s namespace, so every shell has them:

```
ramfs -s tmp; mount -c /srv/tmp /tmp      # N4
dns; cs                                   # N7: each mounts itself, after what's at /net
```

A namespace built later from this file (`newns`) mounts them from their posts with lines of its own, as `ns`
prints them: `mount -c '#s/tmp' /tmp`.

### Standard directories

| | |
|-|-|
| `/bin` | Programs: the disk's, with the boot image's after it |
| `/lib` | System files: `namespace`, `startup`, `motd`, `ndb/`, `font/`, `keyboard/` |
| `/adm` | The machine's own state: `keys/` (Tinderbox's store), `timezone`, `log/` |
| `/home` | The owner's files. One owner, so one home: `$home`, which `init` sets; `lib/profile` in it is rc's start-up file |
| `/sys` | Sources (`/sys/src`), C's headers (`/sys/include`, ape's in `/sys/include/ape`: design.md, D18) and manual pages (`/sys/man`), and Ember's description (`/sys/doc/ember.md`) |
| `/x86_64`, `/arm64` | Each machine's own: `include/` (D18), the C headers that differ by machine. Plan 9's `/$objtype`; every image has both, as Plan 9's tree had every machine's, so a program can be compiled for the other |
| `/dev`, `/proc`, `/srv`, `/env`, `/fd`, `/net` | Bindings (above) |
| `/n` | Mount points: `/n/ash`, `/n/boot` (the EFI system partition), `/n/seg`, imports from other machines |
| `/tmp` | A `ramfs`, emptied at each boot |

## File servers

A file server is an ordinary process that answers 9P2000 messages on a file descriptor. `mount` attaches it to a
namespace; the kernel's mount driver (`#M`) turns each operation on its files into 9P requests (`Twalk`, `Topen`,
`Tread`...) and the replies into results. Requests from many processes are outstanding at once, matched by tag, so one
slow request (a window waiting for a line) holds up nothing else, which is what Torch on Flare's tagged mount
device (M10) did with its own protocol. No kernel process reads the replies: as in Plan 9, the first process waiting
on a connection reads them, handing each to the process that asked, until its own comes, and then another waiting
takes over. An interrupted request sends `Tflush` and waits for its answer (a reply to the request that comes first
means it happened), but for the first request of all, `Tversion`, which has no tag to flush: interrupted, it ends the
connection, so `^C` works on a call to something that never answers; a process killed while it waits leaves both to be freed as their answers come, so a tag is never
used again while the server may still answer it. A reply that doesn't make sense (a count larger than asked, a bad
stat record) fails that request alone (`mount rpc error`, `malformed stat buffer`). A message whose size field is
impossible, the end of the connection, or a write to it that may have sent half a message ends it (a pipe takes a
message whole or not at all, so an interrupted write to one doesn't): everything mounted from it is then hung up
(`i/o on hungup channel`), and can still be unmounted, since naming a mount point as `old` (`bind`, `mount`,
`unmount`) never walks into what's mounted there. Mounting an open file that's already a connection uses it again,
with an attach of its own: a post mounted by many processes is one client to its server. `fversion` agrees the
version and message size ahead of `mount`, but a connection keeps them only while something is mounted from it.

**Posting** (`/srv`): a server writes the number of an open file descriptor to a new file in `/srv`; opening that
name later gives the same open file, so other processes can `mount` the server. Removing the post drops the reference.
When nothing holds a connection any more (no mount, no post, no open file), the kernel closes it, and the server reads
end-of-file and exits.

**`lib9p`** ([userland.md](userland.md)) does the protocol for a server: the server provides functions for the
operations it supports, as `lib/fsrv.em` did on Flare, and `lib9p` handles fids, tags, flushes, and requests answered
later.

**`9P2000` and its variants**: the mount driver speaks plain 9P2000. It is to accept a server that answers `Tversion`
with `9P2000.u` (as Linux and QEMU's servers can) and ignore the extension fields, so a Linux machine's directory can
be mounted (not yet: with the first such server to test against, N5's virtio or N7's network). Torch's servers answer
9P2000.

## Confining a program

A sandbox is three things, all set before the program is `exec`'d:

1. **A namespace with only what it needs**: `rfork(RFCNAMEG)` (empty) or `rfork(RFNAMEG)` (a copy), then binds of the
   directories it may use, and `unmount` of anything it shouldn't see.
2. **A device mask**: `devmask -IlSu...` written to `/proc/n/ctl` removes devices from the set whose `#x` names the
   process may attach. A mask only shrinks, and children inherit it. Without `#S`, `#I` and `#l`, a program can't reach
   a disk or the network directly whatever it's bound, which matters since `#x` names bypass the namespace.
3. **No new mounts**: `nomount` in `/proc/n/ctl` (Plan 9's `RFNOMNT`) stops `mount`, `bind` of `#` names, and
   attaching devices, so the namespace can't be widened again (`segattach` of a `#g` name is refused by the mask, not
   by `nomount`: it adds memory, not names). Unlike Plan 9's, it also stops `unmount` and
   `rfork(RFCNAMEG)`, either of which would show again what the sandbox covered (the writable tree under an `rofs`,
   all of `/`); binds of names it can already reach still work.

Then the program can name only what was bound, and the kernel enforces it in `namec` alone; there's no second
permission system to get wrong. The `sandbox` command does the three steps from its options, then `exec`s the
program:

```
% sandbox -bind /home/downloads /tmp -nonet -ro / hget https://example.com/x.tar
```

With no options it gives a copy of the namespace and of the environment without `#S`, `#u`, `#P`, `#k`, `#s`, `#g`,
`#t`, `#v`, `#m`, `/proc` and `/srv` (the devices masked, their binds and what's at the two directories taken out), and with
`nomount`. `/srv` goes because posts are one directory for the whole machine: a program that can open one has the
server's whole tree over 9P without mounting anything, and one that can remove one can post its own in its place. A
sandbox that needs a server gets it mounted, not posted. `#g` goes for the same reason: its segments are one
directory for the machine, and any program that can name one can read and write every other program's memory in it. The
screen and the pointer (`#v`, `#m`) are the owner's: a program that could attach the one could draw anything, a prompt for a passphrase
say, and read everything shown. What drivers that are programs write to, `#c/kbdin` and `#l/nic`, goes with `#u`: a process that may not have that can't open them, or it could
type at the shell outside. `-nonet` takes `#I`, `#l` and what's at `/net` away too.

`-ro dir` mounts a read-only view of `dir` over it: `rofs`, a small file server that passes reads through to the
tree as its own copy of the namespace shows it and refuses every change (`file system read-only`), its files showing
no `w`. Everything under `dir` is then seen through it, servers mounted there (`/tmp`) and directories bound there
included, except devices: each `bind` that `ns` shows from a `#` name below `dir` is made again over the view, so
`/dev/cons` is still the console and `/env` still the environment. `-bind new old` binds the directory `new` at `old`
with creates allowed (`MREPL|MCREATE`), after the `-ro`s but with `new` named as it was before any of them, so in the
example `/tmp` is the writable downloads directory in a tree that is otherwise read-only. (Each `new` is held as
the current directory of a process sharing the namespace while the views are mounted: a name can't be kept any
other way.)

## Permissions

Files carry 9P's mode bits and owner names (D7). Locally, only the owner bits mean anything: `r`, `w`, `x`, and the
flags `DMAPPEND` (writes go to the end) and `DMEXCL` (one open at a time). `chmod +w`, `-w`, `+x`, `-x`, `+a`, `+l`.
Hearth enforces them; the kernel devices set them on their files (a read-only device's files have no `w`). There is
no other check: who you are doesn't matter, only what you can name.
