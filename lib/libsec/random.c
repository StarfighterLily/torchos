/*
 * random.c: random bytes for keys, from the kernel's (#c/random: ChaCha20
 * stirred with the interrupts' timing and the CPU's own random numbers,
 * kernel/port/random.c).
 */
#include <u.h>
#include <libc.h>
#include "sec.h"

int
genrandom(uchar *p, int n)
{
	int fd;
	long k;

	fd = open("/dev/random", OREAD);
	if(fd < 0)
		return -1;
	while(n > 0){
		k = read(fd, p, n);
		if(k <= 0){
			if(k == 0)
				werrstr("/dev/random ended");
			close(fd);
			return -1;
		}
		p += k;
		n -= k;
	}
	close(fd);
	return 0;
}
