# Flare hardware reference

What a Flare program sees. `flare.md` is the pitch; this is the detail, and the emulator in `src/` follows it.
Numbers are little-endian everywhere. `$` and `0x` both mean hexadecimal in the assembler.

## CPU

Sixteen 16-bit registers, `r0` to `r15`. `r15` is also `sp`, the stack pointer; the rest are general. The stack
grows down, a word at a time, and starts at `$FF00`, the top of RAM. `pc` and the flags are separate.

Flags: **Z** zero, **N** negative (bit 15), **C** carry, **V** signed overflow, **I** interrupts enabled, **U** user
mode (see Memory management). Subtraction and compare set **C** on a *borrow*, so after `cmp a, b`, `jlo` means
`a < b` unsigned.

### Encoding

Every instruction is one 16-bit word, and a second when its operand is a 16-bit immediate.

```
 15      10 9     6 5     2 1  0
[  opcode  ][  rd  ][  rs  ][ m ]
```

For ALU instructions, the source operand `src` is chosen by `m`:

| m | src | assembler |
|---|-----|-----------|
| 0 | register `rs` | `add r1, r2` |
| 1 | the next word | `add r1, 1000` |
| 2 | `rs` as 0..15 | `add r1, 3` |
| 3 | `rs` - 16, so -16..-1 | `add r1, -1` |

For loads and stores, `m` chooses the address:

| m | address | assembler |
|---|---------|-----------|
| 0 | `rs` | `ld r1, [r2]` |
| 1 | `rs` + next word | `ld r1, [r2+4]` |
| 2 | `rs`, then `rs` += size | `ld r1, [r2]+` |
| 3 | next word | `ld r1, [label]` |

The assembler picks the shortest form for a constant it knows on the first pass.

### Instructions

Cycles: one for each word of the instruction, one for each byte or word of memory read or written, and the extra listed.

| Op | Mnemonic | Effect | Flags |
|----|----------|--------|-------|
| 00 | `brk` | Stops the machine with an error: what zeroed memory runs into | |
| 01 | `nop` | | |
| 02 | `halt` | Stops the machine | |
| 03 | `wait` | Sleeps until an enabled interrupt is pending (see Interrupts) | |
| 04 | `ei` | Enable interrupts | I |
| 05 | `di` | Disable interrupts | I |
| 06 | `reti` | Pop flags, pop pc; to user mode if the flags popped have U | all |
| 07 | `ret` | Pop pc | |
| 08 | `call src` | Push pc, pc = src | |
| 09 | `jcc src` | If condition `rd` holds, pc = src | |
| 0A | `push src` | sp -= 2, [sp] = src | |
| 0B | `pop rd` | rd = [sp], sp += 2 | |
| 0C | `getf rd` | rd = flags (Z=1 N=2 C=4 V=8 I=16 U=32) | |
| 0D | `setf src` | flags = src, but U never changes, and in user mode neither does I | Z N C V I |
| 0E | `sys src` | Enter the kernel (see Memory management) at the word at `$FF0C`; src is ignored | I U |
| 10 | `mov rd, src` | rd = src | Z N |
| 11 | `add rd, src` | rd += src | Z N C V |
| 12 | `adc rd, src` | rd += src + C | Z N C V |
| 13 | `sub rd, src` | rd -= src | Z N C V |
| 14 | `sbc rd, src` | rd -= src + C | Z N C V |
| 15 | `cmp rd, src` | rd - src, flags only | Z N C V |
| 16 | `and rd, src` | | Z N |
| 17 | `or rd, src` | | Z N |
| 18 | `xor rd, src` | | Z N |
| 19 | `tst rd, src` | rd & src, flags only | Z N |
| 1A | `shl rd, src` | Shift left by src (0..16; more gives 0) | Z N C (last bit out) |
| 1B | `shr rd, src` | Logical shift right | Z N C |
| 1C | `sar rd, src` | Arithmetic shift right | Z N C |
| 1D | `rol rd, src` | Rotate left by src & 15 | Z N C |
| 1E | `ror rd, src` | Rotate right by src & 15 | Z N C |
| 1F | `mul rd, src` | rd = low word of rd × src; +2 cycles | Z N, C if the high word isn't 0 |
| 20 | `mulh rd, src` | rd = high word of unsigned rd × src; +2 | Z N |
| 21 | `muls rd, src` | rd = high word of signed rd × src; +2 | Z N |
| 22 | `div rd, src` | Unsigned; +8. By zero: rd = $FFFF, C set | Z N C |
| 23 | `mod rd, src` | Unsigned remainder; +8. By zero: rd unchanged, C set | Z N C |
| 24 | `divs rd, src` | Signed, rounding toward zero; +8 | Z N C |
| 25 | `mods rd, src` | Signed remainder, the sign of rd; +8 | Z N C |
| 26 | `neg rd, src` | rd = -src | Z N C V |
| 27 | `not rd, src` | rd = ~src | Z N |
| 28 | `sxb rd, src` | rd = src's low byte, sign-extended | Z N |
| 29 | `swpb rd, src` | rd = src with its bytes swapped | Z N |
| 2A | `fmul rd, src` | 8.8 fixed point: rd = (signed rd × signed src) >> 8; +2 | Z N |
| 2B | `min rd, src` | Signed minimum | Z N |
| 2C | `max rd, src` | Signed maximum | Z N |
| 2D | `abs rd, src` | rd = \|src\| (signed) | Z N |
| 30 | `ld rd, addr` | rd = word at addr | |
| 31 | `ldb rd, addr` | rd = byte at addr | |
| 32 | `st addr, rd` | word at addr = rd | |
| 33 | `stb addr, rd` | byte at addr = rd's low byte | |
| 34 | `lea rd, addr` | rd = addr, the address a load would use (and `[r]+` advances by 2) | |
| 35 | `ldsb rd, addr` | rd = byte at addr, sign-extended | |

