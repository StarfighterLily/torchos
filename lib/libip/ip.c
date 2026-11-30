#include <u.h>
#include <libc.h>
#include <ip.h>

/*
 * Addresses as text and in packets, and the Internet checksum (RFC 1071).
 */

u16
nhgets(uchar *p)
{
	return p[0]<<8 | p[1];
}

u32
nhgetl(uchar *p)
{
	return (u32)p[0]<<24 | p[1]<<16 | p[2]<<8 | p[3];
}

void
hnputs(uchar *p, u16 v)
{
	p[0] = v>>8;
	p[1] = v;
}

void
hnputl(uchar *p, u32 v)
{
	p[0] = v>>24;
	p[1] = v>>16;
	p[2] = v>>8;
	p[3] = v;
}

char*
ipfmt(u32 a, char *buf)
{
	snprint(buf, Ipaddrlen, "%u.%u.%u.%u", a>>24, a>>16 & 0xff, a>>8 & 0xff, a & 0xff);
	return buf;
}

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

int
parseaddr(char *s, u32 *a)
{
	s = parseip(s, a);
	return s != nil && *s == 0 ? 0 : -1;
}

u32
classmask(u32 a)
{
	if(a < 0x80000000U)
		return 0xff000000U;
	return a < 0xc0000000U ? 0xffff0000U : 0xffffff00U;
}

int
maskbits(u32 mask)
{
	int n;

	for(n = 0; n < 32 && (mask & 1u<<(31-n)); n++)
		;
	return n == 32 || (mask & (0xffffffffU >> n)) == 0 ? n : -1;
}

u16
ipcksum(uchar *p, long n, u32 sum)
{
	u64 s;

	s = sum;
	for(; n >= 2; n -= 2, p += 2)
		s += nhgets(p);
	if(n > 0)
		s += p[0]<<8;
	while(s >> 16)
		s = (s & 0xffff) + (s >> 16);
	return ~s;
}

/* RFC 4291, 2.5.5.2: an IPv4 address as an IPv6 one */
u32
udpgetip(uchar *p)
{
	int i;

	for(i = 0; i < 10; i++)
		if(p[i] != 0)
			return 0;
	return nhgetl(p+12);
}

void
udpputip(uchar *p, u32 a)
{
	memset(p, 0, 12);
	if(a != 0)
		p[10] = p[11] = 0xff;
	hnputl(p+12, a);
}
