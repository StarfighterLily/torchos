/*
 * amd64.c: x86-64's instructions for as (as.h), in AT&T's syntax as GNU
 * and LLVM read it: the operands source first, a size in the name's last
 * letter (addq) or in its registers'. The encodings are Intel's (the
 * Software Developer's Manual, volume 2, "Instruction Format" and each
 * instruction's page); where an instruction has more than one, the one
 * chosen is the one LLVM's assembler chooses (X86MCCodeEmitter.cpp and
 * X86EncodingOptimization.cpp): the shortest immediate, the forms
 * with %al, %ax, %eax or %rax built in, a shift by 1 without its
 * immediate, movslq %eax, %rax as cltq. tools/ascheck.py checks every
 * form against clang's.
 */

#include "as.h"

enum {
	/* register classes */
	Cnone,
	C8,		/* %al... %r15b */
	C8h,		/* %ah %ch %dh %bh: not with a REX prefix */
	C16,
	C32,
	C64,
	Cxmm,
	Crip,
	Ccr,		/* %cr0... %cr15: mov's to and from a general register */
	Cseg,		/* %es %cs %ss %ds %fs %gs, alone: mov's */

	/* operand kinds */
	Oreg	= 1,
	Oimm,
	Omem,

	/* prefixes */
	P66	= 1<<0,		/* operand size 16 */
	PF2	= 1<<1,
	PF3	= 1<<2,
	PM66	= 1<<3,		/* 66 as part of an SSE opcode */

	/* the Fix kinds (as.h's Kdata is 0) */
	Kimm	= 1,		/* an immediate, zero-extended: R_X86_64_32, _16, _8 */
	Kimms,			/* an immediate the CPU sign-extends to 64 bits: R_X86_64_32S */
	Kdisp,			/* a displacement: R_X86_64_32S */
	Kpcrel,			/* %rip's: R_X86_64_PC32 */
	Kbranch,		/* a call's or jump's: R_X86_64_PLT32 */
	Krel8,			/* a short jump's */
	Kpcrelx,		/* %rip's in an instruction the linker may relax: R_X86_64_GOTPCRELX with @gotpcrel */
	Kpcrelrx,		/* the same with a REX prefix: R_X86_64_REX_GOTPCRELX */

	/* ELF's relocations for x86-64 (the psABI, "Relocation Types") */
	R_X86_64_64	= 1,
	R_X86_64_PC32	= 2,
	R_X86_64_PLT32	= 4,
	R_X86_64_GOTPCREL = 9,
	R_X86_64_32	= 10,
	R_X86_64_32S	= 11,
	R_X86_64_16	= 12,
	R_X86_64_PC16	= 13,
	R_X86_64_8	= 14,
	R_X86_64_PC8	= 15,
	R_X86_64_TPOFF64 = 18,
	R_X86_64_GOTTPOFF = 22,
	R_X86_64_TPOFF32 = 23,
	R_X86_64_PC64	= 24,
	R_X86_64_GOTPCRELX = 41,
	R_X86_64_REX_GOTPCRELX = 42,

	Rrip	= 16,		/* a base that is %rip */
	Jmp	= -1,		/* Frag.jop: jmp, else a condition */
};

typedef struct Reg Reg;
typedef struct Opd Opd;
typedef struct Code Code;
typedef struct Ins Ins;

/* the instruction as the source spelt it, for messages: addq where the table has add */
static char *typed;

struct Reg {
	char	*name;
	int	cls;
	int	num;
};

struct Opd {
	int	kind;
	int	cls;		/* Oreg's */
	int	reg;
	int	star;		/* *: what a call or jump goes through */
	Expr	e;		/* Oimm's value, Omem's displacement */
	int	hasdisp;
	int	base;		/* -1: none */
	int	index;
	int	scale;
	int	acls;		/* the class of the base and index: C32 needs 67 */
	int	seg;		/* a segment's prefix, or 0 */
};

/* one instruction's bytes, and the values in them still owed */
struct Code {
	uchar	b[32];
	int	n;
	struct {
		int	off;
		int	size;
		int	kind;
		int	pcrel;
		Expr	e;
	} fix[2];
	int	nfix;
	int	relax;		/* a GOT's load the linker may change into an address's (LLVM's reloc_riprel_4byte_relax) */
};

struct Ins {
	char	*name;
	void	(*f)(Ins*, int, Opd*, int);
	int	a;		/* the family's: an opcode, a /digit, a condition */
	int	b;
	int	c;
	int	sizes;		/* the size suffixes it takes: 1<<1 b, 1<<2 w, 1<<4 l, 1<<8 q (as bytes) */
};

static Reg regs[] = {
	{"al", C8, 0}, {"cl", C8, 1}, {"dl", C8, 2}, {"bl", C8, 3},
	{"spl", C8, 4}, {"bpl", C8, 5}, {"sil", C8, 6}, {"dil", C8, 7},
	{"r8b", C8, 8}, {"r9b", C8, 9}, {"r10b", C8, 10}, {"r11b", C8, 11},
	{"r12b", C8, 12}, {"r13b", C8, 13}, {"r14b", C8, 14}, {"r15b", C8, 15},
	{"ah", C8h, 4}, {"ch", C8h, 5}, {"dh", C8h, 6}, {"bh", C8h, 7},
	{"ax", C16, 0}, {"cx", C16, 1}, {"dx", C16, 2}, {"bx", C16, 3},
	{"sp", C16, 4}, {"bp", C16, 5}, {"si", C16, 6}, {"di", C16, 7},
	{"r8w", C16, 8}, {"r9w", C16, 9}, {"r10w", C16, 10}, {"r11w", C16, 11},
	{"r12w", C16, 12}, {"r13w", C16, 13}, {"r14w", C16, 14}, {"r15w", C16, 15},
	{"eax", C32, 0}, {"ecx", C32, 1}, {"edx", C32, 2}, {"ebx", C32, 3},
	{"esp", C32, 4}, {"ebp", C32, 5}, {"esi", C32, 6}, {"edi", C32, 7},
	{"r8d", C32, 8}, {"r9d", C32, 9}, {"r10d", C32, 10}, {"r11d", C32, 11},
	{"r12d", C32, 12}, {"r13d", C32, 13}, {"r14d", C32, 14}, {"r15d", C32, 15},
	{"rax", C64, 0}, {"rcx", C64, 1}, {"rdx", C64, 2}, {"rbx", C64, 3},
	{"rsp", C64, 4}, {"rbp", C64, 5}, {"rsi", C64, 6}, {"rdi", C64, 7},
	{"r8", C64, 8}, {"r9", C64, 9}, {"r10", C64, 10}, {"r11", C64, 11},
	{"r12", C64, 12}, {"r13", C64, 13}, {"r14", C64, 14}, {"r15", C64, 15},
	{"xmm0", Cxmm, 0}, {"xmm1", Cxmm, 1}, {"xmm2", Cxmm, 2}, {"xmm3", Cxmm, 3},
	{"xmm4", Cxmm, 4}, {"xmm5", Cxmm, 5}, {"xmm6", Cxmm, 6}, {"xmm7", Cxmm, 7},
	{"xmm8", Cxmm, 8}, {"xmm9", Cxmm, 9}, {"xmm10", Cxmm, 10}, {"xmm11", Cxmm, 11},
	{"xmm12", Cxmm, 12}, {"xmm13", Cxmm, 13}, {"xmm14", Cxmm, 14}, {"xmm15", Cxmm, 15},
	{"rip", Crip, Rrip},
	{"cr0", Ccr, 0}, {"cr1", Ccr, 1}, {"cr2", Ccr, 2}, {"cr3", Ccr, 3}, {"cr4", Ccr, 4}, {"cr5", Ccr, 5},
	{"cr6", Ccr, 6}, {"cr7", Ccr, 7}, {"cr8", Ccr, 8}, {"cr9", Ccr, 9}, {"cr10", Ccr, 10}, {"cr11", Ccr, 11},
	{"cr12", Ccr, 12}, {"cr13", Ccr, 13}, {"cr14", Ccr, 14}, {"cr15", Ccr, 15},
};

/* the conditions' names, each its number (Intel's tttn) */
static struct {
	char	*name;
	int	cc;
} conds[] = {
	{"o", 0}, {"no", 1}, {"b", 2}, {"c", 2}, {"nae", 2}, {"ae", 3}, {"nb", 3}, {"nc", 3},
	{"e", 4}, {"z", 4}, {"ne", 5}, {"nz", 5}, {"be", 6}, {"na", 6}, {"a", 7}, {"nbe", 7},
	{"s", 8}, {"ns", 9}, {"p", 10}, {"pe", 10}, {"np", 11}, {"po", 11},
	{"l", 12}, {"nge", 12}, {"ge", 13}, {"nl", 13}, {"le", 14}, {"ng", 14}, {"g", 15}, {"nle", 15},
};

