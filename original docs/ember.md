# Ember

Ember is Flare's systems language: C, cut to what a 16-bit machine with 64 KB needs, with Flare's own instructions
within reach. A `.em` file is compiled to assembly, assembled and run in one step:

```bash
./build/flare.exe carts/ember/snake.em          # compile, assemble, run
./build/flare.exe --asm carts/tests/ember3.em   # show the assembly
./build/flare.exe -o game.flr game.em           # a cartridge
```

```c
#include <stdio.em>

struct ball { int x, dx; };
struct ball balls[4] = { { 10, 2 }, { 100, -3 }, { 200, 1 }, { 300, -1 } };

void move(struct ball *b) {
    b->x += b->dx;
    if (b->x < 0 || b->x > 312) b->dx = -b->dx;
}

void main() {
    for (int frame = 0; frame < 60; frame++) {
        for (struct ball *b = balls; b < balls + 4; b++) move(b);
        wait();                       // till the next frame
    }
    printf("ball 0 is at %d\n", balls[0].x);
}
```

`carts/tests/ember3.em` uses nearly everything here, and checks it; `ember4.em` checks macros with arguments,
bit-fields and structs by value.

## Types

| Type | |
|------|-|
| `int` (`short`, `signed`) | 16 bits, signed |
| `uint` (`unsigned`, `unsigned int`) | 16 bits, unsigned |
| `byte` (`char`, `unsigned char`) | 8 bits, unsigned |
| `sbyte` (`signed char`) | 8 bits, signed |
| `long` (`long int`) | 32 bits, signed |
| `ulong` (`unsigned long`) | 32 bits, unsigned |
| `void` | nothing; `void *` is an address of anything |
| `T *` | a pointer: 16 bits, compared unsigned |
| `T a[n]`, `T a[n][m]` | arrays; `T a[] = {...}` takes its length from the values |
| `struct`, `union` | fields laid out in order, words on even addresses |
| `enum { A, B = 5 }` | names for ints |
| `T (*f)(params)` | a pointer to a function |

`typedef` names any of them. There's no floating point: `fmul()` multiplies 8.8 fixed-point numbers.

**Arithmetic** is C's: bytes become ints before anything is done with them, and if either side is a `uint` the
operation is unsigned, which decides `/`, `%`, `>>` (logical or arithmetic) and the comparisons. A number above
32767 (`40000`, `0xFF22`), or with a `u` after it, is a `uint`. Numbers are decimal, hex (`0x1F`), binary
(`0b101`) or, as in C, octal with a leading 0 (`0755`); `_` may go between digits. Everything wraps at 16 bits. Division by zero
doesn't stop the machine: `x / 0` is `$FFFF` and `x % 0` is `x`, as the CPU's `div` gives. A shift by 16 or more
gives 0 (or -1, for a negative int shifted right).

**Longs** follow C's conversions: an int with a long becomes a long (sign-extended; a uint or byte
zero-extended), and the operation is unsigned only if a `ulong` is in it. A number past 16 bits, or with an `l`
(`100000`, `5L`, `0xFFFFFFFFul`), is a long; past `$7FFFFFFF`, a ulong. They take every operator but `[ ]` and
can't be `switch`ed on. A long lives in memory, never a register: arithmetic is a call to a helper in the
prelude (`__ladd` and the rest), so it costs tens to hundreds of cycles where an int's costs one. A long passed to a
function goes as the address of a copy the caller makes, and a function returning a long is given where to put
it as a hidden first argument; to `printf`, `%ld`, `%lu` and `%lx` print one. `src/ember_long.h` says how.

**Pointers** add and subtract in elements, as in C; `p - q` is a count of elements. `void *` converts to and from
any pointer, and pointers to and from ints, without a cast: Ember trusts you with addresses. An int used as a
pointer (`*n`, `n[i]`) is an address of ints, as it was before Ember had pointers.

