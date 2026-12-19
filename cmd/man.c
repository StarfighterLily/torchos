#include <u.h>
#include <libc.h>
#include <bio.h>

/*
 * man [section] name ...: format manual pages from /sys/man.
 * The subset here covers the page markup used by this system.
 */

static Biobuf out;
static int exmode;
static int rsindent;
static int tpnext;
static int afterth;

static void
usage(void)
{
	fprint(2, "usage: man [-aw] [section] name ...\n");
	exits("usage");
}

static char*
trim(char *s)
{
	char *p;

	while(*s == ' ' || *s == '\t')
		s++;
	p = s + strlen(s);
	while(p > s && (p[-1] == '\n' || p[-1] == '\r' || p[-1] == ' ' || p[-1] == '\t'))
		p--;
	*p = 0;
	return s;
}

static void
unescape(char *d, char *s)
{
	char *q;

	q = d;
	while(*s){
		if(*s == '\\' && s[1]){
			if(s[1] == '-' || s[1] == 'e'){
				*q++ = s[1] == '-' ? '-' : '\\';
				s += 2;
				continue;
			}
			if(s[1] == 'f' && s[2]){
				s += 3;
				continue;
			}
		}
		*q++ = *s++;
	}
	*q = 0;
}

static char*
macroargs(char *line)
{
	char *p;

	p = line;
	while(*p && *p != ' ' && *p != '\t')
		p++;
	if(*p)
		*p++ = 0;
	return trim(p);
}

static void
printindent(int n)
{
	int i;

	for(i = 0; i < n; i++)
		Bputc(&out, ' ');
}

static void
printargs(char *args)
{
	char *p, *word;
	int quote, first, last;

	p = args;
	first = 1;
	last = 0;
	while(*p){
		while(*p == ' ' || *p == '\t')
			p++;
		if(*p == 0)
			break;
		if(*p == '"'){
			p++;
			quote = 1;
		}else
			quote = 0;
		word = p;
		while(*p && (quote ? *p != '"' : (*p != ' ' && *p != '\t')))
			p++;
		if(*p && quote)
			*p++ = 0;
		else if(*p)
			*p++ = 0;
		unescape(word, word);
		if(!first && word[0] != ',' && word[0] != ')' && !((word[0] == '.') && strlen(word) == 1) && word[0] != ';' && word[0] != ':' && last != '(')
			Bputc(&out, ' ');
		Bprint(&out, "%s", word);
		last = word[strlen(word)-1];
		first = 0;
	}
}

