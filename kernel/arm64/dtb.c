#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "dat.h"
#include "fns.h"

/*
 * The device tree (docs/platforms.md, "AArch64: the device tree"), read in
 * place as the flattened blob the loader handed over (the Devicetree
 * Specification, v0.4, chapter 5): a header, a block of tokens for the
 * nodes and their properties, and a block of the properties' names. A node
 * is named here by the offset of its FDT_BEGIN_NODE token in the token
 * block. Nothing is allocated, so the console can find its UART before
 * there's memory.
 *
 * Everything in the blob is big-endian. It's the loader's, and is believed
 * only as far as it's consistent: every offset and length is checked
 * against the blocks it's in, and a string is used only if it ends there
 * (dtstr), so a damaged tree is cut short, never read past its end.
 */

enum {
	Fdtmagic = 0xd00dfeed,
	Fdtbegin = 1,
	Fdtend	= 2,
	Fdtprop	= 3,
	Fdtnop	= 4,
	Fdtfinish = 9,
};

enum {
	Maxdepth = 16,
};

static uchar *blob;
static uchar *tokens;
static char *strings;
static u32 tokenslen;
static u32 stringslen;

u32
be32(void *p)
{
	uchar *b;

	b = p;
	return (u32)b[0]<<24 | (u32)b[1]<<16 | (u32)b[2]<<8 | b[3];
}

/* n cells (1 or 2) at p, as one number */
u64
dtcells(u32 *p, int n)
{
	u64 v;

	v = 0;
	for(int i = 0; i < n; i++)
		v = v<<32 | be32(p + i);
	return v;
}

/* the blob at physical address pa, through the direct map; -1 if it isn't one */
int
dtbinit(u64 pa)
{
	uchar *b;
	u32 total;

	if(pa == 0)
		return -1;
	b = KADDR(pa);
	/* the header (5.2): magic, totalsize, off_dt_struct, off_dt_strings, ... version at 20, size_dt_strings 32, size_dt_struct 36 (from version 17) */
	if(be32(b) != Fdtmagic || be32(b + 20) < 17)
		return -1;
	total = be32(b + 4);
	if(total < 40 || be32(b + 8) > total || be32(b + 36) > total - be32(b + 8)
	|| be32(b + 12) > total || be32(b + 32) > total - be32(b + 12) || be32(b + 16) > total - 16)
		return -1;
	blob = b;
	tokens = b + be32(b + 8);
	strings = (char*)b + be32(b + 12);
	tokenslen = be32(b + 36);
	stringslen = be32(b + 32);
	return 0;
}

usize
dtbsize(void)
{
	return blob != nil ? be32(blob + 4) : 0;
}

static u32
align4(u32 off)
{
	return (off + 3) & ~3;
}

/*
 * The token at off, and where the next one is. For a node, *name is its
 * name; for a property, its name, *val its value and *len that's length.
 */
static u32
token(u32 off, u32 *next, char **name, void **val, u32 *len)
{
	u32 t, nameoff;
	char *e;

	for(;;){
		if(off + 4 > tokenslen)
			return Fdtfinish;
		t = be32(tokens + off);
		off += 4;
		switch(t){
		case Fdtnop:
			continue;
		case Fdtbegin:
			*name = (char*)tokens + off;
			e = memchr(*name, 0, tokenslen - off);
			if(e == nil)
				return Fdtfinish;
			*next = align4(off + (e - *name) + 1);
			return t;
		case Fdtprop:
			if(tokenslen - off < 8)
				return Fdtfinish;
			*len = be32(tokens + off);
			nameoff = be32(tokens + off + 4);
			if(*len > tokenslen - off - 8 || nameoff >= stringslen || memchr(strings + nameoff, 0, stringslen - nameoff) == nil)
				return Fdtfinish;
			*name = strings + nameoff;
			*val = tokens + off + 8;
			*next = align4(off + 8 + *len);
			return t;
		case Fdtend:
			*next = off;
			return t;
		default:
			return Fdtfinish;
		}
	}
}

/* the property name of node, or nil; its length in *len */
void*
dtprop(int node, char *name, int *len)
{
	u32 off, next, l, t;
	char *n;
	void *v;

	if(blob == nil || node < 0)
		return nil;
	t = token(node, &off, &n, &v, &l);
	if(t != Fdtbegin)
		return nil;
	while((t = token(off, &next, &n, &v, &l)) == Fdtprop){
		if(strcmp(n, name) == 0){
			if(len != nil)
				*len = l;
			return v;
		}
		off = next;
	}
	return nil;
}