static int
sizeof_(int cls)
{
	switch(cls){
	case C8:
	case C8h:
		return 1;
	case C16:
		return 2;
	case C32:
		return 4;
	case C64:
		return 8;
	}
	return 0;
}

static int
isgpr(Opd *o)
{
	return o->kind == Oreg && sizeof_(o->cls) != 0;
}

static int
isxmm(Opd *o)
{
	return o->kind == Oreg && o->cls == Cxmm;
}

/* the register that needs a REX prefix only to be named: %spl %bpl %sil %dil */
static int
rex8(Opd *o)
{
	return o != nil && o->kind == Oreg && o->cls == C8 && o->reg >= 4 && o->reg < 8;
}

static int
fits8(vlong v)
{
	return v >= -128 && v <= 127;
}

/*
 * an immediate the one-byte form can hold, sign-extended to the
 * operand's size: LLVM's isImmSExti16i8, isImmSExti32i8 and
 * isImmSExti64i8, which take a number as its 64 bits, so that 0xffff is
 * -1 to a 16-bit operand but 0x10000 isn't 0.
 */
static int
fitsimm8(Expr *e, int size)
{
	vlong v;
	uvlong u;

	if(!isconst(e, &v) || e->spec != Snone)
		return 0;
	u = v;
	if(u <= 0x7f || u >= 0xffffffffffffff80ULL)
		return 1;
	if(size == 2)
		return u >= 0xff80 && u <= 0xffff;
	if(size == 4)
		return u >= 0xffffff80 && u <= 0xffffffff;
	return 0;
}

/*
 * an immediate's limits: LLVM cuts any number to a 1, 2 or 4-byte
 * operand's size, but one the CPU sign-extends from 32 bits to 64
 * (sext) must be one it can (isImmSExti64i32)
 */
static int
checkimm(Expr *e, int size, int sext)
{
	vlong v;

	USED(size);
	if(!sext || !isconst(e, &v) || e->spec != Snone || (v >= -0x80000000LL && v <= 0x7fffffffLL))
		return 1;
	error("%s: $%lld doesn't fit in 4 bytes, sign-extended", typed, v);
	return 0;
}

static void
put(Code *c, int b)
{
	if(c->n < (int)sizeof c->b)
		c->b[c->n++] = b;
}

static void
fixat(Code *c, int size, int kind, int pcrel, Expr *e)
{
	int i;

	if(c->nfix == nelem(c->fix)){
		error("too many values in one instruction");
		return;
	}
	c->fix[c->nfix].off = c->n;
	c->fix[c->nfix].size = size;
	c->fix[c->nfix].kind = kind;
	c->fix[c->nfix].pcrel = pcrel;
	c->fix[c->nfix].e = *e;
	c->nfix++;
	for(i = 0; i < size; i++)
		put(c, 0);
}

/* an immediate: its bytes now if it's a number, else a value owed */
static void
imm(Code *c, Expr *e, int size, int kind)
{
	vlong v;
	int i;

	if(isconst(e, &v) && e->spec == Snone){
		for(i = 0; i < size; i++)
			put(c, v >> 8*i);
		return;
	}
	fixat(c, size, kind, 0, e);
}

/* the instruction's bytes into the section, and what's owed in them */
static void
commit(Code *c)
{
	Frag *f;
	vlong base;
	Fix *x;
	int i;

	f = datafrag();
	base = f->len;
	emit(c->b, c->n);
	for(i = 0; i < c->nfix; i++){
		x = addfix(f, base + c->fix[i].off, c->fix[i].kind, c->fix[i].size, c->fix[i].pcrel, &c->fix[i].e);
		if(x != nil && x->pcrel)
			x->pcadj = c->n - c->fix[i].off;
	}
}

/*
 * prefixes, REX, the opcode, ModRM, SIB and displacement: reg is the
 * ModRM's reg field (a register's number, or the opcode's /digit, with
 * ro the register if it is one), rm the operand the rest encodes.
 */
static void
encode(Code *c, int pfx, int w, int op, int reg, Opd *ro, Opd *rm)
{
	int rex, mod, base, index, ss;
	vlong v;

	if(rm->kind == Omem && rm->seg)
		put(c, rm->seg);
	if(rm->kind == Omem && rm->acls == C32)
		put(c, 0x67);
	if(pfx & P66)
		put(c, 0x66);
	if(pfx & PM66)
		put(c, 0x66);
	if(pfx & PF2)
		put(c, 0xf2);
	if(pfx & PF3)
		put(c, 0xf3);
	rex = 0;
	if(w)
		rex |= 8;
	if(reg & 8)
		rex |= 4;
	if(rm->kind == Omem){
		if(rm->index >= 0 && (rm->index & 8))
			rex |= 2;
		if(rm->base >= 0 && rm->base != Rrip && (rm->base & 8))
			rex |= 1;
	}else if(rm->reg & 8)
		rex |= 1;
	if(rex != 0 || rex8(ro) || rex8(rm)){
		if((ro != nil && ro->cls == C8h) || (rm->kind == Oreg && rm->cls == C8h))
			error("%%ah, %%bh, %%ch or %%dh with a register that needs a REX prefix");
		put(c, 0x40 | rex);
	}
	if(op > 0xffff)
		put(c, op >> 16);
	if(op > 0xff)
		put(c, op >> 8);
	put(c, op);
	reg &= 7;
	if(rm->kind == Oreg){
		put(c, 0xc0 | reg<<3 | (rm->reg & 7));
		return;
	}
	if(rm->base == Rrip){
		put(c, 0x00 | reg<<3 | 5);
		if(isconst(&rm->e, &v) && rm->e.spec == Snone)
			imm(c, &rm->e, 4, Kdisp);
		else if(c->relax && rm->e.add != nil && rm->e.sub == nil && rm->e.off == 0)
			fixat(c, 4, rex != 0 ? Kpcrelrx : Kpcrelx, 1, &rm->e);
		else
			fixat(c, 4, Kpcrel, 1, &rm->e);
		return;
	}
	base = rm->base;
	index = rm->index;
	if(index < 0 && base >= 0 && (base & 7) != 4){
		if(isconst(&rm->e, &v) && rm->e.spec == Snone){
			if(v == 0 && (base & 7) != 5){
				put(c, 0x00 | reg<<3 | (base & 7));
				return;
			}
			if(fits8(v)){
				put(c, 0x40 | reg<<3 | (base & 7));
				put(c, v);
				return;
			}
		}
		put(c, 0x80 | reg<<3 | (base & 7));
		imm(c, &rm->e, 4, Kdisp);
		return;
	}
	/* a SIB byte: an index, a base of %rsp or %r12, or no base at all */
	ss = rm->scale == 8 ? 3 : rm->scale == 4 ? 2 : rm->scale == 2 ? 1 : 0;
	if(base < 0){
		put(c, 0x00 | reg<<3 | 4);
		put(c, ss<<6 | (index < 0 ? 4 : index & 7)<<3 | 5);
		imm(c, &rm->e, 4, Kdisp);
		return;
	}
	mod = 2;
	if(isconst(&rm->e, &v) && rm->e.spec == Snone){
		if(v == 0 && (base & 7) != 5)
			mod = 0;
		else if(fits8(v))
			mod = 1;
	}
	put(c, mod<<6 | reg<<3 | 4);
	put(c, ss<<6 | (index < 0 ? 4 : index & 7)<<3 | (base & 7));
	if(mod == 1)
		put(c, rm->e.off);
	else if(mod == 2)
		imm(c, &rm->e, 4, Kdisp);
}

/* an opcode with the register in its low bits (B8+r, 50+r, 90+r) */
static void
encodeplus(Code *c, int pfx, int w, int op, Opd *r)
{
	int rex;

	if(pfx & P66)
		put(c, 0x66);
	rex = (w ? 8 : 0) | (r->reg & 8 ? 1 : 0);
	if(rex != 0 || rex8(r)){
		if(r->cls == C8h)
			error("%%ah, %%bh, %%ch or %%dh with a REX prefix");
		put(c, 0x40 | rex);
	}
	put(c, op + (r->reg & 7));
}

static int
pfxof(int size)
{
	return size == 2 ? P66 : 0;
}