Anything else stops the machine as an illegal instruction (in user mode, it faults).

Conditions for `jcc` (the `rd` field):

| # | Name | Holds when | # | Name | Holds when |
|---|------|-----------|---|------|-----------|
| 0 | `jmp` | always | 8 | `jhi` | !C and !Z (unsigned >) |
| 1 | `jeq` `jz` | Z | 9 | `jls` | C or Z (unsigned <=) |
| 2 | `jne` `jnz` | !Z | 10 | `jge` | N = V |
| 3 | `jlo` `jcs` `jc` | C (unsigned <) | 11 | `jlt` | N != V |
| 4 | `jhs` `jcc` `jnc` | !C (unsigned >=) | 12 | `jgt` | !Z and N = V |
| 5 | `jmi` | N | 13 | `jle` | Z or N != V |
| 6 | `jpl` | !N | 14 | `jvs` | V |
| 7 | — | never | 15 | `jvc` | !V |

### Interrupts

`IE` enables sources, `IF` shows the pending ones (writing a 1 bit clears it), and `IVEC` is the handler. When `I` is set and
`IE & IF` isn't 0, the CPU enters the kernel at `IVEC`: it pushes pc, pushes the flags, clears `I` (and `U`, having
changed stacks if it was set; see Memory management). The handler clears the `IF` bits it handled and returns with `reti`.

| Bit | Source |
|-----|--------|
| 0 | Vertical blank, at the end of each frame |
| 1 | Keyboard: a key arrived in the queue |
| 2 | Scanline: the beam reached `LINE_CMP` |
| 3 | Timer 0 reached 0 |
| 4 | Timer 1 reached 0 |
| 5 | Serial: a byte arrived, or everything has been sent (as `SER_CTRL` chooses) |
| 6 | Tape: a byte came off the tape (playing), or a cell went by (recording) |
| 7 | The other CPU rang: wrote `CPU2_RING` to `CPU2` (see The second CPU) |

A source raises its bit in `IF` whether or not `IE` enables it, so a program can poll `IF` instead.

`wait` sleeps until `IE & IF` isn't 0. With `I` clear it then clears those `IF` bits itself and carries on, so a program that
never touches interrupts can use `wait` as "wait for the next frame": at reset `IE` is 1 and `I` is clear.

### Timing

The CPU runs 3,000,000 cycles a second: 50,000 a frame at 60 frames a second, 200 for each of 250 lines: 200 drawn and
50 of vertical blank. Each line is drawn as the CPU finishes it, and the vertical blank is raised after the last. A program that takes longer than a frame just runs on
into the next, and the picture shows whatever video memory holds when each line is drawn.

The clock runs whether the CPU works or sleeps in `wait`, and the timers, the serial port and the tape deck keep time
by it, to the instruction: an event due part way through one is seen as it ends, and dated when it was due.

## Memory map

| Address | |
|---------|--|
| `$0000`–`$FEFF` | RAM. A cartridge's code is loaded at `$0100` by default |
| `$FF00`–`$FFFF` | I/O registers |

That's what the CPU sees at reset. Behind it are 512 KB of RAM, and the MMU (below) chooses which 64 KB the CPU sees;
at reset, the first.

Every I/O register is a word at an even address. A byte write changes that byte of it; for the data port `VDATA` a
byte access moves one byte and a word access two.

### System, `$FF00`

| Addr | Name | |
|------|------|-|
| `$FF00` | `SYS_ID` | Reads `$F1A2` |
| `$FF02` | `FRAME` | Frames since reset |
| `$FF04` | `RANDOM` | A new random word on each read |
| `$FF06` | `IE` | Interrupts enabled |
| `$FF08` | `IF` | Interrupts pending; write 1s to clear |
| `$FF0A` | `IVEC` | The interrupt handler |
| `$FF0C` | `SYSVEC` | The `sys` handler |
| `$FF0E` | `LINE` | The line being drawn, 0..199, and 200..249 in the vertical blank |
| `$FF10` | `LINE_CMP` | The line that raises the scanline interrupt |
| `$FF12` | `DEBUG_OUT` | A byte written here goes to the emulator's console |

The rest of the page, by address: timers `$FF14`, video `$FF20`, tape `$FF34`, DMA `$FF40`, serial `$FF4C`, the
blitter `$FF56`, the math unit `$FF58`, input and mouse `$FF60`, clock `$FF70`, the echo `$FF7E`, sound `$FF80`, memory
management `$FFE2`, storage `$FFF0`, the second CPU `$FFFE`.

## Memory management, `$FFE2`

The RAM is 512 KB, in 128 **frames** of 4 KB; frame `f` is physical addresses `f × $1000` up. The CPU's 64 KB are
16 **pages** of 4 KB, and a **map** says which frame each page is, or that it has none. There are two maps, the
kernel's and the user's, and the U flag chooses between them.

A map entry is a word:

| Bits | |
|------|-|
| 0–7 | The frame |
| 8–13 | Ignored: the operating system's own |
| 14 | Read-only |
| 15 | Present |

At reset the kernel map is the identity (page `p` is frame `p`, present and writable), the user map is all absent,
and U is clear, so a program that never touches the MMU sees 64 KB of RAM as Flare always had. A frame past the end of
RAM (`RAM_PAGES`) is as good as absent.

