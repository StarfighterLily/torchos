# Torch: storage

Disks and what's on them: the storage device `#S` and its write protection, partitions, the block cache, Hearth
(the native file system), Ash (the archive of daily snapshots), the boot image `#R`, FAT for the EFI partition and
USB sticks, and how a disk is chosen at boot and installed. Decision D13 in [design.md](design.md) is the reason
Hearth is shaped as it is.

## The storage device, `#S`

Each disk is a directory, named by controller type, controller letter and unit (Plan 9's convention):

| Prefix | Controller | Driver |
|-|-|-|
| `sdV` | virtio-blk (QEMU) | `drivers/virtio-blk.c` |
| `sdC` | AHCI SATA (VirtualBox, most laptops 2008–2018) | `drivers/ahci.c` |
| `sdN` | NVMe (laptops from about 2016) | `drivers/nvme.c` |
| `sdD` | IDE/PATA in legacy mode (old laptops, VirtualBox's PIIX) | `drivers/ide.c` |
| `sdU` | USB mass storage, served by `usb/disk` in user mode and attached to `#S` as a file (below) | [platforms.md](platforms.md) |
| `sdM` | eMMC/UFS (phones), if ever | Device-specific |

A disk's number is its place on its controller where the controller has places: `sdC2` is the disk on an AHCI
controller's port 2 (a second AHCI controller's ports are numbered on from the first's last), and `sdV0`, `sdV1`
are virtio disks in the order PCI finds them. An AHCI port holding anything but a disk (a CD drive) is left out
with a `torch:` line.

`/dev/sdC0/` holds `ctl`, `data` (the whole disk as one file, read and written at any byte offset; the driver splits
and aligns), one file per partition, and where the disk can be asked `identify` and `smart` (below).

A driver gives `#S` (`port/devsd.c`) an `SDunit` for each disk with `sdadd`: its name, model, sector count and
sector size, and a `bio` function that reads or writes whole sectors through a buffer of at most 64 KB that `#S`
gives it, physically contiguous so the device can be handed it. `#S` does the rest: byte offsets cut into sectors,
a part of a sector read before it's written, one request at a time on a disk, and the write protection below.

**A disk's write cache.** A disk may answer a write that is only in its own memory, and write those it has in any
order. A driver whose disk keeps such a cache gives `#S` a `flush` too (AHCI: `FLUSH CACHE EXT`, if IDENTIFY says a write
cache is on; virtio-blk: `VIRTIO_BLK_T_FLUSH`, if the device has `F_FLUSH`, without which it writes through), and the
disk's `ctl` says `# write cache`. `#S` flushes a disk, if it's been written since the last time, for
`fsync` of any of its files (a wstat that changes nothing, Plan 9's convention), when a file of it opened for writing is
closed, when `readonly` is written to its `ctl`, and as the machine ends. `fsync` is how everything above asks: the block
cache's `bsync`, so Hearth's commits; a Hearth whose disk is a file in another, whose commit that makes; `fatfs`, between
the writes whose order matters; `mkhearth` and `mkfat`. A flush that fails is an error to whoever asked; nothing
tells which of the writes before it are lost.

**Any file can be a disk.** `attach name file [sector [model]]`, written to `#S/sdctl`, opens the file in the writer's namespace
(to write too, if it can be) and makes a disk of it, `sd` and more letters or digits: its sectors are the file's bytes (what's past the last whole one is left out), its flush an `fsync` of the file, and
everything above, partitions, write protection and all, is as for any other. That is how a disk's driver can be a program: `usb/disk` serves
its disk as a file by 9P and attaches it. Each has a kernel process that does its reads and writes, through a buffer of its own, so that a note or a kill cuts no disk's transfer short, as it
can't a controller's; one that takes three minutes fails (`disk not answering`) and the disk with it. `detach name` takes one away (the machine's own can't be). Whoever has a file of it open
then gets `i/o on hungup channel`: the block cache, so a Hearth on it stops taking changes, and is still to be detached by whoever
attached it. Reading `sdctl` gives the commands for what's attached (principle 4); a disk attached already from the same file is left as it is. A
disk's number in `#S` is never used again, so a file of a disk that's gone never reaches another. At most 16 disks in all.

**Partitions** (`port/sdpart.c`) are found through sector 0. Behind a protective MBR (an entry of type `EE`, as UEFI
requires of a GPT disk; a hybrid MBR has one too) they come from the GPT: its primary header, or the backup in the last
sector if the primary's header or entries fail their CRC. Behind any other MBR they are its four primary partitions
(extended ones aren't followed); Torch reads MBRs but never writes one. A GPT without a protective MBR is not
believed: an MBR image written over a disk that had a GPT leaves the old backup GPT whole in the last sectors, and
those partitions are not the disk's. A partition's file is its sectors and no others, under the
disk's write protection. A partition is named by its GPT name where that is a plain file name (ASCII letters, digits,
`.` `-` `_`, starting with a letter or digit, at most 27 bytes, not `ctl`, `data`, `identify`, `smart` or `p` and digits) and no other
partition's: `hearth`, `ash`. Otherwise the EFI system partition is `esp` (by its type, so Windows' "EFI system
partition" is found too) if no other would be, and anything else is `p` and its entry's number counting from 1, which
another partition changing doesn't move. A Hearth partition's GPT type is Torch's own,
`F31A4727-2183-4AEA-81F7-09AA8D8E73DC` (made for it, so no other system takes the partition for one of its own; Torch
itself finds Hearth by its superblock, not the type), and an Ash arena's is `2E3B67D4-90E3-41D8-8F30-FC462A3E3610`, for the same reason. A disk has at most 16 partitions in `#S`; entries past those, or outside the
disk's usable sectors, are left out with a `torch:` line saying so.

The table is read when the disk's directory or `ctl` is first looked at (drivers find disks before there are
processes to wait for one), and again when `partitions` is written to `ctl`, as the installer does after writing a
GPT. A partition that has the entry and the sectors it had before is the same one, whatever it's called now, and a file of it
that's open goes on: a partition can be added to the disk the root is on. A file of one that moved or went fails
(`partition table changed`) rather than reach sectors that now belong to something else, and still does if the
partition comes back. (A file's qid is its partition's entry number and a version, which a partition keeps from one table to the next only
if neither its entry nor its sectors changed.) If the disk fails while the table is read, the error is
returned (to the `ls`, the `ctl` read or the `partitions` write) and the table stays as it was, so the next look tries
again.

**`disk/part`** (disk/part(8)) prints a disk's table and changes a GPT: `add name [size]`, `del name`, `name old new`, `new` (an
empty one) and `fix` (both copies from the good one, the backup at the disk's end). It's a program: the kernel only reads
tables. It writes the copy that isn't being believed, flushes, and then the other, so a machine that stops leaves the old table
or the new one; keeps the entries where they are and as many as they are, for Limine's stage 2 may be right after them
("Installing", 5); changes nothing but by `fix` on a disk whose backup isn't at its end, where the kernel looks; starts partitions on whole
megabytes; and refuses any change that takes away, moves or renames a partition that `#H/ctl` says a Hearth is attached from (`#H` knows it by the name it had). It asks
nothing and makes nothing writable: the disk's `ctl` has to say `writable` already, and `new` refuses a disk that isn't
empty unless it's told `-f`. `inst` and it share `lib/libdisk` (disk(2)), whose names for partitions are the kernel's.

**What a disk says of itself.** A driver that can ask gives `#S` two more functions, and the disk two more files, which can only be read:
`identify`, what it answers to ATA's IDENTIFY DEVICE (512 bytes), and `smart`, if it keeps SMART (1026: READ DATA, READ THRESHOLDS, and the two
bytes RETURN STATUS answers in). The disk is asked at each read. AHCI's driver has both; virtio-blk's has nothing to ask, and `usb/disk` doesn't
(a stick has no SMART, and what a USB case around a disk passes on varies). The bytes are the disk's own, as they come: **`disk/sd`** (disk/sd(8)) says what's in them, since which
attribute means what is the disks' makers' custom and no business of a kernel's. There is no file to give a disk a command through, as Plan 9's `raw` is: a command
can erase a disk or change its firmware, and what's below would be a rule with a hole in it.

