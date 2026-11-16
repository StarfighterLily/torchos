# Cartridges, tapes and disks

Flare has three places a program can come from and data can go: the **cartridge** slot, the **tape** deck and the
**disk** drive. They work very differently, as they did on the machines Flare is modelled on. This page explains what
each one is for, how to use it from the command line, and how an Ember program uses it. `hardware.md` has the full
register and format details. The commands below are run from `projects/flare`, as in the README.

## The three at a glance

| | Cartridge | Tape | Disk |
|-|-----------|------|------|
| File | `.flr` (or `.s`/`.em`, built as it starts) | `.tap` | `.dsk` |
| What it is | ROM: a program and data, read-only | A cassette: bytes in a row, read and written as they pass the head | 720 KB in 512-byte sectors, with a file system |
| Holds | 128 KB to 1 MB | About 4 minutes 22 seconds, 1000 bytes a second | 128 files, 1424 sectors (712 KB) of data |
| Speed | Instant: loaded at reset, the rest by DMA | 1000 bytes a second; rewind and fast forward 50 times faster | A sector in 512 cycles, about 1/6000 of a second |
| Order | Any | Only in order, from where the head is | Any sector, any file |
| Program can write it | No | Yes, unless `--tape-ro` | Yes, unless `--disk-ro` |
| Boots | Always, if one is in | With no cartridge: the tape loader | With no cartridge: the disk loader |
| Made with | `flare -o game.flr game.em` | `flare --mktape out.tap file...` | `flare --mkdisk out.dsk file...`, `--disk-tool` |
| From Ember | DMA from ROM space | `#include <tape.em>`: files, one after another | `#include <disk.em>`: files |

A program can use all three at once: a cartridge game can save its high scores to a disk and read levels from a
tape. Only one of them **boots**, though:

1. If a cartridge is given (a `.flr`, `.s` or `.em` file on the command line), it runs.
2. Otherwise, if there's a disk (`--disk`), the disk loader runs.
3. Otherwise, if there's a tape (`--tape`), the tape loader runs.

Whatever booted, the disk and tape stay in their drives for the program to use.

## Cartridges

A cartridge is the simplest way to run something, and what you get whenever you name a program on the command line:

```bash
./build/flare.exe carts/ember/snake.em          # compiled, assembled and run: a cartridge built in memory
./build/flare.exe carts/demo.s                  # assembled and run
./build/flare.exe -o snake.flr carts/ember/snake.em   # a cartridge file, kept
./build/flare.exe snake.flr                     # run it
```

### What's in one

A cartridge image starts with a 32-byte header (`FLR1`, load address, entry point, length, initial stack, title),
then the ROM. At reset the first `length` bytes of ROM, the **loaded part**, are copied into RAM at the load address
(`$0100` unless the program says otherwise) and the CPU starts at the entry point. Your program runs from RAM, like
any other.

Everything after the loaded part **stays in ROM**. The CPU can't see it directly, but DMA can copy any piece of it
into RAM or video memory. This is how a cartridge holds more than 64 KB: levels, pictures, music and text sit in ROM
and are copied in as they're needed.

The title shows in the window's title bar and names the program on tape. In assembly it's `.title "My Game"`. Ember
has no title yet, so an Ember cartridge's tape name is its file name in capitals.

### From a program

ROM is DMA space 2. To copy `n` bytes from offset `from` in the cartridge into RAM:

```c
#include <flare.h>

void rom_read(uint from, void *to, uint n) {
    poke(DMA_SRC, from);
    poke(DMA_SRC_HI, SPACE_ROM);        // bits 0-7 would be bits 16-23 of a cartridge offset
    poke(DMA_DST, to);
    poke(DMA_DST_HI, SPACE_RAM);
    poke(DMA_LEN, n);
    poke(DMA_CTRL, 1);                  // copy; the bytes are there when this returns
}
```

