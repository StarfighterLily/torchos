/*
 * dat.h: x86-64's data structures.
 */

/*
 * Ureg: the registers as saved on the kernel stack by every trap
 * (entry.S, alltraps, which must push in this order).
 */
struct Ureg {
	u64	ax, bx, cx, dx, si, di, bp;
	u64	r8, r9, r10, r11, r12, r13, r14, r15;
	u64	type;		/* the vector */
	u64	error;		/* the CPU's error code, or 0 */
	u64	pc;		/* pushed by the CPU from here down */
	u64	cs;
	u64	flags;
	u64	sp;
	u64	ss;
};

enum {
	/* segment selectors: indexes into the GDT that trap.c builds, times 8 */
	Kcs	= 0x08,		/* kernel code */
	Kds	= 0x10,		/* kernel data */
	Uds	= 0x18 | 3,	/* user data */
	Ucs	= 0x20 | 3,	/* user code */
	Tsssel	= 0x28,

	/* exception vectors */
	Vdivide	= 0,
	Vnmi	= 2,
	Vbreak	= 3,
	Villegal = 6,
	Vdouble	= 8,
	Vgp	= 13,
	Vpage	= 14,
	Nexception = 32,
};