static void
bad(void)
{
	error("%s: operands it doesn't take", typed);
}

/* the size the operands say, checked against the suffix's */
static int
opsize(int size, Opd *o, int n)
{
	int i, s;

	for(i = 0; i < n; i++){
		if(!isgpr(&o[i]))
			continue;
		s = sizeof_(o[i].cls);
		if(size == 0)
			size = s;
		else if(s != size){
			error("%s: registers of %d and %d bytes", typed, size, s);
			return size;
		}
	}
	if(size == 0)
		error("%s: no size: give it a suffix", typed);
	return size;
}

static int
isaccum(Opd *o)
{
	return isgpr(o) && o->reg == 0 && o->cls != C8h;
}

/*
 * LLVM's choice of the forms with the accumulator built in: a byte's
 * and test's always, the others' for an immediate that's a number
 */
static int
accumform(Opd *imm, Opd *rm)
{
	vlong v;

	return isaccum(rm) && isconst(&imm->e, &v) && imm->e.spec == Snone;
}

/* add or adc sbb and sub xor cmp: a is the /digit */
static void
alu(Ins *in, int size, Opd *o, int n)
{
	Code c;
	int k;

	memset(&c, 0, sizeof c);
	if(n != 2 || o[1].kind == Oimm){
		bad();
		return;
	}
	size = opsize(size, o, n);
	if(o[0].kind == Oimm){
		if(!checkimm(&o[0].e, size, size == 8))
			return;
		k = size == 8 ? Kimms : Kimm;
		if(size == 1){
			if(isaccum(&o[1])){
				put(&c, in->a<<3 | 4);
				imm(&c, &o[0].e, 1, Kimm);
			}else{
				encode(&c, 0, 0, 0x80, in->a, nil, &o[1]);
				imm(&c, &o[0].e, 1, Kimm);
			}
		}else if(fitsimm8(&o[0].e, size)){
			encode(&c, pfxof(size), size == 8, 0x83, in->a, nil, &o[1]);
			imm(&c, &o[0].e, 1, Kimm);
		}else if(accumform(&o[0], &o[1])){
			if(size == 2)
				put(&c, 0x66);
			if(size == 8)
				put(&c, 0x48);
			put(&c, in->a<<3 | 5);
			imm(&c, &o[0].e, size == 2 ? 2 : 4, k);
		}else{
			encode(&c, pfxof(size), size == 8, 0x81, in->a, nil, &o[1]);
			imm(&c, &o[0].e, size == 2 ? 2 : 4, k);
		}
	}else if(o[0].kind == Oreg)
		encode(&c, pfxof(size), size == 8, in->a<<3 | (size == 1 ? 0 : 1), o[0].reg, &o[0], &o[1]);
	else if(o[1].kind == Oreg){
		c.relax = size >= 4;
		encode(&c, pfxof(size), size == 8, in->a<<3 | (size == 1 ? 2 : 3), o[1].reg, &o[1], &o[0]);
	}else{
		bad();
		return;
	}
	commit(&c);
}

/*
 * mov to or from a control register (0F 22, 0F 20: a 64-bit register,
 * no REX.W) or a segment register (8E, 8C): into one, LLVM gives no 66
 * whatever the source's size, out of one into a 16-bit register it does,
 * and REX.W for a 64-bit one; in memory a segment register is 16 bits
 */
static void
movsys(int size, Opd *o)
{
	Code c;
	int s;

	memset(&c, 0, sizeof c);
	if(o[1].cls == Ccr && isgpr(&o[0]) && sizeof_(o[0].cls) == 8 && (size == 0 || size == 8))
		encode(&c, 0, 0, 0x0f22, o[1].reg, &o[1], &o[0]);
	else if(o[0].cls == Ccr && isgpr(&o[1]) && sizeof_(o[1].cls) == 8 && (size == 0 || size == 8))
		encode(&c, 0, 0, 0x0f20, o[0].reg, &o[0], &o[1]);
	else if(o[1].cls == Cseg && (o[0].kind == Omem || (isgpr(&o[0]) && sizeof_(o[0].cls) >= 2))){
		s = o[0].kind == Omem ? 2 : sizeof_(o[0].cls);
		if(o[0].kind == Omem ? size != 0 && size != 2 : size != 0 && size != s){
			bad();
			return;
		}
		encode(&c, 0, s == 8, 0x8e, o[1].reg, nil, &o[0]);
	}else if(o[0].cls == Cseg && (o[1].kind == Omem || (isgpr(&o[1]) && sizeof_(o[1].cls) >= 2))){
		s = o[1].kind == Omem ? 4 : sizeof_(o[1].cls);	/* memory: 16 bits, written with no 66 */
		if(o[1].kind == Omem ? size != 0 && size != 2 : size != 0 && size != s){
			bad();
			return;
		}
		encode(&c, pfxof(s), s == 8, 0x8c, o[0].reg, nil, &o[1]);
	}else{
		bad();
		return;
	}
	commit(&c);
}

static void
mov(Ins *in, int size, Opd *o, int n)
{
	Code c;
	vlong v;

	memset(&c, 0, sizeof c);
	if(n != 2 || o[1].kind == Oimm){
		bad();
		return;
	}
	if(isxmm(&o[0]) || isxmm(&o[1])){
		bad();
		return;
	}
	if(o[0].cls == Ccr || o[1].cls == Ccr || o[0].cls == Cseg || o[1].cls == Cseg){
		movsys(size, o);
		return;
	}
	size = opsize(size, o, n);
	if(o[0].kind == Oimm){
		if(!checkimm(&o[0].e, size, size == 8 && o[1].kind != Oreg))
			return;
		if(o[1].kind == Oreg){
			if(size == 8){
				if(in->a || !isconst(&o[0].e, &v) || o[0].e.spec != Snone || v < -0x80000000LL || v > 0x7fffffffLL){
					if(!in->a && (!isconst(&o[0].e, &v) || o[0].e.spec != Snone)){
						encode(&c, 0, 1, 0xc7, 0, nil, &o[1]);
						imm(&c, &o[0].e, 4, Kimms);
					}else{
						encodeplus(&c, 0, 1, 0xb8, &o[1]);
						imm(&c, &o[0].e, 8, Kimm);
					}
				}else{
					encode(&c, 0, 1, 0xc7, 0, nil, &o[1]);
					imm(&c, &o[0].e, 4, Kimms);
				}
			}else{
				encodeplus(&c, pfxof(size), 0, size == 1 ? 0xb0 : 0xb8, &o[1]);
				imm(&c, &o[0].e, size, Kimm);
			}
		}else{
			encode(&c, pfxof(size), size == 8, size == 1 ? 0xc6 : 0xc7, 0, nil, &o[1]);
			imm(&c, &o[0].e, size == 8 ? 4 : size, size == 8 ? Kimms : Kimm);
		}
	}else if(o[0].kind == Oreg)
		encode(&c, pfxof(size), size == 8, size == 1 ? 0x88 : 0x89, o[0].reg, &o[0], &o[1]);
	else if(o[1].kind == Oreg){
		c.relax = size >= 4;
		encode(&c, pfxof(size), size == 8, size == 1 ? 0x8a : 0x8b, o[1].reg, &o[1], &o[0]);
	}
	else{
		bad();
		return;
	}
	commit(&c);
}

/* movzb movzw movsb movsw movslq: a the opcode, b the source's size, c the destination's */
static void
movx(Ins *in, int size, Opd *o, int n)
{
	Code c;
	int dsize, ssize;

	memset(&c, 0, sizeof c);
	USED(size);
	if(n != 2 || !isgpr(&o[1]) || o[0].kind == Oimm){
		bad();
		return;
	}
	ssize = in->b;
	dsize = in->c;
	if(o[0].kind == Oreg && (!isgpr(&o[0]) || sizeof_(o[0].cls) != ssize)){
		bad();
		return;
	}
	if(sizeof_(o[1].cls) != dsize){
		bad();
		return;
	}
	encode(&c, pfxof(dsize), dsize == 8, in->a, o[1].reg, &o[1], &o[0]);
	commit(&c);
}

static void
lea(Ins *in, int size, Opd *o, int n)
{
	Code c;

	USED(in);
	memset(&c, 0, sizeof c);
	if(n != 2 || o[0].kind != Omem || !isgpr(&o[1])){
		bad();
		return;
	}
	size = opsize(size, o, n);
	if(size == 1){
		bad();
		return;
	}
	encode(&c, pfxof(size), size == 8, 0x8d, o[1].reg, &o[1], &o[0]);
	commit(&c);
}