| Addr | Name | |
|------|------|-|
| `$FFE2` | `MMU_CTRL` | Bit 0: the I/O page shows in user mode too |
| `$FFE4` | `MMU_SEL` | Which entry `MMU_DATA` reaches: 0–15 the kernel map's pages, 16–31 the user map's |
| `$FFE6` | `MMU_DATA` | The entry; reading or writing it moves `MMU_SEL` on by one (31 wraps to 0) |
| `$FFE8` | `USP` | The user stack pointer, while in kernel mode |
| `$FFEA` | `FAULTVEC` | The fault handler, or 0 for a fault to stop the machine with an error |
| `$FFEC` | `FAULT` | The last fault: bits 0–2 the cause, bit 3 a write, bit 4 in user mode |
| `$FFEE` | `FAULT_ADDR` | The address that faulted: for causes 3 to 5, the instruction's |

`RAM_PAGES` (`$FFFC`, with storage) reads how many frames there are: 128.

**User mode.** With U set, the CPU uses the user map, and `halt`, `wait`, `ei`, `di` and `reti` fault, as do
illegal instructions and `brk`, which in kernel mode stop the machine. `setf` leaves I and U alone. The I/O page isn't
there unless `MMU_CTRL` bit 0 says so: `$FF00`–`$FFFF` are RAM through page 15 like any other address, so a user
program has all 64 KB.

**Two stack pointers.** `r15` is the stack pointer of the mode the CPU is in; the other is kept aside. Entering the
kernel from user mode keeps `r15` as the user's (readable and writable as `USP`) and takes back the kernel's.

**Entering the kernel**, for an interrupt, `sys` or a fault: if U is set, the stacks change as above and U clears, so
what follows goes through the kernel map. Then pc and the flags (U as it was) are pushed, I clears, and pc becomes
the vector: `IVEC`, `SYSVEC` or `FAULTVEC`. **`reti`** pops the flags and pc; if the flags popped have U, the
kernel's stack pointer is kept aside and `r15` becomes the user's. So the way into user mode the first time is to push
an address and flags with U (and I, usually) on the kernel stack, set `USP`, and `reti`.

**Faults.** Causes:

| | |
|-|-|
| 1 | The page isn't present (or its frame is past the end of RAM) |
| 2 | A write to a read-only page |
| 3 | A privileged instruction in user mode |
| 4 | An illegal instruction in user mode |
| 5 | `brk` in user mode |

A fault enters the kernel at `FAULTVEC` whatever I is, with the faulting instruction's address as the pc pushed,
and **nothing the instruction did is kept**: no register changed, no byte written, even if one byte of a word was
writable. So the handler can map the page and `reti` to run the instruction again, or step over it. A word that
crosses into the next page is two bytes, each through its own page. A fault while entering the kernel (the kernel's
stack not writable) stops the machine as a double fault. With `FAULTVEC` 0 a fault stops the machine with an error,
as before.

**DMA and the disk use physical addresses**, not the map: RAM in DMA space 0 is the whole 512 KB (address bits 16–18
in `DMA_*_HI`), and the disk reads to and writes from `DISK_ADDR` + `DISK_ADDR_HI` × 65536. With the kernel map the
identity, a kernel address below `$FF00` is its physical address.

## Timers, `$FF14`

Two interval timers. Each counts down by one a tick, and on reaching 0 raises its interrupt (bit 3 for timer 0, bit 4
for timer 1), then starts again from `RELOAD`, or stops there if it's one-shot. So a repeating timer interrupts every
`RELOAD` ticks: 3000 cycles is 1000 times a second.

| Addr | Name | |
|------|------|-|
| `$FF14` | `T0_RELOAD` | The period, in ticks; 0 means 65536. Writing it starts the count again from it |
| `$FF16` | `T0_COUNT` | The count now; it can be written |
| `$FF18` | `T0_CTRL` | Bit 0 run, bit 1 one-shot, bits 2–3 the tick: 1, 16, 256 or 4096 cycles |
| `$FF1A`–`$FF1E` | `T1_RELOAD`, `T1_COUNT`, `T1_CTRL` | Timer 1, the same |

Ticks fall on the clock's multiples of their length, so a timer's first tick can come early by up to one. Setting the
run bit with `COUNT` at 0 loads it from `RELOAD`; a one-shot timer clears its run bit at 0. With a tick of 4096 cycles
and a period of 65536, a timer reaches 0 once in 89 seconds. All bits clear at reset.

## Video

320×200, each pixel an index into a palette of 256 colours. Video memory is 128 KB of its own, outside the CPU's space,
reached through `VADDR` and `VDATA` or by DMA.

| VRAM | |
|------|--|
| `$00000`–`$01FFF` | Layer A's map: 64×64 entries |
| `$02000`–`$03FFF` | Layer B's map |
| `$00000`–`$03FFF` | In hires instead: layer A's map, 128×64 entries |
| `$04000`–`$07FFF` | In hires: layer B's map (`HIRES_MAP_B`) |
| `$00000`–`$0F9FF` | In bitmap mode instead: the screen, 320 bytes a line |
| `$0FA00`–`$0FCFF` | The palette: 256 × R, G, B |
| `$0FD00`–`$0FEFF` | Sprites: 64 × 8 bytes |
| `$10000`–`$1FFFF` | The sheet: a 256×256 image, a byte a pixel, 256 bytes a row |

The sheet is cut into 1024 tiles of 8×8: tile `n` is at column `n % 32`, row `n / 32`. Both layers and sprites draw from it.
Pixel value 0 is transparent everywhere.

A **map entry** is a word: bits 0–9 the tile, 10 flip horizontally, 11 flip vertically, 12–15 a colour bank `b`. A pixel
`p` other than 0 is drawn as `(p + 16 × b) & 255`, so one tile can be drawn in sixteen sets of colours. A map is 64×64
tiles, 512×512 pixels, and wraps.

A **sprite** is 8 bytes:

