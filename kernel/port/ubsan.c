#include "u.h"
#include "lib.h"
#include "port.h"

/*
 * UBSan: debug kernels are built with -fsanitize=undefined, which makes
 * the compiler check, where C leaves behaviour undefined, that the program
 * doesn't go there, and call one of these handlers when it does. Each
 * report is two lines: what, which tests compare, and where, which is a
 * "torch: " line because it moves with every edit. The kernel then carries
 * on (a nil pointer still faults at the access that follows its report).
 *
 * The handlers' names and the layout of what they're passed are the
 * compiler's: LLVM's compiler-rt/lib/ubsan/ubsan_handlers.h. Every one's
 * first argument starts with the source location, which is all that's read
 * here apart from a pointer's alignment.
 */

enum {
	Maxreports = 32,	/* a mistake in a loop mustn't bury the log */
};

typedef struct Srcloc Srcloc;
struct Srcloc {
	const char	*file;
	u32	line;
	u32	col;
};

typedef struct Mismatch Mismatch;	/* TypeMismatchData */
struct Mismatch {
	Srcloc	loc;
	void	*type;
	u8	logalign;
	u8	kind;
};

static int nreports;

static void
report(Srcloc *l, const char *what)
{
	if(nreports >= Maxreports)
		return;
	if(++nreports == Maxreports)
		what = "more reports than will be printed";
	print("ubsan: %s\ntorch:   %s:%u:%u\n", what, l->file, l->line, l->col);
}

void
__ubsan_handle_type_mismatch_v1(Mismatch *d, uintptr p)
{
	if(p == 0)
		report(&d->loc, "nil pointer used");
	else if((p & ((1UL << d->logalign) - 1)) != 0)
		report(&d->loc, "misaligned pointer used");
	else
		report(&d->loc, "pointer to too small an object used");
}

void
__ubsan_handle_nonnull_return_v1(void *d, Srcloc *l)
{
	USED(d);
	report(l, "nil returned from a function that mustn't");
}

noreturn void
__ubsan_handle_builtin_unreachable(Srcloc *l)
{
	report(l, "unreachable code reached");
	panic("ubsan: unreachable code reached");
}

/* the rest differ only in what they say */
#define HANDLER1(name, what)	void name(Srcloc *l) { report(l, what); }
#define HANDLER2(name, what)	void name(Srcloc *l, uintptr a) { USED(a); report(l, what); }
#define HANDLER3(name, what)	void name(Srcloc *l, uintptr a, uintptr b) { USED(a); USED(b); report(l, what); }
#define HANDLER4(name, what)	void name(Srcloc *l, uintptr a, uintptr b, uintptr c) { USED(a); USED(b); USED(c); report(l, what); }

HANDLER3(__ubsan_handle_add_overflow, "integer overflow in addition")
HANDLER3(__ubsan_handle_sub_overflow, "integer overflow in subtraction")
HANDLER3(__ubsan_handle_mul_overflow, "integer overflow in multiplication")
HANDLER2(__ubsan_handle_negate_overflow, "integer overflow in negation")
HANDLER3(__ubsan_handle_divrem_overflow, "division by zero or overflow")
HANDLER3(__ubsan_handle_shift_out_of_bounds, "shift out of bounds")
HANDLER2(__ubsan_handle_out_of_bounds, "array index out of bounds")
HANDLER2(__ubsan_handle_vla_bound_not_positive, "variable-length array of no length")
HANDLER2(__ubsan_handle_load_invalid_value, "invalid value loaded")
HANDLER1(__ubsan_handle_invalid_builtin, "invalid argument to a builtin")
HANDLER1(__ubsan_handle_nonnull_arg, "nil passed where it mustn't be")
HANDLER3(__ubsan_handle_pointer_overflow, "pointer arithmetic overflow")
HANDLER2(__ubsan_handle_function_type_mismatch, "function called through the wrong type")
HANDLER4(__ubsan_handle_alignment_assumption, "alignment assumption wrong")
