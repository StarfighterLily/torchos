/*
 * hearthsys.h, the kernel's: what Hearth's shared code (port/hearth/)
 * is given here. tools/hearth/hearthsys.h gives the host tools the same
 * names (docs/storage.md, "In the kernel: #H").
 */
#include "u.h"
#include "lib.h"
#include "port.h"
#include "archfns.h"		/* setlabel and up, for waserror */
#include "error.h"

static inline char*
herrstr(void)
{
	return up->errstr;
}
