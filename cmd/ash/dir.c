#include <u.h>
#include <libc.h>
#include "ash.h"

/*
 * dir.c: directories and roots as their blocks hold them (docs/storage.md,
 * "Byte by byte"). A directory's stream is its entries, each a 9P stat
 * record and the hash of the entry's contents; a root is lines of text,
 * an empty line, and the top directory's entry.
 */

char*
hashfmt(uchar *h)
{
	static char s[2*Hashsize+1];
	static char hex[] = "0123456789abcdef";
	int i;

	for(i = 0; i < Hashsize; i++){
		s[2*i] = hex[h[i]>>4];
		s[2*i+1] = hex[h[i]&15];
	}
	s[2*Hashsize] = 0;
	return s;
}

static int
hashparse(char *s, uchar *h)
{
	int i, c, v;

	if(strlen(s) != 2*Hashsize)
		return -1;
	for(i = 0; i < 2*Hashsize; i++){
		c = s[i];
		if(c >= '0' && c <= '9')
			v = c - '0';
		else if(c >= 'a' && c <= 'f')
			v = c - 'a' + 10;
		else
			return -1;
		if(i & 1)
			h[i/2] |= v;
		else
			h[i/2] = v<<4;
	}
	return 0;
}

int
entpack(Ent *e, uchar *buf, int max)
{
	int n;

	n = sizeD2M(&e->d);
	if(n + Hashsize > max)
		return 0;
	if(convD2M(&e->d, buf, max) != (uint)n)
		return 0;
	memmove(buf + n, e->hash, Hashsize);
	return n + Hashsize;
}

/* strs has room for n bytes: an entry's strings take no more than its record */
int
entunpack(uchar *buf, int n, Ent *e, char *strs)
{
	int k;

	if(n < BIT16SZ)
		return 0;
	k = (buf[0] | buf[1]<<8) + BIT16SZ;
	if(k + Hashsize > n || statcheck(buf, k) != 0)
		return 0;
	if(convM2D(buf, k, &e->d, strs) != k)
		return 0;
	memmove(e->hash, buf + k, Hashsize);
	return k + Hashsize;
}

Ent*
dirload(Arena *a, Ent *dir, int *nent, char **strs)
{
	uchar *p;
	char *s;
	Ent *e;
	uvlong o;
	int n, k;

	*nent = 0;
	*strs = nil;
	if((p = sreadall(a, Tdir, dir->hash, dir->d.length)) == nil)
		return nil;
	e = nil;
	if((s = malloc(dir->d.length + 1)) == nil)
		goto bad;
	/* each entry is at least STATFIXLEN+Hashsize bytes */
	if((e = malloc((dir->d.length / (STATFIXLEN+Hashsize) + 1) * sizeof *e)) == nil)
		goto bad;
	n = 0;
	for(o = 0; o < (uvlong)dir->d.length; o += k){
		if((k = entunpack(p + o, dir->d.length - o, &e[n], s + o)) == 0){
			werrstr("directory %s damaged", hashfmt(dir->hash));
			goto bad;
		}
		n++;
	}
	free(p);
	*nent = n;
	*strs = s;
	return e;
bad:
	free(e);
	free(s);
	free(p);
	return nil;
}

void
rootfree(Root *r)
{
	if(r == nil)
		return;
	free(r->buf);
	free(r);
}

Root*
rootload(Arena *a, uvlong off)
{
	Root *r;
	char *p, *e, *line, *val, *end;
	int n, type, k;

	if((r = mallocz(sizeof *r, 1)) == nil)
		return nil;
	if((r->buf = malloc(2*Blocksize + 2)) == nil)
		goto bad;
	if((n = arenareadat(a, off, &type, r->hash, (uchar*)r->buf)) < 0)
		goto bad;
	if(type != Troot)
		goto damaged;
	r->buf[n] = 0;
	if((end = strstr(r->buf, "\n\n")) == nil)
		goto damaged;
	*end = 0;
	end += 2;
	for(p = r->buf; p != nil && *p != 0; p = e){
		line = p;
		if((e = strchr(p, '\n')) != nil)
			*e++ = 0;
		if((val = strchr(line, ' ')) == nil){
			if(strcmp(line, "ash root") != 0)
				goto damaged;
			continue;
		}
		*val++ = 0;
		if(strcmp(line, "ash") == 0)
			continue;
		if(strcmp(line, "name") == 0)
			r->name = val;
		else if(strcmp(line, "source") == 0)
			r->source = val;
		else if(strcmp(line, "tree") == 0)
			r->tree = val;
		else if(strcmp(line, "time") == 0)
			r->time = strtol(val, nil, 10);
		else if(strcmp(line, "files") == 0)
			r->files = strtol(val, nil, 10);
		else if(strcmp(line, "read") == 0)
			r->read = strtol(val, nil, 10);
		else if(strcmp(line, "prev") == 0)
			r->hasprev = hashparse(val, r->prev) == 0;
	}
	if(r->name == nil || r->source == nil || r->tree == nil)
		goto damaged;
	k = n - (end - r->buf);
	if(entunpack((uchar*)end, k, &r->top, r->buf + Blocksize + 1) != k)
		goto damaged;
	return r;
damaged:
	werrstr("root at %llu damaged", off);
bad:
	rootfree(r);
	return nil;
}
