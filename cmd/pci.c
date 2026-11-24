#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * pci: the PCI functions, from /dev/pci (#P), each with what kind of
 * thing it is. Without -v the windows (whose addresses are the firmware's
 * choice) are left out, so the list is the same wherever the machine is.
 */

typedef struct Kind Kind;
struct Kind {
	int	class;
	int	sub;		/* -1: any */
	int	iface;		/* -1: any */
	char	*name;
};

/* PCI Code and ID Assignment Specification 1.11, chapter 1: the classes Torch is likely to meet; first match wins */
static Kind kinds[] = {
	{0x01, 0x00, -1, "scsi"},
	{0x01, 0x01, -1, "ide"},
	{0x01, 0x06, -1, "sata"},
	{0x01, 0x08, 0x02, "nvme"},
	{0x01, -1, -1, "storage"},
	{0x02, 0x00, -1, "ethernet"},
	{0x02, -1, -1, "network"},
	{0x03, 0x00, -1, "vga"},
	{0x03, -1, -1, "display"},
	{0x04, 0x01, -1, "audio"},
	{0x04, 0x03, -1, "hda"},
	{0x04, -1, -1, "multimedia"},
	{0x05, -1, -1, "memory"},
	{0x06, 0x00, -1, "host bridge"},
	{0x06, 0x01, -1, "isa bridge"},
	{0x06, 0x04, -1, "pci bridge"},
	{0x06, -1, -1, "bridge"},
	{0x07, -1, -1, "communication"},
	{0x08, -1, -1, "system"},
	{0x09, -1, -1, "input"},
	{0x0c, 0x03, 0x00, "usb uhci"},
	{0x0c, 0x03, 0x10, "usb ohci"},
	{0x0c, 0x03, 0x20, "usb ehci"},
	{0x0c, 0x03, 0x30, "usb xhci"},
	{0x0c, 0x03, -1, "usb"},
	{0x0c, 0x05, -1, "smbus"},
	{0x0c, -1, -1, "serial bus"},
	{0x0d, -1, -1, "wireless"},
	{0xff, -1, -1, "unassigned"},
};

static char*
kind(char *ccr)
{
	char *f[3];
	char buf[16];
	int c, s, i;
	usize k;

	strecpy(buf, buf + sizeof buf, ccr);
	if(getfields(buf, f, 3, 0, ".") != 3)
		return "?";
	c = strtol(f[0], nil, 16);
	s = strtol(f[1], nil, 16);
	i = strtol(f[2], nil, 16);
	for(k = 0; k < nelem(kinds); k++)
		if(kinds[k].class == c && (kinds[k].sub < 0 || kinds[k].sub == s) && (kinds[k].iface < 0 || kinds[k].iface == i))
			return kinds[k].name;
	return "other";
}

void
main(int argc, char *argv[])
{
	Biobuf *in, out;
	char *line, *f[32];
	int vflag, n, i, j, w;

	vflag = 0;
	ARGBEGIN{
	case 'v':
		vflag = 1;
		break;
	default:
		fprint(2, "usage: pci [-v]\n");
		exits("usage");
	}ARGEND

	if((in = Bopen("/dev/pci", OREAD)) == nil)
		sysfatal("/dev/pci: %r");
	Binit(&out, 1, OWRITE);
	/*
	 * each line: bdf class vid/did, irq and how if its interrupt is on, then barN [io] address size
	 * for each window, then the driver if there is one
	 */
	while((line = Brdstr(in, '\n', 1)) != nil){
		n = getfields(line, f, nelem(f), 1, " ");
		if(n >= 3){
			Bprint(&out, "%s %s %s  %s", f[0], f[1], f[2], kind(f[1]));
			for(i = 3; i < n; i++){
				if(strcmp(f[i], "irq") == 0 && i+1 < n){
					Bprint(&out, "  irq %s", f[++i]);
					continue;
				}
				if(strncmp(f[i], "bar", 3) != 0){
					Bprint(&out, "  %s", f[i]);
					continue;
				}
				w = i+1 < n && strcmp(f[i+1], "io") == 0 ? 4 : 3;
				if(vflag){
					Bprint(&out, " ");
					for(j = i; j < i+w && j < n; j++)
						Bprint(&out, " %s", f[j]);
				}
				i += w - 1;
			}
			Bprint(&out, "\n");
		}
		free(line);
	}
	Bterm(&out);
	Bterm(in);
	exits(nil);
}
