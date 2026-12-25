# Ember

Ember is Torch's own language: Flare's systems language ([the original](../original%20docs/ember.md)), C cut to what
a program needs, grown to 64 bits. `ec` compiles it, on Torch, for x86-64 and AArch64, through QBE as `cproc` compiles
C (D18, D19). An Ember program is a Torch program: it calls libc and libgfx as a C program does, through the same
headers, and C can call it.

**Status: built** (roadmap N14, December 2026): `ec` compiles everything this document describes, on both machines;
[log.md](log.md) says what was found on the way, and ec(1) is its manual page.

```c
#include <u.h>
#include <libc.h>

struct ball { int x, dx; };
struct ball balls[4] = { { 10, 2 }, { 100, -3 }, { 200, 1 }, { 300, -1 } };

void move(struct ball *b) {
    b->x += b->dx;
    if (b->x < 0 || b->x > 312) b->dx = -b->dx;
}

void main(int argc, byte **argv) {
    for (int frame = 0; frame < 60; frame++)
        for (struct ball *b = balls; b < balls + 4; b++) move(b);
    print("ball 0 is at %d\n", balls[0].x);
}
```

```
% ec balls.em
% ./balls
ball 0 is at 130
```

## What changed from Flare's Ember

Ember on Flare was for a 16-bit machine with 64 KB; native Ember keeps its language and drops its machine:

- `int` is 32 bits, `long` 64, pointers 64, as C's on the same machines, and there's `short` (16) of its own.
- The arithmetic is C's: division by zero is the CPU's (a fault on x86-64, which kills the program with a note; 0 on
  AArch64), and so is a shift by the width or more. Flare's Ember defined both; C's answers cost no instructions and
  agree with the C a program is linked with (the owner's choice, 2026-12-25).
- The library is Torch's: `#include <libc.h>` reads the C header C programs read (below), not `stdio.em`.
- Variadic functions are C's: `va_list`, `va_start(ap, last)`, `va_arg(ap, type)`, `va_end(ap)`, since x86-64 and
  AArch64 pass the extra arguments in registers, and Flare's `va_start()`, the address of the first extra word,
  can't be made.
- `asm` is only in `naked` functions and outside functions (below): QBE, which compiles what `ec` writes, has no
  inline assembly.
- Gone with Flare's hardware: `interrupt` functions, and the built-ins that were its instructions (`peek`, `poke`,
  `putc`, `wait`, `halt`, `ei`, `di`, `nop`, `brk`, `fmul`, `mulhi`, `umulhi`, `rol`, `ror`, `swapb`, `sxb`).
  `min`, `max` and `abs` stay.
- An `int` used as a pointer (`*n`) is an error: an `int` can't hold an address now.
- Names are C's: a function or global `f` is the symbol `f`, not `e_f`, so Ember and C link together.
- Line records (`.line`) aren't written: Torch has no debugger that would read them.

## Types

| Type | |
|------|-|
| `int` (`signed`, `signed int`) | 32 bits, signed |
| `uint` (`unsigned`, `unsigned int`) | 32 bits, unsigned |
| `short` (`short int`, `signed short`) | 16 bits, signed |
| `ushort` (`unsigned short`) | 16 bits, unsigned |
| `byte` (`char`, `unsigned char`) | 8 bits, unsigned |
| `sbyte` (`signed char`) | 8 bits, signed |
| `long` (`long int`, `long long`, `signed long`) | 64 bits, signed |
| `ulong` (`unsigned long`, `unsigned long long`) | 64 bits, unsigned |
| `void` | nothing; `void *` is an address of anything |
| `T *` | a pointer: 64 bits, compared unsigned |
| `T a[n]`, `T a[n][m]` | arrays; `T a[] = {...}` takes its length from the values |
| `struct`, `union` | fields laid out as C lays them out on these machines: each on a multiple of its own size |
| `enum { A, B = 5 }` | names for ints |
| `T (*f)(params)` | a pointer to a function |

`typedef` names any of them. A `typedef` of one of Ember's own names (`u.h`'s `typedef unsigned int uint;`) to the
type it already is changes nothing, so C's headers can say it. `char` is a `byte`, unsigned, on both machines (C's
is signed on x86-64): only what a program does with one changes, never a layout or a call. The bits are the same,
but not what they're taken for: a C function on x86-64 given a `byte` of 200 sees -56 in its `char`, and one that
returns a `char` of -1 gives Ember 255. `const` is a name for a
number (below), and anywhere else, as in `const char *`, it's allowed and means nothing more. There's no floating
point, as on Flare.