| Offset | |
|--------|-|
| 0 | X, signed |
| 2 | Y, signed |
| 4 | Tile word, as in a map entry: the top left tile of a block of the sheet |
| 6 | Bits 0–1 width (8, 16, 32 or 64 pixels), 2–3 height, 4 behind layer B, 7 shown |

Sprite 0 is drawn over sprite 1, and so on. A wide sprite takes the tiles to the right of its first in the sheet, and a
tall one those below.

Layers are drawn back to front: the backdrop (`BGCOLOR`), layer A, sprites marked behind, layer B, the other sprites.

| Addr | Name | |
|------|------|-|
| `$FF20` | `VMODE` | Bit 0 layer A, 1 layer B, 2 sprites, 3 bitmap mode, 4 hires (640×400). Reset: 7 |
| `$FF22` | `BGCOLOR` | Palette index of the backdrop |
| `$FF24` | `A_SCX` | Layer A scroll |
| `$FF26` | `A_SCY` | |
| `$FF28` | `B_SCX` | Layer B scroll |
| `$FF2A` | `B_SCY` | |
| `$FF2C` | `VADDR` | VRAM address, low 16 bits |
| `$FF2E` | `VADDR_HI` | Bit 0: VRAM address bit 16 |
| `$FF30` | `VDATA` | Reads or writes VRAM at the address, which then moves on by `VINC` |
| `$FF32` | `VINC` | 1 at reset; 128 walks down a map column (256 in hires) |

Scroll registers are read when each line is drawn, so changing them in a scanline interrupt splits the screen.

At reset the palette holds 16 ramps of 16 colours (row 0 is grey, black to white), and the sheet's tiles 32–126 hold a
font in ASCII order, drawn in pixel value 15. So in bank `b` text is colour `16 × b + 15`, the brightest of ramp `b`, and
writing `'A'` to a map entry puts an A on the screen.

### Hires

With `VMODE` bit 4 (`HIRES`) set, the picture is 640×400 and tiles stay 8×8, so 80×50 of them show. Each map is then
128×64 entries (1024×512 pixels, 256 bytes a row, wrapping), A at `$00000` and B at `$04000`, and sprite places count
hires pixels. Bitmap mode is always 320×200: with bit 3 set, bit 4 is ignored. The CPU's time is unchanged: each of the
200 lines draws two rows of the picture, so `LINE` and `LINE_CMP` count pairs of rows.

Whether a frame is hires is settled when its first line is drawn. A line drawn in lores part way down a hires frame
(the bit cleared, or bitmap mode set, by a scanline interrupt) is drawn at 320 and doubled to fill its two rows; setting
the bit part way down a lores frame takes effect at the next frame.

## DMA, `$FF40`

Copies or fills memory, and takes a cycle for every four bytes.

| Addr | Name | |
|------|------|-|
| `$FF40` | `DMA_SRC` | Source, low 16 bits |
| `$FF42` | `DMA_SRC_HI` | Bits 0–7 address bits 16–23; bits 8–9 the space: 0 RAM (physical, all 512 KB), 1 VRAM, 2 ROM |
| `$FF44` | `DMA_DST` | Destination |
| `$FF46` | `DMA_DST_HI` | As for the source; ROM can't be written |
| `$FF48` | `DMA_LEN` | Bytes; 0 means 65536 |
| `$FF4A` | `DMA_CTRL` | Write 1 to copy, 2 to fill the destination with `DMA_SRC`'s low byte |

## Serial, `$FF4C`

A serial port: a UART with a 16-byte FIFO each way. Bytes cross the line one at a time in each direction, both at
once, each taking a byte-time: 3,000,000 / `SER_RATE` cycles. What's on the other end is up to the emulator: a TCP
connection (`--serial tcp:port`), or the console, with `--serial-in` and `--serial-file` to type into it (and
`--serial-out` to keep what Flare sends in a file).

| Addr | Name | |
|------|------|-|
| `$FF4C` | `SER_DATA` | Read: take the oldest byte received. Write: send a byte (lost if the send FIFO is full) |
| `$FF4E` | `SER_STATUS` | Bit 0 a byte is waiting, 1 room to send, 2 all sent, 3 carrier, 4 overrun |
| `$FF50` | `SER_CTRL` | Bit 0 interrupt when a byte arrives, 1 interrupt when all is sent, 2 hold the other end off |
| `$FF52` | `SER_RATE` | Bytes a second, which is the baud rate ÷ 10. 960 (9600 baud) at reset |
| `$FF54` | `SER_COUNT` | Bytes waiting in the receive FIFO |

A byte arriving to a full FIFO is lost and sets the overrun bit, which reading `SER_STATUS` clears. Like the other data
ports, `SER_DATA` moves one byte for a byte or a word access. **Carrier** says something is on the other end: on the
console always, and over TCP while a client is connected.

**Hold** is flow control, as RTS is on a real port: while it's set, the other end starts no new byte, though one
already on the way still arrives. A program that's busy for longer than a byte-time (printing, say) should hold
the other end off and let go only when it's ready to read; otherwise a fast sender overruns the FIFO. The other end
sends whatever it has as soon as the line is free, so at power-on, before a program can set hold, the FIFO fills.
The serial shell, `carts/ember/shell.em`, sets hold first, and lets one byte through at a time when it's idle.

## Blitter, `$FF56`

Draws into VRAM by itself: lines, rectangles, circles and discs, and copies of blocks from RAM or VRAM, with
transparency, flips and a tint, through four modes. It takes the Nova-16's drawing instructions (`SLINE`, `SRECT`,
`SCIRC`, `SFLIP`, the blend modes of `SBLEND`) as a device. Writing a RAM address to `BLIT` (the word, or its low
byte) runs the **command list** there: a command is 20 bytes, and each says where the next is.