/* rol ror rcl rcr shl sal shr sar: a is the /digit */
static void
shift(Ins *in, int size, Opd *o, int n)
{
	Code c;
	vlong v;
	Opd *rm;

	memset(&c, 0, sizeof c);
	rm = &o[n-1];
	if(n < 1 || n > 2 || rm->kind == Oimm){
		bad();
		return;
	}
	size = opsize(size, rm, 1);
	if(n == 1 || (o[0].kind == Oimm && isconst(&o[0].e, &v) && o[0].e.spec == Snone && v == 1))
		encode(&c, pfxof(size), size == 8, size == 1 ? 0xd0 : 0xd1, in->a, nil, rm);
	else if(o[0].kind == Oimm){
		if(isconst(&o[0].e, &v) && (v < -128 || v > 255)){
			error("%s: a count of %lld", typed, v);
			return;
		}
		encode(&c, pfxof(size), size == 8, size == 1 ? 0xc0 : 0xc1, in->a, nil, rm);
		imm(&c, &o[0].e, 1, Kimm);
	}else if(o[0].kind == Oreg && o[0].cls == C8 && o[0].reg == 1)
		encode(&c, pfxof(size), size == 8, size == 1 ? 0xd2 : 0xd3, in->a, nil, rm);
	else{
		bad();
		return;
	}
	commit(&c);
}

/* not neg mul div idiv, and imul of one operand: F6/F7 /a; inc dec: FE/FF /a (b set) */
static void
unary(Ins *in, int size, Opd *o, int n)
{
	Code c;
	int op;

	memset(&c, 0, sizeof c);
	if(n != 1 || o[0].kind == Oimm){
		bad();
		return;
	}
	size = opsize(size, o, n);
	op = in->b ? 0xfe : 0xf6;
	encode(&c, pfxof(size), size == 8, size == 1 ? op : op+1, in->a, nil, &o[0]);
	commit(&c);
}

static void
imul(Ins *in, int size, Opd *o, int n)
{
	Code c;
	Opd *src, *dst;

	memset(&c, 0, sizeof c);
	if(n == 1){
		unary(in, size, o, n);
		return;
	}
	if(n < 2 || n > 3 || !isgpr(&o[n-1])){
		bad();
		return;
	}
	size = opsize(size, o, n);
	if(size == 1){
		bad();
		return;
	}
	dst = &o[n-1];
	if(o[0].kind != Oimm){
		if(n != 2){
			bad();
			return;
		}
		encode(&c, pfxof(size), size == 8, 0x0faf, dst->reg, dst, &o[0]);
		commit(&c);
		return;
	}
	src = n == 3 ? &o[1] : dst;
	if(src->kind == Oimm){
		bad();
		return;
	}
	if(!checkimm(&o[0].e, size, size == 8))
		return;
	if(fitsimm8(&o[0].e, size)){
		encode(&c, pfxof(size), size == 8, 0x6b, dst->reg, dst, src);
		imm(&c, &o[0].e, 1, Kimm);
	}else{
		encode(&c, pfxof(size), size == 8, 0x69, dst->reg, dst, src);
		imm(&c, &o[0].e, size == 2 ? 2 : 4, size == 8 ? Kimms : Kimm);
	}
	commit(&c);
}

static void
test(Ins *in, int size, Opd *o, int n)
{
	Code c;
	Opd *r, *rm;

	USED(in);
	memset(&c, 0, sizeof c);
	if(n != 2 || o[1].kind == Oimm){
		bad();
		return;
	}
	size = opsize(size, o, n);
	if(o[0].kind == Oimm){
		if(!checkimm(&o[0].e, size, size == 8))
			return;
		if(isaccum(&o[1])){
			if(size == 2)
				put(&c, 0x66);
			if(size == 8)
				put(&c, 0x48);
			put(&c, size == 1 ? 0xa8 : 0xa9);
		}else
			encode(&c, pfxof(size), size == 8, size == 1 ? 0xf6 : 0xf7, 0, nil, &o[1]);
		imm(&c, &o[0].e, size == 1 ? 1 : size == 2 ? 2 : 4, size == 8 ? Kimms : Kimm);
		commit(&c);
		return;
	}
	if(o[0].kind == Oreg){
		r = &o[0];
		rm = &o[1];
	}else if(o[1].kind == Oreg){
		r = &o[1];
		rm = &o[0];
	}else{
		bad();
		return;
	}
	c.relax = size >= 4;
	encode(&c, pfxof(size), size == 8, size == 1 ? 0x84 : 0x85, r->reg, r, rm);
	commit(&c);
}

static void
xchg(Ins *in, int size, Opd *o, int n)
{
	Code c;
	Opd *r, *rm;

	USED(in);
	memset(&c, 0, sizeof c);
	if(n != 2 || o[0].kind == Oimm || o[1].kind == Oimm){
		bad();
		return;
	}
	size = opsize(size, o, n);
	if(size != 1 && isgpr(&o[0]) && isgpr(&o[1]) && (isaccum(&o[0]) || isaccum(&o[1]))
	&& !(size == 4 && isaccum(&o[0]) && isaccum(&o[1]))){
		/* xchgq %rax, %rax is the no-op's 90 as it is: LLVM leaves REX.W out */
		r = isaccum(&o[1]) ? &o[0] : &o[1];
		encodeplus(&c, pfxof(size), size == 8 && !isaccum(r), 0x90, r);
		commit(&c);
		return;
	}
	if(o[1].kind == Oreg){
		r = &o[1];
		rm = &o[0];
	}else if(o[0].kind == Oreg){
		r = &o[0];
		rm = &o[1];
	}else{
		bad();
		return;
	}
	encode(&c, pfxof(size), size == 8, size == 1 ? 0x86 : 0x87, r->reg, r, rm);
	commit(&c);
}

/* xadd cmpxchg: a register to a register or memory; a is the byte form's opcode, the others' one more */
static void
xadd(Ins *in, int size, Opd *o, int n)
{
	Code c;

	memset(&c, 0, sizeof c);
	if(n != 2 || !isgpr(&o[0]) || o[1].kind == Oimm){
		bad();
		return;
	}
	size = opsize(size, o, n);
	encode(&c, pfxof(size), size == 8, size == 1 ? in->a : in->a+1, o[0].reg, &o[0], &o[1]);
	commit(&c);
}

/* push pop: a is the register's opcode, b the memory's, c its /digit */
static void
pushpop(Ins *in, int size, Opd *o, int n)
{
	Code c;

	memset(&c, 0, sizeof c);
	if(n != 1){
		bad();
		return;
	}
	if(size == 0)
		size = isgpr(&o[0]) ? sizeof_(o[0].cls) : 8;
	if(size != 8 && size != 2){
		bad();
		return;
	}
	if(o[0].kind == Oreg){
		if(!isgpr(&o[0]) || sizeof_(o[0].cls) != size){
			bad();
			return;
		}
		encodeplus(&c, pfxof(size), 0, in->a, &o[0]);
	}else if(o[0].kind == Oimm){
		if(in->a != 0x50){
			bad();
			return;
		}
		if(!checkimm(&o[0].e, size, size == 8))
			return;
		if(size == 2)
			put(&c, 0x66);
		if(fitsimm8(&o[0].e, size)){
			put(&c, 0x6a);
			imm(&c, &o[0].e, 1, Kimm);
		}else{
			put(&c, 0x68);
			imm(&c, &o[0].e, size == 8 ? 4 : size, size == 8 ? Kimms : Kimm);
		}
	}else
		encode(&c, pfxof(size), 0, in->b, in->c, nil, &o[0]);
	commit(&c);
}

static int
direct(Opd *o)
{
	return o->kind == Omem && !o->star && o->base < 0 && o->index < 0;
}

/* call jmp: a the /digit of the indirect form */
static void
branch(Ins *in, int size, Opd *o, int n)
{
	Code c;
	Frag *f;

	memset(&c, 0, sizeof c);
	if(n != 1){
		bad();
		return;
	}
	if(direct(&o[0])){
		if(in->a == 4 && size == 8){
			error("jmpq: only through a register or memory");	/* as LLVM has it: callq to a symbol, but not jmpq */
			return;
		}
		if(in->a == 2){
			put(&c, 0xe8);
			fixat(&c, 4, Kbranch, 1, &o[0].e);
			commit(&c);
			return;
		}
		f = newfrag(Fjump);
		f->jop = Jmp;
		f->target = o[0].e;
		return;
	}
	if(!o[0].star || (o[0].kind == Oreg && o[0].cls != C64) || o[0].kind == Oimm){
		bad();
		return;
	}
	c.relax = 1;
	encode(&c, 0, 0, 0xff, in->a, nil, &o[0]);
	commit(&c);
}