**Arithmetic** is C's: bytes and shorts become ints before anything is done with them, an int with a long becomes a
long, and an operation is unsigned if an unsigned operand is at least as wide as the other, which decides `/`, `%`,
`>>` and the comparisons. Numbers are decimal, hex (`0x1F`), binary (`0b101`) or octal with a leading 0 (`0755`);
`_` may go between digits. A number is an `int` if it fits one, else a `uint` if it fits 32 bits, else a `long`,
else a `ulong`; a `u` after it makes it unsigned, an `l` (or `ll`) at least a `long`. A character in quotes (`'a'`,
`'\n'`, `'\x1b'`) is an `int`.

**Pointers** add and subtract in elements, as in C; `p - q` is a count of elements, a `long`. `void *` converts to
and from any pointer, and pointers to and from 64-bit integers (`long`, `ulong`, `uintptr`) without a cast: Ember trusts you with
addresses. A narrower integer can't hold one, so a pointer becomes an `int`, and an `int` a pointer, only by a cast;
a constant (`0`, `0xb8000`) needs none. Other
pointers need a cast to become each other. An array's name is its address. A string literal is a `byte *` to its
bytes, ending in a 0, and strings side by side are one. `sizeof` takes a type or an expression, and is a `ulong`
known as the program compiles.

## Declarations

```c
int score;                            // a global: 0 at the start
int table[4] = { 1, 2, 4, 8 };        // given values: stored in the program
byte name[16] = "torch";              // the rest is 0
byte *words[] = { "one", "two" };     // pointers to strings
const int W = 320 / 8;                // a name for a number: no memory at all
extern int later;                     // declared here, defined further down or elsewhere
void draw(int x, int y);              // a prototype
static int helper(int);               // seen only in this file

void f() {
    int i = 0, *p = &i;
    static int calls;                 // keeps its value between calls
    const int N = 4;
    int a[N] = { 1, 2 };              // local arrays and structs can be given values too
    struct ball b = balls[0];         // a struct can start as a copy of another
}
```

Values are given as in C, and C's inner braces may be left out: `struct rect r = {0};` zeroes all of `r`, and
`struct point grid[2][2] = {1, 2, 3, 4};` fills the first two points in order and zeroes the rest.

A `const` scalar whose value is a constant is a name for it, usable anywhere a number is: array lengths, `case`s,
other constants. A local is in scope from its declaration to the end of its block, and `for (int i = 0; ...)`
declares `i` for the loop. A function declared with `()` takes nothing, as `(void)` does. The same declaration may
be made again (a header read twice); a different one is an error.

`static_assert(condition, "message");` (or C's `_Static_assert`) checks a constant as the program compiles, and
makes no code: at the top or as a statement. The message may be left out.

**Bit-fields** pack small numbers into a struct: `name : width` after a field's type, as in C. A field is put in
the first unit of its type's size, aligned to that size, that it fits in whole, from bit 0 up; a field with no name
pads, and a width of 0 starts the next unit. A field without a name aligns the struct as its type would on AArch64
(AAPCS64), but not on x86-64 (System V): `struct { byte c; int :0; byte d; }` is 8 bytes on one and 5 on the other.
That's C's layout on each machine, so a struct with bit-fields in a C header is the same struct in Ember. Fields of a signed type are signed. Read, a field is an `int` (a `uint`
if it's unsigned and 32 bits wide, a `long` or `ulong` if its type is); written, the value is cut to the width and
the other fields are kept. A bit-field has no address and no `sizeof`.

```c
struct cell {
    uint alive : 1;
    uint age : 6;
    int drift : 3;          // -4 to 3
};
```

## Expressions and statements

All of C's operators, with C's precedence: `= += -= *= /= %= &= |= ^= <<= >>=`, `?:`, `|| &&` (giving 1 or 0, and
stopping early), `| ^ &`, `== != < > <= >=`, `<< >>`, `+ - * / %`, the unary `- + ! ~ & * ++ --`, casts, `sizeof`,
`a[i]`, `f(x)`, `s.f`, `p->f`, and the comma. A struct can be assigned, passed and returned, but not compared.

Statements: `if`/`else`, `while`, `do`/`while`, `for`, `switch` (on any integer, with fall-through, and `case`s
anywhere inside it), `break`, `continue`, `return`, `goto` and labels, and blocks.

## Functions

A function is called as C's are on the machine (QBE's calling convention is the System V ABI on x86-64 and AAPCS64
on AArch64), so Ember calls C and C calls Ember, structs by value included. A program starts at `main`, given the
arguments as `main(int argc, byte **argv)`; returning from it is `exits(nil)`, as for a C program on Torch.

**Structs by value**: passed and returned as in C; the callee has a copy to change as it likes, and a call's result
can be used at once (`make(1, 2).x`). A struct can't be passed to `...`.

```c
struct point { int x, y; };

struct point add(struct point a, struct point b) {
    a.x += b.x;                       // a is the caller's copy, not its variable
    a.y += b.y;
    return a;
}
```

**Variadic functions** take more than they name with `...` after the parameters, and read them as C's do, with the
names `u.h` gives (`va_list`, `va_start`, `va_arg`, `va_end`), which are `__builtin_va_list` and the like:

```c
int sum(int n, ...) {
    va_list ap;
    int total = 0;
    va_start(ap, n);
    while (n--) total += va_arg(ap, int);
    va_end(ap);
    return total;
}
```

**Naked functions**, marked `naked`, are nothing but their `asm`: no frame, no saved registers, no `ret` but the one
written. They're for system-call stubs and the like. Inside the text, `{name}` is replaced: a parameter by the
register it arrives in (as wide as the parameter: `%edi` or `%rdi`, `w0` or `x0`; at most six parameters on x86-64,
eight on AArch64, integers and pointers only), a constant (an `enum` or a `const`) by its number, a function or
global by its symbol. `{{` is a `{`.

```c
enum { Sysclose = 3 };              // docs/abi.md's number

naked int myclose(int fd) {         // x86-64: the number in eax, fd already in {fd}
    asm("movl ${Sysclose}, %eax\nsyscall\nret\n");
}
```

**`asm` outside a function** is assembly of its own, written after the functions in the order given, starting in
`.text`; what it defines, Ember can name with `extern`. An `asm` inside an ordinary function is an error: QBE, which
compiles the function, has no inline assembly.

`noreturn` (C's `_Noreturn`) on a function says it doesn't return, as `exits` doesn't; `ec` accepts it and checks
nothing.

## Built in

`min(a, b)`, `max(a, b)` and `abs(a)` work on integers by the usual conversions, and compile to a comparison, not a
call. They're names like any other: a declaration of `min` (a function, a variable, a field such as `Tm`'s) replaces
the built-in where it's in scope. `sizeof` and `__builtin_offsetof(type, field)` (`u.h`'s `offsetof`) are numbers.