To put data in ROM, write `.rom` before it in assembly and `.ram` after. A label in the `.rom` part is its offset
in the cartridge, which is what DMA wants. `.incbin "file"` brings a file in whole:

```
        .rom
level1: .incbin "level1.bin"
music:  .incbin "song.bin"
        .ram
```

Ember can do the same through `asm()`. The function exists only to hold the data and return where it is. Ember
compiles only the functions a program calls, so call it at least once:

```c
uint rom_level() {
    asm(".rom\nlevel: .asciz \"level one: 40 rows of map\"\n.ram\nmov r1, level");
}

byte buf[64];
void main() {
    rom_read(rom_level(), buf, sizeof(buf));
    printf("%s\n", buf);                // level one: 40 rows of map
}
```

`peek(ROM_SIZE)` is the cartridge's size in 4 KB pages. A cartridge can't be written to: DMA into space 2 stops
the machine with an error.

## Tapes

A tape is a cassette. Bytes sit in a long row of **cells**, one byte or a blank in each, and the deck reads or writes
the cell under its head as the tape goes by: 1000 a second. Moving to another part of the tape takes time, as it did on a
real deck. Loading is slow, and saving goes wherever the head happens to be.

### As a user

```bash
./build/flare.exe --mktape games.tap carts/demo.s carts/ember/snake.em   # programs onto a new tape
./build/flare.exe --mktape game.tap game.em level1.dat level2.dat   # a program, and its data after it
./build/flare.exe --tape games.tap               # no cartridge: the tape loader boots it
./build/flare.exe --tape games.tap --keys snake  # pick a program by typing its name
./build/flare.exe --tape games.tap --tape-ro     # write-protected: nothing can record over it
./build/flare.exe --tape blank.tap game.em       # a cartridge, with a tape in the deck (blank if new)
```

The **tape loader** starts the tape and shows `SEARCHING`. When it finds a program it shows `FOUND` and the name, and
loads it with coloured stripes across the screen as the bytes come in. When it's done it stops the deck and runs the
program. Type a name before the loader finds a header (or give `--keys`) and it shows `SKIPPING` for every
program whose name doesn't start with what you typed, ignoring case. `LOAD ERROR` means a checksum didn't match;
`END OF TAPE`, that it reached the end without finding a program.

The program is left with the tape stopped just past itself, so it can carry on reading whatever comes next on the
tape: its levels, say, with `tape_find()` and `tape_load()` (below).

`--mktape` names each program by its title, or by its file name in capitals if it has none, and says how much of the
tape is used. Only the loaded part of a cartridge goes onto tape. Anything in its `.rom` section is left behind, and
`--mktape` warns about it. Programs on tape must load below `$F000`, where the loader runs.

Any file that isn't a program (`.s`, `.em` or `.flr`) goes on as a **data file**, under its whole file name
(`level1.dat`), as `tape_save()` would record it: the tape loader passes over it, and `tape_find()` finds it by
name. Files go on in the order given, so a program followed by its data can read the data straight on from where the
loader left the tape. A data file's load address is 0, so give `tape_load()` somewhere to put it.
`carts/rpg` (Wildgrass) is a game made this way: the program, then seven files it reads.

A tape that a program records on is saved back to its file when Flare stops. `--tape` with a file that isn't there
puts a blank tape in the deck, which becomes that file if anything is recorded on it.

### From a program

`#include <tape.em>` gives named files on tape, in the same format the tape loader reads:

```c
#include <stdio.em>
#include <tape.em>

int scores[4] = { 900, 750, 400, 120 };
struct tape_header h;

void main() {
    int r = tape_save("scores", scores, sizeof(scores));   // where the head is
    if (r) { printf("save: %s\n", tape_error_text(r)); return; }

    tape_rewind();
    r = tape_find("scores", &h);         // plays on to the file's header, passing any others
    if (!r) r = tape_load(&h, scores);   // then reads the file itself
    if (r) printf("load: %s\n", tape_error_text(r));
}
```