/* a property that's a string, or nil if it isn't one (it must end within its length) */
char*
dtstr(int node, char *name)
{
	char *p;
	int len;

	p = dtprop(node, name, &len);
	if(p == nil || len < 1 || p[len-1] != 0)
		return nil;
	return p;
}

/* a property of one cell, or def */
u32
dtpropu32(int node, char *name, u32 def)
{
	int len;
	u32 *p;

	p = dtprop(node, name, &len);
	return p != nil && len >= 4 ? be32(p) : def;
}

/*
 * Walk the nodes in order, calling f(node, depth, parents, arg) for each
 * until it returns nonzero, which is returned. parents[d] is the node's
 * ancestor at depth d (0 the root).
 */
static int
dtwalk(int (*f)(int, int, int*, void*), void *arg)
{
	int parents[Maxdepth], depth, r;
	u32 off, next, l, t;
	char *n;
	void *v;

	if(blob == nil)
		return 0;
	depth = 0;
	for(off = 0; (t = token(off, &next, &n, &v, &l)) != Fdtfinish; off = next){
		if(t == Fdtbegin){
			if(depth >= Maxdepth)
				return 0;
			parents[depth] = off;
			if((r = f(off, depth, parents, arg)) != 0)
				return r;
			depth++;
		}else if(t == Fdtend){
			if(--depth < 0)
				return 0;
		}
	}
	return 0;
}

/* the node after node in the tree's order, at any depth; -1 at the end */
int
dtnext(int node)
{
	u32 off, next, l, t;
	char *n;
	void *v;

	if(blob == nil || node < 0)
		return -1;
	if(token(node, &off, &n, &v, &l) != Fdtbegin)
		return -1;
	for(; (t = token(off, &next, &n, &v, &l)) != Fdtfinish; off = next)
		if(t == Fdtbegin)
			return off;
	return -1;
}

/* whether a string list holds s */
static int
strlisthas(char *list, int len, char *s)
{
	char *e;

	for(char *p = list; p < list + len; p = e + 1){
		e = memchr(p, 0, list + len - p);
		if(e == nil)
			return 0;
		if(strcmp(p, s) == 0)
			return 1;
	}
	return 0;
}

int
dtcompatible(int node, char *compat)
{
	char *p;
	int len;

	p = dtprop(node, "compatible", &len);
	return p != nil && strlisthas(p, len, compat);
}

static int
okay(int node)
{
	char *s;

	s = dtstr(node, "status");
	return s == nil || strcmp(s, "okay") == 0 || strcmp(s, "ok") == 0;
}

typedef struct Find Find;
struct Find {
	char	*compat;
	int	after;
	int	node;		/* what was found */
	int	parent;
};

static int
findcompat(int node, int depth, int *parents, void *arg)
{
	Find *f;

	f = arg;
	if(node <= f->after || !okay(node) || !dtcompatible(node, f->compat))
		return 0;
	f->node = node;
	f->parent = depth > 0 ? parents[depth-1] : -1;
	return 1;
}

/* the next node after after (-1 to begin) that is compatible with compat and not disabled; -1 if none */
int
dtfind(char *compat, int after)
{
	Find f;

	f.compat = compat;
	f.after = after;
	return dtwalk(findcompat, &f) ? f.node : -1;
}

static int
findparent(int node, int depth, int *parents, void *arg)
{
	Find *f;

	f = arg;
	if(node != f->after)
		return 0;
	f->parent = depth > 0 ? parents[depth-1] : -1;
	return 1;
}

int
dtparent(int node)
{
	Find f;

	f.after = node;
	f.parent = -1;
	dtwalk(findparent, &f);
	return f.parent;
}

static int
findphandle(int node, int depth, int *parents, void *arg)
{
	USED(depth);
	USED(parents);
	if(dtpropu32(node, "phandle", 0) != *(u32*)arg)
		return 0;
	*(u32*)arg = node;
	return 1;
}

int
dtphandle(u32 ph)
{
	return dtwalk(findphandle, &ph) ? (int)ph : -1;
}

typedef struct Path Path;
struct Path {
	char	*path;
	int	node;
};

/* the name of the node at off */
static char*
nodename(u32 off)
{
	u32 next, len;
	char *name;
	void *val;

	return token(off, &next, &name, &val, &len) == Fdtbegin ? name : "";
}

/*
 * Whether the path's elements name node and its ancestors: each element
 * is a node's name, or its name without the unit address ("memory" for
 * "memory@40000000").
 */
