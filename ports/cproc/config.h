/*
 * config.h: what cproc's configure would write for Torch (D18): the passes
 * the driver runs and what it tells the preprocessor. The definitions are
 * configure's for x86-64 or AArch64 and LP64, with no operating system's
 * but __torch__. Plan 9's cpp defines none of C's own (its __STDC__ is
 * only a name that can't be #defined, which -D still can), so __STDC__,
 * __STDC_VERSION__ and __STDC_HOSTED__ are given here too. ape's headers (/sys/include/ape)
 * are searched first; Plan 9's cpp then looks in /$objtype/include and
 * /sys/include, where libc's are. A program is linked by ld as an ape
 * program, as the ports are (D18): libc's start.o first, its own objects,
 * then main wrapped by ape's (environ, exit's flushing) and ape, libm and
 * libc, which ld finds in /$objtype/lib. A native program (void main,
 * exits) links the same way: ape's wrapper calls its main, which never
 * returns. -nostdlib leaves all of it out.
 */
#ifdef __aarch64__
static const char target[]	= "aarch64-unknown-torch";
#define ARCHDEFS	"-D", "__aarch64__",
#define STARTFILE	"/arm64/lib/start.o"
#else
static const char target[]	= "x86_64-unknown-torch";
#define ARCHDEFS	"-D", "__x86_64__", "-D", "__amd64__",
#define STARTFILE	"/x86_64/lib/start.o"
#endif

static const char *const startfiles[]	= {STARTFILE};
static const char *const endfiles[]	= {"--wrap=main", "-l", "ape", "-l", "m", "-l", "c"};
static const char *const preprocesscmd[] = {
	"cpp",
	"-+",	/* // comments, which C99 has and Plan 9's cpp keeps for C++ */
	"-I", "/sys/include/ape",

	"-D", "__STDC__=1",
	"-D", "__STDC_VERSION__=201710L",
	"-D", "__STDC_HOSTED__=1",
	"-D", "__torch__",

	/* we don't yet support these optional features */
	"-D", "__STDC_NO_ATOMICS__",
	"-D", "__STDC_NO_COMPLEX__",
	"-D", "__STDC_NO_THREADS__",

	/* ignore extension markers */
	"-D", "__extension__=",

	"-D", "__STDC_ENDIAN_LITTLE__=1234",
	"-D", "__STDC_ENDIAN_BIG__=4321",
	"-D", "__STDC_ENDIAN_NATIVE__=__STDC_ENDIAN_LITTLE__",
	"-D", "__ORDER_LITTLE_ENDIAN__=__STDC_ENDIAN_LITTLE__",
	"-D", "__ORDER_BIG_ENDIAN__=__STDC_ENDIAN_BIG__",
	"-D", "__BYTE_ORDER__=__STDC_ENDIAN_NATIVE__",
	"-D", "__FLT_EVAL_METHOD__=1",
	/* the memory orders of GCC's atomics, which cproc makes calls of (torch.diff) */
	"-D", "__ATOMIC_RELAXED=0",
	"-D", "__ATOMIC_CONSUME=1",
	"-D", "__ATOMIC_ACQUIRE=2",
	"-D", "__ATOMIC_RELEASE=3",
	"-D", "__ATOMIC_ACQ_REL=4",
	"-D", "__ATOMIC_SEQ_CST=5",
	"-D", "__BITINT_MAXWIDTH__=64",
	ARCHDEFS
	"-D", "__LP64__",
	"-D", "__SIZEOF_LONG__=8",
	"-D", "__SIZEOF_POINTER__=8",
	"-D", "__SIZEOF_SIZE_T__=8",
	"-D", "__SIZEOF_PTRDIFF_T__=8",
	"-D", "__SIZEOF_LONG_DOUBLE__=8",	/* double: ports/cproc/torch.diff, D18 */
};
static const char *const codegencmd[]	= {"qbe"};
static const char *const assemblecmd[]	= {"as"};
static const char *const linkcmd[]	= {"ld"};
