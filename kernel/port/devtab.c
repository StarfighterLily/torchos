#include "u.h"
#include "lib.h"
#include "port.h"

/*
 * The kernel's devices, by letter (docs/files.md, "Devices"). Each is a
 * Dev in its own file; reset and init are called in this order.
 */

extern Dev consdevtab, rootdevtab, pipedevtab, procdevtab, envdevtab, mousedevtab, srvdevtab, mntdevtab, segdevtab, platdevtab,
	sddevtab, hearthdevtab, kerndevtab, etherdevtab, ipdevtab, fbdevtab, usbdevtab, audiodevtab, dupdevtab, uartdevtab;

Dev *devtab[] = {
	&rootdevtab,
	&consdevtab,
	&pipedevtab,
	&procdevtab,
	&envdevtab,
	&mousedevtab,
	&srvdevtab,
	&mntdevtab,
	&segdevtab,
	&platdevtab,
	&sddevtab,
	&hearthdevtab,
	&kerndevtab,
	&etherdevtab,
	&ipdevtab,
	&fbdevtab,
	&usbdevtab,
	&audiodevtab,
	&dupdevtab,
	&uartdevtab,
	nil,
};