static int
findpath(int node, int depth, int *parents, void *arg)
{
	char *p, *e, *name;
	Path *f;
	int n;

	f = arg;
	p = f->path;
	if(*p++ != '/')
		return 0;
	for(int d = 1; d <= depth; d++){
		e = strchr(p, '/');
		if(e == nil)
			e = p + strlen(p);
		n = e - p;
		name = nodename(parents[d]);
		if(n == 0 || strncmp(name, p, n) != 0 || (name[n] != 0 && name[n] != '@'))
			return 0;
		p = *e == '/' ? e + 1 : e;
	}
	if(*p != 0)
		return 0;
	f->node = node;
	return 1;
}

/* the node at an absolute path ("/chosen", "/"); -1 if there's none */
int
dtpath(char *path)
{
	Path f;

	f.path = path;
	return dtwalk(findpath, &f) ? f.node : -1;
}

/*
 * The i'th address and size in node's reg, by its parent's #address-cells
 * and #size-cells, and translated to the CPU's addresses through the
 * ranges of each bus above it. -1 if there's no such entry.
 */
int
dtreg(int node, int i, u64 *addr, u64 *size)
{
	int parent, ac, sc, len;
	u32 *reg;

	parent = dtparent(node);
	if(parent < 0)
		return -1;
	ac = dtpropu32(parent, "#address-cells", 2);
	sc = dtpropu32(parent, "#size-cells", 1);
	reg = dtprop(node, "reg", &len);
	if(reg == nil || (i+1)*(ac+sc)*4 > len || ac > 2 || sc > 2)
		return -1;
	reg += i*(ac+sc);
	*addr = dtcells(reg, ac);
	*size = sc > 0 ? dtcells(reg + ac, sc) : 0;
	return dttranslate(parent, addr);
}

/*
 * An address on bus's side translated to its parent's, and so on up to the
 * root, by each one's ranges: (child address, parent address, size)
 * triples; an empty ranges is the same addresses on both sides, and none
 * at all means the bus's children can't be reached (-1).
 */
int
dttranslate(int bus, u64 *addr)
{
	int parent, cac, pac, sc, len, n;
	u64 c, p, s;
	u32 *r;

	while((parent = dtparent(bus)) >= 0){
		r = dtprop(bus, "ranges", &len);
		if(r == nil)
			return -1;
		if(len > 0){
			cac = dtpropu32(bus, "#address-cells", 2);
			sc = dtpropu32(bus, "#size-cells", 1);
			pac = dtpropu32(parent, "#address-cells", 2);
			if(cac + pac + sc == 0)
				return -1;
			n = len / (4*(cac + pac + sc));
			for(int i = 0; i < n; i++, r += cac + pac + sc){
				c = dtcells(r, cac > 2 ? 2 : cac);
				p = dtcells(r + cac, pac > 2 ? 2 : pac);
				s = dtcells(r + cac + pac, sc > 2 ? 2 : sc);
				if(*addr >= c && *addr - c < s){
					*addr = *addr - c + p;
					break;
				}
				if(i == n-1)
					return -1;
			}
		}
		bus = parent;
	}
	return 0;
}

/*
 * The i'th of node's interrupts, as a GIC's interrupt ID (the ARM GIC
 * binding: three cells, SPI or PPI, its number among those, and flags whose
 * low four bits are the trigger: 1 and 2 edges, 4 and 8 levels); *level
 * says which. -1 if there's no such interrupt, or it isn't the GIC's.
 */
int
dtintr(int node, int i, int *level)
{
	int len, n, p;
	u32 *v, type, num, flags;

	v = dtprop(node, "interrupts", &len);
	if(v == nil)
		return -1;
	/* interrupt-parent is the node's or its nearest ancestor's */
	for(p = node; p >= 0 && dtprop(p, "interrupt-parent", nil) == nil; p = dtparent(p))
		;
	if(p < 0)
		return -1;
	/* the GIC's binding has three cells: anything else isn't one, or isn't known */
	p = dtphandle(dtpropu32(p, "interrupt-parent", 0));
	n = dtpropu32(p, "#interrupt-cells", 0);
	if(p < 0 || dtprop(p, "interrupt-controller", nil) == nil || n != 3 || (i+1)*3*4 > len)
		return -1;
	v += i*3;
	type = be32(v);
	num = be32(v + 1);
	flags = be32(v + 2);
	if(level != nil)
		*level = (flags & 0xc) != 0;
	return type == 1 ? num + 16 : num + 32;
}