## The preprocessor and the headers

`ec` runs Plan 9's `cpp` (D18), as `cproc` does: `#include`, `#define` with arguments, `#`, `##` and `__VA_ARGS__`,
`#if`, `#ifdef`, `#elif`, `#else`, `#endif`, `#undef`, `#error`, and `#pragma once`. `#include "file"` looks beside
the file first, then where `<file>` looks: `-I`'s directories, `/$objtype/include`, `/sys/include`. `__EMBER__` is
defined, as 3 (Flare's was 2), and `__torch__`, `__LP64__`, and `__x86_64__` (with `__amd64__`) or `__aarch64__`, as
for C.

A program includes C's headers, as C's programs do: `<u.h>` and `<libc.h>`, `<gfx.h>` for drawing and windows,
`<bio.h>`. They hold what a header holds, and Ember accepts each of the C spellings they use: `long long`,
`_Noreturn`, `__attribute__((...))` (which says nothing to Ember and is skipped), `__builtin_va_list`, `#pragma`
lines (skipped). A C header with a function's body in it, or a C construct Ember doesn't have (below), is an error
there, as it would be in a program.

## The compiler

```
ec [-S | -c | -emit-qbe] [-o out] [-t machine] [-v] [-I dir] [-D name[=value]] [-l lib]... file...
```

Each `.em` file is preprocessed, compiled to QBE's intermediate language, compiled by `qbe` to assembly (with the
`naked` functions and the `asm` written after QBE's), assembled by `as`, and the objects linked by `ld` with
`/$objtype/lib`'s `start.o`, the `-l` libraries (`-l gfx`, `-l bio`) and libc, into a program called the first
file's name without `.em` (or `-o`'s), in the current directory. `.o` and `.s` files on the line join in, and a
`.i` file is taken as preprocessed already; `-l` may come anywhere on the line. `-emit-qbe` stops at QBE's language. `-c` stops at objects, `-S` at
assembly (`-S -o -` to the standard output); `-t` is the machine (`x86_64` or `arm64`), `$objtype` by default; `-v`
prints each command it runs. The intermediate files are in `/tmp`, and taken away.

An error is reported as `file:line: what`, the first one on a line, and `ec` stops after ten; its status says how
many it found. A program with an error isn't made, and `ec` won't write a program over one of its own files. There
are no warnings: what Ember allows, it compiles. Returning a value from `main` ends the program as `exits(nil)` does;
to fail, call `exits("why")`.

## Not in Ember

Floating point; compound literals; designated initializers; a struct's value from `?:` or the comma; a struct passed
to `...`; arrays whose length isn't a constant; `volatile`, `_Atomic`, `_Generic`, `_Thread_local`, `inline`,
`register`, `restrict` (as a word: QBE keeps no promise they'd make); wide characters and strings (`L"..."`); K&R
function definitions.
