#include <u.h>
#include <libc.h>

/* hello: the first program; it says so, with its arguments and pid as Tos has them */
void
main(int argc, char **argv)
{
	print("hello, world\n");
	for(int i = 0; i < argc; i++)
		print("argv[%d] %s\n", i, argv[i]);
	exits(nil);
}
