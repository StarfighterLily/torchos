#include <u.h>
#include <libc.h>

/*
 * UTF-8 (RFC 3629), with Plan 9's names. A bad sequence, an overlong
 * one, a surrogate or a value past Runemax decodes as Runeerror and
 * takes one byte, so a scan always moves on.
 */

int
chartorune(Rune *r, const char *str)
{
	const uchar *s;
	int c, n, i;
	Rune v, min;

	s = (const uchar*)str;
	c = s[0];
	if(c < 0x80){
		*r = c;
		return 1;
	}
	if((c & 0xE0) == 0xC0){
		n = 2;
		v = c & 0x1F;
		min = 0x80;
	}else if((c & 0xF0) == 0xE0){
		n = 3;
		v = c & 0x0F;
		min = 0x800;
	}else if((c & 0xF8) == 0xF0){
		n = 4;
		v = c & 0x07;
		min = 0x10000;
	}else{
		*r = Runeerror;
		return 1;
	}
	for(i = 1; i < n; i++){
		if((s[i] & 0xC0) != 0x80){
			*r = Runeerror;
			return 1;
		}
		v = v<<6 | (s[i] & 0x3F);
	}
	if(v < min || v > Runemax || (v >= 0xD800 && v <= 0xDFFF)){
		*r = Runeerror;
		return 1;
	}
	*r = v;
	return n;
}

int
runetochar(char *str, const Rune *rp)
{
	uchar *s;
	Rune r;

	s = (uchar*)str;
	r = *rp;
	if(r > Runemax || (r >= 0xD800 && r <= 0xDFFF))
		r = Runeerror;
	if(r < 0x80){
		s[0] = r;
		return 1;
	}
	if(r < 0x800){
		s[0] = 0xC0 | r>>6;
		s[1] = 0x80 | (r & 0x3F);
		return 2;
	}
	if(r < 0x10000){
		s[0] = 0xE0 | r>>12;
		s[1] = 0x80 | (r>>6 & 0x3F);
		s[2] = 0x80 | (r & 0x3F);
		return 3;
	}
	s[0] = 0xF0 | r>>18;
	s[1] = 0x80 | (r>>12 & 0x3F);
	s[2] = 0x80 | (r>>6 & 0x3F);
	s[3] = 0x80 | (r & 0x3F);
	return 4;
}

int
runelen(Rune r)
{
	char buf[UTFmax];

	return runetochar(buf, &r);
}

/* are there enough bytes in s[0..n) for a whole rune? */
int
fullrune(const char *str, int n)
{
	int c;

	if(n <= 0)
		return 0;
	c = (uchar)str[0];
	if(c < 0xC0)
		return 1;
	if(c < 0xE0)
		return n >= 2;
	if(c < 0xF0)
		return n >= 3;
	return n >= 4;
}

int
utflen(const char *s)
{
	Rune r;
	int n;

	for(n = 0; *s != 0; n++)
		s += chartorune(&r, s);
	return n;
}

char*
utfrune(const char *s, Rune c)
{
	Rune r;
	int n;

	if(c < Runeself)
		return strchr(s, c);
	for(; *s != 0; s += n){
		n = chartorune(&r, s);
		if(r == c)
			return (char*)s;
	}
	return nil;
}
