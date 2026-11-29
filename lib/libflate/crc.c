#include <u.h>
#include <libc.h>
#include "flate.h"

/* the CRC of RFC 1952 (and PNG): polynomial 0xEDB88320, the bits backwards, inverted before and after */

enum {
	Poly	= 0xEDB88320U,
};

u32
crc32(u32 crc, void *v, usize n)
{
	static u32 tab[256];
	uchar *p;
	u32 c;

	if(tab[255] == 0)
		for(int i = 0; i < 256; i++){
			c = i;
			for(int k = 0; k < 8; k++)
				c = c & 1 ? c>>1 ^ Poly : c>>1;
			tab[i] = c;
		}
	p = v;
	crc = ~crc;
	while(n-- > 0)
		crc = tab[(crc ^ *p++) & 0xFF] ^ crc>>8;
	return ~crc;
}