### Write protection

**A disk is read-only until its `ctl` says otherwise.** Every `#S` unit starts `readonly`; writing `writable` to its
`ctl` allows writes, `readonly` stops them. `init` makes writable only the disks the boot configuration names (the
root's disk, the Ash disk), and the installer asks before making any other writable. The reason: Torch will be tried
on a laptop that has another OS on its internal disk, from a USB stick, and nothing Torch does by accident (a bug in
Hearth, a mistaken `cp` to `/dev/sdC0/data`) can reach that disk unless someone wrote `writable` to it.

```
% cat /dev/sdN0/ctl
# model Samsung SSD 970 EVO 500GB
# sectors 976773168 512
# partitions esp p2 p3 p4
readonly
```

## The block cache

V6's buffer cache, the same shape (`port/bcache.c`). A `Bdev` is a file used as a disk, usually a partition of `#S`,
cut into 4 KB blocks. `bread(dev, blockno)` returns a locked `Buf` with the block's contents, reading it if it isn't
cached; `bget` the same without reading, for a block about to be written whole. The holder gives it back with
`brelse` (unchanged), `bdwrite` (dirty, to be written later) or `bwrite` (written now, the caller waiting). Dirty
blocks are written by the `kflush` kernel process every 5 seconds, oldest first, passing over any block someone
holds; or by `bsync(dev)`, which writes every dirty block the device has, waiting for those others hold, and flushes
the device, so that when it returns they are all on the disk itself (and when the journal requires, below). So a
process holding a `Buf` never calls `bsync`. Whoever writes a dirty block behind takes with it the dirty ones next to it on
the disk, up to 16 (64 KB) in one transfer; if that fails, each is tried alone. `bahead(dev, blockno, n)` reads blocks
that will be wanted, those next to each other at once; it never fails, and takes no memory anyone else might want. A write behind that fails is reported by the device's next `bsync` (and a `torch:` line), and the
block isn't retried, but keeps what it holds and its place in the list: a read finds that, the newest there is, not
the older copy on the disk (whose journal may have committed the newer), until the block is given back as any clean
one is. Hearth's next `bsync` has said the disk failed by then, and it takes no more changes. A block whose read
failed is forgotten, and goes to the end of the list, the first to be given back.

A journal needs blocks that are changed but mustn't be written yet. `bpin` gives a block back **pinned**: off the
dirty list (what it had there isn't written either), passed over by kflush, `bsync` and the dirty limit, and never
given back for memory, until `bdwrite` or `bwrite` lets it go; `bdiscard` forgets a block, pinned or not, so the next
`bread` reads the disk. Closing a device drops its pinned blocks unwritten. How many there are is the file system's to
bound (Hearth's transaction, a quarter of its journal).

Each block is a page of its own, committed as a program's memory is ([kernel.md](kernel.md), "Commit"): the cache
grows while there is memory nobody has been promised, and when a commit would fail it gives back the blocks nobody
holds that aren't dirty, least recently used first. When nothing more can be committed, a new block takes the place
of the least recently used idle one; only if every block is held, dirty or pinned does the cache commit as anyone would,
which may drop a program nobody runs from the image cache. A dirty block can't be given back until it's written, so
there are at most a sixteenth of the commit limit (at most 32 MB) of them; past that `bdwrite` writes at once (a failure
being `bsync`'s to report). The
`Buf`s themselves are the kernel's heap, so there are only as many as would take about a quarter of the memory kept
back for the kernel. Closing a device writes its dirty blocks and forgets the rest; it fails while any is held, and
a `bread` while it closes fails. `/dev/sysstat` shows `blocks N dirty M`.

The cache holds both metadata and file data for Hearth; the image cache ([kernel.md](kernel.md)) holds program text
separately. (The name `Buf` is V6's; Plan 9's `Block` is left for the network's queues.)

## Hearth

Hearth is Torch's disk file system: V6's inodes and directories, ext2's practical choices, a metadata journal for
crash safety, and the rule that everything but the superblock and the journal is a file.

### Layout

Blocks are 4 KB. Block numbers are 64-bit. All integers are little-endian.

| Block | Contents |
|-|-|
| 0 | Unused (room for a boot sector) |
| 1 | The superblock |
| 2 – 2+J−1 | The journal (J blocks; 8,192 = 32 MB by default, less on small disks) |
| the rest | Every other block belongs to some file, or is free per the bitmap file |
| last | A copy of the superblock, written before each write of block 1 that isn't through the journal ("Crash safety") |

**The superblock**: the magic `HEARTH1\0`, the version, the block size, the block count, the file system's 128-bit
UUID and its name, where the journal is and how long and where replay starts, the count of free blocks and of
inodes in use, a clean/dirty flag, the times it was made, last mounted and last checked, the first of the files
removed while open ("Crash safety"), and the inode table's own inode (the table can't hold the inode that says where the table is). The special files' inode numbers are fixed
(below), so the superblock doesn't name them.

**Special files** (inodes below 16, not visible in any directory):

| Inode | |
|-|-|
| 1 | The inode table: inode n is at byte offset n × 256 of this file. It grows as inodes are allocated. Its own inode is in the superblock; slot 1 of the table is left empty |
| 2 | The root directory |
| 3 | The block bitmap: one bit per block, 1 for in use |
| 4 | The inode bitmap: one bit per inode |
| 5 | The name table: owner names used in inodes, so an inode stores a 32-bit index (one owner, but 9P wants names, and files copied from other machines keep theirs) |
| 6 | A directory kept for the checker, empty (it uses `/lost+found`, which can be seen) |
| 7–15 | Kept for later (allocated, empty). Ordinary files start at 16 |

Because the inode table and bitmaps are files, the file system grows (onto a larger partition) by growing those
files and the bitmap's range, not by moving fixed regions.

**An inode** (256 bytes): mode (type, permission bits, `DMAPPEND`, `DMEXCL`), flags, the qid version, length,
times (access, modify, change, create; nanoseconds since 1970), owner and last modifier (name-table indexes), the
parent directory's inode (for `..` and the checker), a CRC32C, and the data map:

- **Inline data**: a file of 160 bytes or fewer is kept in the inode itself (configuration files, scripts, directories
  with a few entries).
- **Otherwise extents**: 20 inline extents, each 8 bytes: a 48-bit starting block and a 16-bit length (up to
  65,535 blocks, 256 MB). Then one pointer to an **extent block** (509 more extents and a pointer to the next extent
  block). A file written in one go on a disk with free space is a handful of extents whatever its size. Extents
  map the file's blocks in order and there are no holes: a write past the end fills the gap with zeros.

**Directories** are files of records: inode number (64-bit), record length (16), name length (8), file type (8),
and the name (1–255 bytes of UTF-8, not NUL-terminated, case kept and significant). A removed entry's space joins
the record before it. A directory larger than one block gets an in-memory hash index when it's first searched, built
from its blocks: where each name is, and the room in each block. No index is stored, so there's nothing to keep
consistent; it only says where to look, and the record there is compared. Each file system keeps the last 8
directories', 2 MB of them at most; a directory too large for that, or damaged, or with no memory to spare, is read from
the start.

No hard links (each inode has exactly one name, so `..` and Ash are simple) and no symbolic links ([design.md](design.md),
§5): `bind` does their work.

### Byte by byte

All integers little-endian, at the offsets given; anything not listed is zero.

**Metadata blocks** (the superblock and its copy, directory blocks, the bitmaps, the name table, extent blocks, the
journal's descriptor and commit blocks) end in a 16-byte **trailer**, so 4,080 bytes of each are contents:

| Offset | |
|-|-|
| 4080 | u64: the block's own number (the superblock's copy says the last block) |
| 4088 | u32: what kind of block: 1 superblock, 2 directory, 3 bitmap, 4 name table, 5 extent block, 6 journal descriptor, 7 journal commit |
| 4092 | u32: CRC32C (Castagnoli, as iSCSI and ext4) of bytes 0–4091 |

Inode table blocks have no trailer: each inode carries its own number and CRC, so 16 fit a block exactly. Blocks of
ordinary files have none either; their contents are the file's.

**The superblock** (block 1):

| Offset | |
|-|-|
| 0 | `HEARTH1\0` |
| 8 | u32 version (1); 12: u32 block size (4096) |
| 16 | u64 blocks in the file system |
| 24 | the UUID (16 bytes); 40: the name (32 bytes of UTF-8, NUL-padded, at most 31) |
| 72 | u64 the journal's first block; 80: u64 its length in blocks |
| 88 | u64 the journal block where replay starts; 96: u64 the sequence number expected there |
| 104 | u64 free blocks; 112: u64 inodes in use |
| 120 | u32 flags: 1 clean (unmounted properly; a mount clears it and an unmount sets it) |
| 128 | u64 made; 136: last mounted; 144: last checked (nanoseconds since 1970) |
| 152 | u64 the inode of the last file removed and still open, 0 if none |
| 256 | the inode table's inode, 256 bytes, as below |

**An inode** (256 bytes; inode n at byte n × 256 of the table):

| Offset | |
|-|-|
| 0 | u64 its own number (0 in a free slot) |
| 8 | u32 mode: 9P's `DMDIR` 1<<31, `DMAPPEND` 1<<30, `DMEXCL` 1<<29, and the permission bits 0777 |
| 12 | u32 flags: 1 in use, 2 the data is inline, 4 removed and still open |
| 16 | u32 the qid version (bumped by each change to the contents); 20: owner; 24: last modifier (name-table indexes); 28: generation (bumped each time the slot is used again, for qids) |
| 32 | u64 length in bytes; 40: u64 the parent directory's inode |
| 48 | u64 times: access, 56 modify, 64 change, 72 create |
| 80 | u64 the first extent block, or 0 |
| 88 | 160 bytes: the inline data, or 20 extents |
| 248 | u32 with flag 4: the inode of the file removed before it and still open, 0 if none |
| 252 | u32 CRC32C of bytes 0–251 |

**An extent** (8 bytes): bits 0–47 the first block, 48–63 how many (an extent of length 0 ends the list). **An
extent block**: u64 the next extent block (or 0) at 0, then 509 extents from 8.

**A directory record**: u64 inode, u16 record length, u8 name length, u8 type (1 file, 2 directory), then the name;
records begin on 4-byte boundaries and never cross a block. A directory of blocks has one record or more filling
each block's 4,080 bytes (inode 0: unused space), and its length is its blocks × 4,096. An inline directory is the
records and nothing else, its length their total; it becomes a block when an entry won't fit in 160 bytes.

**The journal's blocks.** A transaction is one or more descriptors, each followed by the copies it lists, then a
commit block; its blocks run on from one to the next, past the journal's last block back to its first. A
descriptor's and a commit block's trailers name their own block in the journal, so a misdirected write is found;
one left from an earlier lap is at the same block, and its sequence number is what doesn't fit.

| Offset | Descriptor (kind 6) | Commit (kind 7) |
|-|-|-|
| 0 | u64 the transaction's sequence number | the same |
| 8 | the file system's UUID (16 bytes) | the same |
| 24 | u32 how many blocks it lists, 1 to 506 | u32 the transaction's blocks, every descriptor's together |
| 28 | | u32 CRC32C of every descriptor and copy, whole blocks, in order |
| 32 | u64 each copy's home block number, in order | u64 when it committed (nanoseconds since 1970) |

A copy is the home block's 4,096 bytes as they were at the commit, its trailer too.

**The bitmaps**: 32,640 bits a block (4,080 bytes), bit i of byte j being entry 8j + i. **The name table**: 32-byte
records, 127 a block, a name's index its place; a name is at most 31 bytes, NUL-padded. Index 0 is `torch` (the
owner, [design.md](design.md) D7), written when the file system is made.

### Crash safety: the journal

The journal is a circular log of **transactions**, each a descriptor block (the list of block numbers that
follow), the new contents of those metadata blocks, and a commit block holding a sequence number and a CRC32C of
the whole transaction.

- **Metadata** (inodes, directories, bitmaps, extent blocks, the name table, the superblock) is written to the journal
  first, and to its home location only after the transaction is committed. Until then its block is pinned in the
  cache; once committed it's an ordinary dirty block, which the cache writes home when it likes.
- **File data** is written to its home location **before** the transaction that points to it commits ("ordered"
  mode), so a crash can lose the last few seconds of writes but never leaves a file pointing at garbage.
- **A commit** writes the descriptors and copies and syncs the device (the data goes out here too), then writes the
  commit block and syncs again: the transaction is on the disk once its commit block is, and the CRC in it means a
  commit block that reached the disk before some of what it covers doesn't count. A sync flushes the disk's own
  cache ("The storage device"), so what comes before one is on the disk before anything that comes after it.
- A transaction commits when it reaches a quarter of the journal (at the end of the operation that took it there),
  when a program asks (a write of `sync` to the file system's `ctl`, or the library's `fsync(fd)`), at unmount, and
  every 5 seconds (`#H`'s kernel process `hsync`). A single operation the journal can't hold
  (it would have to change about a quarter of the journal's worth of metadata) breaks the file system.
- **A checkpoint**, when half the journal has been written since the last, syncs every committed block home and then
  writes the superblock saying replay starts where the next transaction will go. Unmounting commits, checkpoints, and
  marks the file system clean.
- **The superblock** is one block, written home from the journal like any other, so a power cut may leave it half one and
  half the other (a disk writes sectors, not blocks), and a mount must have it before it can replay anything. So its
  copy, in the last block, is as good to mount from: each write of block 1 that moves the replay point or says
  clean or not (a mount's, a checkpoint's, an unmount's) writes the copy first and syncs it. A mount that finds block 1
  still begins as a superblock but its CRC is wrong takes the copy, if it has the same UUID and says the file system is as
  long as what it's on, and mends block 1. (Not if block 1 is anything else: the copy may be all that's left of a file
  system that another was made over.)
- **A file removed while open** is freed when it's closed for the last time. Until then it's in a list on the disk, from
  the superblock through each such inode, in the transaction that removed it; a mount frees what's in it.
- **At mount**, if the superblock says dirty, the transactions from its replay point on are copied home in order, each
  only once it's found whole (its sequence number and UUID, every block there, the CRC right), then synced; the first
  that isn't whole ends the replay. A crash during the replay replays the same again. The superblock (now as the last
  transaction left it) then says replay starts after them. A read-only mount of a journal with transactions to replay
  is refused (`hearth: the journal must be replayed: mount it writable`), as ext4 refuses one.
- Every metadata block carries a CRC32C and its own block number, checked on read, so a misdirected or torn write is
  an error (`hearth: bad block 1234`), not silent corruption.
- Making a file system clears its journal, so an older one's transactions can't be replayed into it.

**Freed blocks.** The bitmap says free at once, in the same transaction as the change that freed the blocks, so a crash
doesn't leak them. But a freed block isn't to be had again until that transaction commits (else a crash could leave a
file of the last commit with another file's data in its blocks), and one that's in the journal not until a checkpoint
(else a replay of its old copy could write over the file that has it now: the problem ext3's revoke records solve,
solved here by waiting). The file system keeps both lists in memory and the allocator passes over them. An operation
that finds no room while blocks are waiting commits (and checkpoints, if it must) and tries once more, as ext4 does.

**Past the end of a file.** After a crash, a file's last block may hold, past the file's length, what a later write
that never committed put there (its data went home first). So growing a file zeroes the old last block past the old
length rather than trusting it to be zero, and `hearthck` doesn't count it a problem.

**Errors.** An operation that can't be done (no room, a name that's taken or not allowed, a directory not empty)
fails having changed nothing, or having undone what it changed (blocks, and the memory to track them, are got
first where they can be; a file's inline data may have moved to a block of its own). Any other error during a
change (a block that won't read or write, a damaged block, no memory for the cache) may come part way through it,
so the file system then refuses changes (`hearth: file system damaged; remount it`) until it's mounted again, when
the journal puts it back as of the last commit, as ext4 does when it can't finish a transaction. Reading goes on.

### In the kernel: `#H`

`#H/ctl` attaches and detaches file systems, and reads back as the commands for what's attached (principle 4):

```
% cat '#H/ctl'
attach main /dev/sdC0/hearth
attach usb /dev/sdU0/p1 readonly
% echo sync main > '#H/ctl'
% echo attach usb /dev/sdU0/p1 > '#H/ctl'     # then '#H/usb' is its tree
% echo detach usb > '#H/ctl'                  # "file in use" while a file in it is open
```

`attach name file [readonly]` opens the file (a partition of `#S`, or any file used as a disk) in the writer's
namespace, writable unless `readonly`, and mounts it; the same file can't be attached twice. Each attached tree is
`#H/name/`, with a `ctl` of its own at `#H/name.ctl` so it doesn't take a name in the tree: `sync` written, counters
read (blocks and those free, inodes, the journal's length, commits, checkpoints, transactions replayed). At most 16
are attached at once; hearth(3) is the manual.

- **Files.** A qid's path is the inode's generation above its number, so a Chan to a removed file whose slot another
  file has now finds nothing rather than that file; `Chan.dev` is the file system's slot with a serial number above it,
  given at attach, so a Chan kept across a detach (a `bind` of the tree) finds `hearth: file system not attached`. A
  Chan holds its inode only while it's open, so a detach is refused only while a file is open.
- **Permissions** are kept and checked at open, the owner's bits only (D7); a new file's are limited by its directory's
  (`perm & (~0666 | dir & 0666)`, `0777` for a directory), as Plan 9's file servers do. An append-only file
  (`DMAPPEND`) is written only at its end, and `OTRUNC` leaves it as it is; an exclusive-use file (`DMEXCL`) is open
  once at a time (`exclusive use file already open`).
- **Directories** are read as stat records from offset 0 on, each read going on from the last (another offset is
  `bad offset in directory read`, as Plan 9's servers say). A directory changed between reads is found again after the
  last name given, or failing that at the first record at or past where the read had got to, so a reader never
  lands inside a record that a removal moved or joined to another.
- **wstat** changes the name (within the directory: moving between directories is a copy, as Plan 9's `mv` does), the
  length, the permissions (never `DMDIR`) and the time written; the owner can't be other than `torch`. Everything
  that could refuse is asked before anything changes (permissions, the name's being free and allowed), so a refused
  wstat changes nothing; only no room or the disk's error can come between its changes, as Plan 9's wstat(5) wants
  all or none. A wstat that changes nothing (`nulldir`) commits the file system's running transaction: that's
  `fsync(fd)`, Plan 9's convention.
- **Locks.** The shared code takes none: a slot's QLock is held across each call into it, and the slot's file system
  and id change only with it held, so an operation takes it and then looks. The table's lock is held only for a
  moment, never across I/O or while waiting for a slot, so a slow disk holds up only its own file system, and an
  `attach` can open a file reached through a tree of `#H`'s (the root's, once that's Hearth). An attach or detach under
  way marks its slot busy: not shown, not to be had, its name taken. User memory is read and written through a buffer
  of the kernel's, 128 KB at a time, with no lock held: a fault that fails (a stack at its limit) can't leave a block
  of the cache held, or the file system broken.

Reads go through the block cache. What a read wants that's in a row on the disk is read at once, up to 16 blocks, and a
file being read in order is read 16 blocks ahead; writes allocate blocks near the file's last extent.

Hearth's code is shared between the kernel, the host tools (`tools/hearth/`) and Torch's own `mkhearth` and
`hearthck`, as Flare's `disk.em` and `--disk-tool` read each other's disks: `kernel/port/hearth/*.c` compiles in all
three. It includes `hearthsys.h`, of which each side has its own (`kernel/include/`, `tools/hearth/`,
`lib/libhearth/`), giving the types, `mem*` and `str*`, `malloc`, the kernel's errors (`error`, `waserror`,
`poperror`, `nexterror`: setjmp outside the kernel), the time, and the block cache's interface (`Bdev`, `Buf`,
`bread`, `bget`, `bahead`, `brelse`, `bdwrite`, `bsync`). On the host the cache is a small one over a file, keeping every
block, with hooks for the crash tests; in Torch's programs (`libhearth`: the shared code, `sys.c`, `fill.c` and `fix.c`) it is
one over a file descriptor, kept to 2,048 blocks: past that, the dirty blocks not held are written and the clean ones
not held or pinned forgotten, and `bsync` writes in block order, a run of contiguous blocks as one `pwrite`, then
`fsync`s. `fill.c`'s `hfill`, a file or directory put into a file system being made, is both `mkhearth`s' `-r`, and
`fix.c`'s `hfix` both `hearthck`s' `-f`. The shared code
takes no locks; `#H` holds a file system's lock across each call into it.

### Tools

| | |
|-|-|
| `mkhearth [-s size] [-o offset] [-n name] [-u uuid] [-r dir\|tar] file` | Makes a file system in a file or partition, optionally filled from a directory or a tar archive, keeping modes, times and owners (on the host, `root.tar`, so the disk has the boot image's modes; on Torch, the installer). `-s` makes a file that size, or uses that much of a partition; `-o` puts the file system that many bytes into a file there already (a partition in an image of a disk); `-u` gives the UUID (else random); on the host `-t` gives the time to stamp, so the build's image is the same bytes each time. The journal is a sixteenth of the blocks, at least 64 and at most 8,192; the smallest file system is 2 MB, and the largest it makes is about 8 TB (the block bitmap is made as one extent; the format's own limit is 2^48 blocks) |
| `hearthck [-v] [-f] [-o offset] [-s size] file` | Checks everything, changing nothing (it reads the disk, not `#H`'s cache: check a file system detached or attached read-only): superblock (a journal with transactions to replay it refuses, as a read-only mount does: mount it first), every inode's CRC and extents, no block used twice or both used and free, every directory entry pointing at a live inode whose parent is that directory, link from each inode to exactly one entry. `-v` adds a line of totals. `-o` and `-s` say where in the file it is. `-f` replays the journal, and if there are problems mends them and checks again (below) |
| `hearthdump device` | Prints the superblock, the special files and any inode or block, for debugging. Still to come |

**`hearthck -f`** (`lib/libhearth/fix.c`) works in an order in which each step can trust the one before. Inodes: one that
can't be read is freed; one with blocks that can't be right (out of range, another file's already, or in an extent block
that can't be read) keeps those up to the first that can't, its length cut to match, and the rest are free. Two that claim
one block: the special files first, then the lower inode number, has it. Then the bitmaps and the counts, made again from
the inodes. Then directories: a block that isn't one is emptied; an entry whose name no file may have, that names
nothing, or whose file another directory has (the one the file says is its parent, if both do), is taken out; parents
and types are made right. A file no directory has goes in `/lost+found`, as `i` and its inode number (or is freed, if it says it was removed while
open); so does one of a ring of directories each inside another. The contents of files are never changed. What isn't mended: a file system whose
inode table's own inode, bitmaps' inodes or name table can't be read. It prints what it does, and Torch's exits with
`mended` (the host's with 3) if there were problems and now there are none. It mounts the file system, so it must not be
attached.

`hearthck` runs after every test that writes a disk (`run.sh` does it, as Flare's `--disk-tool check`).

## Ash: every day's files

Ash keeps snapshots of a file tree, sharing every block that didn't change. It's Plan 9's Venti and dump file
system, made simpler: a **store** of blocks addressed by their hash, and **snapshots** that are trees of hashes.

### The store

An append-only **arena**: a file or partition into which blocks are written once and never changed. A block is up
to 64 KB of data with a header (type, length, compression, the BLAKE2b-256 hash of the data). An **index** maps each
hash to its place in the arena; it's a hash table in its own file, rebuilt from the arena by a scan if it's lost.
Writing a block whose hash is already stored writes nothing: that's the deduplication.

Blocks are typed: data, a pointer block (a list of hashes, for a large file's blocks, as a tree), a directory (a
list of entries: name, qid, mode, times, length, owner, the hash of its contents), and a root (the date, the source,
the hash of the top directory, the hash of the previous root).

The arena is the truth and the index only a guide to it: every place the index gives is checked against the block
it finds there, and a block the index doesn't know is looked for by a scan. So a machine that stops while `ash`
writes loses at most the blocks not yet wholly written, and the snapshot they were for: never one already stored.
One program writes an arena at a time: each holds the file `INDEX.lock`, made exclusive-use (`DMEXCL`), while it
does; `ash serve` only reads.

### Byte by byte

All integers little-endian. **The arena** begins with a 512-byte header:

| Offset | |
|-|-|
| 0 | `torch ash arena\n` (16 bytes) |
| 16 | u32 version (1) |
| 20 | the arena's id (16 random bytes) |
| 36 | u64 its size: the most it may hold, header included (a partition's size; 0 for a file that may grow) |

Blocks follow from byte 512, one after another with nothing between. **A block** is a 52-byte header and the block's
bytes as stored:

| Offset | |
|-|-|
| 0 | the arena id's first 8 bytes: a block of some earlier arena, on a partition used again, isn't taken for one |
| 8 | u8 type: 1 data, 2 pointer, 3 directory, 4 root; 9: u8 compression: 0 none, 1 deflate (RFC 1951, raw) |
| 12 | u32 its length as stored; 16: u32 its length (at most 65,536) |
| 20 | the hash: BLAKE2b-256 of the type's byte followed by the block's data (uncompressed), so a file holding a directory's bytes isn't taken for one |

A block is deflated when that makes it smaller, and stored as it is otherwise; pointer blocks never are. The arena
ends at the first place a block doesn't begin (the wrong id, a length out of range, the end of the file) or doesn't
hash to what its header says (a write cut short).

**The index** is a file of its own (by default the arena's name with `.index` after it): a 64-byte header, a table,
and the roots.

| Offset | |
|-|-|
| 0 | `torch ash index\n` (16 bytes); 16: the arena's id (an index of another arena is rebuilt) |
| 32 | u64 the table's slots (a power of two); 40: u64 those in use |
| 48 | u64 where in the arena the index is complete to: blocks from there on are found by a scan when it's opened |
| 56 | u32 how many roots |

A **slot** is 40 bytes: a hash, then the u64 place of its block in the arena (0 in an empty slot). A hash's first slot
is its first 8 bytes, as a u64, modulo the slots, and it's looked for from there on (linear probing). When half the
slots are used, the table is written again twice the size, as `INDEX.new`, which takes the index's place (the old
removed, then the new renamed: Hearth, as Plan 9, won't rename a file over another; a crash between leaves no index,
which a writer makes again). The
**roots** follow the table: a u64 place in the arena for each root block, in the order they were written.

**A stream**, a file's contents or a directory's entries, is cut into 64 KB blocks, of type data or directory; its
length says how deep the tree over them is. Up to 64 KB, the stream's hash is its one block's (an empty stream's is
the hash of an empty block). Longer, pointer blocks hold the hashes of up to 2,048 blocks of the level below, in order,
and the stream's hash is the top one's: depth *d* is the least for which 65,536 × 2,048^*d* bytes holds it.

**A directory's entries** are, one after another, a 9P stat record (as `stat(2)` gives it, its size first) then the
32-byte hash of the entry's contents. Its length is the contents' length (for a directory, its entries'), and its
access time is its modification time: reading a file mustn't make tomorrow's snapshot of its directory differ.

**A root** is text, lines of a word and a value, then an empty line and the top directory's entry as a directory
block holds it:

```
ash root
name 2026/1116
source torch
tree /
time 1794787200
prev 9d4f...e1 (the previous root of this source's hash, or none)
files 1834
read 12
```

### Snapshots

`ash snap [-t tree] [-n name]` walks a tree (by default `/`, less `/tmp`, `/n`, the arena and its index, and the
bindings: a directory whose device isn't the tree's own) and stores it:

1. For each file, if its qid path, qid version and modification time match the previous snapshot's entry, its hash
   is reused without reading it. Otherwise it's read, cut into blocks (a 64 KB fixed size at first; content-defined
   chunking later, so an insertion in a big file doesn't change every block after it), and each block stored.
2. Each directory's entries are stored as a directory block once its children are done.
3. The root block is written and the snapshot named by date (UTC, until there are time zones): `2026/1116`, then
   `2026/1116.1` for a second that day.

"The previous snapshot" is the newest of this machine's (its `sysname`) of the same tree.

The snapshot of a day where little changed costs a walk of the tree's inodes and a few blocks. **Consistency**: each
file is stored as it was when read, and a file being written while it's read is read again until its qid version
holds still; the tree as a whole is not an instant (D13). Programs that need a consistent pair of files (a database)
should keep them in one file or snapshot themselves.

### Reading the past

`ash serve` is a file server, posted as `/srv/ash` and mounted at `/n/ash` by `/lib/startup` when an arena is
configured. Its tree is `/n/ash/YYYY/MMDD/` followed by the snapshot's paths, read-only: a snapshot of `/home`
is at `/n/ash/2026/1116/home`, so any file's path in a snapshot is the snapshot's directory and the path. It shows
this machine's snapshots (`-s` another source's), and a new one as soon as it's taken.

```
% ls /n/ash/2026
1101
1102
...
1116
% yesterday -d /home/notes/torch.txt        # diff today's against the last snapshot's
% yesterday -c -n 7 /home/notes/torch.txt   # copy last week's back over it
```

`yesterday` (Plan 9's) prints the path of a file in the most recent snapshot, or in the one `-n` days back (the
newest taken on or before that day); `-d` diffs, `-c` copies back.

### Where the arena lives

| | |
|-|-|
| A partition of its own on the same disk | `ash` in the GPT; protects against mistakes, not against the disk dying |
| A second disk or a USB disk | `#H` isn't used: the arena partition is raw, written by `ash` through `/dev/sdU0/ash` |
| Another of your machines | `ash snap -r laptop` sends blocks over a sealed link to the laptop's `ash store`, which stores them in its arena; the phone's history lives on the laptop ([network.md](network.md); below) |

`ash snap` runs once a day, at 03:00 UTC, through `cron` when an arena is configured: `/lib/cron` has the line, and
`/lib/startup` starts `cron`. `/adm/ash` is a ctl-style file: `arena /dev/sdC0/ash`, `index /adm/ash.index`, `tree
/home` (what `ash snap` takes when `-t` doesn't say; `/` if no line does), `keep daily 30, weekly 52, monthly all`
(prune's policy; `all` if no line says). An arena on a partition has its index named there, since a partition has no
room beside it for a file. A different time, or a prune now and then, is a line of the owner's `/adm/cron`. `ash format` writes an arena's header (and makes
the file, for one that's a file); `-s` limits a file's size.

### Snapshots on another machine

`ash snap -r machine` (`-h address`, `-k keys` as `import`'s) calls a paired machine over a sealed link
([network.md](network.md), "Sealed links"), asking for the service `ash`; `seal` there runs `ash store`, which
opens the arena `/adm/ash` names for writing, and so holds its lock, for as long as the call lasts. The snapshot is
taken as it is locally, each block sent as it fills and read back the same way, and its name, its previous
snapshot and its `source` are the far arena's: the source is the name the caller was paired as there (`$peer`),
which may not be its `sysname`. The far end takes a root only with that source, and lists only those roots: a
machine adds its own snapshots, and sees only its own. On the far machine, `ash serve -s phone` shows them.

Not 9P: what's wanted is a block by its hash, which 9P would make a walk to a made-up name and a read, or an RPC
over a file. The service speaks its own protocol after the sealed link's `ok`, as the link allows. Each message,
both ways, is a u32 length (little-endian) and then the op and what it carries:

| Asked | Answered |
|-|-|
| `l` | `l`, a byte of length and the caller's name there, then the 32-byte hashes of its roots in the order they were taken: the newest that fit in a message (over 2,000), which is all a snapshot needs (the last of its tree, today's names) |
| `r` type hash | `r` and the block's data (the caller checks its hash) |
| `w` type data | `w`, a byte (1 if the block was new) and its hash |
| `R` hash | `R`: the root block with that hash is a snapshot now, and the arena is synced |

Any can be answered `e` and why not (`in use`, `arena full`, `a root of another machine's`). A message longer than a
block and its header ends the call. Blocks a call stores for a root it never sends stay unreachable, as a failed
snapshot's do, until a prune.

### Removing snapshots

`ash prune -k 'daily 30, weekly 52, monthly all'` (or `/adm/ash`'s `keep` line) writes a new arena with only the
blocks still reachable and swaps it in: the arena itself is never edited in place. Each rule keeps the newest snapshot
of each of the last *n* days, weeks (from Monday), months or years that have one, in UTC (`last n`: the newest *n*;
`all` for *n*: no limit; `all` alone: every snapshot); what any rule keeps is kept, and the rules are applied to each
series, a source's snapshots of one tree, apart. Counting periods that have a snapshot, not the calendar, means a
machine that was off for a month still has its last thirty days of snapshots, not none.

The kept snapshots are copied in the order they were taken, each block as stored (not deflated again), the blocks a
pointer or directory block points at before it, so a directory found already copied has its whole tree there. The new
arena has a new id, so an index of either is never taken for the other's. The swap:

| The arena | Made as | Becomes the arena when | Then |
|-|-|-|-|
| A file | `ARENA.prune.new`, `INDEX.prune` | it's renamed `ARENA.prune`, whole | the arena removed and `ARENA.prune` renamed in its place; the same for the index and `INDEX.prune` |
| A partition | `INDEX.arena.new` (a file), `INDEX.prune` | it's renamed `INDEX.arena`, whole | copied onto the partition (and a zero block header after it); the index removed and `INDEX.prune` renamed in its place; `INDEX.arena` removed |

A file takes another's place by that one being removed and it renamed: Hearth, as Plan 9, won't rename a file over
another. A machine that stops before the new arena is whole leaves the old one as it was, and the new one's files,
which the next prune removes. After, the next writer finishes the swap before it does anything else: it puts an
`ARENA.prune` in the arena's place, copies an `INDEX.arena` onto its partition again, and puts `INDEX.prune` in the
index's place when the index is missing or another arena's and `INDEX.prune` is this arena's. Until a writer has, a reader sees the old arena, or refuses it if the machine stopped in the middle of
putting a file in another's place. For a partition, the file system holding the index needs room
for what's kept. `ash serve` sees the index name a new arena, opens it again, and stops showing the snapshots that
went.

## The boot image, `#R`

The boot loader loads, next to the kernel, a module called `root.tar`: a ustar archive of `/bin`, `/lib` and enough to
start the system. `#R` serves it as a read-only file tree, straight from the memory it was loaded into (no copy).
Torch on Flare's `#R` served the cartridge's ROM the same way, so the whole system ran from one cartridge with no
disk; now it runs from one USB stick, CD image or `fastboot boot` image with no disk.

- At boot, `#R` builds an index of the archive (path → offset, length, mode, time) in kernel memory: about 64 bytes a
  file.
- A program run from `#R` is shared through the image cache like any other.
- `root=rom` on the kernel's command line makes `#R` the root, with a `ramfs` at `/tmp` and `/home`: the live
  system. That's what the ISO boots by default, and what the phone boots first.
- With a disk root, `#R` is bound after it at `/` and `/bin`, so a program missing from the disk comes from the boot
  image, as on Flare.

## FAT: the EFI partition and USB sticks

`fatfs` (after Plan 9's `dossrv`) is a file server in user mode for FAT12, FAT16 and FAT32 with long names. It serves
the EFI system partition at `/n/boot` (where the kernel, `root.tar` and `limine.conf` live, so updating Torch is
copying files there), and any USB stick formatted elsewhere:

```
% fatfs /dev/sdU0/p1 /n/stick          # posts /srv/fat.sdU0p1 and mounts it
% cp /n/stick/photos/*.jpg /home/photos/
% unmount /n/stick; rm /srv/fat.sdU0p1 # and the server ends
```

On a machine whose root is on a disk, `/lib/startup` mounts that disk's `esp`, if it has one, at `/n/boot`: `init`
leaves the disk's name in `$rootdisk`. The live system mounts nothing.

The parsing and changing of the file system is a library, `libfat` (`lib/libfat/`), which `fatfs` serves, `mkfat`
formats with, and the host's `fattest` runs against a model and against damaged images ([build.md](build.md)); being a
user program, `fatfs` can't take the kernel down with a bad FAT image. The format is Microsoft's *FAT32 File System
Specification* (fatgen103); the type is chosen by the count of clusters, as it says, and by nothing else.

- **Names** are UTF-8 in 9P and UTF-16 on the disk. A file is found by its long name or its 8.3 one, without regard to
  case (ASCII, Latin-1, Greek and Cyrillic letters); the case a name is made with is kept. A name that is already an
  8.3 one in capitals gets no long entry; any other gets one, with an 8.3 name made from it (`~1`). A long name
  that can't be a file's name here (a `/`, a control character, half a surrogate pair, over 255 bytes in UTF-8) isn't
  shown: the 8.3 one is. 8.3 names' high bytes are code page 437. `"*/:<>?\|`, control characters, and a dot or a
  space at the end are refused in a new name, as Windows would lose the file.
- **Modes**: everything is `torch`'s, directories 0777, files 0777, or 0555 with the read-only attribute, which
  `chmod` sets from the owner's `w` and nothing else. No `DMAPPEND`, no `DMEXCL`. Times are kept as UTC.
- **Qids**: the path is where the file's directory entry is, with a count of the files the server has seen go from
  that place, so no two files it has served share one; the version counts the server's own writes.
- **The order of writes**, so that a machine stopped at any moment leaves at worst lost clusters, a file short of what
  was being added to it, or (stopped within a rename) a file under both its names: a file's data as it's written; then
  the FAT (a chain the disk has is joined to what's added to it after that is there), then the directory entries, when
  the file is closed, or by `fsync`, or when anything else changes the tree.
  A removed file's entry goes before its clusters do, and those only when it's no longer open. The FAT's copies are
  all written. Between one step and the next the disk is flushed (`fsync` of the device), so its own cache keeps the order. The clean bit (FAT16 and FAT32) is cleared on the disk before a change and set again once
  nothing is waiting to be written; a volume that was not clean when the server started is said so and left
  so.
- **Damage** (a chain that leaves the volume, a directory within itself) is an error to the call that met it, and from
  then on the server refuses changes: `file system damaged`. A failed write the same.
- **Limits**: the format's. A file of 4 GB less a byte, a directory of 65,536 entries (a fixed root's own size), 2^28
  clusters. Nothing is written back after a server is killed, so it's the close that says a file is on the disk.

`mkfat [-t 12|16|32] [-c sectors] [-n label] [-s size] file` formats a partition or a file, choosing the type and the
cluster's size as Windows does for the size. All of the reserved sectors, and at least the first 8 KB, are zeroed, so
that what was there before (Hearth's superblock is at 4 KB) isn't found again.

## Choosing the root at boot

The kernel's command line (from `limine.conf`, or the Android boot image) says where the root is:

| | |
|-|-|
| `root=rom` | `#R` alone: the live system |
| `root=hearth:UUID` | The Hearth file system with that UUID, on whichever disk has it (found by reading the superblock of each disk's partitions, and of each whole disk's `data`) |
| `root=hearth:sdC0/hearth` | That partition |
| `root=ask` | `init` lists the Hearth file systems it found (path, name, UUID) and asks on the console for a path, a UUID or `rom` |

A root that isn't found, or can't be attached, is said so and asked for as with `ask`, so a machine whose disk moved
can still be booted from the console; an empty answer is the live system. Two file systems with one UUID (a cloned
disk) aren't told apart: the first found in `#S`'s order is taken. A root that isn't found at once may be on a USB
disk: if there's a USB controller `init` runs an early `usb/start`, for disks, hubs and keyboards only (`/lib/usbdb.root`), in a namespace of the boot image's,
and looks again for up to 8 seconds (2 before asking); `/lib/startup`'s `usb/start` leaves what that one found alone. `init` makes the root's disk writable (that disk
only: a root that then fails to attach makes it read-only again, and one that fails to bind is detached), attaches
it (`attach main #S/sdC0/hearth` to `#H/ctl`) and, in a clean namespace, binds it at `/` with `-c` and `#R` after it,
then `/bin` over itself with `-c` and `#R/bin` after that, so a program made in `/bin` goes to the disk and one the
disk lacks comes from the boot image (`ns` shows the four binds). Then it goes on with the root's `/lib/namespace`, as
init(8) says.

The root is never detached. When process 1 ends, each device's `shutdown` runs before the halt, and `#H`'s puts each
attached file system on the disk as an unmount would (committed, checkpointed, marked clean) but leaves it attached and
read-only for whatever still runs: processes that outlive init have the root in their namespaces, and may have files
in it open. The last attached goes first, so one attached from a file in another commits before that one stops taking
writes. A file removed while open and still open is freed by the next mount. One being attached or detached at that
moment is left as it is, and so is one attached after. `#S` then flushes each disk written to since its last flush.

## Installing

`inst` (a program on the boot image, run from the live system) installs Torch on a disk:

1. Lists the disks and their partitions; the owner picks one and either free space on it or the whole disk. Taking the
   whole disk, or any disk that has partitions of another system, needs the disk's name typed back.
2. Writes `writable` to that disk's `ctl`, and only that one.
3. Writes the GPT (adding to an existing one in free space, or a new one), making `esp` (FAT32, 256 MB) if there's none,
   `hearth` (the rest, or what was chosen) and optionally `ash`; then `partitions` to the disk's `ctl`.
4. `mkfat` (if new), `mkhearth`, then copies the boot image's tree to Hearth and the kernel, `root.tar` and Limine to the
   ESP, and writes `limine.conf` with `root=hearth:UUID`.
5. For BIOS machines, writes Limine's boot sector to the disk: stage 1 in sector 0, stage 2 whole after the primary
   GPT's entries (sector 34 on), before the first MiB, and the GPT's first usable sector moved to the first MiB so no
   partition is put over it; both arrays keep their 128 entries. A BIOS then reads only the start of the disk,
   and needn't reach its end, where `limine bios-install` puts half of stage 2. The boot sector is Limine's, mended by
   the build (`limine_mend()` in `tools/mkimage.py`: [platforms.md](platforms.md), "Limine"). Only on a disk with a partition inside the first MiB
   does `inst` do what `limine bios-install` does: stage 2 in halves after the primary and the backup GPT's entries,
   both arrays cut to 52 entries to make the room. So there a GPT using an entry past the 52nd can't take it, a tool
   that later writes the arrays out at 128 entries overwrites stage 2 (BIOS boot then needs `inst` again), and the
   BIOS must reach the disk's end. For UEFI, adds
   `\EFI\BOOT\BOOTX64.EFI` if the ESP has none, and otherwise leaves the firmware's boot entries alone and says how
   to choose Torch from the firmware's boot menu.

On the first real laptop, Torch is installed to a USB stick or a second disk only, never to the internal disk
([bringup.md](bringup.md)).

What `inst` copies comes from the running system, not from the boot medium, which it can't always read (an ISO's
files are in ISO 9660, and its FAT image holds Limine's EFI program alone): the kernel and the modules from
`/dev/boot` (`#P`, [files.md](files.md): the files the loader loaded, kept where it put them), and Limine's from
`/lib/limine` in the boot image (`limine-bios-hdd.bin`, the boot sector and stage 2 that Limine's release has only as a
C header, `limine-bios.sys` and `BOOTX64.EFI`). So a system `inst` installed can install another. As built (N10):
`inst disk` takes the whole disk, after its name is typed back; `inst disk free` puts Hearth in the largest free space of
the disk's GPT, beside the ESP it has (the kernel and Limine go there; beside another's `\EFI\BOOT\BOOTX64.EFI` Limine's
goes in `\EFI\torch`, and `inst` says to choose it from the firmware's menu) or a new one, asking for the name if another
system's partitions are there; `-s` limits Hearth's size, `-u` gives its UUID. The ESP is 256 MB, or 40 MB on a disk
under 2 GB. `limine.conf` is replaced only if `inst` wrote it (its first line says so); another's has Torch's entry
added. It makes no `ash` partition: `disk/part $rootdisk add ash` does, in space that `-s` left.

Before `inst` existed the build made the disk it would leave, and still does for the tests that boot one:
`disk.img` ([build.md](build.md)), a GPT with `esp` (40 MB here) and `hearth`, Limine's BIOS stage 2 before the first
MiB as step 5 says, and `root=hearth:UUID`.