| Offset | |
|--------|-|
| 0 | `CMD`: bits 0–3 what (below), 4 the target, 5–6 the mode, 7 transparent, 8 flip across, 9 flip up and down, 10 the source for a VRAM copy |
| 2 | `X`, signed: a line's first end, a circle's centre, a block's top left |
| 4 | `Y`, signed |
| 6 | `W`: a block's width; a line's other end's x; a circle's radius |
| 8 | `H`: a block's height; a line's other end's y |
| 10 | `COLOR`: a shape's colour (low byte); for a copy, added to each pixel (a tint, as a map entry's bank is) |
| 12 | `SRC`: a copy from RAM: the address, low 16 bits; from VRAM: the source x |
| 14 | `SRC_HI`: from RAM: address bits 16–18; from VRAM: the source y |
| 16 | `PITCH`: a copy from RAM: bytes from one row to the next, or 0 for `W` |
| 18 | `NEXT`: the next command's address, or 0 to stop |

| `CMD` bits 0–3 | |
|---|---|
| 0 | Nothing (a list can skip a command this way) |
| 1 | Line from (`X`, `Y`) to (`W`, `H`), both ends drawn |
| 2 | Rectangle outline, `W` × `H` |
| 3 | Rectangle filled |
| 4 | Circle of radius `W`: the edge of the disc below |
| 5 | Disc: the pixels with dx² + dy² ≤ r² + r |
| 6 | Copy `W` × `H` bytes from RAM, a pixel each |
| 7 | Copy a `W` × `H` block of VRAM: of the bitmap, or (bit 10) the sheet; source pixels off its edge are 0 |

The **target** (bit 4) is the bitmap, 320×200 at VRAM `$00000`, or with the bit set the tile sheet, 256×256 at
`$10000`, so a program can draw tiles. Drawing off the target's edges is clipped. **Modes**, bits 5–6: 0 sets the
pixel, 1 xors it, 2 adds (wrapping at 256), 3 draws only where the target is 0, behind what's there. Every shape
touches each of its pixels once, so a shape drawn twice in xor mode is gone. A **copy** reads its whole source before
it writes, so a block copied onto itself moved a pixel is right; with bit 7 its pixels of 0 are left out, and bits
8–9 mirror it.

The list's addresses are physical, as DMA's are (with the kernel map at reset, the same as the CPU's below `$FF00`):
`BLIT` and `NEXT` reach the first 64 KB, a copy's source all 512 KB. A list runs at most 1024 commands for a write,
so one that loops on itself ends. It's done when the write returns: each command takes 8 cycles and one for every
four pixels it touches (and for a copy, one for every four it reads). Reading `BLIT` gives the address last written.
`lib/blit.em` has a `struct blit` and helpers.

## Math unit, `$FF58`

The arithmetic a 16-bit CPU spends hundreds of cycles on, as the Nova-16's math instructions (`SQRT`, `SIN`, `COS`,
`ATAN`, `DIVH`, `CLZ`, `POPCNT`) had it: put the operands in `MATH_A`, `MATH_B` and `MATH_C`, write the command to
`MATH_CMD`'s low byte, and the results are in the same three registers when the write returns, 8 cycles later.

| Addr | Name | |
|------|------|-|
| `$FF58` | `MATH_A` | |
| `$FF5A` | `MATH_B` | |
| `$FF5C` | `MATH_C` | |
| `$FF5E` | `MATH_CMD` | Write: run a command. Read: 0 it worked, 1 divided by zero, 2 no such command |

Angles are 65536ths of a turn (`$4000` a quarter), from the x axis toward y, which on the screen, where y grows
down, is clockwise.

| Command | Given | Gives |
|---------|-------|-------|
| 1 `SQRT` | A, with B the high word: a 32-bit number | A = its square root, rounded down |
| 2 `SINCOS` | A an angle, B a radius (signed) | A = B × cos, B = B × sin, each rounded (halves away from 0). B = 256 gives 8.8 fixed point, for `fmul` |
| 3 `ATAN2` | A = x, B = y, signed | A = the angle of (x, y), 0 for (0, 0); B = the length, rounded |
| 4 `DIV` | B:A divided by C, unsigned | B:A the quotient, C the remainder. By 0: A = B = `$FFFF`, C unchanged, status 1 |
| 5 `DIVS` | The same, signed | Rounds toward 0; the remainder has the dividend's sign |
| 6 `MULDIV` | A × B / C, signed, the product 32 bits | B:A the quotient (toward 0), C the remainder. By 0 as `DIV` |
| 7 `BITS` | A | A = bits set, B = leading zeros, C = trailing zeros (16 each for 0) |

A byte write to an operand changes that byte. `lib/math.em` has `isqrt`, `polar`, `angle_of`, `length_of`,
`udiv32`, `sdiv32`, `muldiv`, `popcount`, `clz` and `ctz`.

## The second CPU, `$FFFE`

A second CPU, the same as the first, on the same 512 KB of RAM. It stays stopped until CPU 1 starts it. It has its own
registers, flags, stack pointers, MMU (its kernel map the identity at each start) and math unit, and an I/O page of
its own with only these in it:

| Addr | |
|------|-|
| `$FF00` `SYS_ID` | Reads `$F1A3` (CPU 1 reads `$F1A2`), so code shared by both can tell which it's on |
| `$FF02` `FRAME`, `$FF0E` `LINE` | The machine's, as CPU 1 reads them |
| `$FF04` `RANDOM` | The machine's one generator: a read by either CPU moves it on |
| `$FF06` `IE`, `$FF08` `IF`, `$FF0A` `IVEC`, `$FF0C` `SYSVEC`, `$FF10` `LINE_CMP` | Its own. Interrupt bits 0 (the vertical blank), 2 (its `LINE_CMP`) and 7 (CPU 1 rang) |
| `$FF12` `DEBUG_OUT` | The console, shared with CPU 1 |
| `$FF58`–`$FF5E` | Its own math unit |
| `$FF7E`–`$FFE0` | The sound chip, the echo and `MASTER_VOL`: the machine's, shared with CPU 1 |
| `$FFE2`–`$FFEE` | Its own MMU |
| `$FFFC` `RAM_PAGES` | 128 |
| `$FFFE` `CPU2` | Writing 3 (`CPU2_RING`) raises interrupt 7 on CPU 1; 1 (`CPU2_STOP`) stops this CPU. Reads as below |

