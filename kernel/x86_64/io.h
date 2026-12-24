/*
 * io.h: x86 port I/O and the few instructions C has no word for, which
 * cpu.S has.
 * Only kernel/x86_64/ and PC-only drivers include this.
 */

/* each in cpu.S: the kernel has no inline assembly (design.md D18) */
u8	inb(u16 port);
void	outb(u16 port, u8 v);
u16	inw(u16 port);
void	outw(u16 port, u16 v);
u32	inl(u16 port);
void	outl(u16 port, u32 v);
void	pause(void);
void	invlpg(uintptr va);
void	wbinvd(void);
void	cpuid(u32 leaf, u32 sub, u32 *a, u32 *b, u32 *c, u32 *d);
u64	rdmsr(u32 msr);
void	wrmsr(u32 msr, u64 v);
u64	getcr0(void);
void	putcr0(u64);
u64	getcr2(void);
u64	getcr3(void);
void	putcr3(u64);
u64	getcr4(void);
void	putcr4(u64);
u64	rdtsc(void);
void	ltr(u16 sel);
void	lidt(void *tabptr);
void	fpuon(void);
void	fninit(void);
int	rdrand64(u64 *v);		/* 1 if the CPU had a number for v */
noreturn void	triplefault(void);	/* a trap with no IDT, which resets the CPU */

/* memory reached through the accumulator, at exactly this width (pci.c's ECAM, uacpi.c) */
u8	axread8(void *p);
void	axwrite8(void *p, u8 v);
u16	axread16(void *p);
void	axwrite16(void *p, u16 v);
u32	axread32(void *p);
void	axwrite32(void *p, u32 v);
u64	axread64(void *p);
void	axwrite64(void *p, u64 v);

/* device registers in memory: one access of exactly this width, never merged or repeated by the compiler */
static inline u32
mmio32(void *base, usize off)
{
	return *(volatile u32*)((uchar*)base + off);
}

static inline void
mmiow32(void *base, usize off, u32 v)
{
	*(volatile u32*)((uchar*)base + off) = v;
}
