#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"
#include "error.h"
#include "net.h"
#include "ip.h"

/*
 * Addresses as text, and the Internet checksum (RFC 1071).
 */

char*
ipstr(u32 a, char *buf)
{
	snprint(buf, Addrlen, "%u.%u.%u.%u", a>>24, a>>16 & 0xff, a>>8 & 0xff, a & 0xff);
	return buf;
}

/* four numbers with dots between, and nothing else: an address in any other form is for cs */
char*
parseip(char *s, u32 *a)
{
	u32 v, n;
	int i;

	v = 0;
	for(i = 0; i < 4; i++){
		if(i > 0 && *s++ != '.')
			return nil;
		if(*s < '0' || *s > '9')
			return nil;
		for(n = 0; *s >= '0' && *s <= '9'; s++)
			if((n = n*10 + (*s - '0')) > 255)
				return nil;
		v = v<<8 | n;
	}
	*a = v;
	return s;
}

u32
parseaddr(char *s)
{
	char *e;
	u32 a;

	e = parseip(s, &a);
	if(e == nil || *e != 0)
		errorf("bad address: %s", s);
	return a;
}

int
parsenum(char *s, int min, int max)
{
	char *p;
	vlong v;

	v = 0;
	for(p = s; *p >= '0' && *p <= '9'; p++)
		if((v = v*10 + (*p - '0')) > 0x7fffffff)
			break;
	if(p == s || *p != 0)
		errorf("bad number: %s", s);
	if(v < min || v > max)
		errorf("out of range: %s", s);
	return v;
}

int
maskbits(u32 mask)
{
	int n;

	for(n = 0; n < 32 && (mask & 1u<<(31-n)); n++)
		;
	return n == 32 || (mask & (0xffffffffU >> n)) == 0 ? n : -1;
}

u32
parsemask(char *s)
{
	u32 mask;
	int n;

	if(*s == '/'){
		n = parsenum(s+1, 0, 32);
		return n == 0 ? 0 : 0xffffffffU << (32-n);
	}
	mask = parseaddr(s);
	if(maskbits(mask) < 0)
		errorf("bad mask: %s", s);
	return mask;
}

u16
ipcksum(uchar *p, usize n, u32 sum)
{
	u64 s;

	/* big-endian words, so the sum is the same on any machine */
	s = sum;
	for(; n >= 8; n -= 8, p += 8)
		s += (u64)nhgets(p) + nhgets(p+2) + nhgets(p+4) + nhgets(p+6);
	for(; n >= 2; n -= 2, p += 2)
		s += nhgets(p);
	if(n > 0)
		s += p[0]<<8;
	while(s >> 16)
		s = (s & 0xffff) + (s >> 16);
	return ~s;
}

u32
pseudosum(u32 src, u32 dst, int proto, usize n)
{
	return (src>>16) + (src & 0xffff) + (dst>>16) + (dst & 0xffff) + proto + (u32)n;
}