```bash
./build/flare.exe --tape scores.tap scores.em
```

A file on tape is a **header**, with its name, kind, length, load address and entry point, followed by its
**bytes**. `tape_find()` reads headers until it reaches the one named (ignoring case) and stops the tape just after it.
At that point `h` already tells you the file's size and kind, so you can show its name, check it fits, or look for
another before `tape_load()` reads it. Given `NULL` or `""` as the name, it stops at the next file of any kind. Names
are 1 to 16 characters, and spaces are allowed.

| Function | |
|----------|-|
| `tape_save(name, src, n)` | `n` bytes as a data file, recorded where the head is |
| `tape_save_program(name, load, n, entry)` | A program: one the tape loader can boot |
| `tape_find(name, &h)` | On to a file's header; `TAPE_NOT_FOUND` if there are no more |
| `tape_load(&h, dst)` | The file `tape_find()` just found, to `dst`, or with `NULL` back where it was saved from |
| `tape_rewind()`, `tape_wind(TAPE_FFWD)` | To the start, or the end |
| `tape_tell(&pos)`, `tape_seek(&pos)` | The tape counter, and winding back (or on) to a place it gave |
| `tape_stop()`, `tape_ready()` | Stop the motor; is there a tape in the deck |
| `tape_hook`, `tape_stripes` | A function called with each byte, and while waiting |
| `tape_quiet` | Frames of blank tape before giving up: 300, or 0 for never |
| `tape_write_block`, `tape_read_block` | A block in your own format: gap, leader, sync, bytes, sum |
| `tape_play`, `tape_record`, `tape_getc`, `tape_putc`, `tape_gap`, `tape_flush` | Byte by byte |
| `tape_error_text(r)` | An error in words |

Each call returns 0 when it works, or an error below 0: `TAPE_NO_TAPE`, `TAPE_PROTECTED` (`--tape-ro`),
`TAPE_END` (the deck reached the end of the tape), `TAPE_BLANK` (nothing but blank tape for `tape_quiet` frames),
`TAPE_NOT_FOUND`, `TAPE_BAD_SUM` (a load error), `TAPE_OVERRUN`, `TAPE_ABORTED` or `TAPE_BAD_NAME`. The deck is
stopped again when a call returns.

**Keeping your place.** The tape counter tells you where a file starts, and `tape_seek()` winds back there, at 50
times play speed, to within a cell or two. A position is a `struct tape_pos` of two words, because a tape is longer
than 65,535 cells:

```c
struct tape_pos saves;

tape_tell(&saves);                       // where the save file starts
tape_save("game1", &state, sizeof(state));
...
tape_seek(&saves);                       // later: back there,
if (tape_find(NULL, &h) == 0)            // and the first file after it
    tape_load(&h, &state);
```

**Loading screens.** `tape_hook` is called with each byte as it's read or recorded, and with -1 over and over while
the library waits for the tape. If the hook returns anything but 0, the call stops with `TAPE_ABORTED`.
`tape_stripes` is a hook that draws the tape loader's stripes:

```c
int loading(int c) {
    tape_stripes(c);                                          // the loader's stripes in the backdrop
    return peek(KEY_COUNT) && peek(KEY_DATA) == KEY_ESCAPE;   // Escape stops the load
}

tape_hook = loading;
poke(TAPE_VOL, 96);                      // and hear it
r = tape_load(&h, buffer);               // TAPE_ABORTED if Escape was pressed
tape_hook = NULL;
poke(TAPE_VOL, 0);
poke(BGCOLOR, 0);                        // the stripes leave the backdrop as it was last
```

A hook has 3000 cycles between bytes. One that takes longer misses bytes, and the load fails with `TAPE_OVERRUN`.

Things to know:

- **Recording erases.** `tape_save()` records where the head is, over whatever was there. On a tape of programs,
  `tape_rewind()` and then `tape_save()` wipes out the first one. Keep data on a tape of its own, or call
  `tape_find(NULL, &h)` until it gives `TAPE_NOT_FOUND`: the head is then a few seconds past the last file, which is a
  safe place to record.