Everything else in its page reads 0 and ignores writes: video, DMA, the blitter, timers, serial, tape, the disk, input and
the clock are CPU 1's alone. So CPU 2 computes, or plays sound, and hands what it makes to CPU 1 in RAM.

**`CPU2` from CPU 1** (a word):

| Write | |
|-------|-|
| An even address `a` | Starts CPU 2 afresh from a block of four words at physical address `a`: pc, sp, r1, r2. Other registers are 0, flags clear, `IE` = `IRQ_VBLANK` \| `IRQ_CPU`, its `IF` clear. Whatever it was running is abandoned. A stack of 0 means `$FF00` |
| 1 (`CPU2_STOP`) | Stops it |
| 3 (`CPU2_RING`) | Raises interrupt 7 (`IRQ_CPU`) on CPU 2 |

A byte write to the low byte gives a command (1 or 3), never an address. Reading `CPU2`, on either CPU: bit 0
(`CPU2_RUNNING`) running, bit 1 (`CPU2_ASLEEP`) asleep in `wait`, bit 2 (`CPU2_ERROR`) stopped by an error. CPU 2 stops on
`halt`, on `CPU2_STOP`, or on an error (`brk`, an illegal instruction, a fault with no `FAULTVEC`), which the console
reports as `CPU 2: ` and the reason; it doesn't stop the machine. When CPU 1 stops, so does everything.

**Timing.** CPU 2 runs at the same 3 MHz. The two take turns a line at a time: CPU 1 runs its 200 cycles, then CPU 2 its
200, then the line is drawn. So anything one CPU writes, the other sees by its next line at the latest, and a ring
raised during a line is taken by the other CPU in its next turn. Neither can tell how far through a sequence of
instructions the other is: a word store is whole, but two aren't together. Share data so that each thing has one writer
(a queue whose head one CPU moves and whose tail the other does needs no lock), and use rings to wake a CPU that's
waiting.

**For Ember**, `lib/cpu2.em`: `cpu2_start(f, stack_top, arg)` runs `f(arg)` on CPU 2, with the program's globals shared
and its own stack (`uint stack2[128];` ... `stack2 + 128`), and stops it when `f` returns; `cpu2_status`, `cpu2_running`,
`cpu2_stop`, `cpu_ring` (interrupt the other CPU, from either), `cpu_number` (1 or 2).

The monitor's Devices tab and the MCP server's `state` show what CPU 2 is doing once it has been started; breakpoints,
stepping, watchpoints and `--profile` are CPU 1's only.

## Input, `$FF60`

| Addr | Name | |
|------|------|-|
| `$FF60` | `PAD1` | Bits: 0 up, 1 down, 2 left, 3 right, 4 A, 5 B, 6 C, 7 X, 8 Y, 9 Z, 10 start, 11 select |
| `$FF62` | `PAD2` | |
| `$FF64` | `KEY_COUNT` | Keys waiting |
| `$FF66` | `KEY_DATA` | Reading takes the next: ASCII, or the codes below |

Keys that aren't characters: `$80` up, `$81` down, `$82` left, `$83` right, `$08` backspace, `$0D` enter, `$1B` escape,
`$09` tab, `$7F` delete, `$84`–`$8F` F1–F12, and Ctrl with a letter `$01`–`$1A`. On a keyboard, pad 1 is the
arrows, Z X C (A B C), A S D (X Y Z), Enter (start) and Right Shift (select); pad 2 is I J K L, and Q W E for A B C.

The queue holds 64 keys. Keys typed while it's full wait in the keyboard's own buffer and go in, each with its
interrupt, as the program takes keys out, so a long `--keys` is all delivered.

The mouse:

| Addr | Name | |
|------|------|-|
| `$FF68` | `MOUSE_X` | Where the pointer is, in the pixels of the frame last drawn: 0..319, or 0..639 in hires |
| `$FF6A` | `MOUSE_Y` | 0..199, or 0..399 in hires |
| `$FF6C` | `MOUSE_BTN` | Bit 0 left, 1 right, 2 middle; bit 7 the pointer is over the screen |
| `$FF6E` | `MOUSE_WHEEL` | Notches turned since it was last read, signed, away from you positive. Reading clears it |

Off the screen, the position is the nearest edge.

## Clock, `$FF70`

A real-time clock: the date and time, counted in the machine's own time from what it was at power-on (the host's local
time, or `--clock` seconds since 1970, which makes a run repeatable). Reading `RTC_SEC` latches the others, so read it
first and the rest agree with it.

| Addr | Name | |
|------|------|-|
| `$FF70` | `RTC_SEC` | 0..59 |
| `$FF72` | `RTC_MIN` | 0..59 |
| `$FF74` | `RTC_HOUR` | 0..23 |
| `$FF76` | `RTC_DAY` | 1..31 |
| `$FF78` | `RTC_MONTH` | 1..12 |
| `$FF7A` | `RTC_YEAR` | 2026, say |
| `$FF7C` | `RTC_WDAY` | 0 Sunday .. 6 Saturday |

## Sound, `$FF80`

Four channels: 0 and 1 pulse, 2 wavetable, 3 noise. Each has an ADSR envelope. Channel `n`'s registers are at
`$FF80 + 16n`:

