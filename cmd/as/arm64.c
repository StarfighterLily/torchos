/*
 * arm64.c: AArch64's instructions for as (as.h), as GNU and LLVM read
 * them: the destination first, immediates with # or without, memory as
 * [base, offset]. The encodings are Arm's (the Architecture Reference
 * Manual for A-profile, "A64 Instruction Set Encoding"); an alias (mov,
 * cmp, lsl, cset, uxtb...) is made the instruction LLVM's assembler
 * makes of it (AArch64AsmParser.cpp, AArch64InstrInfo.td), and where a
 * value fits more than one form, LLVM's choice is taken: add of a
 * negative number is sub, mov of a number is movz, else movn, else orr,
 * a load's offset its scaled form can't hold is ldur's. Every
 * instruction is four bytes, so nothing is relaxed; a branch to a local
 * label of its own section is settled here. tools/ascheck.py checks
 * every form against clang's.
 */

#include "as.h"

enum {
	/* register classes */
	Cnone,
	Cw,		/* w0... w30, and wzr */
	Cx,		/* x0... x30, and xzr */
	Cwsp,		/* wsp */
	Csp,		/* sp */
	Cb,		/* the floating-point and SIMD registers, by the size used */
	Ch,
	Cs,
	Cd,
	Cq,

	/* operand kinds */
	Oreg	= 1,
	Oimm,		/* a value; or a name, a condition's or a system register's */
	Ofloat,		/* a floating-point number (fmov, fcmp) */
	Omem,
	Oshift,		/* lsl #n... */
	Oext,		/* uxtw #n... */

	/* shifts, and extends, as their fields have them */
	Lsl	= 0,
	Lsr,
	Asr,
	Ror,
	Uxtb	= 0,
	Uxth,
	Uxtw,
	Uxtx,
	Sxtb,
	Sxth,
	Sxtw,
	Sxtx,

	/* the Fix kinds (as.h's Kdata is 0) */
	Kb26	= 1,	/* b */
	Kbl26,		/* bl */
	Kcond19,	/* b.cond, cbz, cbnz */
	Ktb14,		/* tbz, tbnz */
	Klit19,		/* ldr's literal */
	Kadr21,		/* adr */
	Kadrp21,	/* adrp: a page, which only the linker knows */
	Kadd12,		/* add's 12 bits */
	Kldst8,		/* a load's or store's 12 bits, scaled by its size */
	Kldst16,
	Kldst32,
	Kldst64,
	Kldst128,
	Kmovw,		/* movz's, movn's or movk's 16 bits */

	/* ELF's relocations for AArch64 (AAELF64, "Relocation codes") */
	R_AARCH64_ABS64	= 257,
	R_AARCH64_ABS32	= 258,
	R_AARCH64_ABS16	= 259,
	R_AARCH64_PREL64 = 260,
	R_AARCH64_PREL32 = 261,
	R_AARCH64_PREL16 = 262,
	R_AARCH64_MOVW_UABS_G0 = 263,
	R_AARCH64_MOVW_UABS_G0_NC = 264,
	R_AARCH64_MOVW_UABS_G1 = 265,
	R_AARCH64_MOVW_UABS_G1_NC = 266,
	R_AARCH64_MOVW_UABS_G2 = 267,
	R_AARCH64_MOVW_UABS_G2_NC = 268,
	R_AARCH64_MOVW_UABS_G3 = 269,
	R_AARCH64_LD_PREL_LO19 = 273,
	R_AARCH64_ADR_PREL_LO21 = 274,
	R_AARCH64_ADR_PREL_PG_HI21 = 275,
	R_AARCH64_ADD_ABS_LO12_NC = 277,
	R_AARCH64_LDST8_ABS_LO12_NC = 278,
	R_AARCH64_TSTBR14 = 279,
	R_AARCH64_CONDBR19 = 280,
	R_AARCH64_JUMP26 = 282,
	R_AARCH64_CALL26 = 283,
	R_AARCH64_LDST16_ABS_LO12_NC = 284,
	R_AARCH64_LDST32_ABS_LO12_NC = 285,
	R_AARCH64_LDST64_ABS_LO12_NC = 286,
	R_AARCH64_LDST128_ABS_LO12_NC = 299,
	R_AARCH64_ADR_GOT_PAGE = 311,
	R_AARCH64_LD64_GOT_LO12_NC = 312,
	R_AARCH64_TLSIE_ADR_GOTTPREL_PAGE21 = 541,
	R_AARCH64_TLSIE_LD64_GOTTPREL_LO12_NC = 542,
	R_AARCH64_TLSLE_ADD_TPREL_HI12 = 549,
	R_AARCH64_TLSLE_ADD_TPREL_LO12 = 550,
	R_AARCH64_TLSLE_ADD_TPREL_LO12_NC = 551,
	R_AARCH64_TLSLE_LDST8_TPREL_LO12 = 552,	/* and _NC one after; 16, 32, 64 two by two after them */
	R_AARCH64_TLSLE_LDST128_TPREL_LO12 = 570,

	Nopd	= 6,
	Nhash	= 512,
};

typedef struct Opd Opd;
typedef struct Ins Ins;

/* the instruction as the source spelt it, for messages */
static char *typed;

struct Opd {
	int	kind;
	int	cls;		/* Oreg's */
	int	reg;		/* 0 to 31: 31 is sp or zr as cls says */
	char	*text;		/* Oimm's and Ofloat's, as written but for a # */
	int	sh;		/* Oshift's or Oext's kind */
	int	amt;		/* its amount */
	int	hasamt;
	int	base;		/* Omem's base: a register of class Cx or Csp */
	char	*off;		/* Omem's offset's text, or nil */
	int	idx;		/* Omem's index register, or -1 */
	int	icls;
	int	ext;		/* the index's extend (Uxtw, Uxtx for lsl or none...), or -1 */
	int	extamt;
	int	hasextamt;
	int	pre;		/* Omem: written with ! after it */
};

struct Ins {
	char	*name;
	void	(*f)(Ins*, Opd*, int);
	u32	a;		/* the family's: an opcode, its bits */
	int	b;
	int	c;
};

static void
bad(void)
{
	error("%s: operands this can't take", typed);
}

/* the operand's text, cut to lower case where a name is compared */
static void
lower(char *d, char *s, int n)
{
	int i;

	for(i = 0; s[i] && i < n-1; i++)
		d[i] = s[i] >= 'A' && s[i] <= 'Z' ? s[i] - 'A' + 'a' : s[i];
	d[i] = 0;
}

/* n in s, all of s: 0 to max */
static int
regnum(char *s, int max)
{
	int n;

	if(*s < '0' || *s > '9' || (s[0] == '0' && s[1] != 0))
		return -1;
	for(n = 0; *s >= '0' && *s <= '9'; s++){
		n = n*10 + *s - '0';
		if(n > max)
			return -1;
	}
	return *s == 0 ? n : -1;
}

static int
regname(char *s, int *cls, int *num)
{
	static struct {
		char	*name;
		int	cls;
		int	num;
	} named[] = {
		{"wzr", Cw, 31}, {"xzr", Cx, 31}, {"wsp", Cwsp, 31}, {"sp", Csp, 31},
		{"fp", Cx, 29}, {"lr", Cx, 30},
	};
	static char letters[] = "wxbhsdq";
	static int classes[] = {Cw, Cx, Cb, Ch, Cs, Cd, Cq};
	char buf[16];
	char *p;
	uint i;
	int n;

	lower(buf, s, sizeof buf);
	for(i = 0; i < nelem(named); i++)
		if(strcmp(buf, named[i].name) == 0){
			*cls = named[i].cls;
			*num = named[i].num;
			return 1;
		}
	p = strchr(letters, buf[0]);
	if(p == nil || buf[0] == 0)
		return 0;
	i = p - letters;
	n = regnum(buf+1, i < 2 ? 30 : 31);
	if(n < 0)
		return 0;
	*cls = classes[i];
	*num = n;
	return 1;
}