- **Everything happens at tape speed.** A file of `n` bytes takes about `n / 1000 + 0.9` seconds to save or load, and
  the call doesn't return until it's done. Use `tape_hook` to keep the screen alive.
- **Giving up.** `tape_find()` stops after 5 seconds (`tape_quiet = 300` frames) of blank tape. If your files are
  further apart than that, raise it, or set 0 to search to the very end of the tape, which can take minutes.
- The tape loader boots programs saved by `tape_save_program()` and passes over data files. A program has to load
  below `$F000`.
- The library polls the deck and doesn't use the tape interrupt, so it works with interrupts on or off. An
  interrupt handler mustn't read `TAPE_DATA` while it's running.

### Underneath: the deck's registers

The library is built on five registers, named in `flare.h`, which a program can also drive itself:

| | |
|-|-|
| `TAPE_CTRL` | Write `TAPE_STOP`, `TAPE_PLAY`, `TAPE_RECORD`, `TAPE_REWIND` or `TAPE_FFWD`. Reads back what it's doing: 0 once it has stopped at an end |
| `TAPE_STATUS` | `TS_BYTE` a byte is waiting, `TS_READY` ready for the next byte to record, `TS_NOTAPE`, `TS_END`, `TS_START`, `TS_BLANK`, `TS_PROTECT`, `TS_OVERRUN` |
| `TAPE_DATA` | Playing: the byte just read (reading it clears `TS_BYTE`). Recording: the byte for the next cell |
| `TAPE_POS`, `TAPE_POS_HI` | The tape counter: cells from the start |
| `TAPE_VOL` | How loud the tape is through the speaker: 0 is silent |

While **recording**, each cell that passes takes the byte written to `TAPE_DATA` since the last one, or is left blank
if nothing was written. While **playing**, a cell with a byte in it sets `TS_BYTE` and raises `IRQ_TAPE`. A blank cell
raises nothing, so a program waiting on blank tape has to keep time some other way: the library uses `FRAME`. The
block layout, and the header the loader expects, are in `hardware.md`.

## Disks

A disk is a 720 KB floppy with a small file system: named files, a directory, and a loader that lists programs and
runs one. A program can read any file at any time, and write files that are still there next time. This is the one to
use for saved games, documents and collections of programs.

### As a user

```bash
./build/flare.exe --mkdisk games.dsk carts/demo.s carts/ember/snake.em README.md   # a new disk with these on it
./build/flare.exe --disk games.dsk               # no cartridge: the disk loader
./build/flare.exe --disk games.dsk --keys 'snake\n' # choose by typing: \n is Enter (keep the quotes)
./build/flare.exe --disk games.dsk --disk-ro     # write-protected
./build/flare.exe --disk games.dsk mygame.em     # a cartridge, with the disk in the drive
```

`--mkdisk` assembles or compiles the programs it's given (`.s`, `.em`, `.flr`) and stores anything else as a data
file. A program is named by its file name in capitals without the extension (`SNAKE`); other files keep their whole
name (`README.md`). Names are 1 to 16 characters with no spaces, and are matched ignoring case.

The **disk loader** lists the disk's programs with their sizes. Up and down (keys, or pad 1) move, and Enter (or A,
or Start) runs one. Typing a name jumps to the first program that starts with it.

`--disk-tool` changes a disk from outside Flare:

```bash
./build/flare.exe --disk-tool games.dsk ls                # the files, with sizes, types and dates
./build/flare.exe --disk-tool games.dsk put level2.bin    # add a file (a program if it's .s, .em or .flr)
./build/flare.exe --disk-tool games.dsk get SAVE1         # copy a file out
./build/flare.exe --disk-tool games.dsk get SNAKE snake.flr   # a program out as a cartridge again
./build/flare.exe --disk-tool games.dsk boot SNAKE        # the loader runs SNAKE at once (boot none: the menu)
./build/flare.exe --disk-tool games.dsk protect README.md # read-only (unprotect undoes it)
./build/flare.exe --disk-tool new.dsk format MYDISK       # an empty disk, made if the file isn't there
./build/flare.exe --disk-tool games.dsk                   # every command
```