| Offset | Name | |
|--------|------|-|
| 0 | `FREQ` | Hz (the noise channel: its clock, Hz × 16) |
| 2 | `VOL` | 0..255 |
| 4 | `DUTY` | Pulse: high fraction, 0..255. Noise: 1 for the short, metallic pattern |
| 6 | `ATTACK` | Milliseconds to full volume |
| 8 | `DECAY` | Milliseconds to the sustain level |
| 10 | `SUSTAIN` | 0..255 |
| 12 | `RELEASE` | Milliseconds to silence |
| 14 | `CTRL` | Bit 0 gate: 1 starts the note (attack), 0 releases it. Bit 1 pans left, bit 2 right (neither: both). Bits 3–4, channels 0 and 1: the shape. Bit 8 reads 1 while the envelope runs (writing it does nothing). Bits 9–15: the sweep |

**Shapes.** The pulse channels can play other waves, as the Nova-16's channels do: `CTRL` bits 3–4 are 0 the pulse
(`DUTY` its width), 1 a triangle, 2 a sawtooth (rising), 3 a sine. The other channels ignore them.

**Sweep.** `CTRL` bits 9–15, signed (−64..63), glide the pitch by that many quarter octaves a second while the
envelope runs: 4 is an octave a second up, −32 eight octaves down, the Nova-16's laser and falling tones. `FREQ`
follows the glide (read it to see where it's got to), within 1..65535 Hz, and writing `FREQ` starts it again from
there. A frame's sound is made as the frame ends, so the value read lags by up to a frame.

The wavetable is 32 signed samples at `$FFC0`–`$FFDF`, one byte each. `$FFE0` is the master volume, 0..255.

**Echo**, `$FF7E` (`ECHO`): the mix of the channels (not the tape) comes back after a delay, quieter, and again, as the
Nova-16's `SECHO` did. Bits 0–7 the delay in 4 ms steps (1..255, up to about a second; 0 turns it off and
forgets what it held), bits 8–15 how loud each repeat is of the one before, out of 256. It shapes only what's
heard and recorded: nothing in the machine reads it back but the register.

## Storage, `$FFF0`

The cartridge is ROM, read by DMA from space 2. A disk is 1440 sectors of 512 bytes, 720 KB.

| Addr | Name | |
|------|------|-|
| `$FFF0` | `ROM_SIZE` | The cartridge's size in 4 KB pages |
| `$FFF2` | `DISK_SECTOR` | |
| `$FFF4` | `DISK_ADDR` | RAM address to read to or write from: physical, low 16 bits |
| `$FFF6` | `DISK_CMD` | Write 1 to read the sector into RAM, 2 to write it |
| `$FFF8` | `DISK_STATUS` | 0 ready, 1 no disk, 2 bad sector, 3 write-protected |
| `$FFFA` | `DISK_ADDR_HI` | Physical address bits 16–23; 0 at reset |
| `$FFFC` | `RAM_PAGES` | The RAM's size in 4 KB frames: 128 |

A command takes 512 cycles, and the bytes are there when it returns. The address is physical (see Memory
management): with the kernel map as it is at reset, the same as the CPU's below `$FF00`. A sector
written goes to the image file at once; `--disk-ro` write-protects the disk.

### The file system

Flare's disks have a small file system of their own, which `lib/disk.em` reads and writes from Ember, the disk
loader boots from, and `flare --disk-tool` (or `--mkdisk`) makes and changes from outside:

| Sectors | |
|---------|-|
| 0 | The boot sector: run at boot if it starts `FB` (below) |
| 1 | The volume: `FFS1`, then words: 1440 sectors, the FAT's first sector (2) and length (6), the directory's (8, 8), the first data sector (16); the label (16 bytes, zero padded); the program to boot (its directory slot + 1, or 0 for the menu); the date and time it was formatted |
| 2–7 | The FAT: a word for each sector of the disk. 0 free, `$FFFF` a file's last sector, `$FFFE` reserved (sectors 0–15), anything else the file's next sector |
| 8–15 | The root directory: 128 entries of 32 bytes |
| 16–1439 | Files, and the other directories |

| Entry offset | |
|--------------|-|
| 0 | Name, 16 bytes, zero padded: 1 to 16 characters from `!` to `~` but `/`, matched ignoring case; not `.` or `..` |
| 16 | Type: 0 a free entry, 1 a program, 2 data, 3 a directory |
| 17 | Flags: bit 0 read-only |
| 18 | First sector (0 for an empty file) |
| 20 | Size in bytes, 4 bytes |
| 24 | A program's load address |
| 26 | A program's entry point |
| 28 | Date: (year − 1980) << 9 \| month << 5 \| day |
| 30 | Time: hour << 11 \| minute << 5 \| second / 2 |

A program is the bytes to load and nothing more, as on tape: a cartridge's `.rom` section and stack address don't go.

**Directories.** An entry of type 3 is a directory: its first sector starts a chain in the FAT, as a file's
does, of sectors holding 16 entries each, laid out as the root's. Its size is 0; its sectors say how big it is,
and it grows by a sector when it's full. A path names entries from the root, with `/` between: `bin/ls`. `.`
and `..` aren't stored: a path's `..` takes back the name before it, as Plan 9 cleans a name. The disk
loader only looks in the root.

### The disk loader

Given a disk and no cartridge, Flare boots the **disk loader** (`src/diskboot.c`, at `$F000`):

1. Sector 0 is read to `$EE00`. If it starts `FB`, the loader jumps to the word after that: the disk runs its own
   code. `--disk-tool d.dsk bootsector code.s` puts one there (`.org $EE00`, `.ascii "FB"`, `.word start`; at most
   512 bytes); `carts/tests/bootsec.s` is one.
