#include <u.h>
#include <libc.h>
#include <ip.h>

/*
 * DNS messages (RFC 1035): a question made, and the answers to it taken
 * out of what may be anything at all.
 */

enum {
	Hdrlen	= 12,
	Cin	= 1,

	/* a message's flags (RFC 1035, 4.1.1) */
	Fresp	= 0x8000,
	Ftrunc	= 0x0200,
	Frecurse = 0x0100,
	Rcode	= 0xf,
	Rok	= 0,
	Rname	= 3,		/* there's no such name */
};

static int
lower(int c)
{
	return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

int
dnssame(char *a, char *b)
{
	while(*a != 0 && lower(*a) == lower(*b)){
		a++;
		b++;
	}
	return lower(*a) == lower(*b);
}

/* name in a message's form: where it ends, or nil if it isn't one */
static uchar*
putname(uchar *p, uchar *e, char *name)
{
	char *dot;
	int n;

	while(*name != 0){
		dot = strchr(name, '.');
		n = dot != nil ? dot - name : (int)strlen(name);
		if(n == 0 || n > 63 || p + n + 2 > e)
			return nil;
		*p++ = n;
		memmove(p, name, n);
		p += n;
		name += n;
		if(*name == '.')
			name++;
	}
	*p++ = 0;
	return p;
}

/*
 * The name at p in the message [m, e), as text in buf (Dnsname+1): where it
 * ends, or nil if it's no good. A pointer must be to before where it is, so
 * there's an end to them.
 */
static uchar*
getname(uchar *m, uchar *e, uchar *p, char *buf)
{
	uchar *end, *limit;
	int n, k, off;

	end = nil;
	limit = p;
	k = 0;
	for(;;){
		if(p >= e)
			return nil;
		n = *p;
		if((n & 0xc0) == 0xc0){
			if(p+1 >= e)
				return nil;
			off = (n & 0x3f)<<8 | p[1];
			if(end == nil)
				end = p+2;
			if(m + off >= limit)
				return nil;
			p = limit = m + off;
			continue;
		}
		if(n & 0xc0)
			return nil;
		p++;
		if(n == 0)
			break;
		if(p + n > e || k + n + 1 > Dnsname)
			return nil;
		if(k > 0)
			buf[k++] = '.';
		for(; n > 0; n--, p++){
			/* a name with a blank or worse in it isn't one that's read by a line */
			if(*p <= ' ' || *p >= 0x7f)
				return nil;
			buf[k++] = *p;
		}
	}
	buf[k] = 0;
	return end != nil ? end : p;
}

/* the answers of the message of n bytes at m to a question id: 0, -1 if it isn't one, 1 if it's cut short */
int
dnsparse(uchar *m, int n, int id, Dnsans *a)
{
	char name[Dnsname+1], want[Dnsname+1];
	uchar *p, *e;
	int flags, nq, na, type, len, i, got;
	u32 ttl, min;

	e = m + n;
	if(n < Hdrlen || nhgets(m) != id)
		return -1;
	flags = nhgets(m+2);
	nq = nhgets(m+4);
	na = nhgets(m+6);
	if(!(flags & Fresp) || nq != 1)
		return -1;
	p = getname(m, e, m + Hdrlen, name);
	if(p == nil || p + 4 > e || !dnssame(name, a->name) || nhgets(p) != a->type || nhgets(p+2) != Cin)
		return -1;
	p += 4;
	if(flags & Ftrunc)
		return 1;
	a->n = 0;
	a->none = (flags & Rcode) == Rname;
	if((flags & Rcode) != Rok && !a->none)
		return -1;
	min = a->none ? Dnsnottl : Dnsmaxttl;
	strcpy(want, a->name);
	got = 0;
	for(i = 0; i < na; i++){
		p = getname(m, e, p, name);
		if(p == nil || p + 10 > e)
			break;
		type = nhgets(p);
		ttl = nhgetl(p+4);
		len = nhgets(p+8);
		p += 10;
		if(p + len > e)
			break;
		/* only what's said of the name asked for, or of what it's another name for */
		if(dnssame(name, want) && nhgets(p-8) == Cin){
			if(type == Dnscname && a->type != Dnscname){
				if(getname(m, e, p, want) == nil)
					break;
				if(ttl < min)
					min = ttl;
			}else if(type == a->type && a->n < Dnsmax){
				if(type == Dnsa && len == 4){
					ipfmt(nhgetl(p), a->val[a->n++]);
					got = 1;
				}else if(type != Dnsa && getname(m, e, p, a->val[a->n]) != nil){
					a->n++;
					got = 1;
				}
				if(ttl < min)
					min = ttl;
			}
		}
		p += len;
	}
	if(!got && !a->none)
		min = Dnsnottl;
	a->ttl = min;
	return 0;
}

int
dnsquestion(uchar *m, int id, char *name, int type)
{
	uchar *p;

	memset(m, 0, Hdrlen);
	hnputs(m, id);
	hnputs(m+2, Frecurse);
	hnputs(m+4, 1);
	p = putname(m + Hdrlen, m + Hdrlen + Dnsname, name);
	if(p == nil)
		return -1;
	hnputs(p, type);
	hnputs(p+2, Cin);
	return p + 4 - m;
}