static int
isfloat(char *s)
{
	if(*s == '-' || *s == '+')
		s++;
	if(*s < '0' || *s > '9')
		return 0;
	if(s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
		return 0;
	/* LLVM's lexer reads 0e0 as a number and a name: only 0. starts a floating-point one */
	if(s[0] == '0' && s[1] != '.')
		return 0;
	while(*s >= '0' && *s <= '9')
		s++;
	return *s == '.' || ((*s == 'e' || *s == 'E') && (s[1] == '-' || s[1] == '+' || (s[1] >= '0' && s[1] <= '9')));
}

static char*
trim(char *s)
{
	char *e;

	s = skipsp(s);
	e = s + strlen(s);
	while(e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'))
		*--e = 0;
	return s;
}

/* s cut at the commas outside [ ] into at most max pieces */
static int
split(char *s, char **part, int max)
{
	int n, depth;

	n = 0;
	s = trim(s);
	if(*s == 0)
		return 0;
	part[n++] = s;
	for(depth = 0; *s; s++){
		if(*s == '[')
			depth++;
		else if(*s == ']')
			depth--;
		else if(*s == ',' && depth == 0){
			if(n == max)
				return -1;
			*s = 0;
			part[n++] = s+1;
		}
	}
	for(depth = 0; depth < n; depth++)
		part[depth] = trim(part[depth]);
	return n;
}

/* the expression of s, which must be a number now */
static int
constant(char *s, vlong *v)
{
	Expr e;
	char *t;

	if(*s == '#')
		s = skipsp(s+1);
	t = skipsp(expr(s, &e));
	if(*t != 0){
		error("'%s' after a number", t);
		return 0;
	}
	if(!isconst(&e, v) || e.spec != Snone){
		error("a number expected, not a symbol");
		return 0;
	}
	return 1;
}

static struct {
	char	*name;
	int	kind;
	int	sh;
} shifts[] = {
	{"lsl", Oshift, Lsl}, {"lsr", Oshift, Lsr}, {"asr", Oshift, Asr}, {"ror", Oshift, Ror},
	{"uxtb", Oext, Uxtb}, {"uxth", Oext, Uxth}, {"uxtw", Oext, Uxtw}, {"uxtx", Oext, Uxtx},
	{"sxtb", Oext, Sxtb}, {"sxth", Oext, Sxth}, {"sxtw", Oext, Sxtw}, {"sxtx", Oext, Sxtx},
};

/* lsl #3, uxtw, sxtw #2... or 0 if s is none of them */
static int
shiftop(char *s, Opd *o)
{
	char buf[8];
	vlong v;
	uint i;
	int n;

	for(n = 0; s[n] && s[n] != ' ' && s[n] != '\t' && s[n] != '#' && n < (int)sizeof buf-1; n++)
		;
	if(s[n] != 0 && s[n] != ' ' && s[n] != '\t' && s[n] != '#')
		return 0;
	lower(buf, s, n+1);
	for(i = 0; i < nelem(shifts); i++)
		if(strcmp(buf, shifts[i].name) == 0)
			break;
	if(i == nelem(shifts))
		return 0;
	s = skipsp(s+n);
	if(*s == 0 && shifts[i].kind == Oshift)
		return 0;
	o->kind = shifts[i].kind;
	o->sh = shifts[i].sh;
	if(*s != 0){
		if(!constant(s, &v))
			v = 0;
		if(v < 0 || v > 63){
			error("a shift of %lld", v);
			v = 0;
		}
		o->amt = v;
		o->hasamt = 1;
	}
	return 1;
}

static int
memop(char *s, Opd *o)
{
	char *part[4], *e;
	int n, cls, num;
	Opd t;

	e = strrchr(s, ']');
	if(e == nil){
		error("a [ with no ]");
		return 0;
	}
	*e++ = 0;
	e = skipsp(e);
	if(*e == '!'){
		o->pre = 1;
		e = skipsp(e+1);
	}
	if(*e != 0){
		error("'%s' after a ]", e);
		return 0;
	}
	n = split(s+1, part, 3);
	if(n < 1){
		error("a [ ] with nothing in it, or too much");
		return 0;
	}
	o->kind = Omem;
	o->idx = -1;
	o->ext = -1;
	if(!regname(part[0], &cls, &num) || (cls != Cx && cls != Csp) || (cls == Cx && num == 31)){
		error("%s: not a base", part[0]);
		return 0;
	}
	o->base = num;
	if(n == 1)
		return 1;
	if(regname(part[1], &cls, &num)){
		if(cls != Cx && cls != Cw){
			error("%s: not an index", part[1]);
			return 0;
		}
		o->idx = num;
		o->icls = cls;
		o->ext = Uxtx;		/* lsl's option */
		if(n == 3){
			memset(&t, 0, sizeof t);
			if(!shiftop(part[2], &t) || (t.kind == Oshift && t.sh != Lsl) || (t.kind == Oshift && !t.hasamt)){
				error("%s: not an index's extension", part[2]);
				return 0;
			}
			if(t.kind == Oext){
				if(t.sh == Uxtx){
					error("%s: lsl or sxtx with an index", part[2]);
					return 0;
				}
				o->ext = t.sh;
			}
			o->extamt = t.amt;
			o->hasextamt = t.hasamt;
		}
		return 1;
	}
	if(n == 3){
		error("%s after an offset", part[2]);
		return 0;
	}
	o->off = part[1];
	if(*o->off == '#')
		o->off = skipsp(o->off+1);
	return 1;
}

static int
operand(char *s, Opd *o)
{
	memset(o, 0, sizeof *o);
	o->idx = -1;
	o->ext = -1;
	o->text = s;	/* a register's too: adr's label may be named as one is */
	if(*s == '[')
		return memop(s, o);
	if(regname(s, &o->cls, &o->reg)){
		o->kind = Oreg;
		return 1;
	}
	if(shiftop(s, o))
		return 1;
	if(*s == '#')
		s = skipsp(s+1);
	o->kind = isfloat(s) ? Ofloat : Oimm;
	o->text = s;
	return 1;
}

/* an Oimm's expression */
static int
value(Opd *o, Expr *e)
{
	char *t;

	if(o->kind != Oimm){
		bad();
		return 0;
	}
	t = skipsp(expr(o->text, e));
	if(*t != 0){
		error("'%s' after a value", t);
		return 0;
	}
	return 1;
}

/* an Oimm that must be a number now */
static int
number(Opd *o, vlong *v)
{
	if(o->kind != Oimm){
		bad();
		return 0;
	}
	return constant(o->text, v);
}

/* an Oimm that's a name: a condition's, a system register's */
static char*
name(Opd *o, char *buf, int n)
{
	if(o->kind != Oimm)
		return nil;
	lower(buf, o->text, n);
	return buf;
}

static void
put32(u32 w)
{
	mapsym(Mcode);
	emitle(w, 4);
}

static void
putfix(u32 w, int kind, int pcrel, Expr *e)
{
	Frag *f;

	mapsym(Mcode);
	f = datafrag();
	addfix(f, f->len, kind, 4, pcrel, e);
	emitle(w, 4);
}

/* the register classes */
static int
isr(Opd *o)		/* a general register, zr its 31 */
{
	return o->kind == Oreg && (o->cls == Cw || o->cls == Cx);
}

static int
isrsp(Opd *o)		/* a general register, sp its 31 */
{
	return o->kind == Oreg && (o->cls == Cwsp || o->cls == Csp || ((o->cls == Cw || o->cls == Cx) && o->reg != 31));
}

static int
issp(Opd *o)
{
	return o->kind == Oreg && (o->cls == Cwsp || o->cls == Csp);
}

static int
is64(Opd *o)
{
	return o->cls == Cx || o->cls == Csp;
}

static int
isfp(Opd *o)		/* s or d */
{
	return o->kind == Oreg && (o->cls == Cs || o->cls == Cd);
}

static int
samew(Opd *a, Opd *b)
{
	return is64(a) == is64(b);
}

static u32
sf(Opd *o)
{
	return is64(o) ? 1U<<31 : 0;
}

static Opd
zr(int wide)
{
	Opd o;

	memset(&o, 0, sizeof o);
	o.kind = Oreg;
	o.cls = wide ? Cx : Cw;
	o.reg = 31;
	return o;
}

static char *conds[16] = {
	"eq", "ne", "cs", "cc", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le", "al", "nv",
};

static int
condnum(char *s)
{
	int i;

	if(strcmp(s, "hs") == 0)
		return 2;
	if(strcmp(s, "lo") == 0)
		return 3;
	for(i = 0; i < 16; i++)
		if(strcmp(s, conds[i]) == 0)
			return i;
	return -1;
}

static int
cond(Opd *o)
{
	char buf[8];

	if(name(o, buf, sizeof buf) == nil)
		return -1;
	return condnum(buf);
}

/*
 * a logical instruction's immediate: N, immr and imms (12 bits), or -1
 * where the value isn't a run of ones repeated (LLVM's
 * processLogicalImmediate). For a w register the 32 bits above must be
 * all zero or all one.
 */
static int
logimm(uvlong v, int wide)
{
	uvlong mask, up, nimms;
	int size, i, cto, clo, immr;

	if(!wide){
		up = v >> 32;
		if(up != 0 && up != 0xffffffff)
			return -1;
		v &= 0xffffffff;
	}
	size = wide ? 64 : 32;
	if(v == 0 || (wide && v == ~0ULL) || (!wide && v == 0xffffffff))
		return -1;
	do{
		size /= 2;
		mask = (1ULL << size) - 1;
		if((v & mask) != ((v >> size) & mask)){
			size *= 2;
			break;
		}
	}while(size > 2);
	mask = ~0ULL >> (64 - size);
	v &= mask;
	/* a run of ones, shifted: 0...01...10...0 */
	if(v != 0 && (((v | (v-1)) + 1) & (v | (v-1))) == 0){
		for(i = 0; !(v >> i & 1); i++)
			;
		for(cto = 0; i+cto < 64 && (v >> (i+cto) & 1); cto++)
			;
	}else{
		v |= ~mask;
		up = ~v;
		if(up == 0 || (((up | (up-1)) + 1) & (up | (up-1))) != 0)
			return -1;
		for(clo = 0; clo < 64 && (v >> (63-clo) & 1); clo++)
			;
		i = 64 - clo;
		for(cto = 0; cto < 64 && (v >> cto & 1); cto++)
			;
		cto = clo + cto - (64 - size);
	}
	immr = (size - i) & (size - 1);
	nimms = ~(uvlong)(size - 1) << 1;
	nimms |= cto - 1;
	return (((nimms >> 6) & 1) ^ 1) << 12 | immr << 6 | (nimms & 0x3f);
}

/*
 * add, sub, adds, subs (op 0 or 1, s for the flags): an immediate, an
 * extended register (where sp is one of them), or a shifted register
 */
static void
addsub4(int op, int s, Opd *o, int n)
{
	vlong v, first;
	int sh, opt, amt;
	Expr e;

	if(n < 3 || n > 4)
		goto bad;
	if(o[2].kind == Oimm){
		if(!(s ? isr(&o[0]) : isrsp(&o[0])) || !isrsp(&o[1]) || !samew(&o[0], &o[1]))
			goto bad;
		/* lsl #0 is as if there were no shift: a number whose low 12 bits are zero is still shifted */
		sh = -1;
		if(n == 4){
			if(o[3].kind != Oshift || o[3].sh != Lsl || (o[3].amt != 0 && o[3].amt != 12))
				goto bad;
			if(o[3].amt == 12)
				sh = 12;
		}
		if(!value(&o[2], &e))
			return;
		if(e.spec != Snone){
			/* only add takes a part of an address (LLVM's) */
			if(op != 0 || s)
				goto bad;
			switch(e.spec){
			case Slo12:
			case Stprello12:
			case Stprello12nc:
				break;
			case Stprelhi12:
				sh = 12;
				break;
			default:
				goto bad;
			}
			putfix(sf(&o[0]) | op<<30 | s<<29 | 0x11000000 | (sh == 12)<<22 | o[1].reg<<5 | o[0].reg, Kadd12, 0, &e);
			return;
		}
		if(!isconst(&e, &v)){
			error("%s: a symbol's value needs :lo12: or the like", typed);
			return;
		}
		/* LLVM's getShiftedVal<12>: a number whose low 12 bits are zero is shifted */
		if(sh == 12)
			first = v;
		else if(v != 0 && (vlong)((uvlong)(v >> 12) << 12) == v){
			first = v >> 12;
			sh = 12;
		}else{
			first = v;
			sh = 0;
		}
		if(first < 0 && -first <= 0xfff){
			op ^= 1;
			first = -first;
		}
		if(first < 0 || first > 0xfff){
			error("%s: %lld doesn't fit in 12 bits", typed, v);
			return;
		}
		put32(sf(&o[0]) | op<<30 | s<<29 | 0x11000000 | (sh == 12)<<22 | first<<10 | o[1].reg<<5 | o[0].reg);
		return;
	}
	if(!isr(&o[2]))
		goto bad;
	if((n == 4 && o[3].kind == Oext) || issp(&o[0]) || issp(&o[1]) || (is64(&o[0]) && o[2].cls == Cw && n == 4 && s)){
		/*
		 * the extended register's form. lsl is uxtx of an x, uxtw of a w;
		 * an x is extended only by uxtx or sxtx. LLVM's adds, subs, cmp
		 * and cmn (not add and sub) also take a w for an x by lsl,
		 * uxtx and sxtx (AArch64InstrFormats.td: arith_extended_reg32_i64
		 * where add has arith_extended_reg32to64_i64).
		 */
		if(!(s ? isr(&o[0]) : isrsp(&o[0])) || !isrsp(&o[1]) || !samew(&o[0], &o[1]))
			goto bad;
		if(!is64(&o[0]) && o[2].cls != Cw)
			goto bad;
		/* a w for an x is extended only as it says */
		if(is64(&o[0]) && o[2].cls == Cw && n == 3)
			goto bad;
		opt = o[2].cls == Cx ? Uxtx : Uxtw;
		amt = 0;
		if(n == 4){
			if(o[3].kind == Oshift && o[3].sh != Lsl)
				goto bad;
			if(o[3].kind == Oshift && is64(&o[0]) && o[2].cls == Cw && !s)
				goto bad;
			if(o[3].kind == Oext)
				opt = o[3].sh;
			amt = o[3].amt;
			if(amt > 4)
				goto bad;
		}
		if(is64(&o[0]) && o[2].cls == Cx && (opt & 3) != 3)
			goto bad;
		if(is64(&o[0]) && o[2].cls == Cw && (opt & 3) == 3 && !s)
			goto bad;
		put32(sf(&o[0]) | op<<30 | s<<29 | 0x0b200000 | o[2].reg<<16 | opt<<13 | amt<<10 | o[1].reg<<5 | o[0].reg);
		return;
	}
	if(!isr(&o[0]) || !isr(&o[1]) || !samew(&o[0], &o[1]) || !samew(&o[0], &o[2]))
		goto bad;
	sh = Lsl;
	amt = 0;
	if(n == 4){
		if(o[3].kind != Oshift || o[3].sh == Ror || o[3].amt > (is64(&o[0]) ? 63 : 31))
			goto bad;
		sh = o[3].sh;
		amt = o[3].amt;
	}
	put32(sf(&o[0]) | op<<30 | s<<29 | 0x0b000000 | sh<<22 | o[2].reg<<16 | amt<<10 | o[1].reg<<5 | o[0].reg);
	return;
bad:
	bad();
}

static void
addsub(Ins *in, Opd *o, int n)
{
	addsub4(in->a, in->b, o, n);
}

/* cmp, cmn: subs and adds to zr */
static void
cmp(Ins *in, Opd *o, int n)
{
	Opd t[Nopd];

	if(n < 2 || n > 3 || o[0].kind != Oreg){
		bad();
		return;
	}
	t[0] = zr(is64(&o[0]));
	memmove(t+1, o, n * sizeof o[0]);
	addsub4(in->a, 1, t, n+1);
}

/* neg, negs: sub and subs from zr */
static void
neg(Ins *in, Opd *o, int n)
{
	Opd t[Nopd];

	if(n < 2 || n > 3 || !isr(&o[0]) || !isr(&o[1])){
		bad();
		return;
	}
	t[0] = o[0];
	t[1] = zr(is64(&o[0]));
	memmove(t+2, o+1, (n-1) * sizeof o[0]);
	addsub4(1, in->b, t, n+1);
}

/* and, orr, eor, ands (opc), and bic, orn, eon, bics (inv): an immediate or a shifted register */
static void
logic4(int opc, int inv, Opd *o, int n)
{
	vlong v;
	int imm, amt, sh;

	if(n < 3 || n > 4)
		goto bad;
	if(o[2].kind == Oimm){
		if(n != 3 || !(opc == 3 ? isr(&o[0]) : isrsp(&o[0])) || !isr(&o[1]) || !samew(&o[0], &o[1]))
			goto bad;
		if(!number(&o[2], &v))
			return;
		if(inv)
			v = ~v;
		imm = logimm(v, is64(&o[0]));
		if(imm < 0 || (!is64(&o[0]) && (imm & 1<<12))){
			error("%s: %lld isn't a logical immediate", typed, inv ? ~v : v);
			return;
		}
		put32(sf(&o[0]) | opc<<29 | 0x12000000 | imm<<10 | o[1].reg<<5 | o[0].reg);
		return;
	}
	if(!isr(&o[0]) || !isr(&o[1]) || !isr(&o[2]) || !samew(&o[0], &o[1]) || !samew(&o[0], &o[2]))
		goto bad;
	sh = Lsl;
	amt = 0;
	if(n == 4){
		if(o[3].kind != Oshift || o[3].amt > (is64(&o[0]) ? 63 : 31))
			goto bad;
		sh = o[3].sh;
		amt = o[3].amt;
	}
	put32(sf(&o[0]) | opc<<29 | 0x0a000000 | sh<<22 | inv<<21 | o[2].reg<<16 | amt<<10 | o[1].reg<<5 | o[0].reg);
	return;
bad:
	bad();
}

static void
logic(Ins *in, Opd *o, int n)
{
	logic4(in->a, in->b, o, n);
}

/* tst: ands to zr */
static void
tst(Ins *in, Opd *o, int n)
{
	Opd t[Nopd];

	USED(in);
	if(n < 2 || n > 3 || o[0].kind != Oreg){
		bad();
		return;
	}
	t[0] = zr(is64(&o[0]));
	memmove(t+1, o, n * sizeof o[0]);
	logic4(3, 0, t, n+1);
}

/* mvn: orn from zr */
static void
mvn(Ins *in, Opd *o, int n)
{
	Opd t[Nopd];

	USED(in);
	if(n < 2 || n > 3 || !isr(&o[0]) || !isr(&o[1])){
		bad();
		return;
	}
	t[0] = o[0];
	t[1] = zr(is64(&o[0]));
	memmove(t+2, o+1, (n-1) * sizeof o[0]);
	logic4(1, 1, t, n+1);
}

/* the 16 bits of v movz could make at shift sh, or -1 (LLVM's isMOVZMovAlias) */
static int
movzable(uvlong v, int sh, int wide)
{
	if(!wide)
		v &= 0xffffffff;
	if(v == 0 && sh != 0)
		return 0;
	return (v & ~(0xffffULL << sh)) == 0;
}

static void
movimm(Opd *d, vlong v)
{
	int wide, sh, imm;
	uvlong u;

	wide = is64(d);
	if(isr(d)){
		for(sh = 0; sh < (wide ? 64 : 32); sh += 16)
			if(movzable(v, sh, wide)){
				u = wide ? (uvlong)v : (uvlong)v & 0xffffffff;
				put32(sf(d) | 0x52800000 | (sh/16)<<21 | ((u >> sh) & 0xffff)<<5 | d->reg);
				return;
			}
		u = ~(uvlong)v;
		if(!wide)
			u &= 0xffffffff;
		for(sh = 0; sh < (wide ? 64 : 32); sh += 16)
			if(movzable(u, sh, wide)){
				put32(sf(d) | 0x12800000 | (sh/16)<<21 | ((u >> sh) & 0xffff)<<5 | d->reg);
				return;
			}
	}
	imm = logimm(v, wide);
	if(imm < 0 || (!wide && (imm & 1<<12)) || (isr(d) && d->reg == 31)){
		error("%s: %lld can't be made by one instruction", typed, v);
		return;
	}
	put32(sf(d) | 1<<29 | 0x12000000 | imm<<10 | 31<<5 | d->reg);
}

/* mov: a register (orr, or add where sp is one), or a number (movz, movn, orr) */
static void
mov(Ins *in, Opd *o, int n)
{
	vlong v;

	USED(in);
	if(n != 2)
		goto bad;
	if(o[1].kind == Oimm){
		if(!isrsp(&o[0]) && !isr(&o[0]))
			goto bad;
		if(!number(&o[1], &v))
			return;
		movimm(&o[0], v);
		return;
	}
	if(issp(&o[0]) || issp(&o[1])){
		if(!isrsp(&o[0]) || !isrsp(&o[1]) || !samew(&o[0], &o[1]))
			goto bad;
		put32(sf(&o[0]) | 0x11000000 | o[1].reg<<5 | o[0].reg);
		return;
	}
	if(!isr(&o[0]) || !isr(&o[1]))
		goto bad;
	if(!samew(&o[0], &o[1])){
		error("%s: registers of %d and %d bytes", typed, is64(&o[0]) ? 8 : 4, is64(&o[1]) ? 8 : 4);
		return;
	}
	put32(sf(&o[0]) | 0x2a0003e0 | o[1].reg<<16 | o[0].reg);
	return;
bad:
	bad();
}

/* movz, movn, movk (in->a): 16 bits at a shift, or an address's part by :abs_g1: or the like */
static void
movw(Ins *in, Opd *o, int n)
{
	Expr e;
	vlong v;
	int hw;

	if(n < 2 || n > 3 || !isr(&o[0]) || o[1].kind != Oimm)
		goto bad;
	hw = 0;
	if(n == 3){
		if(o[2].kind != Oshift || o[2].sh != Lsl || o[2].amt % 16 != 0 || o[2].amt >= (is64(&o[0]) ? 64 : 32))
			goto bad;
		hw = o[2].amt / 16;
	}
	if(!value(&o[1], &e))
		return;
	if(e.spec != Snone){
		if(n == 3)
			goto bad;
		switch(e.spec){
		case Sabsg0: case Sabsg0nc: hw = 0; break;
		case Sabsg1: case Sabsg1nc: hw = 1; break;
		case Sabsg2: case Sabsg2nc: hw = 2; break;
		case Sabsg3: hw = 3; break;
		default: goto bad;
		}
		if(hw >= 2 && !is64(&o[0]))
			goto bad;
		putfix(sf(&o[0]) | in->a | hw<<21 | o[0].reg, Kmovw, 0, &e);
		return;
	}
	if(!isconst(&e, &v)){
		error("%s: a symbol's value needs :abs_g0: or the like", typed);
		return;
	}
	if(v < 0 || v > 0xffff){
		error("%s: %lld doesn't fit in 16 bits", typed, v);
		return;
	}
	put32(sf(&o[0]) | in->a | hw<<21 | v<<5 | o[0].reg);
	return;
bad:
	bad();
}

static void
bitfield(u32 opc, Opd *d, Opd *s, int immr, int imms)
{
	put32(sf(d) | opc<<29 | 0x13000000 | (is64(d) ? 1<<22 : 0) | immr<<16 | imms<<10 | s->reg<<5 | d->reg);
}

/* lsl, lsr, asr, ror (in->a): by a register (lslv...), or a number (ubfm, sbfm, extr) */
static void
shift(Ins *in, Opd *o, int n)
{
	vlong v;
	int w;

	if(n != 3 || !isr(&o[0]) || !isr(&o[1]) || !samew(&o[0], &o[1]))
		goto bad;
	if(o[2].kind == Oreg){
		if(!isr(&o[2]) || !samew(&o[0], &o[2]))
			goto bad;
		put32(sf(&o[0]) | 0x1ac02000 | o[2].reg<<16 | in->a<<10 | o[1].reg<<5 | o[0].reg);
		return;
	}
	if(!number(&o[2], &v))
		return;
	w = is64(&o[0]) ? 64 : 32;
	if(v < 0 || v >= w){
		error("%s: a shift of %lld", typed, v);
		return;
	}
	switch(in->a){
	case Lsl:
		bitfield(2, &o[0], &o[1], (w - v) % w, w - 1 - v);
		break;
	case Lsr:
		bitfield(2, &o[0], &o[1], v, w - 1);
		break;
	case Asr:
		bitfield(0, &o[0], &o[1], v, w - 1);
		break;
	case Ror:
		put32(sf(&o[0]) | 0x13800000 | (w == 64 ? 1<<22 : 0) | o[1].reg<<16 | v<<10 | o[1].reg<<5 | o[0].reg);
		break;
	}
	return;
bad:
	bad();
}

/* sbfm, bfm, ubfm (in->a, the opc): their two numbers as they are */
static void
bfm(Ins *in, Opd *o, int n)
{
	vlong r, s;
	int w;

	if(n != 4 || !isr(&o[0]) || !isr(&o[1]) || !samew(&o[0], &o[1]))
		goto bad;
	if(!number(&o[2], &r) || !number(&o[3], &s))
		return;
	w = is64(&o[0]) ? 64 : 32;
	if(r < 0 || r >= w || s < 0 || s >= w)
		goto bad;
	bitfield(in->a, &o[0], &o[1], r, s);
	return;
bad:
	bad();
}

/*
 * ubfx, sbfx, bfxil (in->b 0), ubfiz, sbfiz, bfi (in->b 1): a field,
 * its lowest bit and its width
 */
static void
bfield(Ins *in, Opd *o, int n)
{
	vlong lsb, wd;
	int w;

	if(n != 4 || !isr(&o[0]) || !isr(&o[1]) || !samew(&o[0], &o[1]))
		goto bad;
	if(!number(&o[2], &lsb) || !number(&o[3], &wd))
		return;
	w = is64(&o[0]) ? 64 : 32;
	if(lsb < 0 || lsb >= w || wd < 1 || wd > w - lsb)
		goto bad;
	if(in->b)
		bitfield(in->a, &o[0], &o[1], (w - lsb) % w, wd - 1);
	else
		bitfield(in->a, &o[0], &o[1], lsb, lsb + wd - 1);
	return;
bad:
	bad();
}

/*
 * sxtb, sxth, sxtw, uxtb, uxth, uxtw (in->a the opc, in->b the top bit):
 * the source a w register, or for a signed one or uxtw into an x an x
 * too. LLVM makes uxtb and uxth into an x register the w one's, and uxtw
 * ubfm's.
 */
static void
extend(Ins *in, Opd *o, int n)
{
	Opd d;

	if(n != 2 || !isr(&o[0]) || !isr(&o[1]) || (o[1].cls != Cw && ((in->a != 0 && in->b != 31) || o[0].cls != Cx)))
		goto bad;
	d = o[0];
	if(in->b == 31 && d.cls != Cx)
		goto bad;
	if(in->a == 2 && in->b != 31)
		d.cls = Cw;
	bitfield(in->a, &d, &o[1], 0, in->b);
	return;
bad:
	bad();
}

/* extr */
static void
extr(Ins *in, Opd *o, int n)
{
	vlong v;

	USED(in);
	if(n != 4 || !isr(&o[0]) || !isr(&o[1]) || !isr(&o[2]) || !samew(&o[0], &o[1]) || !samew(&o[0], &o[2])){
		bad();
		return;
	}
	if(!number(&o[3], &v))
		return;
	if(v < 0 || v >= (is64(&o[0]) ? 64 : 32)){
		bad();
		return;
	}
	put32(sf(&o[0]) | 0x13800000 | (is64(&o[0]) ? 1<<22 : 0) | o[2].reg<<16 | v<<10 | o[1].reg<<5 | o[0].reg);
}

/* udiv, sdiv, lslv..., adc, sbc...: three registers of one size, in->a the rest */
static void
rrr(Ins *in, Opd *o, int n)
{
	if(n != 3 || !isr(&o[0]) || !isr(&o[1]) || !isr(&o[2]) || !samew(&o[0], &o[1]) || !samew(&o[0], &o[2])){
		bad();
		return;
	}
	put32(sf(&o[0]) | in->a | o[2].reg<<16 | o[1].reg<<5 | o[0].reg);
}

/* ngc, ngcs: sbc and sbcs from zr */
static void
ngc(Ins *in, Opd *o, int n)
{
	if(n != 2 || !isr(&o[0]) || !isr(&o[1]) || !samew(&o[0], &o[1])){
		bad();
		return;
	}
	put32(sf(&o[0]) | in->a | o[1].reg<<16 | 31<<5 | o[0].reg);
}

/* rbit, rev16, rev, clz, cls: in->a, in->b the 64-bit opcode (-1 for none), in->c the 32-bit one */
static void
rr(Ins *in, Opd *o, int n)
{
	int op;

	if(n != 2 || !isr(&o[0]) || !isr(&o[1]) || !samew(&o[0], &o[1])){
		bad();
		return;
	}
	op = is64(&o[0]) ? in->b : in->c;
	if(op < 0){
		bad();
		return;
	}
	put32(sf(&o[0]) | 0x5ac00000 | op<<10 | o[1].reg<<5 | o[0].reg);
}

/* madd, msub (4), mul, mneg (3, ra zr): in->a */
static void
madd(Ins *in, Opd *o, int n)
{
	int ra;

	if(n != in->b || !isr(&o[0]) || !isr(&o[1]) || !isr(&o[2]) || !samew(&o[0], &o[1]) || !samew(&o[0], &o[2]))
		goto bad;
	ra = 31;
	if(n == 4){
		if(!isr(&o[3]) || !samew(&o[0], &o[3]))
			goto bad;
		ra = o[3].reg;
	}
	put32(sf(&o[0]) | in->a | o[2].reg<<16 | ra<<10 | o[1].reg<<5 | o[0].reg);
	return;
bad:
	bad();
}

/* smaddl, umsubl... (4), smull, umnegl... (3): an x made of two w; smulh, umulh three x */
static void
maddl(Ins *in, Opd *o, int n)
{
	int ra, src;

	src = in->c ? Cx : Cw;
	if(n != in->b || !isr(&o[0]) || o[0].cls != Cx || !isr(&o[1]) || o[1].cls != src || !isr(&o[2]) || o[2].cls != src)
		goto bad;
	ra = 31;
	if(n == 4){
		if(!isr(&o[3]) || o[3].cls != Cx)
			goto bad;
		ra = o[3].reg;
	}
	put32(in->a | o[2].reg<<16 | ra<<10 | o[1].reg<<5 | o[0].reg);
	return;
bad:
	bad();
}

/* csel, csinc, csinv, csneg (in->a) */
static void
csel(Ins *in, Opd *o, int n)
{
	int c;

	if(n != 4 || !isr(&o[0]) || !isr(&o[1]) || !isr(&o[2]) || !samew(&o[0], &o[1]) || !samew(&o[0], &o[2])
	|| (c = cond(&o[3])) < 0){
		bad();
		return;
	}
	put32(sf(&o[0]) | in->a | o[2].reg<<16 | c<<12 | o[1].reg<<5 | o[0].reg);
}

/* cset, csetm (in->a csinc, csinv): from zr, the condition inverted */
static void
cset(Ins *in, Opd *o, int n)
{
	int c;

	if(n != 2 || !isr(&o[0]) || (c = cond(&o[1])) < 0 || c >= 14){
		bad();
		return;
	}
	put32(sf(&o[0]) | in->a | 31<<16 | (c^1)<<12 | 31<<5 | o[0].reg);
}

/* cinc, cinv, cneg (in->a csinc, csinv, csneg): the register twice, the condition inverted */
static void
cinc(Ins *in, Opd *o, int n)
{
	int c;

	if(n != 3 || !isr(&o[0]) || !isr(&o[1]) || !samew(&o[0], &o[1]) || (c = cond(&o[2])) < 0 || c >= 14){
		bad();
		return;
	}
	put32(sf(&o[0]) | in->a | o[1].reg<<16 | (c^1)<<12 | o[1].reg<<5 | o[0].reg);
}

/* ccmp, ccmn (in->a): a register or five bits, the flags to set if the condition fails, the condition */
static void
ccmp(Ins *in, Opd *o, int n)
{
	vlong nzcv, v;
	int c;

	if(n != 4 || !isr(&o[0]) || (c = cond(&o[3])) < 0)
		goto bad;
	if(!number(&o[2], &nzcv))
		return;
	if(nzcv < 0 || nzcv > 15)
		goto bad;
	if(o[1].kind == Oreg){
		if(!isr(&o[1]) || !samew(&o[0], &o[1]))
			goto bad;
		put32(sf(&o[0]) | in->a | o[1].reg<<16 | c<<12 | o[0].reg<<5 | nzcv);
		return;
	}
	if(!number(&o[1], &v))
		return;
	if(v < 0 || v > 31)
		goto bad;
	put32(sf(&o[0]) | in->a | v<<16 | c<<12 | 1<<11 | o[0].reg<<5 | nzcv);
	return;
bad:
	bad();
}

static u32	field(vlong, int, int, int);

/*
 * where a branch goes: a symbol and a number, settled here or by the
 * linker; or a number alone, the distance from the branch (b #8)
 */
static void
branchto(u32 w, int kind, Opd *o)
{
	Expr e;
	vlong v;
	u32 f;

	if(!value(o, &e))
		return;
	if(e.spec != Snone){
		bad();
		return;
	}
	if(!isconst(&e, &v)){
		putfix(w, kind, 1, &e);
		return;
	}
	switch(kind){
	case Kb26:
	case Kbl26:
		f = field(v, 26, 0, 2);
		break;
	case Kadr21:
		f = field(v, 21, 0, 0);
		f = (f & 3)<<29 | (f >> 2 & 0x7ffff)<<5;
		break;
	case Kadrp21:
		f = field(v, 21, 0, 12);
		f = (f & 3)<<29 | (f >> 2 & 0x7ffff)<<5;
		break;
	case Ktb14:
		f = field(v, 14, 5, 2);
		break;
	default:
		f = field(v, 19, 5, 2);
		break;
	}
	put32(w | f);
}

/* b, bl */
static void
branch(Ins *in, Opd *o, int n)
{
	if(n != 1){
		bad();
		return;
	}
	branchto(in->a, in->b, &o[0]);
}

static void
bcond(int c, Opd *o, int n)
{
	if(n != 1){
		bad();
		return;
	}
	branchto(0x54000000 | c, Kcond19, &o[0]);
}

/* cbz, cbnz (in->a) */
static void
cbz(Ins *in, Opd *o, int n)
{
	if(n != 2 || !isr(&o[0])){
		bad();
		return;
	}
	branchto(sf(&o[0]) | in->a | o[0].reg, Kcond19, &o[1]);
}

/* tbz, tbnz (in->a): the bit's number says the register's size */
static void
tbz(Ins *in, Opd *o, int n)
{
	vlong b;

	if(n != 3 || !isr(&o[0])){
		bad();
		return;
	}
	if(!number(&o[1], &b))
		return;
	if(b < 0 || b >= (is64(&o[0]) ? 64 : 32)){
		bad();
		return;
	}
	branchto((b >> 5)<<31 | in->a | (b & 31)<<19 | o[0].reg, Ktb14, &o[2]);
}

/* br, blr, ret (in->a; ret's register x30 if none) */
static void
breg(Ins *in, Opd *o, int n)
{
	int r;

	r = 30;
	if(n == 1 && isr(&o[0]) && o[0].cls == Cx)
		r = o[0].reg;
	else if(n != 0 || in->b == 0){
		bad();
		return;
	}
	put32(in->a | r<<5);
}

/* adr, adrp (in->a) */
static void
adr(Ins *in, Opd *o, int n)
{
	Expr e;
	vlong v;

	if(n != 2 || !isr(&o[0]) || o[0].cls != Cx){
		bad();
		return;
	}
	/* a label named as a register is (musl's B1) is the label: LLVM's adr and adrp look for one first */
	if(o[1].kind == Oreg)
		o[1].kind = Oimm;
	if(!value(&o[1], &e))
		return;
	if(in->b == Kadr21 ? e.spec != Snone : (e.spec != Snone && e.spec != Sgot && e.spec != Sgottprel)){
		bad();
		return;
	}
	if(e.spec == Snone && isconst(&e, &v)){
		branchto(in->a | o[0].reg, in->b, &o[1]);
		return;
	}
	putfix(in->a | o[0].reg, in->b, in->b == Kadr21, &e);
}

enum {
	/* a load's or store's kind (Ins.a) */
	Ldr,
	Str,
	Ldrb,
	Strb,
	Ldrh,
	Strh,
	Ldrsb,
	Ldrsh,
	Ldrsw,
	Prfm,
};

/* the size (as a power of two), V and opc a load or store of register r has, or -1 */
static int
ldstbits(int kind, Opd *r, int *size, int *v, int *opc)
{
	*v = 0;
	if(r->kind != Oreg)
		return -1;
	switch(kind){
	case Ldr:
	case Str:
		*opc = kind == Ldr;
		switch(r->cls){
		case Cw:	*size = 2; break;
		case Cx:	*size = 3; break;
		case Cb:	*size = 0; *v = 1; break;
		case Ch:	*size = 1; *v = 1; break;
		case Cs:	*size = 2; *v = 1; break;
		case Cd:	*size = 3; *v = 1; break;
		case Cq:	*size = 4; *v = 1; *opc += 2; break;
		default:	return -1;
		}
		return 0;
	case Ldrb:
	case Strb:
	case Ldrh:
	case Strh:
		if(r->cls != Cw)
			return -1;
		*size = kind <= Strb ? 0 : 1;
		*opc = kind == Ldrb || kind == Ldrh;
		return 0;
	case Ldrsb:
	case Ldrsh:
		if(r->cls != Cw && r->cls != Cx)
			return -1;
		*size = kind == Ldrsb ? 0 : 1;
		*opc = r->cls == Cw ? 3 : 2;
		return 0;
	case Ldrsw:
		if(r->cls != Cx)
			return -1;
		*size = 2;
		*opc = 2;
		return 0;
	}
	return -1;
}

/* a general register that is the base of a load's or store's writeback, which LLVM refuses (unpredictable) */
static int
overlaps(Opd *r, int base)
{
	return isr(r) && r->reg == base && base != 31;
}

/*
 * ldr w or x, =value: a number a movz makes is that mov (LLVM's
 * AArch64AsmParser: sixteen bits, shifted past what's zeros sixteen at
 * a time, by no more than the register has); anything else is loaded
 * from its section's constant pool (as.c's pooled), 4 bytes for w, 8 for
 * x. ldr s, d or q (fp, its literal load), =value: as a w register's,
 * 4 bytes whatever the register's size, and refused where a w's would be
 * a mov, as LLVM has it
 */
static void
ldrpool(Opd *r, u32 fp, char *s)
{
	Expr e, at;
	vlong v;
	uvlong u;
	int x, sh;
	char *t;

	t = skipsp(poolexpr(s, &e));
	if(*t != 0){
		error("'%s' after a value", t);
		return;
	}
	x = r->cls == Cx;
	if(isconst(&e, &v) && e.spec == Snone){
		if(!x && (v < -0x80000000LL || v > 0xffffffffLL)){
			error("%s: %lld is too large for the register", typed, v);
			return;
		}
		u = v;
		for(sh = 0; u > 0xffff && (u & 0xffff) == 0; sh += 16)
			u >>= 16;
		if(sh <= (x ? 48 : 16) && u <= 0xffff){
			if(fp)
				bad();
			else
				put32((x ? 0xd2800000 : 0x52800000) | (u32)(sh/16)<<21 | (u32)u<<5 | r->reg);
			return;
		}
	}
	memset(&at, 0, sizeof at);
	at.add = pooled(&e, x ? 8 : 4);
	putfix(fp ? fp | r->reg : (x ? 0x58000000 : 0x18000000) | r->reg, Klit19, 1, &at);
}

/*
 * ldr, str and the rest (in->a), the unscaled ones (in->b 1: ldur...):
 * [base, #n] scaled if it fits, else unscaled; [base, #n]!; [base], #n;
 * [base, index...]; ldr's literal, a label within a megabyte; and ldr's =value
 */
static void
ldst(Ins *in, Opd *o, int n)
{
	int size, v, opc, s;
	u32 w;
	vlong off;
	Expr e;
	Opd *m;
	char *t;

	if(n < 2 || n > 3 || ldstbits(in->a, &o[0], &size, &v, &opc) < 0)
		goto bad;
	if(o[1].kind == Oimm && o[1].text[0] == '='){
		if(n != 2 || in->b || in->a != Ldr || (!v && o[0].cls != Cw && o[0].cls != Cx) || (v && size < 2))
			goto bad;
		ldrpool(&o[0], v ? 0x1c000000 | (u32)(size - 2)<<30 : 0, skipsp(o[1].text+1));
		return;
	}
	if(o[1].kind == Oimm){
		/* the literal: ldr of w, x, s, d, q, and ldrsw */
		if(n != 2 || in->b || (in->a != Ldr && in->a != Ldrsw) || size == 0 || size == 1)
			goto bad;
		if(in->a == Ldrsw)
			w = 0x98000000;
		else if(v)
			w = 0x1c000000 | (u32)(size - 2)<<30;
		else
			w = 0x18000000 | (u32)(size - 2)<<30;
		branchto(w | o[0].reg, Klit19, &o[1]);
		return;
	}
	if(o[1].kind != Omem)
		goto bad;
	m = &o[1];
	/* size 4 (q) is size 0 with opc's top bit */
	w = 0x38000000 | (u32)(size & 3)<<30 | v<<26 | opc<<22 | m->base<<5 | o[0].reg;
	if(n == 3){
		/* post-indexed */
		if(in->b || m->pre || m->off != nil || m->idx >= 0)
			goto bad;
		if(!number(&o[2], &off))
			return;
		if(off < -256 || off > 255 || overlaps(&o[0], m->base))
			goto bad;
		put32(w | (off & 0x1ff)<<12 | 1<<10);
		return;
	}
	if(m->idx >= 0){
		if(in->b || m->pre)
			goto bad;
		if(m->icls == Cx ? (m->ext != Uxtx && m->ext != Sxtx) : (m->ext != Uxtw && m->ext != Sxtw))
			goto bad;
		/* S says the index is scaled: an amount of the size's, written (a byte's #0 is) */
		if(m->hasextamt && m->extamt != 0 && m->extamt != size)
			goto bad;
		s = m->hasextamt && m->extamt == size;
		put32(w | 1<<21 | m->idx<<16 | m->ext<<13 | s<<12 | 2<<10);
		return;
	}
	off = 0;
	if(m->off != nil){
		t = skipsp(expr(m->off, &e));
		if(*t != 0){
			error("'%s' after an offset", t);
			return;
		}
		if(e.spec != Snone){
			if(m->pre || in->b)
				goto bad;
			switch(e.spec){
			case Slo12:
			case Stprello12:
			case Stprello12nc:
				break;
			case Sgotlo12:
			case Sgottprello12:
				if(size != 3)
					goto bad;
				break;
			default:
				goto bad;
			}
			putfix(w | 1<<24, Kldst8 + size, 0, &e);
			return;
		}
		if(!isconst(&e, &off)){
			error("%s: a symbol's offset needs :lo12: or the like", typed);
			return;
		}
	}
	if(m->pre){
		if(in->b || off < -256 || off > 255 || overlaps(&o[0], m->base))
			goto bad;
		put32(w | (off & 0x1ff)<<12 | 3<<10);
		return;
	}
	if(!in->b && off >= 0 && (off & ((1<<size)-1)) == 0 && (off >> size) < 4096){
		put32(w | 1<<24 | (off >> size)<<10);
		return;
	}
	if(off >= -256 && off <= 255){
		put32(w | (off & 0x1ff)<<12);
		return;
	}
	error("%s: an offset of %lld that doesn't fit", typed, off);
	return;
bad:
	bad();
}

/* ldp, stp, ldpsw, ldnp, stnp (in->a the opcode's L and no-allocate bits, in->b: 1 ldpsw, 2 the nontemporal ones) */
static void
ldp(Ins *in, Opd *o, int n)
{
	int size, opc, v, type, same, wb;
	vlong off;
	Opd *m;

	if(n < 3 || n > 4 || o[0].kind != Oreg || o[1].kind != Oreg || o[0].cls != o[1].cls || o[2].kind != Omem)
		goto bad;
	v = 0;
	switch(o[0].cls){
	case Cw:	opc = 0; size = 2; break;
	case Cx:	opc = 2; size = 3; break;
	case Cs:	opc = 0; size = 2; v = 1; break;
	case Cd:	opc = 1; size = 3; v = 1; break;
	case Cq:	opc = 2; size = 4; v = 1; break;
	default:	goto bad;
	}
	if(in->b == 1){
		if(o[0].cls != Cx)
			goto bad;
		opc = 1;
		size = 2;
	}
	m = &o[2];
	if(m->idx >= 0)
		goto bad;
	off = 0;
	if(m->off != nil && !constant(m->off, &off))
		return;
	if(n == 4){
		if(m->pre || m->off != nil || in->b == 2)
			goto bad;
		if(!number(&o[3], &off))
			return;
		type = 1;
	}else if(m->pre){
		if(in->b == 2)
			goto bad;
		type = 3;
	}else
		type = in->b == 2 ? 0 : 2;
	if((off & ((1<<size)-1)) != 0 || (off >> size) < -64 || (off >> size) > 63)
		goto bad;
	/*
	 * what LLVM refuses as unpredictable (validateInstruction): a pair's
	 * writeback to one of its registers, and a load of one register twice,
	 * each where LLVM looks for it: not ldp's or ldpsw's pre-indexed twice,
	 * not ldpsw's post-indexed writeback, not the nontemporal ones at all
	 */
	if(in->b != 2){
		same = o[0].reg == o[1].reg;
		wb = !v && (type == 1 || type == 3) && (overlaps(&o[0], m->base) || overlaps(&o[1], m->base));
		if(in->a == 0 && wb)
			goto bad;
		if(in->a != 0 && wb && !(in->b == 1 && type == 1))
			goto bad;
		if(in->a != 0 && same && (type == 2 || v || (in->b == 1 && type == 1)))
			goto bad;
	}
	put32((u32)opc<<30 | 0x28000000 | v<<26 | type<<23 | in->a | ((off >> size) & 0x7f)<<15 | o[1].reg<<10 | m->base<<5 | o[0].reg);
	return;
bad:
	bad();
}

/* the exclusive and acquire-release loads and stores: in->a, in->b 1 for a status register first, in->c the size (-1 by the register) */
static void
ldx(Ins *in, Opd *o, int n)
{
	Opd *t, *m;
	int size, rs;

	rs = 31;
	t = &o[0];
	if(in->b){
		if(n != 3 || !isr(&o[0]) || o[0].cls != Cw)
			goto bad;
		rs = o[0].reg;
		t = &o[1];
	}else if(n != 2)
		goto bad;
	m = t + 1;
	if(!isr(t) || m->kind != Omem || m->idx >= 0 || m->pre)
		goto bad;
	if(m->off != nil){
		vlong off;

		if(!constant(m->off, &off))
			return;
		if(off != 0)
			goto bad;
	}
	size = in->c;
	if(size < 0)
		size = t->cls == Cx ? 3 : 2;
	else if(t->cls != Cw)
		goto bad;
	/* LLVM refuses a status register that's also the value or the base (unpredictable) */
	if(in->b && (rs == t->reg || (rs == m->base && m->base != 31)))
		goto bad;
	put32((u32)size<<30 | in->a | rs<<16 | m->base<<5 | t->reg);
	return;
bad:
	bad();
}

/* the floating point's type field: s 0, d 1 */
static int
ftype(Opd *o)
{
	return o->cls == Cd;
}

/* fadd, fmul...: three of one type (in->a) */
static void
fp3(Ins *in, Opd *o, int n)
{
	if(n != 3 || !isfp(&o[0]) || o[1].cls != o[0].cls || o[2].cls != o[0].cls || o[1].kind != Oreg || o[2].kind != Oreg){
		bad();
		return;
	}
	put32(0x1e200800 | ftype(&o[0])<<22 | o[2].reg<<16 | in->a<<12 | o[1].reg<<5 | o[0].reg);
}

/* fabs, fneg, fsqrt, frint... (in->a): two of one type */
static void
fp2(Ins *in, Opd *o, int n)
{
	if(n != 2 || !isfp(&o[0]) || o[1].kind != Oreg || o[1].cls != o[0].cls){
		bad();
		return;
	}
	put32(0x1e204000 | ftype(&o[0])<<22 | in->a<<15 | o[1].reg<<5 | o[0].reg);
}

/* fmadd, fmsub, fnmadd, fnmsub (in->a) */
static void
fp4(Ins *in, Opd *o, int n)
{
	int i;

	if(n != 4 || !isfp(&o[0]))
		goto bad;
	for(i = 1; i < 4; i++)
		if(o[i].kind != Oreg || o[i].cls != o[0].cls)
			goto bad;
	put32(in->a | ftype(&o[0])<<22 | o[2].reg<<16 | o[3].reg<<10 | o[1].reg<<5 | o[0].reg);
	return;
bad:
	bad();
}

/* a decimal number as a fraction: its digits and the power of ten under them */
static int
decimal(char *s, int *neg, uvlong *m, int *k)
{
	int e, eneg, any;

	*neg = 0;
	*m = 0;
	*k = 0;
	any = 0;
	if(*s == '-' || *s == '+')
		*neg = *s++ == '-';
	for(; *s >= '0' && *s <= '9'; s++, any = 1){
		if(*m > 100000000000000ULL)
			return 0;
		*m = *m*10 + *s - '0';
	}
	if(*s == '.')
		for(s++; *s >= '0' && *s <= '9'; s++, any = 1){
			if(*m > 100000000000000ULL)
				return 0;
			*m = *m*10 + *s - '0';
			(*k)++;
		}
	if(!any)
		return 0;
	if(*s == 'e' || *s == 'E'){
		s++;
		eneg = 0;
		if(*s == '-' || *s == '+')
			eneg = *s++ == '-';
		for(e = 0; *s >= '0' && *s <= '9'; s++)
			if((e = e*10 + *s - '0') > 40)
				return 0;
		*k += eneg ? e : -e;
	}
	while(*k < 0){
		if(*m > 1000000000000000ULL)
			return 0;
		*m *= 10;
		(*k)++;
	}
	return *skipsp(s) == 0;
}

/*
 * fmov's 8 bits for a number, or -1: ±(16+f)/16 × 2^r, f 0 to 15 and r
 * -3 to 4 (the Arm ARM's VFPExpandImm), found by trying each
 */
static int
fpimm(char *s)
{
	int neg, k, f, r, i;
	uvlong m, a, b;

	if(!decimal(s, &neg, &m, &k) || k > 12)
		return -1;
	for(r = -3; r <= 4; r++)
		for(f = 0; f < 16; f++){
			/* m / 10^k == (16+f) * 2^(r+3) / 128 */
			a = m * 128;
			b = (uvlong)(16+f) << (r+3);
			for(i = 0; i < k; i++)
				b *= 10;
			if(a == b)
				return neg<<7 | (r >= 1 ? 0 : 1)<<6 | ((r >= 1 ? r-1 : r+3) & 3)<<4 | f;
		}
	return -1;
}

/* fmov: two of one type, a general register to one of its size and back, or a number */
static void
fmov(Ins *in, Opd *o, int n)
{
	int imm, neg, k;
	vlong v;
	uvlong m;

	USED(in);
	if(n != 2 || o[0].kind != Oreg)
		goto bad;
	if(isfp(&o[0]) && (o[1].kind == Ofloat || o[1].kind == Oimm)){
		/* LLVM's: a hex number is the 8 bits themselves; zero is zr's */
		if(o[1].kind == Oimm && o[1].text[0] == '0' && (o[1].text[1] == 'x' || o[1].text[1] == 'X')){
			if(!number(&o[1], &v))
				return;
			if(v < 0 || v > 255)
				goto bad;
			put32(0x1e201000 | ftype(&o[0])<<22 | v<<13 | o[0].reg);
			return;
		}
		if(o[1].kind == Oimm && !number(&o[1], &v))
			return;
		if(decimal(o[1].text, &neg, &m, &k) && m == 0){
			if(neg)
				goto bad;
			put32((o[0].cls == Cd ? 1U<<31 : 0) | 0x1e270000 | ftype(&o[0])<<22 | 31<<5 | o[0].reg);
			return;
		}
		imm = fpimm(o[1].text);
		if(imm < 0){
			error("%s: %s can't be made by fmov", typed, o[1].text);
			return;
		}
		put32(0x1e201000 | ftype(&o[0])<<22 | imm<<13 | o[0].reg);
		return;
	}
	if(o[1].kind != Oreg)
		goto bad;
	if(isfp(&o[0]) && o[1].cls == o[0].cls){
		put32(0x1e204000 | ftype(&o[0])<<22 | o[1].reg<<5 | o[0].reg);
		return;
	}
	if(isfp(&o[0]) && isr(&o[1]) && is64(&o[1]) == (o[0].cls == Cd)){
		put32(sf(&o[1]) | 0x1e270000 | ftype(&o[0])<<22 | o[1].reg<<5 | o[0].reg);
		return;
	}
	if(isr(&o[0]) && isfp(&o[1]) && is64(&o[0]) == (o[1].cls == Cd)){
		put32(sf(&o[0]) | 0x1e260000 | ftype(&o[1])<<22 | o[1].reg<<5 | o[0].reg);
		return;
	}
bad:
	bad();
}

/* fcmp, fcmpe (in->a): two of one type, or one and 0.0 */
static void
fcmp(Ins *in, Opd *o, int n)
{
	int m;
	uvlong mm;
	int neg, k;

	if(n != 2 || !isfp(&o[0]))
		goto bad;
	if(o[1].kind == Ofloat){
		if(!decimal(o[1].text, &neg, &mm, &k) || mm != 0 || neg)
			goto bad;
		put32(0x1e202000 | ftype(&o[0])<<22 | o[0].reg<<5 | in->a | 8);
		return;
	}
	if(o[1].kind != Oreg || o[1].cls != o[0].cls)
		goto bad;
	m = o[1].reg;
	put32(0x1e202000 | ftype(&o[0])<<22 | m<<16 | o[0].reg<<5 | in->a);
	return;
bad:
	bad();
}

/* fcsel */
static void
fcsel(Ins *in, Opd *o, int n)
{
	int c;

	USED(in);
	if(n != 4 || !isfp(&o[0]) || o[1].kind != Oreg || o[1].cls != o[0].cls || o[2].kind != Oreg
	|| o[2].cls != o[0].cls || (c = cond(&o[3])) < 0){
		bad();
		return;
	}
	put32(0x1e200c00 | ftype(&o[0])<<22 | o[2].reg<<16 | c<<12 | o[1].reg<<5 | o[0].reg);
}

/* fcvt: s, d and h to each other */
static void
fpcvt(Ins *in, Opd *o, int n)
{
	static int type[] = {[Ch] = 3, [Cs] = 0, [Cd] = 1};
	static int opc[] = {[Ch] = 3, [Cs] = 0, [Cd] = 1};

	USED(in);
	if(n != 2 || o[0].kind != Oreg || o[1].kind != Oreg || o[0].cls == o[1].cls
	|| (o[0].cls != Ch && o[0].cls != Cs && o[0].cls != Cd) || (o[1].cls != Ch && o[1].cls != Cs && o[1].cls != Cd)){
		bad();
		return;
	}
	put32(0x1e224000 | type[o[1].cls]<<22 | opc[o[0].cls]<<15 | o[1].reg<<5 | o[0].reg);
}

/* fcvtzs and the rest, floating point to a general register (in->a its rmode and opcode), or SIMD's scalar one to one of its size (in->b) */
static void
fcvti(Ins *in, Opd *o, int n)
{
	if(n == 2 && isfp(&o[0]) && o[1].kind == Oreg && o[1].cls == o[0].cls){
		put32(in->b | ftype(&o[0])<<22 | o[1].reg<<5 | o[0].reg);
		return;
	}
	if(n != 2 || !isr(&o[0]) || !isfp(&o[1])){
		bad();
		return;
	}
	put32(sf(&o[0]) | 0x1e200000 | ftype(&o[1])<<22 | in->a | o[1].reg<<5 | o[0].reg);
}

/* scvtf, ucvtf: a general register to floating point, or SIMD's scalar one to one of its size (in->b) */
static void
cvtf(Ins *in, Opd *o, int n)
{
	if(n == 2 && isfp(&o[0]) && o[1].kind == Oreg && o[1].cls == o[0].cls){
		put32(in->b | ftype(&o[0])<<22 | o[1].reg<<5 | o[0].reg);
		return;
	}
	if(n != 2 || !isfp(&o[0]) || !isr(&o[1])){
		bad();
		return;
	}
	put32(sf(&o[1]) | 0x1e200000 | ftype(&o[0])<<22 | in->a | o[1].reg<<5 | o[0].reg);
}

/* nop, yield... and the others with no operands */
static void
bare(Ins *in, Opd *o, int n)
{
	USED(o);
	if(n != 0){
		bad();
		return;
	}
	put32(in->a);
}

/* hint, brk, svc, hvc, smc, udf: a number of in->b bits at bit in->c */
static void
immins(Ins *in, Opd *o, int n)
{
	vlong v;

	if(n != 1){
		bad();
		return;
	}
	if(!number(&o[0], &v))
		return;
	if(v < 0 || v >= 1LL << in->b){
		error("%s: %lld doesn't fit in %d bits", typed, v, in->b);
		return;
	}
	put32(in->a | v<<in->c);
}

/* dmb, dsb, isb (in->a): a barrier's domain by name or number (in->b: what none means) */
static void
barrier(Ins *in, Opd *o, int n)
{
	static char *opts[16] = {
		nil, "oshld", "oshst", "osh", nil, "nshld", "nshst", "nsh",
		nil, "ishld", "ishst", "ish", nil, "ld", "st", "sy",
	};
	char buf[8];
	vlong v;
	int i;

	if(n == 0 && in->b){
		put32(in->a | 15<<8);
		return;
	}
	if(n != 1){
		bad();
		return;
	}
	name(&o[0], buf, sizeof buf);
	for(i = 0; i < 16; i++)
		if(opts[i] != nil && strcmp(buf, opts[i]) == 0){
			if(in->b && i != 15)
				break;
			put32(in->a | i<<8);
			return;
		}
	if(!number(&o[0], &v))
		return;
	if(v < 0 || v > 15){
		bad();
		return;
	}
	put32(in->a | v<<8);
}

/* the system registers a program may name, by op0, op1, CRn, CRm and op2: the kernel's and a program's,
 * their encodings and whether each may be read (mrs) or written (msr) as clang has them */
enum {
	Rd = 1,
	Wr = 2,
};

static struct {
	char	*name;
	u32	enc;
	int	how;
} sysregs[] = {
	{"cntfrq_el0", 3<<14 | 3<<11 | 14<<7 | 0<<3 | 0, Rd|Wr},
	{"cnthctl_el2", 3<<14 | 4<<11 | 14<<7 | 1<<3 | 0, Rd|Wr},
	{"cntkctl_el1", 3<<14 | 0<<11 | 14<<7 | 1<<3 | 0, Rd|Wr},
	{"cntv_ctl_el0", 3<<14 | 3<<11 | 14<<7 | 3<<3 | 1, Rd|Wr},
	{"cntv_cval_el0", 3<<14 | 3<<11 | 14<<7 | 3<<3 | 2, Rd|Wr},
	{"cntvct_el0", 3<<14 | 3<<11 | 14<<7 | 0<<3 | 2, Rd},
	{"cntvoff_el2", 3<<14 | 4<<11 | 14<<7 | 0<<3 | 3, Rd|Wr},
	{"cpacr_el1", 3<<14 | 0<<11 | 1<<7 | 0<<3 | 2, Rd|Wr},
	{"cptr_el2", 3<<14 | 4<<11 | 1<<7 | 1<<3 | 2, Rd|Wr},
	{"ctr_el0", 3<<14 | 3<<11 | 0<<7 | 0<<3 | 1, Rd},
	{"currentel", 3<<14 | 0<<11 | 4<<7 | 2<<3 | 2, Rd},
	{"daif", 3<<14 | 3<<11 | 4<<7 | 2<<3 | 1, Rd|Wr},
	{"dczid_el0", 3<<14 | 3<<11 | 0<<7 | 0<<3 | 7, Rd},
	{"elr_el1", 3<<14 | 0<<11 | 4<<7 | 0<<3 | 1, Rd|Wr},
	{"elr_el2", 3<<14 | 4<<11 | 4<<7 | 0<<3 | 1, Rd|Wr},
	{"esr_el1", 3<<14 | 0<<11 | 5<<7 | 2<<3 | 0, Rd|Wr},
	{"far_el1", 3<<14 | 0<<11 | 6<<7 | 0<<3 | 0, Rd|Wr},
	{"fpcr", 3<<14 | 3<<11 | 4<<7 | 4<<3 | 0, Rd|Wr},
	{"fpsr", 3<<14 | 3<<11 | 4<<7 | 4<<3 | 1, Rd|Wr},
	{"hcr_el2", 3<<14 | 4<<11 | 1<<7 | 1<<3 | 0, Rd|Wr},
	{"hstr_el2", 3<<14 | 4<<11 | 1<<7 | 1<<3 | 3, Rd|Wr},
	{"icc_bpr1_el1", 3<<14 | 0<<11 | 12<<7 | 12<<3 | 3, Rd|Wr},
	{"icc_ctlr_el1", 3<<14 | 0<<11 | 12<<7 | 12<<3 | 4, Rd|Wr},
	{"icc_eoir1_el1", 3<<14 | 0<<11 | 12<<7 | 12<<3 | 1, Wr},
	{"icc_iar1_el1", 3<<14 | 0<<11 | 12<<7 | 12<<3 | 0, Rd},
	{"icc_igrpen1_el1", 3<<14 | 0<<11 | 12<<7 | 12<<3 | 7, Rd|Wr},
	{"icc_pmr_el1", 3<<14 | 0<<11 | 4<<7 | 6<<3 | 0, Rd|Wr},
	{"icc_sgi1r_el1", 3<<14 | 0<<11 | 12<<7 | 11<<3 | 5, Wr},
	{"icc_sre_el1", 3<<14 | 0<<11 | 12<<7 | 12<<3 | 5, Rd|Wr},
	{"icc_sre_el2", 3<<14 | 4<<11 | 12<<7 | 9<<3 | 5, Rd|Wr},
	{"id_aa64isar0_el1", 3<<14 | 0<<11 | 0<<7 | 6<<3 | 0, Rd},
	{"id_aa64mmfr0_el1", 3<<14 | 0<<11 | 0<<7 | 7<<3 | 0, Rd},
	{"id_aa64pfr0_el1", 3<<14 | 0<<11 | 0<<7 | 4<<3 | 0, Rd},
	{"mair_el1", 3<<14 | 0<<11 | 10<<7 | 2<<3 | 0, Rd|Wr},
	{"mdcr_el2", 3<<14 | 4<<11 | 1<<7 | 1<<3 | 1, Rd|Wr},
	{"midr_el1", 3<<14 | 0<<11 | 0<<7 | 0<<3 | 0, Rd},
	{"mpidr_el1", 3<<14 | 0<<11 | 0<<7 | 0<<3 | 5, Rd},
	{"nzcv", 3<<14 | 3<<11 | 4<<7 | 2<<3 | 0, Rd|Wr},
	{"par_el1", 3<<14 | 0<<11 | 7<<7 | 4<<3 | 0, Rd|Wr},
	{"pmcr_el0", 3<<14 | 3<<11 | 9<<7 | 12<<3 | 0, Rd|Wr},
	{"sctlr_el1", 3<<14 | 0<<11 | 1<<7 | 0<<3 | 0, Rd|Wr},
	{"sp_el0", 3<<14 | 0<<11 | 4<<7 | 1<<3 | 0, Rd|Wr},
	{"spsel", 3<<14 | 0<<11 | 4<<7 | 2<<3 | 0, Rd|Wr},
	{"spsr_el1", 3<<14 | 0<<11 | 4<<7 | 0<<3 | 0, Rd|Wr},
	{"spsr_el2", 3<<14 | 4<<11 | 4<<7 | 0<<3 | 0, Rd|Wr},
	{"tcr_el1", 3<<14 | 0<<11 | 2<<7 | 0<<3 | 2, Rd|Wr},
	{"tpidr_el0", 3<<14 | 3<<11 | 13<<7 | 0<<3 | 2, Rd|Wr},
	{"tpidr_el1", 3<<14 | 0<<11 | 13<<7 | 0<<3 | 4, Rd|Wr},
	{"tpidrro_el0", 3<<14 | 3<<11 | 13<<7 | 0<<3 | 3, Rd|Wr},
	{"ttbr0_el1", 3<<14 | 0<<11 | 2<<7 | 0<<3 | 0, Rd|Wr},
	{"ttbr1_el1", 3<<14 | 0<<11 | 2<<7 | 0<<3 | 1, Rd|Wr},
	{"vbar_el1", 3<<14 | 0<<11 | 12<<7 | 0<<3 | 0, Rd|Wr},
	{"vmpidr_el2", 3<<14 | 4<<11 | 0<<7 | 0<<3 | 5, Rd|Wr},
	{"vpidr_el2", 3<<14 | 4<<11 | 0<<7 | 0<<3 | 0, Rd|Wr},
};

/* a system register's 16 bits: op0, op1, CRn, CRm and op2, or -1; how is Rd or Wr, what's to be done to it */
static int
sysreg(Opd *o, int how)
{
	char buf[32];
	uint i;
	int f[5], k;
	char *s;

	if(name(o, buf, sizeof buf) == nil)
		return -1;
	for(i = 0; i < nelem(sysregs); i++)
		if(strcmp(buf, sysregs[i].name) == 0)
			return sysregs[i].how & how ? (int)sysregs[i].enc : -1;
	/* s3_3_c13_c0_2 */
	s = buf;
	if(*s++ != 's')
		return -1;
	for(k = 0; k < 5; k++){
		if(k == 2 || k == 3){
			if(*s++ != 'c')
				return -1;
		}
		if(*s < '0' || *s > '9')
			return -1;
		for(f[k] = 0; *s >= '0' && *s <= '9'; s++)
			f[k] = f[k]*10 + *s - '0';
		if(k < 4 && *s++ != '_')
			return -1;
	}
	if(*s != 0 || f[0] > 3 || f[1] > 7 || f[2] > 15 || f[3] > 15 || f[4] > 7)
		return -1;
	return f[0]<<14 | f[1]<<11 | f[2]<<7 | f[3]<<3 | f[4];
}

/* the fields of PSTATE msr sets from a number (Arm ARM C5.2: MSR (immediate)), by op1 and op2 */
static struct {
	char	*name;
	u32	op1;
	u32	op2;
} pstate[] = {
	{"spsel", 0, 5},
	{"daifset", 3, 6},
	{"daifclr", 3, 7},
};

/* msr field, #n: n's four bits in CRm */
static int
msrimm(Opd *o)
{
	char buf[16];
	uint i;
	vlong v;

	if(name(&o[0], buf, sizeof buf) == nil)
		return 0;
	for(i = 0; i < nelem(pstate); i++)
		if(strcmp(buf, pstate[i].name) == 0)
			break;
	if(i == nelem(pstate))
		return 0;
	if(!number(&o[1], &v))
		return 1;
	if(v < 0 || v > 15){
		error("%s: %lld doesn't fit in 4 bits", typed, v);
		return 1;
	}
	put32(0xd500401f | pstate[i].op1<<16 | v<<8 | pstate[i].op2<<5);
	return 1;
}

/* mrs x, reg; msr reg, x; msr field, #n */
static void
mrs(Ins *in, Opd *o, int n)
{
	Opd *r, *s;
	int enc;

	if(n != 2){
		bad();
		return;
	}
	if(in->b && o[1].kind == Oimm && msrimm(o))
		return;
	r = in->b ? &o[1] : &o[0];
	s = in->b ? &o[0] : &o[1];
	if(!isr(r) || r->cls != Cx || (enc = sysreg(s, in->b ? Wr : Rd)) < 0){
		bad();
		return;
	}
	put32(in->a | enc<<5 | r->reg);
}

/* the SYS instruction's aliases (Arm ARM C5.3), those of Armv8.0: an operation by op1, CRn, CRm and op2, and whether it takes a register */
static struct {
	char	*ins;
	char	*name;
	u32	enc;
	int	reg;
} sysops[] = {
	{"at", "s1e1r", 0<<11 | 7<<7 | 8<<3 | 0, 1},
	{"at", "s1e2r", 4<<11 | 7<<7 | 8<<3 | 0, 1},
	{"at", "s1e3r", 6<<11 | 7<<7 | 8<<3 | 0, 1},
	{"at", "s1e1w", 0<<11 | 7<<7 | 8<<3 | 1, 1},
	{"at", "s1e2w", 4<<11 | 7<<7 | 8<<3 | 1, 1},
	{"at", "s1e3w", 6<<11 | 7<<7 | 8<<3 | 1, 1},
	{"at", "s1e0r", 0<<11 | 7<<7 | 8<<3 | 2, 1},
	{"at", "s1e0w", 0<<11 | 7<<7 | 8<<3 | 3, 1},
	{"at", "s12e1r", 4<<11 | 7<<7 | 8<<3 | 4, 1},
	{"at", "s12e1w", 4<<11 | 7<<7 | 8<<3 | 5, 1},
	{"at", "s12e0r", 4<<11 | 7<<7 | 8<<3 | 6, 1},
	{"at", "s12e0w", 4<<11 | 7<<7 | 8<<3 | 7, 1},
	{"dc", "zva", 3<<11 | 7<<7 | 4<<3 | 1, 1},
	{"dc", "ivac", 0<<11 | 7<<7 | 6<<3 | 1, 1},
	{"dc", "isw", 0<<11 | 7<<7 | 6<<3 | 2, 1},
	{"dc", "cvac", 3<<11 | 7<<7 | 10<<3 | 1, 1},
	{"dc", "csw", 0<<11 | 7<<7 | 10<<3 | 2, 1},
	{"dc", "cvau", 3<<11 | 7<<7 | 11<<3 | 1, 1},
	{"dc", "civac", 3<<11 | 7<<7 | 14<<3 | 1, 1},
	{"dc", "cisw", 0<<11 | 7<<7 | 14<<3 | 2, 1},
	{"ic", "ialluis", 0<<11 | 7<<7 | 1<<3 | 0, 0},
	{"ic", "iallu", 0<<11 | 7<<7 | 5<<3 | 0, 0},
	{"ic", "ivau", 3<<11 | 7<<7 | 5<<3 | 1, 1},
	{"tlbi", "ipas2e1is", 4<<11 | 8<<7 | 0<<3 | 1, 1},
	{"tlbi", "ipas2le1is", 4<<11 | 8<<7 | 0<<3 | 5, 1},
	{"tlbi", "vmalle1is", 0<<11 | 8<<7 | 3<<3 | 0, 0},
	{"tlbi", "alle2is", 4<<11 | 8<<7 | 3<<3 | 0, 0},
	{"tlbi", "alle3is", 6<<11 | 8<<7 | 3<<3 | 0, 0},
	{"tlbi", "vae1is", 0<<11 | 8<<7 | 3<<3 | 1, 1},
	{"tlbi", "vae2is", 4<<11 | 8<<7 | 3<<3 | 1, 1},
	{"tlbi", "vae3is", 6<<11 | 8<<7 | 3<<3 | 1, 1},
	{"tlbi", "aside1is", 0<<11 | 8<<7 | 3<<3 | 2, 1},
	{"tlbi", "vaae1is", 0<<11 | 8<<7 | 3<<3 | 3, 1},
	{"tlbi", "alle1is", 4<<11 | 8<<7 | 3<<3 | 4, 0},
	{"tlbi", "vale1is", 0<<11 | 8<<7 | 3<<3 | 5, 1},
	{"tlbi", "vale2is", 4<<11 | 8<<7 | 3<<3 | 5, 1},
	{"tlbi", "vale3is", 6<<11 | 8<<7 | 3<<3 | 5, 1},
	{"tlbi", "vmalls12e1is", 4<<11 | 8<<7 | 3<<3 | 6, 0},
	{"tlbi", "vaale1is", 0<<11 | 8<<7 | 3<<3 | 7, 1},
	{"tlbi", "ipas2e1", 4<<11 | 8<<7 | 4<<3 | 1, 1},
	{"tlbi", "ipas2le1", 4<<11 | 8<<7 | 4<<3 | 5, 1},
	{"tlbi", "vmalle1", 0<<11 | 8<<7 | 7<<3 | 0, 0},
	{"tlbi", "alle2", 4<<11 | 8<<7 | 7<<3 | 0, 0},
	{"tlbi", "alle3", 6<<11 | 8<<7 | 7<<3 | 0, 0},
	{"tlbi", "vae1", 0<<11 | 8<<7 | 7<<3 | 1, 1},
	{"tlbi", "vae2", 4<<11 | 8<<7 | 7<<3 | 1, 1},
	{"tlbi", "vae3", 6<<11 | 8<<7 | 7<<3 | 1, 1},
	{"tlbi", "aside1", 0<<11 | 8<<7 | 7<<3 | 2, 1},
	{"tlbi", "vaae1", 0<<11 | 8<<7 | 7<<3 | 3, 1},
	{"tlbi", "alle1", 4<<11 | 8<<7 | 7<<3 | 4, 0},
	{"tlbi", "vale1", 0<<11 | 8<<7 | 7<<3 | 5, 1},
	{"tlbi", "vale2", 4<<11 | 8<<7 | 7<<3 | 5, 1},
	{"tlbi", "vale3", 6<<11 | 8<<7 | 7<<3 | 5, 1},
	{"tlbi", "vmalls12e1", 4<<11 | 8<<7 | 7<<3 | 6, 0},
	{"tlbi", "vaale1", 0<<11 | 8<<7 | 7<<3 | 7, 1},
};

/* at, dc, ic, tlbi: an operation, then a register if it takes one (31 if not) */
static void
sysop(Ins *in, Opd *o, int n)
{
	char buf[16];
	uint i;

	if(n < 1 || name(&o[0], buf, sizeof buf) == nil){
		bad();
		return;
	}
	for(i = 0; i < nelem(sysops); i++)
		if(strcmp(in->name, sysops[i].ins) == 0 && strcmp(buf, sysops[i].name) == 0)
			break;
	if(i == nelem(sysops) || n != 1 + sysops[i].reg || (n == 2 && (!isr(&o[1]) || o[1].cls != Cx))){
		bad();
		return;
	}
	put32(0xd5080000 | sysops[i].enc<<5 | (n == 2 ? o[1].reg : 31));
}

static Ins tab[] = {
	{"add", addsub, 0, 0, 0},
	{"adds", addsub, 0, 1, 0},
	{"sub", addsub, 1, 0, 0},
	{"subs", addsub, 1, 1, 0},
	{"cmp", cmp, 1, 0, 0},
	{"cmn", cmp, 0, 0, 0},
	{"neg", neg, 0, 0, 0},
	{"negs", neg, 0, 1, 0},
	{"and", logic, 0, 0, 0},
	{"orr", logic, 1, 0, 0},
	{"eor", logic, 2, 0, 0},
	{"ands", logic, 3, 0, 0},
	{"bic", logic, 0, 1, 0},
	{"orn", logic, 1, 1, 0},
	{"eon", logic, 2, 1, 0},
	{"bics", logic, 3, 1, 0},
	{"tst", tst, 0, 0, 0},
	{"mvn", mvn, 0, 0, 0},
	{"mov", mov, 0, 0, 0},
	{"movz", movw, 0x52800000, 0, 0},
	{"movn", movw, 0x12800000, 0, 0},
	{"movk", movw, 0x72800000, 0, 0},
	{"lsl", shift, Lsl, 0, 0},
	{"lsr", shift, Lsr, 0, 0},
	{"asr", shift, Asr, 0, 0},
	{"ror", shift, Ror, 0, 0},
	{"lslv", rrr, 0x1ac02000, 0, 0},
	{"lsrv", rrr, 0x1ac02400, 0, 0},
	{"asrv", rrr, 0x1ac02800, 0, 0},
	{"rorv", rrr, 0x1ac02c00, 0, 0},
	{"udiv", rrr, 0x1ac00800, 0, 0},
	{"sdiv", rrr, 0x1ac00c00, 0, 0},
	{"adc", rrr, 0x1a000000, 0, 0},
	{"adcs", rrr, 0x3a000000, 0, 0},
	{"sbc", rrr, 0x5a000000, 0, 0},
	{"sbcs", rrr, 0x7a000000, 0, 0},
	{"ngc", ngc, 0x5a000000, 0, 0},
	{"ngcs", ngc, 0x7a000000, 0, 0},
	{"sbfm", bfm, 0, 0, 0},
	{"bfm", bfm, 1, 0, 0},
	{"ubfm", bfm, 2, 0, 0},
	{"sbfx", bfield, 0, 0, 0},
	{"bfxil", bfield, 1, 0, 0},
	{"ubfx", bfield, 2, 0, 0},
	{"sbfiz", bfield, 0, 1, 0},
	{"bfi", bfield, 1, 1, 0},
	{"ubfiz", bfield, 2, 1, 0},
	{"sxtb", extend, 0, 7, 0},
	{"sxth", extend, 0, 15, 0},
	{"sxtw", extend, 0, 31, 0},
	{"uxtb", extend, 2, 7, 0},
	{"uxth", extend, 2, 15, 0},
	{"uxtw", extend, 2, 31, 0},
	{"extr", extr, 0, 0, 0},
	{"rbit", rr, 0, 0, 0},
	{"rev16", rr, 0, 1, 1},
	{"rev32", rr, 0, 2, -1},
	{"rev", rr, 0, 3, 2},
	{"rev64", rr, 0, 3, -1},
	{"clz", rr, 0, 4, 4},
	{"cls", rr, 0, 5, 5},
	{"madd", madd, 0x1b000000, 4, 0},
	{"msub", madd, 0x1b008000, 4, 0},
	{"mul", madd, 0x1b000000, 3, 0},
	{"mneg", madd, 0x1b008000, 3, 0},
	{"smaddl", maddl, 0x9b200000, 4, 0},
	{"smsubl", maddl, 0x9b208000, 4, 0},
	{"umaddl", maddl, 0x9ba00000, 4, 0},
	{"umsubl", maddl, 0x9ba08000, 4, 0},
	{"smull", maddl, 0x9b200000, 3, 0},
	{"smnegl", maddl, 0x9b208000, 3, 0},
	{"umull", maddl, 0x9ba00000, 3, 0},
	{"umnegl", maddl, 0x9ba08000, 3, 0},
	{"smulh", maddl, 0x9b400000, 3, 1},
	{"umulh", maddl, 0x9bc00000, 3, 1},
	{"csel", csel, 0x1a800000, 0, 0},
	{"csinc", csel, 0x1a800400, 0, 0},
	{"csinv", csel, 0x5a800000, 0, 0},
	{"csneg", csel, 0x5a800400, 0, 0},
	{"cset", cset, 0x1a800400, 0, 0},
	{"csetm", cset, 0x5a800000, 0, 0},
	{"cinc", cinc, 0x1a800400, 0, 0},
	{"cinv", cinc, 0x5a800000, 0, 0},
	{"cneg", cinc, 0x5a800400, 0, 0},
	{"ccmp", ccmp, 0x7a400000, 0, 0},
	{"ccmn", ccmp, 0x3a400000, 0, 0},
	{"b", branch, 0x14000000, Kb26, 0},
	{"bl", branch, 0x94000000, Kbl26, 0},
	{"cbz", cbz, 0x34000000, 0, 0},
	{"cbnz", cbz, 0x35000000, 0, 0},
	{"tbz", tbz, 0x36000000, 0, 0},
	{"tbnz", tbz, 0x37000000, 0, 0},
	{"br", breg, 0xd61f0000, 0, 0},
	{"blr", breg, 0xd63f0000, 0, 0},
	{"ret", breg, 0xd65f0000, 1, 0},
	{"adr", adr, 0x10000000, Kadr21, 0},
	{"adrp", adr, 0x90000000, Kadrp21, 0},
	{"ldr", ldst, Ldr, 0, 0},
	{"str", ldst, Str, 0, 0},
	{"ldrb", ldst, Ldrb, 0, 0},
	{"strb", ldst, Strb, 0, 0},
	{"ldrh", ldst, Ldrh, 0, 0},
	{"strh", ldst, Strh, 0, 0},
	{"ldrsb", ldst, Ldrsb, 0, 0},
	{"ldrsh", ldst, Ldrsh, 0, 0},
	{"ldrsw", ldst, Ldrsw, 0, 0},
	{"ldur", ldst, Ldr, 1, 0},
	{"stur", ldst, Str, 1, 0},
	{"ldurb", ldst, Ldrb, 1, 0},
	{"sturb", ldst, Strb, 1, 0},
	{"ldurh", ldst, Ldrh, 1, 0},
	{"sturh", ldst, Strh, 1, 0},
	{"ldursb", ldst, Ldrsb, 1, 0},
	{"ldursh", ldst, Ldrsh, 1, 0},
	{"ldursw", ldst, Ldrsw, 1, 0},
	{"ldp", ldp, 1<<22, 0, 0},
	{"stp", ldp, 0, 0, 0},
	{"ldpsw", ldp, 1<<22, 1, 0},
	{"ldnp", ldp, 1<<22, 2, 0},
	{"stnp", ldp, 0, 2, 0},
	{"ldxr", ldx, 0x085f7c00, 0, -1},
	{"ldxrb", ldx, 0x085f7c00, 0, 0},
	{"ldxrh", ldx, 0x085f7c00, 0, 1},
	{"ldaxr", ldx, 0x085ffc00, 0, -1},
	{"ldaxrb", ldx, 0x085ffc00, 0, 0},
	{"ldaxrh", ldx, 0x085ffc00, 0, 1},
	{"stxr", ldx, 0x08007c00, 1, -1},
	{"stxrb", ldx, 0x08007c00, 1, 0},
	{"stxrh", ldx, 0x08007c00, 1, 1},
	{"stlxr", ldx, 0x0800fc00, 1, -1},
	{"stlxrb", ldx, 0x0800fc00, 1, 0},
	{"stlxrh", ldx, 0x0800fc00, 1, 1},
	{"ldar", ldx, 0x08dffc00, 0, -1},
	{"ldarb", ldx, 0x08dffc00, 0, 0},
	{"ldarh", ldx, 0x08dffc00, 0, 1},
	{"stlr", ldx, 0x089ffc00, 0, -1},
	{"stlrb", ldx, 0x089ffc00, 0, 0},
	{"stlrh", ldx, 0x089ffc00, 0, 1},
	{"fmul", fp3, 0, 0, 0},
	{"fdiv", fp3, 1, 0, 0},
	{"fadd", fp3, 2, 0, 0},
	{"fsub", fp3, 3, 0, 0},
	{"fmax", fp3, 4, 0, 0},
	{"fmin", fp3, 5, 0, 0},
	{"fmaxnm", fp3, 6, 0, 0},
	{"fminnm", fp3, 7, 0, 0},
	{"fnmul", fp3, 8, 0, 0},
	{"fabs", fp2, 1, 0, 0},
	{"fneg", fp2, 2, 0, 0},
	{"fsqrt", fp2, 3, 0, 0},
	{"frintn", fp2, 8, 0, 0},
	{"frintp", fp2, 9, 0, 0},
	{"frintm", fp2, 10, 0, 0},
	{"frintz", fp2, 11, 0, 0},
	{"frinta", fp2, 12, 0, 0},
	{"frintx", fp2, 14, 0, 0},
	{"frinti", fp2, 15, 0, 0},
	{"fmadd", fp4, 0x1f000000, 0, 0},
	{"fmsub", fp4, 0x1f008000, 0, 0},
	{"fnmadd", fp4, 0x1f200000, 0, 0},
	{"fnmsub", fp4, 0x1f208000, 0, 0},
	{"fmov", fmov, 0, 0, 0},
	{"fcmp", fcmp, 0, 0, 0},
	{"fcmpe", fcmp, 16, 0, 0},
	{"fcsel", fcsel, 0, 0, 0},
	{"fcvt", fpcvt, 0, 0, 0},
	{"fcvtns", fcvti, 0<<19 | 0<<16, 0x5e21a800, 0},
	{"fcvtnu", fcvti, 0<<19 | 1<<16, 0x7e21a800, 0},
	{"fcvtas", fcvti, 0<<19 | 4<<16, 0x5e21c800, 0},
	{"fcvtau", fcvti, 0<<19 | 5<<16, 0x7e21c800, 0},
	{"fcvtps", fcvti, 1<<19 | 0<<16, 0x5ea1a800, 0},
	{"fcvtpu", fcvti, 1<<19 | 1<<16, 0x7ea1a800, 0},
	{"fcvtms", fcvti, 2<<19 | 0<<16, 0x5e21b800, 0},
	{"fcvtmu", fcvti, 2<<19 | 1<<16, 0x7e21b800, 0},
	{"fcvtzs", fcvti, 3<<19 | 0<<16, 0x5ea1b800, 0},
	{"fcvtzu", fcvti, 3<<19 | 1<<16, 0x7ea1b800, 0},
	{"scvtf", cvtf, 0<<19 | 2<<16, 0x5e21d800, 0},
	{"ucvtf", cvtf, 0<<19 | 3<<16, 0x7e21d800, 0},
	{"nop", bare, 0xd503201f, 0, 0},
	{"yield", bare, 0xd503203f, 0, 0},
	{"wfe", bare, 0xd503205f, 0, 0},
	{"wfi", bare, 0xd503207f, 0, 0},
	{"sev", bare, 0xd503209f, 0, 0},
	{"sevl", bare, 0xd50320bf, 0, 0},
	{"clrex", bare, 0xd5033f5f, 0, 0},
	{"hint", immins, 0xd503201f, 7, 5},
	{"brk", immins, 0xd4200000, 16, 5},
	{"svc", immins, 0xd4000001, 16, 5},
	{"hvc", immins, 0xd4000002, 16, 5},
	{"smc", immins, 0xd4000003, 16, 5},
	{"udf", immins, 0x00000000, 16, 0},
	{"dmb", barrier, 0xd50330bf, 0, 0},
	{"dsb", barrier, 0xd503309f, 0, 0},
	{"isb", barrier, 0xd50330df, 1, 0},
	{"mrs", mrs, 0xd5200000, 0, 0},
	{"msr", mrs, 0xd5000000, 1, 0},
	{"at", sysop, 0, 0, 0},
	{"dc", sysop, 0, 0, 0},
	{"ic", sysop, 0, 0, 0},
	{"tlbi", sysop, 0, 0, 0},
	{"eret", bare, 0xd69f03e0, 0, 0},
	{"hlt", immins, 0xd4400000, 16, 5},
};

static short hash[Nhash];	/* the first entry of tab with the hash, +1 */
static short chain[nelem(tab)];

static uint
hashof(char *s)
{
	uint h;

	for(h = 0; *s; s++)
		h = h*31 + (uchar)*s;
	return h % Nhash;
}

static Ins*
find(char *name)
{
	static int ready;
	uint i, h;
	int k;

	if(!ready){
		for(i = 0; i < nelem(tab); i++){
			h = hashof(tab[i].name);
			chain[i] = hash[h];
			hash[h] = i+1;
		}
		ready = 1;
	}
	for(k = hash[hashof(name)]; k != 0; k = chain[k-1])
		if(strcmp(tab[k-1].name, name) == 0)
			return &tab[k-1];
	return nil;
}

static void
ins(char *name, char *args)
{
	char buf[16], *part[Nopd];
	Opd o[Nopd];
	Ins *in;
	int n, i, c;

	typed = name;
	lower(buf, name, sizeof buf);
	n = split(args, part, Nopd);
	if(n < 0){
		error("%s: too many operands", name);
		return;
	}
	for(i = 0; i < n; i++){
		if(*part[i] == 0){
			error("%s: an operand missing", name);
			return;
		}
		if(!operand(part[i], &o[i]))
			return;
	}
	in = find(buf);
	/*
	 * $x before the symbols the instruction names, which its handler makes:
	 * LLVM's is made first, so a section's first instruction's label is after it
	 */
	if(in != nil){
		mapsym(Mcode);
		in->f(in, o, n);
		return;
	}
	/* b.eq, and beq as LLVM also takes it */
	c = -1;
	if(buf[0] == 'b')
		c = condnum(buf + 1 + (buf[1] == '.'));
	if(c < 0){
		error("%s: not an instruction this knows", name);
		return;
	}
	mapsym(Mcode);
	bcond(c, o, n);
}

/* n bytes of no-ops: LLVM's, zeros to a multiple of four, then nops */
static void
nops(uchar *p, vlong n)
{
	for(; n % 4; n--)
		*p++ = 0;
	for(; n > 0; n -= 4, p += 4){
		p[0] = 0x1f;
		p[1] = 0x20;
		p[2] = 0x03;
		p[3] = 0xd5;
	}
}

static vlong
jumpsize(Frag *f)
{
	USED(f);
	return 4;
}

static void
jump(Frag *f)
{
	USED(f);
	fatal("internal error: AArch64 has no jumps to lay out");
}

/* a pc-relative distance, a multiple of 1<<scale, in a field of bits (the distance's, over 1<<scale) at shift: 0 if it can't be */
static u32
field(vlong v, int bits, int shift, int scale)
{
	if(v & ((1<<scale)-1)){
		error("a branch or literal %lld bytes away, not a multiple of %d", v, 1<<scale);
		return 0;
	}
	v >>= scale;
	if(v < -(1LL << (bits-1)) || v >= 1LL << (bits-1)){
		error("a branch or literal too far away to reach");
		return 0;
	}
	return ((u32)v & ((1U<<bits)-1)) << shift;
}

static void
apply(Fix *x, uchar *p, vlong v)
{
	u32 w, f;
	int i;

	if(x->kind == Kdata){
		if(x->size < 8){
			if(x->pcrel){
				if(v < -(1LL << (8*x->size-1)) || v >= 1LL << (8*x->size-1))
					error("a value of %lld that doesn't fit in %d signed bytes", v, x->size);
			}else if(v < -(1LL << (8*x->size-1)) || v >= 1LL << 8*x->size)
				error("a value of %lld that doesn't fit in %d bytes", v, x->size);
		}
		for(i = 0; i < x->size; i++)
			p[i] = v >> 8*i;
		return;
	}
	switch(x->kind){
	case Kb26:
	case Kbl26:
		f = field(v, 26, 0, 2);
		break;
	case Kcond19:
	case Klit19:
		f = field(v, 19, 5, 2);
		break;
	case Ktb14:
		f = field(v, 14, 5, 2);
		break;
	case Kadr21:
		/* immlo in bits 29 and 30, immhi in 5 to 23 */
		f = field(v, 21, 0, 0);
		f = (f & 3)<<29 | (f >> 2 & 0x7ffff)<<5;
		break;
	default:
		if(v != 0)
			error("a part of an address that's a number: it needs a symbol");
		return;
	}
	w = p[0] | p[1]<<8 | p[2]<<16 | (u32)p[3]<<24;
	w |= f;
	for(i = 0; i < 4; i++)
		p[i] = w >> 8*i;
}

static int
reltype(Fix *x, Sym *s)
{
	int spec;

	if(s == nil){
		error("a branch to a number");
		return -1;
	}
	spec = x->e.spec;
	switch(x->kind){
	case Kdata:
		if(spec != Snone)
			break;
		switch(x->size){
		case 2:	return x->pcrel ? R_AARCH64_PREL16 : R_AARCH64_ABS16;
		case 4:	return x->pcrel ? R_AARCH64_PREL32 : R_AARCH64_ABS32;
		case 8:	return x->pcrel ? R_AARCH64_PREL64 : R_AARCH64_ABS64;
		}
		break;
	case Kb26:	return R_AARCH64_JUMP26;
	case Kbl26:	return R_AARCH64_CALL26;
	case Kcond19:	return R_AARCH64_CONDBR19;
	case Ktb14:	return R_AARCH64_TSTBR14;
	case Klit19:	return R_AARCH64_LD_PREL_LO19;
	case Kadr21:	return R_AARCH64_ADR_PREL_LO21;
	case Kadrp21:
		switch(spec){
		case Snone:	return R_AARCH64_ADR_PREL_PG_HI21;
		case Sgot:	return R_AARCH64_ADR_GOT_PAGE;
		case Sgottprel:	return R_AARCH64_TLSIE_ADR_GOTTPREL_PAGE21;
		}
		break;
	case Kadd12:
		switch(spec){
		case Slo12:	return R_AARCH64_ADD_ABS_LO12_NC;
		case Stprelhi12:	return R_AARCH64_TLSLE_ADD_TPREL_HI12;
		case Stprello12:	return R_AARCH64_TLSLE_ADD_TPREL_LO12;
		case Stprello12nc:	return R_AARCH64_TLSLE_ADD_TPREL_LO12_NC;
		}
		break;
	case Kldst8:
	case Kldst16:
	case Kldst32:
	case Kldst64:
	case Kldst128:
		switch(spec){
		case Slo12:
			switch(x->kind){
			case Kldst8:	return R_AARCH64_LDST8_ABS_LO12_NC;
			case Kldst16:	return R_AARCH64_LDST16_ABS_LO12_NC;
			case Kldst32:	return R_AARCH64_LDST32_ABS_LO12_NC;
			case Kldst64:	return R_AARCH64_LDST64_ABS_LO12_NC;
			}
			return R_AARCH64_LDST128_ABS_LO12_NC;
		case Sgotlo12:		return R_AARCH64_LD64_GOT_LO12_NC;
		case Sgottprello12:	return R_AARCH64_TLSIE_LD64_GOTTPREL_LO12_NC;
		case Stprello12:
		case Stprello12nc:
			if(x->kind == Kldst128)
				return R_AARCH64_TLSLE_LDST128_TPREL_LO12 + (spec == Stprello12nc);
			return R_AARCH64_TLSLE_LDST8_TPREL_LO12 + 2*(x->kind - Kldst8) + (spec == Stprello12nc);
		}
		break;
	case Kmovw:
		switch(spec){
		case Sabsg0:	return R_AARCH64_MOVW_UABS_G0;
		case Sabsg0nc:	return R_AARCH64_MOVW_UABS_G0_NC;
		case Sabsg1:	return R_AARCH64_MOVW_UABS_G1;
		case Sabsg1nc:	return R_AARCH64_MOVW_UABS_G1_NC;
		case Sabsg2:	return R_AARCH64_MOVW_UABS_G2;
		case Sabsg2nc:	return R_AARCH64_MOVW_UABS_G2_NC;
		case Sabsg3:	return R_AARCH64_MOVW_UABS_G3;
		}
		break;
	}
	error("%s: a reference of a kind this can't make here", s->name);
	return -1;
}

/* a GOT's or a TLS's relocation names the symbol itself; :lo12: and the rest name its section */
static int
withsym(Fix *x)
{
	switch(x->e.spec){
	case Sgot:
	case Sgotlo12:
	case Sgottprel:
	case Sgottprello12:
	case Stprelhi12:
	case Stprello12:
	case Stprello12nc:
		return 1;
	}
	return 0;
}

Arch arm64 = {
	.name = "arm64",
	.machine = 183,		/* EM_AARCH64 */
	.alignpow2 = 1,
	.wordsize = 4,
	.hashcomment = 0,
	.textalign = 4,
	.codealign = 4,
	.mapsyms = 1,
	.ins = ins,
	.nops = nops,
	.jumpsize = jumpsize,
	.jump = jump,
	.apply = apply,
	.reltype = reltype,
	.withsym = withsym,
};
