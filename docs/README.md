# Torch

Torch is an operating system for real computers: x86-64 PCs from the first 64-bit laptops to today's, and 64-bit
ARM phones and boards. It started life on Flare, a 16-bit fantasy computer, as a small Unix in the shape of the
1975 Sixth Edition with Plan 9's best ideas added (`../original docs/`). This is the same system grown up: the
same shape and the same ideas, freed from 64 KB address spaces and 52 KB of kernel, and turned into something
with an identity of its own.

**Status: being built**, milestone by milestone: [log.md](log.md)'s table says what there is. These documents say what will be built,
why, and in what order. They follow the Flare docs' habits: each one says what's decided, gives the reasons, and is
corrected as the work proves it wrong.

## Reading order

| If you want | Read |
|-|-|
| What Torch is and why you'd want it | [pitch.md](pitch.md) |
| How to use Torch as it is today, for newcomers and Linux users alike | [userguide/users guide.md](userguide/users%20guide.md) |
| The ideas, the heritage, and the decisions behind them | [design.md](design.md) |
| How the kernel works | [kernel.md](kernel.md) |
| Devices, namespaces, 9P, `ctl` files | [files.md](files.md) |
| Disks, Hearth, Ash, the boot image | [storage.md](storage.md) |
| TCP/IP, `/net`, sharing machines, keys | [network.md](network.md) |
| The screen, input, Lantern (windows) | [graphics.md](graphics.md) |
| System calls, registers, executables | [abi.md](abi.md) |
| The libraries, the shell, the programs, Ember | [userland.md](userland.md) |
| Ember, Torch's own language, and `ec` | [ember.md](ember.md) |
| Which hardware, which drivers, which boot paths | [platforms.md](platforms.md) |
| Getting it onto the old laptop and the phone | [bringup.md](bringup.md) |
| Building, running in QEMU and VirtualBox, testing | [build.md](build.md) |
| What gets built in what order | [roadmap.md](roadmap.md) |
| Lantern's modernization plan and rationale | [lantern-modernization.md](lantern-modernization.md) |

`../original docs/` holds Flare's documents: `os.md` (Torch on Flare's plan and history, M0–M12 and hardening),
`kernel.md` (its reference), `torch-guide.md` (its user guide), `hardware.md`, `ember.md`, `storage.md`, `todo.md`.
These docs refer to that system as **Torch on Flare** and to this one as **Torch**.

## The short version

- **A personal computer's OS, not a time-sharing system.** One owner, no `root`, no logins at the console. What a
  program can touch is what its namespace contains.
- **Everything is a file, and every file can travel.** Devices, processes, the network and windows are file trees;
  any tree can be exported to your other machines over 9P, sealed with keys made when you paired them. The laptop
  can mount the phone's `/dev`.
- **State reads as the commands that make it.** Read any control file and you get the text that, written back,
  recreates that state. `ns` already did this on Flare; on Torch every `ctl` file does.
- **Nothing fails by surprise.** Memory is never overcommitted, so running out is an error at the call that asked,
  not a killed process later. Files are journaled. Every day's files are kept, deduplicated, in Ash
  (`/n/ash/2026/1116/...`).
- **Small enough to read.** The portable kernel has a budget in lines, as Torch on Flare had one in bytes. 38
  system calls, no `ioctl`, no signals, no dynamic linking, no symbolic links.

## Names used throughout

| Name | What it is |
|-|-|
| **Torch** | The operating system |
| **Hearth** | Torch's disk file system, in the kernel (`#H`) |
| **Ash** | The archive of daily snapshots, a file server in user mode (`/n/ash`) |
| **Lantern** | The window system, a file server in user mode, after Plan 9's rio and Torch on Flare's `wm` |
| **Tinderbox** | The key agent: holds this machine's keys and its paired machines' (`/n/keys`) |
| **rc** | The shell, Torch's dialect of Plan 9's |
| **Ember** | Torch's own systems language, from Flare; native compiler later (roadmap N14) |
| **carry** | Run a command on another of your machines, with this one's terminal: "carry the torch" |
