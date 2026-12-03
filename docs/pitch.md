# Torch: the pitch

*For anyone deciding whether Torch is worth their time: what it is, what it feels like, and what it isn't. The
sessions below show the design. Nothing of native Torch is built yet ([roadmap.md](roadmap.md)).*

## One computer, many machines, all of it files

You own a laptop and a phone, maybe an old desktop. Each runs a separate operating system. Each has its own
files, its own idea of a "device", and its own permissions model built for a 1970s computer with forty users
sharing one CPU. Moving a file from one to the other means a cloud service, a cable, or an app.

Torch starts from a different place. **You are the only user.** Your machines are one system that happens to be
spread over several boxes. Everything on each of them is a file: the keyboard, the screen, each window, each
process, each network connection, the battery, the camera. A file can be reached from any of your machines,
because Torch shares files between machines natively, encrypted with keys the machines exchanged when you paired
them.

```
% pair phone                          # once: both screens show 417 902, you confirm on both
% import phone /dev /n/phone          # the phone's devices, here
% cat /n/phone/power
# ac off
# battery 64 discharging 5h12m
% import phone /home /n/phonehome     # and its files
% cp /n/phonehome/notes/list.txt /home/notes/
% carry phone                         # a shell on the phone, using this keyboard and screen
phone% ls /dev
...
```

## What it feels like

**Small and readable.** Torch has 38 system calls. There is no `ioctl`: devices are controlled by writing text
to `ctl` files. There are no signals, only notes (short strings like `interrupt`). There are no shared
libraries, no symbolic links, no `root`. The kernel is meant to be read in a few evenings.

**Your namespace is yours.** Every process has its own view of the file tree. `/dev/cons` in one window is that
window's console, and in another window it's a different one, so every text program works in a window without
knowing windows exist. A sandbox is a namespace with less in it:

```
% sandbox -bind /home/downloads /tmp -nonet hget https://example.com/file.tar
```

That program sees `/tmp` and nothing of your home directory, and the network isn't there at all.

**State you can read is state you can save.** Every control file reads back as the commands that would recreate
it:

```
% cat /net/ipifc/0/ctl
bind ether /net/ether0
add 192.168.1.40 255.255.255.0
% cat /dev/audioctl
rate 44100
volume 70
% cat /dev/audioctl > /lib/saved/audio      # and later: cat /lib/saved/audio > /dev/audioctl
```

**Nothing is lost.** Hearth, the disk file system, journals what it changes, so a pulled plug costs at most the last few
seconds. Each day Ash keeps a snapshot of your files, sharing everything that didn't change, so yesterday's
version of anything is a path:

```
% yesterday /home/notes/torch.txt
/n/ash/2026/1115/home/notes/torch.txt
% diff /n/ash/2026/1101/home/notes/torch.txt /home/notes/torch.txt
```

The phone can keep its snapshots on the laptop's disk, over the same sealed link.

**Failure is an answer, not a surprise.** Torch never promises memory it doesn't have. When memory is short,
`fork` and `exec` and `brk` say `out of memory` to whoever asked, and nothing already running is killed to make
room. Errors are text (`/tmp/x: file does not exist`), and so is a process's exit status.

**Windows, the old-fashioned way.** Lantern gives you overlapping windows, a mouse menu, and text that you can
select and run. Each window is a directory of files: a script can make a window, label it, move it, read
everything it shows.

## Who it's for

- People who want to understand their whole computer, and have it fit in their head.
- People who liked Plan 9's ideas but wanted them on the hardware they own, including a phone.
- People who own several machines and want them to behave as one.
- Students of operating systems: Torch is small enough to read and real enough to boot on a laptop.

## What it isn't

- **Not a Linux replacement.** It won't run Linux programs, browse the modern web with a full browser, or drive
  every GPU and Wi-Fi card. Programs written for Torch, or ported to it, run.
- **Not multi-user.** If two people share a machine, they each get a Torch of their own, or one of them carries in
  from their own machine.
- **Not a Plan 9 clone, and not a Unix.** It keeps V6's small, plain kernel and Plan 9's namespaces and 9P, and
  then makes choices of its own: no `root`, replayable control files, memory never overcommitted, daily archives
  built in, pairing between your machines.

## Where it runs

| | |
|-|-|
| First | Virtual machines: QEMU and VirtualBox, on any PC |
| Then | x86-64 PCs and laptops, from 2004-era 64-bit machines to new ones, by BIOS or UEFI, from a USB stick |
| Then | 64-bit ARM: QEMU's `virt` board, then a real phone with an unlockable bootloader, booted from RAM so Android stays untouched |

Wi-Fi, Bluetooth and accelerated graphics are out of scope for a long time. A wired network (built in, or a USB
Ethernet adapter) is how a Torch laptop goes online.

## Where it came from

Torch was first written for Flare, a fantasy 16-bit computer, to find out whether a real operating system could
fit in it. It could: virtual memory, processes, copy-on-write `fork`, namespaces, a window system, a shell, an
editor, an assembler and a Lisp, on two CPUs, in a kernel that ended with 4 bytes to spare. Native Torch keeps
what that proved and adds what didn't fit: networking, real disks, many cores, shared program text, archives, and
machines that know each other.