An array's name is its address. A string literal is a `byte *` to its bytes, ending in a 0; the same text is stored
once. `sizeof` takes a type or an expression, and is a number known as the program compiles.

## Declarations

```c
int score;                            // a global: 0 at reset
int table[4] = { 1, 2, 4, 8 };        // given values: stored in the program
byte name[16] = "flare";              // the rest is 0
byte *words[] = { "one", "two" };     // pointers to strings
const int W = 320 / 8;                // a name for a number: no memory at all
extern int later;                     // declared here, defined further down
void draw(int x, int y);              // a prototype: or call a function before it's written

void f() {
    int i = 0, *p = &i;               // locals: in registers when they can be
    static int calls;                 // keeps its value between calls
    const int N = 4;
    int a[N] = { 1, 2 };              // local arrays and structs can be given values too
    struct ball b = balls[0];         // a struct can start as a copy of another
}
```

A global without a value takes no room in the cartridge: Ember puts it after the program, and the start-up code
zeroes that memory by DMA before `main()`. A `const` scalar whose value is a constant is just a name for it, usable
anywhere a number is: array lengths, `case`s, other constants. A local is in scope from its declaration to the end
of its block, and `for (int i = 0; ...)` declares `i` for the loop.

`static_assert(condition, "message");` checks a constant as the program compiles, and makes no code: at the top
or as a statement, where a function's own names (`sizeof(local)`) can be in it. The message may be left out.

```c
struct sprite { int x, y; uint tile; byte flags, pad; };
static_assert(sizeof(struct sprite) * 64 <= 512, "the sprite table fits its page");
```

**Bit-fields** pack small numbers into a struct's words: `name : width` after a field's type.

```c
struct cell {
    uint alive : 1;
    uint age : 4;
    int drift : 3;          // signed: -4 to 3
    uint : 0;               // the next field starts a new word
    byte kind : 2, mark : 6;
};
```

An `int` or `uint` field goes in a word, a `byte` or `sbyte` field in a byte; fields share one while they fit,
from bit 0 up, and one that doesn't fit starts the next. A field with no name pads, and a width of 0 ends the
word. `int` and `sbyte` fields are signed, the others not. Read, a field is an int (a whole 16-bit field keeps its
type); written, the value is cut to the width and the other fields in the word are kept, which takes a load, two
`and`s, an `or` and a store. A bit-field has no address and no `sizeof`. Initializers fill them as any field:
`struct cell c = { 1, 7, -2 };`.

## Expressions and statements

All of C's operators, with C's precedence: `= += -= *= /= %= &= |= ^= <<= >>=`, `?:`, `|| &&` (giving 1 or 0, and
stopping early), `| ^ &`, `== != < > <= >=`, `<< >>`, `+ - * / %`, the unary `- ! ~ & * ++ --`, casts, `sizeof`,
`a[i]`, `f(x)`, `s.f`, `p->f`, and the comma.

Statements: `if`/`else`, `while`, `do`/`while`, `for`, `switch` (with fall-through, and `case`s anywhere inside it),
`break`, `continue`, `return`, `goto` and labels, and blocks.

## Functions

The first four arguments go in registers and the rest on the stack; a function can take any number. A function
with `...` after its parameters takes more than it names, all on the stack: `va_start()` is the address of the
first extra one, and each is a word.

```c
int sum(int n, ...) {
    int *arg = va_start();
    int total = 0;
    while (n--) total += *arg++;
    return total;
}
```

A function returns a number, a pointer, a struct or nothing. Recursion works: locals are on the stack or in
registers saved there.

**Structs by value.** A struct can be passed and returned as in C. The caller copies an argument into a frame
slot of its own and passes that slot's address, so the function has a copy to change as it likes; a function
returning a struct is given, as a hidden first argument, where to put it, and gives that address back in r1. A
call's result can be used at once (`make(1, 2).x`, `sum(make(1, 2))`) or assigned. Small structs (8 bytes or
fewer) are copied with loads and stores, bigger ones by `__memcpy`. For a big struct that's only read, a pointer
still costs less.