There are also `cat`, `rm`, `rename`, `label`, `put-data` (any file as data, even a `.s`), `check` (and `check fix`),
`sector N` and `bootsector`. Disks have directories: `mkdir bin`, then `put ls.em bin` (into it, under the
file's own name) or `put notes.txt docs/notes`; `ls bin` lists one, and `rm` takes away an empty one. Every
command takes a path where it takes a name; `boot` and the disk loader stick to the root. When a disk boots a program at once, a key already pressed as the loader starts
(`--keys x`, say) brings up the menu instead.

A `--disk` file that doesn't exist yet is an **unformatted** disk: programs see "not a Flare disk" until it's
formatted. Use `--disk-tool file.dsk format` or `--mkdisk` first.

The serial shell (`carts/ember/shell.em`) works on disks too: `dir`, `type NAME`, `save NAME ADDR LENGTH`,
`load NAME ADDR`, `del NAME` and `ren NAME NEW`, with addresses and lengths in hex:

```
> dir
disk SHELL
HELLO            80 prog
note.txt         53 data ro
2 files, 711 KB free
> type note.txt
A note on a Flare disk, put there by flare --mkdisk.
```

### From a program

`#include <disk.em>` gives files. Most programs need only `fs_save()` and `fs_load()`, which write or read a whole
file in one go:

```c
#include <stdio.em>
#include <disk.em>

int scores[4] = { 900, 750, 400, 120 };

void main() {
    int r = fs_save("scores", scores, sizeof(scores));
    if (r < 0) { printf("save: %s\n", fs_error_text(r)); return; }
    r = fs_load("scores", scores);       // the file's size, or an error
}
```

Bigger files, or ones built up a piece at a time, go through a `struct file`:

```c
struct file f;                           // holds a sector: about 530 bytes, so a global, not a local

if (fs_open(&f, "log.txt", FS_WRITE) == 0) {      // made, or emptied if it was there
    fs_puts(&f, "started\n");
    fs_puts(&f, "high score 900\n");
    fs_close(&f);                        // until this, the file is empty in the directory
}
if (fs_open(&f, "log.txt", FS_READ) == 0) {
    int c;
    while ((c = fs_getc(&f)) >= 0) putchar(c);
    fs_close(&f);
}
```

The directory, slot by slot:

```c
struct fs_entry e;
byte name[17];

for (int i = 0; i < FS_ENTRIES; i++) {
    if (fs_entry(i, &e) <= 0) continue;  // 0: an empty slot
    memcpy(name, e.name, 16);            // a 16-character name has no 0 after it
    printf("%-16s %5u %s\n", name, e.size, e.type == FILE_PROGRAM ? "program" : "data");
}
printf("%d sectors free\n", fs_free());
```

That's the root. Names can be paths, `levels/one`, and directories are made with `fs_mkdir()` and read
with `fs_opendir()` and `fs_readdir()`:

```c
fs_mkdir("levels");
fs_save("levels/one", level, sizeof(level));
int dir = fs_opendir("levels");          // or an error: FS_NOT_FOUND, FS_NOT_DIR
uint at = 0;
while (fs_readdir(dir, &at, &e) > 0) {   // 1 for each entry, 0 at the end
    memcpy(name, e.name, 16);
    printf("%s%s\n", name, e.type == FILE_DIR ? "/" : "");
}
```

| Function | |
|----------|-|
| `fs_save(name, src, n)`, `fs_load(name, dst)` | A whole file, up to 64 KB |
| `fs_open(&f, name, FS_READ or FS_WRITE)`, `fs_close(&f)` | A file a piece at a time; `FS_WRITE` always starts it empty |
| `fs_open(&f, name, FS_UPDATE)`, `FS_UPDATE | FS_TRUNC` | A file to read, write over, seek in and add to as you like (made or emptied first with `FS_TRUNC`); its size and date reach the directory on `fs_close()` |
| `fs_read`, `fs_write`, `fs_getc`, `fs_putc`, `fs_puts` | Bytes in and out |
| `fs_seek(f, off)` | Reading or updating: on from `off` bytes into the file (a `ulong`) |
| `fs_truncate(name, len)` | A file cut to `len` bytes (a `ulong`, no more than it has) |
| `fs_entry(i, &e)`, `fs_stat(name, &e)`, `fs_free()` | The root directory, one entry, free sectors |
| `fs_mkdir(path)`, `fs_opendir(path)`, `fs_readdir(dir, &at, &e)` | Directories |
| `fs_delete`, `fs_rename`, `fs_set_program(name, load, entry)` | Change a directory (`fs_delete` takes an empty directory too; `fs_rename` stays in the same one); the last makes a file something the loader can run |
| `fs_mount()`, `fs_label` | Read the disk's volume sector (the other functions do it the first time); the disk's name |
| `disk_read(sector, buf)`, `disk_write(sector, buf)` | Raw 512-byte sectors, under the file system |
| `fs_error_text(r)` | An error in words |

Every function returns 0 or more when it works and an `FS_` error, below 0, when it doesn't: `FS_NO_DISK`,
`FS_NOT_FLARE` (unformatted), `FS_NOT_FOUND`, `FS_FULL`, `FS_PROTECTED` (`--disk-ro`), `FS_READ_ONLY` (the file's
flag), `FS_BAD_NAME`... Check the result: a game with no disk in the drive should still run, just without saving.

Things to know:

- **Close what you write.** A file open for writing is in the directory but empty until `fs_close()`. Its last part
  is still in the `struct file` until then.
- **Writes go straight to the image file**, sector by sector, so there's nothing to flush when Flare stops.
- The library keeps a sector of the FAT and one of the directory in RAM (about 1 KB with its other globals), and each
  `struct file` holds a sector of its own. With `fs_load()` or `fs_save()` it uses one more, `fs_tmp`.
- Disk access is fast but not free: 512 cycles a sector, and `fs_free()` reads the whole FAT.

## Moving programs between them

The same program can go on all three. Ember and assembly sources can be given straight to `--mktape`, `--mkdisk` and
`--disk-tool put`, or build a cartridge first:

| From | To | |
|------|----|-|
| Source | Cartridge | `flare -o game.flr game.em` |
| Source or cartridge | Tape | `flare --mktape t.tap game.em other.flr` |
| Source or cartridge | Disk | `flare --mkdisk d.dsk game.em`, or `--disk-tool d.dsk put game.flr` |
| Disk | Cartridge | `flare --disk-tool d.dsk get GAME game.flr` |

Only a cartridge has ROM. On tape and disk a program is its loaded part and nothing else, loaded into RAM below
`$F000`, with the stack at `$FF00`. A program that copies data out of ROM won't find it there. Keep that data in RAM
(an ordinary Ember global with a value), or, on a disk, in a file of its own that the program loads.

## Which one to use

- **Writing and testing a program:** run the `.em` or `.s` file directly. That's a cartridge, built fresh each time.
- **A game bigger than RAM:** a cartridge, with its levels and pictures in ROM.
- **Saving anything:** a disk. Files, any order, and nothing to wait for. A tape can save too (`tape_save()`), but
  the player waits a second or more, and the program has to know where on the tape to record.
- **A collection of programs:** a disk, for the menu. A tape works too, and has the loading stripes and screech.
- **The tape's own feel:** loading screens timed to the tape (`tape_hook`), levels read in from the tape as they're
  reached, or a program that saves its own programs. The tape is the only one where time matters, which is either the
  point or the problem.