static void
jcc(Ins *in, int size, Opd *o, int n)
{
	Frag *f;

	USED(size);
	if(n != 1 || !direct(&o[0])){
		bad();
		return;
	}
	f = newfrag(Fjump);
	f->jop = in->a;
	f->target = o[0].e;
}

/*
 * loop, loope, loopne, jrcxz, jecxz (in->a the opcode, in->b 1 for 67):
 * only a byte's reach, and LLVM makes no long form of them
 */
static void
loop(Ins *in, int size, Opd *o, int n)
{
	Code c;

	USED(size);
	if(n != 1 || !direct(&o[0])){
		bad();
		return;
	}
	memset(&c, 0, sizeof c);
	if(in->b)
		put(&c, 0x67);
	put(&c, in->a);
	fixat(&c, 1, Krel8, 1, &o[0].e);
	commit(&c);
}

static void
setcc(Ins *in, int size, Opd *o, int n)
{
	Code c;

	memset(&c, 0, sizeof c);
	USED(size);
	if(n != 1 || o[0].kind == Oimm || (o[0].kind == Oreg && sizeof_(o[0].cls) != 1)){
		bad();
		return;
	}
	encode(&c, 0, 0, 0x0f90 + in->a, 0, nil, &o[0]);
	commit(&c);
}

static void
cmovcc(Ins *in, int size, Opd *o, int n)
{
	Code c;

	memset(&c, 0, sizeof c);
	if(n != 2 || !isgpr(&o[1]) || o[0].kind == Oimm){
		bad();
		return;
	}
	size = opsize(size, o, n);
	if(size == 1){
		bad();
		return;
	}
	encode(&c, pfxof(size), size == 8, 0x0f40 + in->a, o[1].reg, &o[1], &o[0]);
	commit(&c);
}

/*
 * the x87's and SSE's control and status: one operand in memory; a is
 * the opcode, b the /digit. fnstsw takes %ax too, as DF E0 (c). For
 * musl's fenv.s.
 */
static void
memonly(Ins *in, int size, Opd *o, int n)
{
	Code c;

	memset(&c, 0, sizeof c);
	USED(size);
	if(n == 1 && in->c != 0 && o[0].kind == Oreg && o[0].cls == C16 && o[0].reg == 0){
		put(&c, in->c >> 8);
		put(&c, in->c);
		commit(&c);
		return;
	}
	if(n != 1 || o[0].kind != Omem){
		bad();
		return;
	}
	encode(&c, 0, 0, in->a, in->b, nil, &o[0]);
	commit(&c);
}

/* fxsave64 fxrstor64: memonly's with REX.W */
static void
memonlyw(Ins *in, int size, Opd *o, int n)
{
	Code c;

	memset(&c, 0, sizeof c);
	USED(size);
	if(n != 1 || o[0].kind != Omem){
		bad();
		return;
	}
	encode(&c, 0, 1, in->a, in->b, nil, &o[0]);
	commit(&c);
}

/* ltr: a 16-bit register or memory, a the opcode, b the /digit; LLVM gives no 66 */
static void
rm16(Ins *in, int size, Opd *o, int n)
{
	Code c;

	memset(&c, 0, sizeof c);
	if(n != 1 || !(o[0].kind == Omem || (isgpr(&o[0]) && sizeof_(o[0].cls) == 2)) || (size != 0 && size != 2)){
		bad();
		return;
	}
	encode(&c, 0, 0, in->a, in->b, nil, &o[0]);
	commit(&c);
}

/* rdrand rdseed: a 16, 32 or 64-bit register, b the /digit */
static void
rdrand(Ins *in, int size, Opd *o, int n)
{
	Code c;

	memset(&c, 0, sizeof c);
	if(n != 1 || !isgpr(&o[0]) || sizeof_(o[0].cls) < 2){
		bad();
		return;
	}
	size = opsize(size, o, n);
	encode(&c, pfxof(size), size == 8, 0x0fc7, in->b, nil, &o[0]);
	commit(&c);
}

/*
 * in and out: the port %dx or a number below 256, the value in %al, %ax
 * or %eax; a is in's opcode for a byte by %dx (EC), out's (EE): an
 * immediate's is 8 below, a wider value's 1 above
 */
static void
inout(Ins *in, int size, Opd *o, int n)
{
	Code c;
	Opd *port, *acc;
	vlong v;

	memset(&c, 0, sizeof c);
	if(n != 2){
		bad();
		return;
	}
	port = in->a == 0xec ? &o[0] : &o[1];
	acc = in->a == 0xec ? &o[1] : &o[0];
	if(!isaccum(acc) || sizeof_(acc->cls) > 4){
		bad();
		return;
	}
	size = opsize(size, acc, 1);
	if(size == 2)
		put(&c, 0x66);
	if(port->kind == Oreg && port->cls == C16 && port->reg == 2)
		put(&c, in->a + (size != 1));
	else if(port->kind == Oimm && isconst(&port->e, &v) && port->e.spec == Snone && v >= 0 && v <= 255){
		put(&c, in->a - 8 + (size != 1));
		put(&c, v);
	}else{
		bad();
		return;
	}
	commit(&c);
}

/* no operands: a is the bytes, b how many */
static void
bare(Ins *in, int size, Opd *o, int n)
{
	Code c;
	int i;

	memset(&c, 0, sizeof c);
	USED(size);
	USED(o);
	if(n != 0){
		bad();
		return;
	}
	for(i = in->b-1; i >= 0; i--)
		put(&c, in->a >> 8*i);
	commit(&c);
}

static void
ret(Ins *in, int size, Opd *o, int n)
{
	Code c;

	USED(in);
	USED(size);
	memset(&c, 0, sizeof c);
	if(n == 0)
		put(&c, 0xc3);
	else if(n == 1 && o[0].kind == Oimm){
		put(&c, 0xc2);
		imm(&c, &o[0].e, 2, Kimm);
	}else{
		bad();
		return;
	}
	commit(&c);
}

/* SSE's: a the opcode, b the prefixes; the destination an xmm register, the source one or memory */
static void
sse(Ins *in, int size, Opd *o, int n)
{
	Code c;

	memset(&c, 0, sizeof c);
	USED(size);
	if(n != 2 || !isxmm(&o[1]) || !(isxmm(&o[0]) || o[0].kind == Omem)){
		bad();
		return;
	}
	encode(&c, in->b, 0, in->a, o[1].reg, &o[1], &o[0]);
	commit(&c);
}

/* movss movsd movaps movups...: a the load's opcode, c the store's */
static void
ssemov(Ins *in, int size, Opd *o, int n)
{
	Code c;

	memset(&c, 0, sizeof c);
	USED(size);
	if(n != 2){
		bad();
		return;
	}
	if(isxmm(&o[1]) && (isxmm(&o[0]) || o[0].kind == Omem))
		encode(&c, in->b, 0, in->a, o[1].reg, &o[1], &o[0]);
	else if(isxmm(&o[0]) && o[1].kind == Omem)
		encode(&c, in->b, 0, in->c, o[0].reg, &o[0], &o[1]);
	else{
		bad();
		return;
	}
	commit(&c);
}

/* movq: a general register's, or an xmm register's 64 bits */
static void
movq(Ins *in, int size, Opd *o, int n)
{
	Code c;

	memset(&c, 0, sizeof c);
	USED(size);
	if(n != 2 || (!isxmm(&o[0]) && !isxmm(&o[1]))){
		mov(in, 8, o, n);
		return;
	}
	if(isxmm(&o[1]) && isgpr(&o[0]) && o[0].cls == C64)
		encode(&c, PM66, 1, 0x0f6e, o[1].reg, &o[1], &o[0]);
	else if(isxmm(&o[0]) && isgpr(&o[1]) && o[1].cls == C64)
		encode(&c, PM66, 1, 0x0f7e, o[0].reg, &o[0], &o[1]);
	else if(isxmm(&o[1]) && (isxmm(&o[0]) || o[0].kind == Omem))
		encode(&c, PF3, 0, 0x0f7e, o[1].reg, &o[1], &o[0]);
	else if(isxmm(&o[0]) && o[1].kind == Omem)
		encode(&c, PM66, 0, 0x0fd6, o[0].reg, &o[0], &o[1]);
	else{
		bad();
		return;
	}
	commit(&c);
}

