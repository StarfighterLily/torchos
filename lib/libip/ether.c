#include <u.h>
#include <libc.h>
#include <ip.h>

/*
 * An interface's Ethernet address, as #l gives it.
 */

static int
hex(int c)
{
	if(c >= '0' && c <= '9')
		return c - '0';
	if(c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	return -1;
}

int
myetheraddr(uchar *ea, char *dir)
{
	char name[128], buf[2*Etheraddrlen+1];
	int fd, n, i;

	snprint(name, sizeof name, "%s/addr", dir);
	if((fd = open(name, OREAD)) < 0)
		return -1;
	n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if(n != 2*Etheraddrlen)
		return -1;
	for(i = 0; i < Etheraddrlen; i++){
		if(hex(buf[2*i]) < 0 || hex(buf[2*i+1]) < 0)
			return -1;
		ea[i] = hex(buf[2*i])<<4 | hex(buf[2*i+1]);
	}
	return 0;
}