```c
struct point { int x, y; };

struct point add(struct point a, struct point b) {
    a.x += b.x;                       // a is the caller's copy, not its variable
    a.y += b.y;
    return a;
}

void main() {
    struct point p = { 1, 2 }, q = add(p, add(p, p));     // q is 3, 6
}
```

**Naked functions**, marked `naked`, are nothing but their `asm`: no frame, no saved registers, no `ret` but
the one written. They're for trap entries and system-call stubs; `{p}` for a parameter is the register it
arrives in.

```c
naked int write(int fd, void *buf, uint n) {
    asm("mov r0, {SYS_WRITE}\nsys 0\nret");
}
```

**`asm` outside a function** is assembly of its own, placed after the functions; the functions and globals it
names as `e_name` are kept. A label it defines can be named in Ember with `extern` (`extern byte table[];`).

**Interrupt handlers** are marked `interrupt`, take nothing and return nothing. One saves every register it
changes and ends in `reti`. Install it at `IVEC`, enable its sources in `IE`, then `ei()`; it should clear the
`IF` bits it handled:

```c
#include <flare.h>

int frames;
interrupt void on_vblank() { frames++; poke(IF, IRQ_VBLANK); }

void main() {
    poke(IVEC, on_vblank);
    poke(IE, IRQ_VBLANK);
    ei();
    while (1) wait();
}
```

## Built in

These compile to an instruction or two, not a call. A function of your own with the same name replaces one;
`__poke` and the like always mean the built-in.

| | |
|-|-|
| `peek(a)`, `peekb(a)` | The word (an `int`: cast it to `uint` for unsigned sums) or byte at address `a` |
| `poke(a, v)`, `pokeb(a, v)` | Store a word or a byte |
| `putc(c)` | A character to `DEBUG_OUT`, the emulator's console |
| `wait()`, `halt()`, `ei()`, `di()`, `nop()`, `brk()` | The instructions |
| `min(a, b)`, `max(a, b)`, `abs(a)` | Signed |
| `fmul(a, b)` | 8.8 fixed point: `(a * b) >> 8`, signed |
| `mulhi(a, b)`, `umulhi(a, b)` | The high word of a 32-bit product, signed or not |
| `rol(a, n)`, `ror(a, n)`, `swapb(a)`, `sxb(a)` | Rotate, swap bytes, sign-extend a byte |
| `va_start()` | See above |
| `asm("...")` | Assembly, a line per `\n`; `{x}` is where variable `x` lives (`r13`, `[r14-4]`, `[e_x]`) |

Inside `asm`, r0–r6 are yours to change; anything else, put back. A global or function is `e_` and its name.

## The preprocessor

`#include "file"` looks beside the file first, then in `lib/`; `#include <file>` only in `lib/`. A file is read
once, however often it's included. `#define NAME text` and `#undef NAME`. `#if`, `#elif`, `#else`, `#endif`,
`#ifdef`, `#ifndef` with constant expressions and `defined(NAME)`; `#error`. `__EMBER__` is defined, as 2, and
`__OS__` when compiling for the OS.

Macros take arguments as C's do, with the `(` straight after the name (with a space, `#define F (x)` is just text
starting with a bracket):

```c
#define SQ(x) ((x) * (x))
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define CHECK(c) if (!(c)) printf("failed: %s\n", #c)
#define FIELD(n) field_ ## n
#define LOG(fmt, ...) printf("log: " fmt, __VA_ARGS__)
```

A macro's text is expanded where it's used, not where it's defined. Each argument is expanded before it goes in,
unless it's beside `#` (which makes it a string) or `##` (which joins two tokens into one). `...` as the last
parameter takes the rest of the arguments, commas and all, as `__VA_ARGS__`. Commas inside brackets don't split
arguments, a use may run over several lines, and a macro's name without `(` after it is just a name.