static void
movd(Ins *in, int size, Opd *o, int n)
{
	Code c;

	USED(in);
	USED(size);
	memset(&c, 0, sizeof c);
	if(n != 2){
		bad();
		return;
	}
	if(isxmm(&o[1]) && ((isgpr(&o[0]) && o[0].cls == C32) || o[0].kind == Omem))
		encode(&c, PM66, 0, 0x0f6e, o[1].reg, &o[1], &o[0]);
	else if(isxmm(&o[0]) && ((isgpr(&o[1]) && o[1].cls == C32) || o[1].kind == Omem))
		encode(&c, PM66, 0, 0x0f7e, o[0].reg, &o[0], &o[1]);
	else{
		bad();
		return;
	}
	commit(&c);
}

/* cvtsi2ss cvtsi2sd: a general register or memory to xmm; b the prefix */
static void
cvtsi(Ins *in, int size, Opd *o, int n)
{
	Code c;

	memset(&c, 0, sizeof c);
	if(n != 2 || !isxmm(&o[1]) || !(isgpr(&o[0]) || o[0].kind == Omem)){
		bad();
		return;
	}
	if(isgpr(&o[0])){
		if(size != 0 && size != sizeof_(o[0].cls)){
			bad();
			return;
		}
		size = sizeof_(o[0].cls);
	}else if(size == 0)
		size = 4;
	if(size != 4 && size != 8){
		bad();
		return;
	}
	encode(&c, in->b, size == 8, 0x0f2a, o[1].reg, &o[1], &o[0]);
	commit(&c);
}

/* cvttss2si cvttsd2si cvtss2si cvtsd2si: xmm or memory to a general register; a the opcode, b the prefix */
static void
cvt2si(Ins *in, int size, Opd *o, int n)
{
	Code c;

	memset(&c, 0, sizeof c);
	if(n != 2 || !isgpr(&o[1]) || !(isxmm(&o[0]) || o[0].kind == Omem)){
		bad();
		return;
	}
	if(size != 0 && size != sizeof_(o[1].cls)){
		bad();
		return;
	}
	size = sizeof_(o[1].cls);
	if(size != 4 && size != 8){
		bad();
		return;
	}
	encode(&c, in->b, size == 8, in->a, o[1].reg, &o[1], &o[0]);
	commit(&c);
}

enum {
	B = 1<<1,
	W = 1<<2,
	L = 1<<4,
	Q = 1<<8,
	BWLQ = B|W|L|Q,
	WLQ = W|L|Q,
	WQ = W|Q,
	LQ = L|Q,
};

static Ins tab[] = {
	{"add", alu, 0, 0, 0, BWLQ},
	{"or", alu, 1, 0, 0, BWLQ},
	{"adc", alu, 2, 0, 0, BWLQ},
	{"sbb", alu, 3, 0, 0, BWLQ},
	{"and", alu, 4, 0, 0, BWLQ},
	{"sub", alu, 5, 0, 0, BWLQ},
	{"xor", alu, 6, 0, 0, BWLQ},
	{"cmp", alu, 7, 0, 0, BWLQ},
	{"mov", mov, 0, 0, 0, BWLQ},
	{"movabs", mov, 1, 0, 0, Q},
	{"movq", movq, 0, 0, 0, 0},
	{"movd", movd, 0, 0, 0, 0},
	{"movzbw", movx, 0x0fb6, 1, 2, 0},
	{"movzbl", movx, 0x0fb6, 1, 4, 0},
	{"movzbq", movx, 0x0fb6, 1, 8, 0},
	{"movzwl", movx, 0x0fb7, 2, 4, 0},
	{"movzwq", movx, 0x0fb7, 2, 8, 0},
	{"movsbw", movx, 0x0fbe, 1, 2, 0},
	{"movsbl", movx, 0x0fbe, 1, 4, 0},
	{"movsbq", movx, 0x0fbe, 1, 8, 0},
	{"movswl", movx, 0x0fbf, 2, 4, 0},
	{"movswq", movx, 0x0fbf, 2, 8, 0},
	{"movslq", movx, 0x63, 4, 8, 0},
	{"lea", lea, 0, 0, 0, WLQ},
	{"rol", shift, 0, 0, 0, BWLQ},
	{"ror", shift, 1, 0, 0, BWLQ},
	{"rcl", shift, 2, 0, 0, BWLQ},
	{"rcr", shift, 3, 0, 0, BWLQ},
	{"shl", shift, 4, 0, 0, BWLQ},
	{"sal", shift, 4, 0, 0, BWLQ},
	{"shr", shift, 5, 0, 0, BWLQ},
	{"sar", shift, 7, 0, 0, BWLQ},
	{"not", unary, 2, 0, 0, BWLQ},
	{"neg", unary, 3, 0, 0, BWLQ},
	{"mul", unary, 4, 0, 0, BWLQ},
	{"imul", imul, 5, 0, 0, BWLQ},
	{"div", unary, 6, 0, 0, BWLQ},
	{"idiv", unary, 7, 0, 0, BWLQ},
	{"inc", unary, 0, 1, 0, BWLQ},
	{"dec", unary, 1, 1, 0, BWLQ},
	{"test", test, 0, 0, 0, BWLQ},
	{"xchg", xchg, 0, 0, 0, BWLQ},
	{"xadd", xadd, 0x0fc0, 0, 0, BWLQ},
	{"cmpxchg", xadd, 0x0fb0, 0, 0, BWLQ},
	{"push", pushpop, 0x50, 0xff, 6, WQ},
	{"pop", pushpop, 0x58, 0x8f, 0, WQ},
	{"call", branch, 2, 0, 0, Q},
	{"jmp", branch, 4, 0, 0, Q},
	{"loop", loop, 0xe2, 0, 0, 0},
	{"loope", loop, 0xe1, 0, 0, 0},
	{"loopz", loop, 0xe1, 0, 0, 0},
	{"loopne", loop, 0xe0, 0, 0, 0},
	{"loopnz", loop, 0xe0, 0, 0, 0},
	{"jrcxz", loop, 0xe3, 0, 0, 0},
	{"jecxz", loop, 0xe3, 1, 0, 0},
	{"ret", ret, 0, 0, 0, Q},
	{"leave", bare, 0xc9, 1, 0, Q},
	{"cbtw", bare, 0x6698, 2, 0, 0},
	{"cwtl", bare, 0x98, 1, 0, 0},
	{"cltq", bare, 0x4898, 2, 0, 0},
	{"cwtd", bare, 0x6699, 2, 0, 0},
	{"cltd", bare, 0x99, 1, 0, 0},
	{"cqto", bare, 0x4899, 2, 0, 0},
	{"nop", bare, 0x90, 1, 0, 0},
	{"hlt", bare, 0xf4, 1, 0, 0},
	{"lock", bare, 0xf0, 1, 0, 0},	/* a prefix, on a line of its own: the next instruction's */
	{"fnclex", bare, 0xdbe2, 2, 0, 0},
	{"fnstsw", memonly, 0xdd, 7, 0xdfe0, 0},
	{"fnstcw", memonly, 0xd9, 7, 0, 0},
	{"fldcw", memonly, 0xd9, 5, 0, 0},
	{"fnstenv", memonly, 0xd9, 6, 0, 0},
	{"fldenv", memonly, 0xd9, 4, 0, 0},
	{"stmxcsr", memonly, 0x0fae, 3, 0, 0},
	{"ldmxcsr", memonly, 0x0fae, 2, 0, 0},
	{"int3", bare, 0xcc, 1, 0, 0},
	{"pause", bare, 0xf390, 2, 0, 0},
	{"ud2", bare, 0x0f0b, 2, 0, 0},
	{"endbr64", bare, 0xf30f1efa, 4, 0, 0},
	{"mfence", bare, 0x0faef0, 3, 0, 0},
	{"lfence", bare, 0x0faee8, 3, 0, 0},
	{"sfence", bare, 0x0faef8, 3, 0, 0},
	{"cpuid", bare, 0x0fa2, 2, 0, 0},
	{"rdtsc", bare, 0x0f31, 2, 0, 0},
	{"syscall", bare, 0x0f05, 2, 0, 0},
	/* the kernel's, in kernel/x86_64's assembly */
	{"cli", bare, 0xfa, 1, 0, 0},
	{"sti", bare, 0xfb, 1, 0, 0},
	{"cld", bare, 0xfc, 1, 0, 0},
	{"fninit", bare, 0xdbe3, 2, 0, 0},
	{"iretq", bare, 0x48cf, 2, 0, 0},
	{"iretl", bare, 0xcf, 1, 0, 0},
	{"iret", bare, 0xcf, 1, 0, 0},
	{"lretq", bare, 0x48cb, 2, 0, 0},
	{"pushfq", bare, 0x9c, 1, 0, 0},
	{"popfq", bare, 0x9d, 1, 0, 0},
	{"rdmsr", bare, 0x0f32, 2, 0, 0},
	{"wrmsr", bare, 0x0f30, 2, 0, 0},
	{"wbinvd", bare, 0x0f09, 2, 0, 0},
	{"swapgs", bare, 0x0f01f8, 3, 0, 0},
	{"sysretq", bare, 0x480f07, 3, 0, 0},
	{"rdtscp", bare, 0x0f01f9, 3, 0, 0},
	{"lgdt", memonly, 0x0f01, 2, 0, Q},
	{"lidt", memonly, 0x0f01, 3, 0, Q},
	{"invlpg", memonly, 0x0f01, 7, 0, 0},
	{"fxsave", memonly, 0x0fae, 0, 0, 0},
	{"fxrstor", memonly, 0x0fae, 1, 0, 0},
	{"fxsave64", memonlyw, 0x0fae, 0, 0, 0},
	{"fxrstor64", memonlyw, 0x0fae, 1, 0, 0},
	{"ltr", rm16, 0x0f00, 3, 0, W},
	{"rdrand", rdrand, 0, 6, 0, WLQ},
	{"rdseed", rdrand, 0, 7, 0, WLQ},
	{"in", inout, 0xec, 0, 0, B|W|L},
	{"out", inout, 0xee, 0, 0, B|W|L},
	{"movss", ssemov, 0x0f10, PF3, 0x0f11, 0},
	{"movsd", ssemov, 0x0f10, PF2, 0x0f11, 0},
	{"movaps", ssemov, 0x0f28, 0, 0x0f29, 0},
	{"movapd", ssemov, 0x0f28, PM66, 0x0f29, 0},
	{"movups", ssemov, 0x0f10, 0, 0x0f11, 0},
	{"movupd", ssemov, 0x0f10, PM66, 0x0f11, 0},
	{"addss", sse, 0x0f58, PF3, 0, 0},
	{"addsd", sse, 0x0f58, PF2, 0, 0},
	{"mulss", sse, 0x0f59, PF3, 0, 0},
	{"mulsd", sse, 0x0f59, PF2, 0, 0},
	{"subss", sse, 0x0f5c, PF3, 0, 0},
	{"subsd", sse, 0x0f5c, PF2, 0, 0},
	{"divss", sse, 0x0f5e, PF3, 0, 0},
	{"divsd", sse, 0x0f5e, PF2, 0, 0},
	{"minss", sse, 0x0f5d, PF3, 0, 0},
	{"minsd", sse, 0x0f5d, PF2, 0, 0},
	{"maxss", sse, 0x0f5f, PF3, 0, 0},
	{"maxsd", sse, 0x0f5f, PF2, 0, 0},
	{"sqrtss", sse, 0x0f51, PF3, 0, 0},
	{"sqrtsd", sse, 0x0f51, PF2, 0, 0},
	{"cvtss2sd", sse, 0x0f5a, PF3, 0, 0},
	{"cvtsd2ss", sse, 0x0f5a, PF2, 0, 0},
	{"ucomiss", sse, 0x0f2e, 0, 0, 0},
	{"ucomisd", sse, 0x0f2e, PM66, 0, 0},
	{"comiss", sse, 0x0f2f, 0, 0, 0},
	{"comisd", sse, 0x0f2f, PM66, 0, 0},
	{"andps", sse, 0x0f54, 0, 0, 0},
	{"andpd", sse, 0x0f54, PM66, 0, 0},
	{"andnps", sse, 0x0f55, 0, 0, 0},
	{"andnpd", sse, 0x0f55, PM66, 0, 0},
	{"orps", sse, 0x0f56, 0, 0, 0},
	{"orpd", sse, 0x0f56, PM66, 0, 0},
	{"xorps", sse, 0x0f57, 0, 0, 0},
	{"xorpd", sse, 0x0f57, PM66, 0, 0},
	{"pxor", sse, 0x0fef, PM66, 0, 0},
	{"cvtsi2ss", cvtsi, 0, PF3, 0, LQ},
	{"cvtsi2sd", cvtsi, 0, PF2, 0, LQ},
	{"cvttss2si", cvt2si, 0x0f2c, PF3, 0, LQ},
	{"cvttsd2si", cvt2si, 0x0f2c, PF2, 0, LQ},
	{"cvtss2si", cvt2si, 0x0f2d, PF3, 0, LQ},
	{"cvtsd2si", cvt2si, 0x0f2d, PF2, 0, LQ},
};