static void
format(char *path)
{
	Biobuf *in;
	char *line, *copy, *args, *macro, buf[4096];
	int len;

	in = Bopen(path, OREAD);
	if(in == nil)
		return;
	while((line = Brdline(in, '\n')) != nil){
		len = Blinelen(in);
		copy = buf;
		if(len + 1 > (int)sizeof buf)
			copy = malloc(len + 1);
		memcpy(copy, line, len);
		copy[len] = 0;
		if(len > 0 && copy[len-1] == '\n')
			copy[--len] = 0;
		if(len > 0 && copy[len-1] == '\r')
			copy[--len] = 0;
		trim(copy);
		if(copy[0] == '.' && (copy[1] == 0 || copy[1] == ' ' || copy[1] == '\t')){
			macro = copy + 1;
			args = macroargs(macro);
			macro = copy + 1;
		}else if(copy[0] == '.'){
			macro = copy + 1;
			args = macroargs(macro);
		}else
			macro = nil;

		if(macro != nil){
			if(strcmp(macro, "TH") == 0){
				char *p;
				p = args;
				while(*p && *p != ' ' && *p != '\t')
					p++;
				if(*p){
					*p++ = 0;
					while(*p == ' ' || *p == '\t')
						p++;
					Bprint(&out, "%s(%s)\n\n", args, p);
				}else
					Bprint(&out, "%s\n\n", args);
				afterth = 1;
			}else if(strcmp(macro, "SH") == 0 || strcmp(macro, "SS") == 0){
				if(afterth)
					Bprint(&out, "%s\n", args);
				else
					Bprint(&out, "\n%s\n", args);
				afterth = 0;
			}else if(strcmp(macro, "PP") == 0 || strcmp(macro, "PD") == 0){
				if(strcmp(macro, "PP") == 0)
					Bprint(&out, "\n");
			}else if(strcmp(macro, "TP") == 0){
				Bprint(&out, "\n");
				if(*args){
					printindent(rsindent + 2);
					printargs(args);
					Bputc(&out, '\n');
				}
				tpnext = 1;
		}else if(strcmp(macro, "TF") == 0){
		}else if(strcmp(macro, "IP") == 0){
				Bprint(&out, "\n");
				printindent(rsindent + 2);
				printargs(args);
				Bputc(&out, '\n');
				tpnext = 1;
		}else if(strcmp(macro, "EX") == 0){
				Bprint(&out, "\n");
				exmode = 1;
		}else if(strcmp(macro, "EE") == 0){
				exmode = 0;
				Bprint(&out, "\n");
			}else if(strcmp(macro, "nf") == 0){
				exmode = 1;
		}else if(strcmp(macro, "fi") == 0){
				exmode = 0;
		}else if(strcmp(macro, "RS") == 0){
				rsindent += 4;
		}else if(strcmp(macro, "RE") == 0){
				rsindent -= 4;
			if(rsindent < 0)
				rsindent = 0;
		}else if(strcmp(macro, "B") == 0 || strcmp(macro, "I") == 0 ||
			strcmp(macro, "BR") == 0 || strcmp(macro, "BI") == 0 ||
			strcmp(macro, "RB") == 0 || strcmp(macro, "RI") == 0 ||
			strcmp(macro, "IB") == 0 || strcmp(macro, "IR") == 0){
				if(tpnext){
					printindent(rsindent + 2);
					tpnext = 0;
				}
				printargs(args);
				Bputc(&out, '\n');
			}
		}else{
			char *escaped;
			escaped = malloc(len + 1);
			if(escaped == nil){
				if(copy != buf)
					free(copy);
				continue;
			}
			if(exmode || rsindent)
				printindent(rsindent + (exmode ? 4 : 0));
			else if(tpnext){
				printindent(rsindent + 4);
				tpnext = 0;
			}
			unescape(escaped, copy);
			Bprint(&out, "%s\n", escaped);
			free(escaped);
		}
		if(copy != buf)
			free(copy);
	}
	Bterm(in);
}

static int
page(char *name, char *section, int all, int where)
{
	char path[512];
	Dir d;
	int found;

	found = 0;
	if(section != nil){
		snprint(path, sizeof path, "/sys/man/%s/%s", section, name);
		if(dirstat(path, &d) >= 0 && !(d.mode & DMDIR)){
			found = 1;
			if(where)
				Bprint(&out, "%s\n", path);
			else
				format(path);
		}
	}else{
		static char *sections[] = {"1", "2", "3", "4", "6", "8", nil};
		int i;
		for(i = 0; sections[i] != nil; i++){
			snprint(path, sizeof path, "/sys/man/%s/%s", sections[i], name);
			if(dirstat(path, &d) >= 0 && !(d.mode & DMDIR)){
				found = 1;
				if(where)
					Bprint(&out, "%s\n", path);
				else
					format(path);
				if(!all)
					break;
			}
		}
	}
	if(!found)
		fprint(2, "man: %s: no manual page\n", name);
	return found;
}

void
main(int argc, char *argv[])
{
	char *section, *dot, path[512];
	int i, all, where, any, ok;

	all = 0;
	where = 0;
	ARGBEGIN{
	case 'a':
		all = 1;
		break;
	case 'w':
		where = 1;
		break;
	default:
		usage();
	}ARGEND
	if(argc == 0)
		usage();

	Binit(&out, 1, OWRITE);
	any = 0;
	ok = 1;
	exmode = 0;
	rsindent = 0;
	tpnext = 0;
	afterth = 0;
	for(i = 0; i < argc; i++){
		section = nil;
		if(i + 1 < argc && strlen(argv[i]) == 1 && argv[i][0] >= '1' && argv[i][0] <= '8'){
			section = argv[i++];
		}
		dot = strchr(argv[i], '(');
		if(dot != nil){
			char *end;
			*dot++ = 0;
			end = strchr(dot, ')');
			if(end != nil)
				*end = 0;
			section = dot;
		}
		if(strchr(argv[i], '/') != nil){
			Dir d;
			snprint(path, sizeof path, "%s", argv[i]);
			if(dirstat(path, &d) >= 0 && !(d.mode & DMDIR))
				format(path);
			else{
				fprint(2, "man: %s: no manual page\n", argv[i]);
				ok = 0;
			}
		}else{
			if(!page(argv[i], section, all, where))
				ok = 0;
		}
		any = 1;
	}
	Bterm(&out);
	exits(ok && any ? nil : "no manual page");
}