## Programs for the OS

`flare --target os` compiles Ember programs for the operating system (`docs/os.md`) rather than as cartridges:

- The program is at `$1000` (page 0 stays unmapped, so a null pointer faults), and starts with a 16-byte
  header: `FX`, then words: version 1, the entry, the end of the code, the end of the data, the end of the BSS.
- The start-up code calls `main(argc, argv)` with what the kernel passes in r1 and r2, then `exits(0)`. The
  kernel zeroes the BSS.
- User mode has no I/O page and no DMA: the prelude's `memcpy`, `memmove` and `memset` are loops (a word at a
  time where they can be), there's no drawing, and `exits()` is a system call. `lib/sys.h` numbers the system
  calls, for the kernel and the library alike.

## The library

**The prelude**, `lib/builtin.em`, is part of every program, but only what a program uses is compiled into it:
`memcpy`, `memmove` and `memset` (by DMA: a cycle for every four bytes), and drawing into the bitmap (`VMODE` bit 3)
with `pixel(x, y, c)`, `line(x1, y1, x2, y2, c)`, `circle(x, y, r, c)`, `square(x, y, size, c)` (filled, clipped)
and `triangle(x1, y1, x2, y2, x3, y3, c)`.

The rest is included as it's wanted, each in `lib/`:

| | |
|-|-|
| `flare.h` | Every I/O register by name, and their bits: `BGCOLOR`, `IRQ_VBLANK`, `PAD_A`, `SER_HOLD`... |
| `stdio.em` | `putchar`, `print`, `println`, `print_int`, `print_uint`, `print_hex`, `print_lbase`, `printf` (`%d %u %x %c %s %%`, `%ld %lu %lx`, widths, `0` to pad, `-` to put a string on the left). Output goes to `putchar_hook` if it's set, else `DEBUG_OUT` |
| `string.em` | `strlen`, `strcpy`, `strncpy`, `strcat`, `strncat`, `strcmp`, `strncmp`, `strchr`, `strrchr`, `strstr`, `memcmp`, `atoi`, `itoa`, `isdigit`... |
| `serial.em` | `serial_init(rate)` (holding the other end off), `serial_getc`, `serial_trygetc`, `serial_putc`, `serial_puts`, `serial_gets`, `serial_flush`, `serial_poll` |
| `disk.em` | Files on the disk, by path (`games/scores`): `fs_open` (`FS_READ`, `FS_WRITE`, `FS_UPDATE` to read and write anywhere), `fs_read`, `fs_seek`, `fs_write`, `fs_getc`, `fs_putc`, `fs_puts`, `fs_close`; `fs_load` and `fs_save` for whole files; `fs_mkdir`, `fs_opendir` and `fs_readdir` for directories, `fs_entry` (the root, slot by slot), `fs_stat`, `fs_delete` (an empty directory too), `fs_rename`, `fs_truncate`, `fs_free`, `fs_set_program`; `disk_read`/`disk_write` for sectors. Errors are below 0, and `fs_error_text()` names them |
| `tape.em` | Files on tape, in the tape loader's format: `tape_save`, `tape_save_program` (one the loader boots), `tape_find` (on to a file's header, by name or the next), `tape_load`; `tape_rewind`, `tape_wind`, `tape_tell`/`tape_seek` (the counter); `tape_hook` (each byte, for loading screens, and stopping), `tape_stripes`, `tape_quiet`; `tape_read_block`/`tape_write_block` and `tape_getc`/`tape_putc` for formats of your own. Errors are below 0, and `tape_error_text()` names them |
| `malloc.em` | For the OS only: `malloc`, `free`, `calloc`, `realloc` on memory from `sbrk()` (`docs/kernel.md`, "Programs") |
| `fsrv.em` | For the OS only: a file server's side of `mount()`, `fsrv_serve(fd, &s)` (`docs/kernel.md`, "Mounting") |
| `date.em` | For the OS only: the disk's dates to seconds since 1970 and back (`to_unix`, `from_unix`), `now()` from `/dev/time` |
| `text.em` | A 40×25 text console on layer A, scrolled by the hardware: `con_clear`, `con_putc`, `con_print`, `con_at`, `con_color` |
| `blit.em` | The blitter: `blit_line`, `blit_rect`, `blit_fill`, `blit_circle`, `blit_disc`, `blit_image` (pixels from RAM: `BLIT_CLEAR` for transparency, `BLIT_FLIPX`, `BLIT_FLIPY`), `blit_vcopy` (from the bitmap, or the sheet); `blit_target` (`BLIT_SHEET` to draw tiles), `blit_mode` (`BLIT_XOR`, `BLIT_ADD`, `BLIT_UNDER`), `blit_tint`; `struct blit` and `blit_run` for lists of commands |
| `math.em` | The math unit: `isqrt` (of a ulong), `polar(angle, r, &x, &y)`, `cos_r`, `sin_r`, `angle_of(x, y)`, `length_of(x, y)` (angles are 65536ths of a turn), `udiv32`, `sdiv32`, `muldiv(a, b, c)`, `popcount`, `clz`, `ctz` |
| `cpu2.em` | The second CPU: `cpu2_start(f, stack_top, arg)` runs `f(arg)` on it beside the program, sharing its globals; `cpu2_status`, `cpu2_running`, `cpu2_stop`, `cpu_ring` (interrupt the other CPU), `cpu_number` |