enum {
	Nhash	= 1024,
	Ncc	= nelem(conds),
	Nopd	= 4,
};

static Ins *hash[Nhash];
static Ins ccs[3*Ncc];
static char ccname[3*Ncc][12];

static uint
hashof(char *s)
{
	uint h;

	h = 0;
	for(; *s; s++)
		h = h*31 + (uchar)*s;
	return h % Nhash;
}

static void
enter(Ins *in)
{
	uint h;

	for(h = hashof(in->name); hash[h] != nil; h = (h+1) % Nhash)
		;
	hash[h] = in;
}

static void
init(void)
{
	uint i;

	for(i = 0; i < nelem(tab); i++)
		enter(&tab[i]);
	for(i = 0; i < Ncc; i++){
		snprint(ccname[3*i], sizeof ccname[0], "j%s", conds[i].name);
		ccs[3*i] = (Ins){ccname[3*i], jcc, conds[i].cc, 0, 0, 0};
		snprint(ccname[3*i+1], sizeof ccname[0], "set%s", conds[i].name);
		ccs[3*i+1] = (Ins){ccname[3*i+1], setcc, conds[i].cc, 0, 0, B};
		snprint(ccname[3*i+2], sizeof ccname[0], "cmov%s", conds[i].name);
		ccs[3*i+2] = (Ins){ccname[3*i+2], cmovcc, conds[i].cc, 0, 0, WLQ};
	}
	for(i = 0; i < 3*Ncc; i++)
		enter(&ccs[i]);
}

static Ins*
find(char *name)
{
	uint h;

	for(h = hashof(name); hash[h] != nil; h = (h+1) % Nhash)
		if(strcmp(hash[h]->name, name) == 0)
			return hash[h];
	return nil;
}

static Reg*
findreg(char *name)
{
	uint i;

	for(i = 0; i < nelem(regs); i++)
		if(strcmp(regs[i].name, name) == 0)
			return &regs[i];
	return nil;
}