2. If the volume names a program to boot (`--disk-tool d.dsk boot NAME`) and no key is waiting, it's loaded and run.
3. Otherwise the loader lists the disk's programs. Up and down (keys, or pad 1) move, Enter (or A, or Start) loads
   one, and a name typed moves to the first program whose name starts with it, ignoring case.

It keeps the FAT at `$D400` and the directory at `$E000` while it chooses, and works out a program's sectors before
reading any, so a program can load anywhere below `$F000`. Then, as the tape loader does, it clears layer A's map
and jumps to the entry with `sp` at `$FF00`.

## Cartridges

A cartridge image is the ROM, 32 bytes of header first:

| Offset | |
|--------|-|
| 0 | `FLR1` |
| 4 | Load address in RAM |
| 6 | Entry point |
| 8 | Bytes to load: ROM from offset 32 on is copied to RAM at the load address at reset |
| 10 | Initial stack pointer, or 0 for `$FF00` |
| 12 | Title, up to 20 bytes, zero padded |

Anything after the loaded part stays in ROM, for DMA. Images run from 128 KB to 1 MB; a shorter file reads as zeros past
its end. `flare --romfs dir` puts a directory tree there, after the image at a 4 KB boundary, for an OS to read as
files (Torch's `#R`, `kernel.md`, "The cartridge's files"); with `-o` it writes the cartridge, else it runs it.

**Symbols.** A cartridge file written with `-o` keeps the assembler's labels and line records after the image, as
the Nova-16's NOMF files keep theirs, so `--debug`, `--break`, `--profile` and `--mcp` name things in a `.flr` as they
do from its source. They're text, `L name address`, `F n path` (a source file) and `S address n line` (where line
`line` of file `n` starts), all numbers but `n` and `line` in hex, followed by eight bytes: their length (4 bytes)
and `FSY1`, at the very end of the file. They aren't part of the ROM: Flare takes them off before it loads the
image, so `ROM_SIZE` and DMA see what they did. `--strip` leaves them out; `--target os` never has them.

## Tape, `$FF34`

A cassette deck. A tape is a row of cells, each a byte or blank, about 4 minutes 22 seconds of them on a new tape
(262,144). Playing or recording, a cell passes the head every 3000 cycles: 1000 bytes a second. Rewind and fast
forward wind 50 times as fast, and stop at the ends. The program runs the motor.

| Addr | Name | |
|------|------|-|
| `$FF34` | `TAPE_CTRL` | Write: 0 stop, 1 play, 2 record, 3 rewind, 4 fast forward. Read: what it's doing (0 once it stops at an end) |
| `$FF36` | `TAPE_STATUS` | See below |
| `$FF38` | `TAPE_DATA` | Playing: the last byte read. Recording: the next byte to record |
| `$FF3A` | `TAPE_POS` | Where the head is, in cells from the start: the tape counter. Low word |
| `$FF3C` | `TAPE_POS_HI` | High word |
| `$FF3E` | `TAPE_VOL` | How loud the tape is through the speaker, 0..255; 0 at reset |

`TAPE_STATUS`: bit 0 a byte is waiting in `TAPE_DATA` (playing; reading it clears this), 1 ready for the next byte
(recording), 2 no tape, 3 at the end, 4 at the start, 5 the last cell played was blank, 6 write-protected, 7 overrun:
a byte came before the last was read, or was written before the last went to tape. Reading the status clears bit 7.

**Playing**, each cell that holds a byte puts it in `TAPE_DATA`, sets bit 0 and raises the tape interrupt (bit 6);
a blank cell sets bit 5 and nothing more. **Recording**, each cell gets the byte written to `TAPE_DATA` since the last
one, or blank if there wasn't one, since the erase head clears what was there, and each raises the interrupt. So
to record, write a byte, wait for the interrupt (or `IF` bit 6), and write the next. Recording a write-protected tape
(`--tape-ro`) does nothing. A tape that's been recorded on is saved to its file when the emulator stops.

What the head hears goes to the speaker at `TAPE_VOL`: a byte's bits as a square wave, the screech of a program
loading, and hiss over blank tape. Stopping, starting or reset leave the tape where it is.

### Tape files and the loader

A tape file (`.tap`) is `FTP1`, the length in cells (4 bytes), the number of recorded stretches (4 bytes), then each
stretch: where it starts (4 bytes), its length (4 bytes) and its bytes. Everything outside a stretch is blank.

Given a tape and no cartridge, Flare boots the **tape loader** (`src/boot.c`, at `$F000`). It starts the tape, reads
headers until it finds a program, loads it with stripes in the backdrop as the bytes arrive, clears layer A's map and
jumps to the program's entry with `sp` at `$FF00`. A name typed at the keyboard (or with `--keys`) before a header is
found picks the first program whose name starts with it, ignoring case; others are skipped. `--mktape out.tap file...`
puts programs on a tape this way, each one's loaded part (a cartridge's `.rom` section doesn't go), and any other file as a
data file.

A program on tape is two blocks, each a gap, a leader of `$55` bytes (at least 16), a sync byte `$D3`, the block's bytes
and a checksum, their sum modulo 256:

| Block | Gap | Leader | Bytes |
|-------|-----|--------|-------|
| Header | 500 cells | 128 | `FH`, load address, length, entry (words), name (16 bytes, zero padded) |
| Data | 200 cells | 64 | the program, `length` bytes, loaded at `load address` |

Programs must load below `$F000`, where the loader lives. A data file, as `lib/tape.em` saves it, is the same two
blocks with `FD` in place of `FH`, the address it was saved from as its load address, and an entry of 0; the loader
passes over any header but `FH`. A name is 1 to 16 characters from space to `~`, matched ignoring case.
