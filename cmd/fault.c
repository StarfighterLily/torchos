#include <u.h>
#include <libc.h>

/*
 * fault how: die of the fault named, for the tests (Flare's fault):
 * read (a nil pointer), write (into the text), jump (to nil), priv (a
 * privileged instruction), illegal (an undefined one), divide (by zero),
 * brk (past the end of the heap), stack (a recursion with no end).
 * The status, the fault's note, says what happened.
 */

static volatile int forever = 1;
extern char end[];
void main(int, char**);

static int
deep(int n)
{
	volatile char big[64*1024];

	big[0] = n;
	if(forever)
		return deep(n + 1) + big[0];
	return 0;
}

void
main(int argc, char *argv[])
{
	volatile int zero;
	char *how;

	if(argc != 2){
		fprint(2, "usage: fault read|write|jump|priv|illegal|divide|brk|stack\n");
		exits("usage");
	}
	how = argv[1];
	zero = 0;
	if(strcmp(how, "read") == 0)
		print("%d\n", *(volatile int*)(uintptr)zero);
	else if(strcmp(how, "write") == 0)
		*(volatile char*)main = 0;
	else if(strcmp(how, "jump") == 0)
		((void(*)(void))(uintptr)zero)();
#ifdef __x86_64__
	else if(strcmp(how, "priv") == 0)
		__asm__ volatile("hlt");
	else if(strcmp(how, "illegal") == 0)
		__asm__ volatile("ud2");
#else
	else if(strcmp(how, "priv") == 0)
		__asm__ volatile("msr daifset, #2");
	else if(strcmp(how, "illegal") == 0)
		__asm__ volatile("udf #0");
#endif
	else if(strcmp(how, "divide") == 0)
		print("%d\n", 7 / zero);
	else if(strcmp(how, "brk") == 0)
		print("%d\n", *(volatile char*)(((uintptr)end + 4095 & ~4095UL) + 64*4096));
	else if(strcmp(how, "stack") == 0)
		deep(0);
	else{
		fprint(2, "fault: %s: no such fault\n", how);
		exits("usage");
	}
	print("fault: %s: still here\n", how);
	exits("no fault");
}
