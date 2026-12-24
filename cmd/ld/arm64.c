/*
 * arm64.c: AArch64's relocations (AAELF64, "Relocation"), settled as
 * lld's AArch64::relocateAlloc settles them in a static program, with
 * its one relaxation: an adrp and the add after it of the same symbol
 * into the same register, the symbol within an adr's reach, become a
 * nop and an adr. Branches out of a bl's reach (128 MB) would want
 * lld's thunks: Torch's programs aren't that big.
 */

#include "ld.h"

enum {
	R_AARCH64_NONE			= 0,
	R_AARCH64_NONE2			= 256,
	R_AARCH64_ABS64			= 257,
	R_AARCH64_ABS32			= 258,
	R_AARCH64_ABS16			= 259,
	R_AARCH64_PREL64		= 260,
	R_AARCH64_PREL32		= 261,
	R_AARCH64_PREL16		= 262,
	R_AARCH64_LD_PREL_LO19		= 273,
	R_AARCH64_ADR_PREL_LO21		= 274,
	R_AARCH64_ADR_PREL_PG_HI21	= 275,
	R_AARCH64_ADR_PREL_PG_HI21_NC	= 276,
	R_AARCH64_ADD_ABS_LO12_NC	= 277,
	R_AARCH64_LDST8_ABS_LO12_NC	= 278,
	R_AARCH64_TSTBR14		= 279,
	R_AARCH64_CONDBR19		= 280,
	R_AARCH64_JUMP26		= 282,
	R_AARCH64_CALL26		= 283,
	R_AARCH64_LDST16_ABS_LO12_NC	= 284,
	R_AARCH64_LDST32_ABS_LO12_NC	= 285,
	R_AARCH64_LDST64_ABS_LO12_NC	= 286,
	R_AARCH64_LDST128_ABS_LO12_NC	= 299,

	Nop	= 0xd503201f,
};

static u64
page(u64 a)
{
	return a & ~(u64)0xfff;
}

static void
masked(uchar *p, u32 v, u32 mask)
{
	put32(p, (get32(p) & ~mask) | (v & mask));
}

/* adr's and adrp's immediate: its low two bits at 29, the rest at 5 */
static void
adrimm(uchar *p, u64 imm)
{
	masked(p, (imm & 3) << 29 | (imm & 0x1ffffc) << 3, 3 << 29 | 0x1ffffc << 3);
}

static void
imm12(uchar *p, u64 imm)
{
	masked(p, (imm & 0xfff) << 10, 0xfff << 10);
}

static void
aligned(Isec *s, Rela *r, u64 v, int n)
{
	if(v & (n-1))
		error("%s: relocation %ud is not aligned to %d bytes", where(s, r->off), r->type, n);
}

static void
apply(Isec *s, Rela *r, uchar *p, u64 v, u64 pc)
{
	switch(r->type){
	case R_AARCH64_ABS64:
		put64(p, v);
		break;
	case R_AARCH64_ABS32:
		checkintuint(s, r, v, 32);
		put32(p, v);
		break;
	case R_AARCH64_ABS16:
		checkintuint(s, r, v, 16);
		put16(p, v);
		break;
	case R_AARCH64_PREL64:
		put64(p, v - pc);
		break;
	case R_AARCH64_PREL32:
		checkint(s, r, v - pc, 32);
		put32(p, v - pc);
		break;
	case R_AARCH64_PREL16:
		checkint(s, r, v - pc, 16);
		put16(p, v - pc);
		break;
	case R_AARCH64_ADR_PREL_PG_HI21:
		v = page(v) - page(pc);
		checkint(s, r, v, 33);
		adrimm(p, v >> 12);
		break;
	case R_AARCH64_ADR_PREL_PG_HI21_NC:
		adrimm(p, (page(v) - page(pc)) >> 12);
		break;
	case R_AARCH64_ADR_PREL_LO21:
		v -= pc;
		checkint(s, r, v, 21);
		adrimm(p, v);
		break;
	case R_AARCH64_ADD_ABS_LO12_NC:
	case R_AARCH64_LDST8_ABS_LO12_NC:
		imm12(p, v);
		break;
	case R_AARCH64_LDST16_ABS_LO12_NC:
		aligned(s, r, v, 2);
		imm12(p, (v & 0xfff) >> 1);
		break;
	case R_AARCH64_LDST32_ABS_LO12_NC:
		aligned(s, r, v, 4);
		imm12(p, (v & 0xfff) >> 2);
		break;
	case R_AARCH64_LDST64_ABS_LO12_NC:
		aligned(s, r, v, 8);
		imm12(p, (v & 0xfff) >> 3);
		break;
	case R_AARCH64_LDST128_ABS_LO12_NC:
		aligned(s, r, v, 16);
		imm12(p, (v & 0xfff) >> 4);
		break;
	case R_AARCH64_JUMP26:
		/* lld writes the whole b, as its erratum fixes use it to make one */
		put32(p, 0x14000000);
		/* fall through */
	case R_AARCH64_CALL26:
		v -= pc;
		checkint(s, r, v, 28);
		masked(p, (v & 0x0ffffffc) >> 2, 0x0ffffffc >> 2);
		break;
	case R_AARCH64_CONDBR19:
	case R_AARCH64_LD_PREL_LO19:
		v -= pc;
		aligned(s, r, v, 4);
		checkint(s, r, v, 21);
		masked(p, (v & 0x1ffffc) << 3, 0x1ffffc << 3);
		break;
	case R_AARCH64_TSTBR14:
		v -= pc;
		checkint(s, r, v, 16);
		masked(p, (v & 0xfffc) << 3, 0xfffc << 3);
		break;
	default:
		badrel(s, r);
	}
}

