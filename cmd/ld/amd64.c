/*
 * amd64.c: x86-64's relocations (the System V ABI's AMD64 supplement,
 * "Relocation Types"), settled as lld's X86_64::relocate settles them in
 * a static program: S+A or S+A-P, each checked against its field's
 * width. Torch's programs are linked at their address, so nothing needs
 * a GOT or a PLT; @GOTPCREL and TLS's aren't taken yet.
 */

#include "ld.h"

enum {
	R_X86_64_NONE	= 0,
	R_X86_64_64	= 1,
	R_X86_64_PC32	= 2,
	R_X86_64_PLT32	= 4,
	R_X86_64_32	= 10,
	R_X86_64_32S	= 11,
	R_X86_64_16	= 12,
	R_X86_64_PC16	= 13,
	R_X86_64_8	= 14,
	R_X86_64_PC8	= 15,
	R_X86_64_PC64	= 24,
};

static void
reloc(Isec *s, uchar *buf, u64 addr)
{
	Rela *r;
	uchar *p;
	u64 v;
	int i;

	for(i = 0; i < s->nrel; i++){
		r = &s->rel[i];
		p = buf + r->off;
		if(r->type == R_X86_64_NONE)
			continue;
		v = relval(s, r);
		switch(r->type){
		case R_X86_64_64:
			put64(p, v);
			break;
		case R_X86_64_32:
			checkuint(s, r, v, 32);
			put32(p, v);
			break;
		case R_X86_64_32S:
			checkint(s, r, v, 32);
			put32(p, v);
			break;
		case R_X86_64_16:
			checkintuint(s, r, v, 16);
			put16(p, v);
			break;
		case R_X86_64_8:
			checkintuint(s, r, v, 8);
			p[0] = v;
			break;
		case R_X86_64_PC32:
		case R_X86_64_PLT32:
			v -= addr + r->off;
			checkint(s, r, v, 32);
			put32(p, v);
			break;
		case R_X86_64_PC16:
			v -= addr + r->off;
			checkint(s, r, v, 16);
			put16(p, v);
			break;
		case R_X86_64_PC8:
			v -= addr + r->off;
			checkint(s, r, v, 8);
			p[0] = v;
			break;
		case R_X86_64_PC64:
			put64(p, v - (addr + r->off));
			break;
		default:
			badrel(s, r);
		}
	}
}

/* in a section that isn't loaded (DWARF's): an address, the tombstone 0 if it's of nothing kept */
static void
relocabs(Isec *s, Rela *r, uchar *p, u64 v, int tomb)
{
	switch(r->type){
	case R_X86_64_NONE:
		break;
	case R_X86_64_64:
		put64(p, v);
		break;
	case R_X86_64_32:
		if(tomb)
			v = (u32)v;
		checkuint(s, r, v, 32);
		put32(p, v);
		break;
	default:
		error("%s: a relocation of type %ud in a section that isn't loaded: not yet", where(s, r->off), r->type);
	}
}

Arch amd64 = {
	"x86_64",
	EM_X86_64,
	{0xcc, 0xcc, 0xcc, 0xcc},	/* int3 */
	reloc,
	relocabs,
};
