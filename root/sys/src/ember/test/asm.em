// asm.em: naked functions and asm outside functions (docs/ember.md, "Functions"), on each machine;
// and a static named as an AArch64 register, which must still be called, not taken for the register
#include "check.h"

int print(byte *, ...);
int open(byte *, int);

enum { Sysclose = 3 };			// docs/abi.md's number

extern int table[];

#ifdef __x86_64__
naked int myclose(int fd) {		// the number in eax; fd is in {fd} already
	asm("movl ${Sysclose}, %eax\n"
	    "syscall\n"
	    "ret\n");
}

naked long add3(int a, long b, int c) {
	asm("movslq {a}, %rax\n"
	    "addq {b}, %rax\n"
	    "movslq {c}, %rdx\n"	// {c} is %edx: an int's register is 32 bits wide
	    "addq %rdx, %rax\n"
	    "ret\n");
}

naked int callprint(byte *fmt, int n) {	// a symbol by its name; the stack kept aligned
	asm("pushq %rbp\n"
	    "xorl %eax, %eax\n"	// print is variadic: no vector registers
	    "call {print}\n"
	    "popq %rbp\n"
	    "ret\n");
}

asm(".data\n"
    ".globl table\n"
    "table: .long 7, 11, {Sysclose}\n");
#endif

#ifdef __aarch64__
naked int myclose(int fd) {		// the number in x8; fd is in {fd} already
	asm("mov x8, #{Sysclose}\n"
	    "svc #0\n"
	    "ret\n");
}

naked long add3(int a, long b, int c) {
	asm("sxtw x9, {a}\n"
	    "add x9, x9, {b}\n"
	    "add x0, x9, {c}, sxtw\n"
	    "ret\n");
}

naked int callprint(byte *fmt, int n) {
	asm("stp x29, x30, [sp, #-16]!\n"
	    "bl {print}\n"
	    "ldp x29, x30, [sp], #16\n"
	    "ret\n");
}

asm(".data\n"
    ".globl table\n"
    "table: .word 7, 11, {Sysclose}\n");
#endif

static int
x16(int n)			// .Lx16.N to the assembler, not the register
{
	return n + 16;
}

static int sp = 5;		// an object too

void
main()
{
	int fd;

	fd = open("/sys/src/ember/test/asm.em", 0);
	CHECK(fd >= 0);
	CHECK(myclose(fd) == 0);
	CHECK(myclose(fd) == -1);
	CHECK(add3(-1, 1L << 40, -2) == (1L << 40) - 3);
	CHECK(callprint("asm %d\n", 42) == 7);
	CHECK(table[0] == 7 && table[1] == 11 && table[2] == 3);
	CHECK(x16(1) == 17);
	CHECK(sp == 5);
	DONE("asm");
}