```c
#include <stdio.em>
#include <text.em>

void main() {
    con_clear();
    putchar_hook = con_putc;          // printf now writes on the screen
    printf("%d lives, %04x\n", 3, 0xBEEF);
    while (1) wait();
}
```

## How it compiles

What `--asm` shows, and why:

- **Registers.** Each function's scalar locals and parameters live in registers unless their address is taken:
  those that are live across a call in r7–r13, which a function saves if it uses them; the rest in r1–r6, which
  cost nothing, and a parameter stays in the register it came in. When there are too many, the most used (a use in
  a loop counts eight times) get registers and the others go in the frame, at `[r14-n]`. A function that needs no
  frame has no frame pointer.
- **Calls** pass the first four arguments in r1–r4 and the result comes back in r1. r0–r6 are the caller's to save,
  r7–r13 the callee's.
- **Addresses** fold into the instruction: `table[i]` is `ld r1, [r2+e_table]`, `p->y` is `ld r1, [r13+2]`.
- **Conditions** are a compare and a branch; `==`, `!=` and unsigned `<` as values come from the flags with `getf`,
  without a branch. Loops test at the bottom. A dense `switch` is a jump table.
- **Arithmetic** by a power of two is a shift where that's the same thing; constants are worked out as the program
  compiles; `x + 0` and the like disappear.
- **A peephole pass** then threads jumps, turns `call f; ret` into `jmp f`, copies short epilogues over jumps to
  them, and drops dead code, unused labels, loads of what was just stored, and compares the flags already answer.
- **Only what's used** is compiled: functions not reached from `main()` (or an interrupt handler or a global's
  value) are left out, prelude and library alike. A function that only passes its parameters on to another is
  just a jump to it.
- **Line records**, `.line 12, "file.em"`, mark where each statement's code starts (and each loop's test, and each
  function), for the monitor's Source tab and its F6. They make no code: the peephole looks past them, and a
  program compiles to the same bytes with them as without.

Errors come with the file and line, one per line: the first thing wrong there.

## Not in Ember

Floating point, compound literals, designated initializers, a struct's value from `?:` or the comma, a struct
passed to `...`, `#include` of anything but Ember. An array's length must be a constant known by the time it's
declared (a literal, a `const`, an `enum`, `sizeof`).