/* %name: the register, and where the operand goes on */
static char*
reg(char *s, Opd *o)
{
	char buf[16];
	int i;
	Reg *r;

	s++;
	for(i = 0; ((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9')) && i < (int)sizeof buf-1; )
		buf[i++] = *s++;
	buf[i] = 0;
	r = findreg(buf);
	if(r == nil){
		error("%%%s: not a register this knows", buf);
		o->kind = 0;
		return s;
	}
	o->kind = Oreg;
	o->cls = r->cls;
	o->reg = r->num;
	return s;
}

/* (base, index, scale) */
static char*
memref(char *s, Opd *o)
{
	Opd r;

	s = skipsp(s+1);
	if(*s == '%'){
		s = reg(s, &r);
		if(r.kind != Oreg || (r.cls != C64 && r.cls != C32 && r.cls != Crip)){
			error("a base that isn't a 32 or 64-bit register");
			return s;
		}
		o->base = r.reg;
		o->acls = r.cls == C32 ? C32 : C64;
		s = skipsp(s);
	}
	if(*s == ','){
		s = skipsp(s+1);
		if(*s == '%'){
			s = reg(s, &r);
			if(r.kind != Oreg || (r.cls != C64 && r.cls != C32) || r.reg == 4){
				error("an index that isn't a 32 or 64-bit register other than %%rsp");
				return s;
			}
			if(o->base == Rrip){
				error("%%rip with an index");
				return s;
			}
			if(o->base >= 0 && (r.cls == C32) != (o->acls == C32))
				error("a base and an index of different sizes");
			o->index = r.reg;
			o->acls = r.cls == C32 ? C32 : C64;
			o->scale = 1;
			s = skipsp(s);
		}
		if(*s == ','){
			Expr e;
			vlong v;

			s = expr(s+1, &e);
			if(!isconst(&e, &v) || (v != 1 && v != 2 && v != 4 && v != 8))
				error("a scale of 1, 2, 4 or 8 expected");
			else
				o->scale = v;
			s = skipsp(s);
		}
	}
	if(*s != ')')
		error("a memory operand's ( has no )");
	else
		s++;
	return s;
}

/* %es: %cs: %ss: %ds: %fs: %gs:, their prefixes; *num the register's number (Intel's Sreg) */
static int
segment(char *s, char **end, int *num)
{
	static char *names[] = {"es", "cs", "ss", "ds", "fs", "gs"};
	static int pfx[] = {0x26, 0x2e, 0x36, 0x3e, 0x64, 0x65};
	uint i;

	for(i = 0; i < nelem(names); i++)
		if(strncmp(s+1, names[i], 2) == 0 && !(s[3] >= 'a' && s[3] <= 'z') && !(s[3] >= '0' && s[3] <= '9')){
			*end = s+3;
			*num = i;
			return pfx[i];
		}
	return 0;
}

static char*
operand(char *s, Opd *o)
{
	char *t;
	int seg, num;

	seg = 0;
	memset(o, 0, sizeof *o);
	o->base = -1;
	o->index = -1;
	s = skipsp(s);
	if(*s == '*'){
		o->star = 1;
		s = skipsp(s+1);
	}
	if(*s == '$'){
		o->kind = Oimm;
		return expr(s+1, &o->e);
	}
	if(*s == '%'){
		seg = segment(s, &t, &num);
		if(seg == 0)
			return reg(s, o);
		s = skipsp(t);
		if(*s != ':'){
			o->kind = Oreg;
			o->cls = Cseg;
			o->reg = num;
			return s;
		}
		s++;
	}
	o->kind = Omem;
	o->seg = seg;
	t = skipsp(s);
	if(*t == '('){
		t = skipsp(t+1);
		if(*t == '%' || *t == ','){
			return memref(skipsp(s), o);
		}
	}
	s = expr(s, &o->e);
	o->hasdisp = 1;
	s = skipsp(s);
	if(*s == '(')
		s = memref(s, o);
	return s;
}

static void
ins(char *name, char *args)
{
	static int ready;
	Opd o[Nopd];
	Ins *in;
	char buf[32];
	int n, size, len;

	if(!ready){
		init();
		ready = 1;
	}
	size = 0;
	in = find(name);
	if(in == nil){
		len = strlen(name);
		if(len > 1 && len < (int)sizeof buf){
			switch(name[len-1]){
			case 'b':	size = 1; break;
			case 'w':	size = 2; break;
			case 'l':	size = 4; break;
			case 'q':	size = 8; break;
			}
			if(size != 0){
				memmove(buf, name, len-1);
				buf[len-1] = 0;
				in = find(buf);
				if(in != nil && !(in->sizes & 1<<size))
					in = nil;
			}
		}
	}
	if(in == nil){
		error("%s: not an instruction this knows", name);
		return;
	}
	typed = name;
	n = 0;
	args = skipsp(args);
	while(*args != 0){
		if(n == Nopd){
			error("%s: too many operands", name);
			return;
		}
		args = operand(args, &o[n]);
		if(o[n].kind == 0)
			return;
		n++;
		args = skipsp(args);
		if(*args == ',')
			args = skipsp(args+1);
		else if(*args != 0){
			error("%s: '%s' after its operands", name, args);
			return;
		}
	}
	in->f(in, size, o, n);
}

static void
nops(uchar *p, vlong n)
{
	/* LLVM's for a generic x86-64: the longest is ten bytes */
	static uchar nop[10][10] = {
		{0x90},
		{0x66, 0x90},
		{0x0f, 0x1f, 0x00},
		{0x0f, 0x1f, 0x40, 0x00},
		{0x0f, 0x1f, 0x44, 0x00, 0x00},
		{0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00},
		{0x0f, 0x1f, 0x80, 0x00, 0x00, 0x00, 0x00},
		{0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00},
		{0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00},
		{0x66, 0x2e, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00},
	};
	int k;

	while(n > 0){
		k = n > 10 ? 10 : n;
		memmove(p, nop[k-1], k);
		p += k;
		n -= k;
	}
}

static vlong
jumpsize(Frag *f)
{
	if(!f->big)
		return 2;
	return f->jop == Jmp ? 5 : 6;
}

static void
jump(Frag *f)
{
	Fix *x;
	int n;

	f->cap = 8;
	f->buf = emalloc(f->cap);
	n = 0;
	if(!f->big){
		f->buf[n++] = f->jop == Jmp ? 0xeb : 0x70 + f->jop;
		x = addfix(f, n, Krel8, 1, 1, &f->target);
	}else{
		if(f->jop == Jmp)
			f->buf[n++] = 0xe9;
		else{
			f->buf[n++] = 0x0f;
			f->buf[n++] = 0x80 + f->jop;
		}
		x = addfix(f, n, Kbranch, 4, 1, &f->target);
	}
	if(x != nil){
		x->pcadj = x->size;
		x->line = f->line;	/* made once laid out: the jump's own line */
	}
	f->len = n + x->size;
}

static void
apply(Fix *x, uchar *p, vlong v)
{
	int i;

	if(x->size < 8){
		if(x->pcrel || x->kind == Kimms || x->kind == Kdisp){
			if(v < -(1LL << (8*x->size-1)) || v >= 1LL << (8*x->size-1))
				error("a value of %lld that doesn't fit in %d signed bytes", v, x->size);
		}else if(v < -(1LL << (8*x->size-1)) || v >= 1LL << 8*x->size)
			error("a value of %lld that doesn't fit in %d bytes", v, x->size);
	}
	for(i = 0; i < x->size; i++)
		p[i] = v >> 8*i;
}

static int
reltype(Fix *x, Sym *s)
{
	if(s == nil)		/* to a number */
		return x->pcrel && x->size == 4 && x->e.spec == Snone ? R_X86_64_PC32 : -1;
	switch(x->e.spec){
	case Splt:
		if(x->kind == Kbranch)
			return R_X86_64_PLT32;
		break;
	case Sgotpcrel:
		if(x->kind == Kpcrel)
			return R_X86_64_GOTPCREL;
		if(x->kind == Kpcrelx)
			return R_X86_64_GOTPCRELX;
		if(x->kind == Kpcrelrx)
			return R_X86_64_REX_GOTPCRELX;
		break;
	case Sgottpoff:
		if(x->kind == Kpcrel || x->kind == Kpcrelx || x->kind == Kpcrelrx)
			return R_X86_64_GOTTPOFF;
		break;
	case Stpoff:
		if(x->pcrel)
			break;
		if(x->size == 4)
			return R_X86_64_TPOFF32;
		if(x->size == 8)
			return R_X86_64_TPOFF64;
		break;
	case Snone:
		goto plain;
	}
	error("%s: a reference of a kind this can't make here", s->name);
	return -1;
plain:
	switch(x->kind){
	case Kdata:
		if(x->pcrel)
			switch(x->size){
			case 1:	return R_X86_64_PC8;
			case 2:	return R_X86_64_PC16;
			case 4:	return R_X86_64_PC32;
			case 8:	return R_X86_64_PC64;
			}
		/* fall through */
	case Kimm:
		switch(x->size){
		case 1:	return R_X86_64_8;
		case 2:	return R_X86_64_16;
		case 4:	return R_X86_64_32;
		case 8:	return R_X86_64_64;
		}
		break;
	case Kimms:
	case Kdisp:
		return R_X86_64_32S;
	case Kpcrel:
	case Kpcrelx:
	case Kpcrelrx:
		return R_X86_64_PC32;
	case Kbranch:
		/* to a symbol and somewhere past it, LLVM's is PC32: a PLT's entry is the symbol's alone */
		return x->e.off != 0 ? R_X86_64_PC32 : R_X86_64_PLT32;
	case Krel8:
		return R_X86_64_PC8;	/* loop's and jrcxz's: a short jump is made long instead */
	}
	error("a value that can't be left to the linker");
	return -1;
}

/* a GOT's or a TLS's relocation names the symbol itself */
static int
withsym(Fix *x)
{
	return x->e.spec != Snone;
}

Arch amd64 = {
	.name = "x86_64",
	.machine = 62,		/* EM_X86_64 */
	.alignpow2 = 0,
	.wordsize = 2,
	.hashcomment = 1,
	.textalign = 4,
	.ins = ins,
	.nops = nops,
	.jumpsize = jumpsize,
	.jump = jump,
	.apply = apply,
	.reltype = reltype,
	.withsym = withsym,
};
