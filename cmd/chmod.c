#include <u.h>
#include <libc.h>

/*
 * chmod mode file...: change files' permissions (Plan 9's). mode is
 * octal (755), or [ugoa]*[+-=][rwxal]+: whose bits (u, g, o, or a for
 * all three, the default) and which: r w x, and a for append only and
 * l for exclusive use, which are the file's, not anyone's. One owner
 * (D7) means only u's bits are asked about, but all nine are kept.
 */

static int
newmode(char *s, u32 old, u32 *new)
{
	u32 who, what, m;
	char op;

	if(*s >= '0' && *s <= '7'){
		m = 0;
		for(; *s != 0; s++){
			if(*s < '0' || *s > '7' || m > 0777)
				return -1;
			m = m*8 + *s - '0';
		}
		if(m > 0777)
			return -1;
		*new = (old & ~0777) | m;
		return 0;
	}
	who = 0;
	for(;; s++){
		if(*s == 'u')
			who |= 0700;
		else if(*s == 'g')
			who |= 0070;
		else if(*s == 'o')
			who |= 0007;
		else if(*s == 'a')
			who |= 0777;
		else
			break;
	}
	if(who == 0)
		who = 0777;
	op = *s++;
	if(op != '+' && op != '-' && op != '=')
		return -1;
	what = 0;
	for(; *s != 0; s++){
		switch(*s){
		case 'r': what |= 0444; break;
		case 'w': what |= 0222; break;
		case 'x': what |= 0111; break;
		case 'a': what |= DMAPPEND; break;
		case 'l': what |= DMEXCL; break;
		default: return -1;
		}
	}
	m = (what & who) | (what & (DMAPPEND|DMEXCL));
	if(op == '+')
		*new = old | m;
	else if(op == '-')
		*new = old & ~m;
	else
		*new = (old & ~(who | DMAPPEND | DMEXCL)) | m;
	return 0;
}

void
main(int argc, char *argv[])
{
	char *status;
	Dir d, nd;
	u32 mode;

	/* not ARGBEGIN: -w is a mode */
	argc--;
	argv++;
	if(argc < 2 || newmode(argv[0], 0, &mode) < 0)
		goto Usage;
	status = nil;
	for(int i = 1; i < argc; i++){
		if(dirstat(argv[i], &d) < 0 || newmode(argv[0], d.mode, &mode) < 0){
			fprint(2, "chmod: %s: %r\n", argv[i]);
			status = "errors";
			continue;
		}
		nulldir(&nd);
		nd.mode = mode;
		if(dirwstat(argv[i], &nd) < 0){
			fprint(2, "chmod: %s: %r\n", argv[i]);
			status = "errors";
		}
	}
	exits(status);
Usage:
	fprint(2, "usage: chmod 755|[ugoa][+-=][rwxal] file...\n");
	exits("usage");
}