/* lld's tryRelaxAdrpAdd: adrp xn, sym; add xn, xn, :lo12:sym into nop; adr xn, sym */
static int
relax(Isec *s, Rela *a, Rela *b, uchar *buf, u64 addr)
{
	u32 adrp, add;
	vlong v;
	Rela adr;

	if(b->type != R_AARCH64_ADD_ABS_LO12_NC || a->off + 4 != b->off)
		return 0;
	if(s->obj->sym[a->sym] != s->obj->sym[b->sym] || a->addend != 0 || b->addend != 0)
		return 0;
	adrp = get32(buf + a->off);
	add = get32(buf + b->off);
	if((adrp & 0x9f000000) != 0x90000000 || (add & 0xffc00000) != 0x91000000)
		return 0;
	if((adrp & 0x1f) != (add & 0x1f) || (adrp & 0x1f) != ((add >> 5) & 0x1f))
		return 0;
	v = relval(s, b) - (addr + b->off);
	if(v < -1024*1024 || v >= 1024*1024)
		return 0;
	put32(buf + a->off, Nop);
	put32(buf + b->off, 0x10000000 | (adrp & 0x1f));
	adr = *b;
	adr.type = R_AARCH64_ADR_PREL_LO21;
	apply(s, &adr, buf + b->off, v + addr + b->off, addr + b->off);
	return 1;
}

/*
 * S+A; but if S is an undefined weak symbol, a branch to it goes to the
 * next instruction and anything else relative to the place is the
 * place (lld's getAArch64UndefinedRelativeWeakVA)
 */
static u64
target(Isec *s, Rela *r, u64 pc)
{
	u64 v;

	v = relval(s, r);
	if(!relundef(s, r))
		return v;
	switch(r->type){
	case R_AARCH64_CALL26:
	case R_AARCH64_JUMP26:
	case R_AARCH64_CONDBR19:
	case R_AARCH64_TSTBR14:
		return pc + 4 + r->addend;
	case R_AARCH64_PREL16:
	case R_AARCH64_PREL32:
	case R_AARCH64_PREL64:
	case R_AARCH64_ADR_PREL_LO21:
	case R_AARCH64_LD_PREL_LO19:
	case R_AARCH64_ADR_PREL_PG_HI21:
	case R_AARCH64_ADR_PREL_PG_HI21_NC:
		return pc + r->addend;
	}
	return v;
}

static void
reloc(Isec *s, uchar *buf, u64 addr)
{
	Rela *r;
	int i;

	for(i = 0; i < s->nrel; i++){
		r = &s->rel[i];
		if(r->type == R_AARCH64_NONE || r->type == R_AARCH64_NONE2)
			continue;
		if(r->type == R_AARCH64_ADR_PREL_PG_HI21 && i+1 < s->nrel && relax(s, r, &s->rel[i+1], buf, addr)){
			i++;
			continue;
		}
		apply(s, r, buf + r->off, target(s, r, addr + r->off), addr + r->off);
	}
}

static void
relocabs(Isec *s, Rela *r, uchar *p, u64 v, int tomb)
{
	USED(tomb);
	switch(r->type){
	case R_AARCH64_NONE:
	case R_AARCH64_NONE2:
		break;
	case R_AARCH64_ABS64:
		put64(p, v);
		break;
	case R_AARCH64_ABS32:
		checkintuint(s, r, v, 32);
		put32(p, v);
		break;
	default:
		error("%s: a relocation of type %ud in a section that isn't loaded: not yet", where(s, r->off), r->type);
	}
}

Arch arm64 = {
	"arm64",
	EM_AARCH64,
	{0, 0, 0, 0},
	reloc,
	relocabs,
};
