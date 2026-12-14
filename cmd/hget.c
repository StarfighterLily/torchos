#include <u.h>
#include <libc.h>
#include <bio.h>
#include <sec.h>

/*
 * hget [-v] [-o file] url: the page at a URL, to standard output or a file
 * (hget(1)). HTTP/1.1 as RFC 9112 has it, a connection a page: a length, or
 * chunks, or the connection's end says where the page stops, and one that
 * stops short is an error. Redirections are followed, so many. https is
 * the same over TLS (libsec's tlsclient).
 */

enum {
	Maxline	= 4096,
	Maxurl	= 2048,
	Maxmoves = 10,
	Bufsize	= 16*1024,
};

typedef struct Url Url;
struct Url {
	int	tls;
	char	host[256];
	char	port[16];
	char	path[Maxurl];
};

static int verbose;
static char moved[Maxurl];

static void
usage(void)
{
	fprint(2, "usage: hget [-v] [-o file] url\n");
	exits("usage");
}

static int
lower(int c)
{
	return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

/* does s begin with word, in either case? What's after it, or nil */
static char*
prefix(char *s, char *word)
{
	for(; *word != 0; s++, word++)
		if(lower(*s) != lower(*word))
			return nil;
	return s;
}

static void
parseurl(char *s, Url *u)
{
	char *p, *e;
	int n;

	u->tls = 0;
	if((p = prefix(s, "https://")) != nil)
		u->tls = 1;
	else if((p = prefix(s, "http://")) == nil){
		if(strstr(s, "://") != nil)
			sysfatal("%s: not a kind of url I know", s);
		p = s;
	}
	for(e = p; *e != 0 && *e != '/' && *e != '?' && *e != '#'; e++)
		;
	n = e - p;
	if(n == 0 || n >= (int)sizeof u->host)
		sysfatal("%s: no host in the url", s);
	memmove(u->host, p, n);
	u->host[n] = 0;
	strcpy(u->port, u->tls ? "443" : "80");
	if((p = strchr(u->host, ':')) != nil){
		*p++ = 0;
		if(*p != 0)
			strecpy(u->port, u->port + sizeof u->port, p);
	}
	p = u->path;
	if(*e != '/')
		*p++ = '/';
	for(; *e != 0 && *e != '#' && p < u->path + sizeof u->path - 4; e++)
		if(*e <= ' ' || *e == 0x7f)
			p += snprint(p, 4, "%%%02X", *e & 0xff);	/* so that it can't end the request */
		else
			*p++ = *e;
	*p = 0;
}

/* a line of the header, without its end; nil at the connection's */
static char*
line(Biobuf *b)
{
	static char buf[Maxline];
	int c, n;

	n = 0;
	while((c = Bgetc(b)) >= 0 && c != '\n')
		if(n < Maxline-1)
			buf[n++] = c;
	if(c < 0 && n == 0)
		return nil;
	if(n > 0 && buf[n-1] == '\r')
		n--;
	buf[n] = 0;
	if(verbose)
		fprint(2, "%s\n", buf);
	return buf;
}

/* the port the url needn't say */
static char*
defport(Url *u)
{
	return u->tls ? "443" : "80";
}

static vlong
number(char *s, int base)
{
	vlong v;
	int d, c;

	while(*s == ' ' || *s == '\t')
		s++;
	v = -1;
	for(; *s != 0; s++){
		c = lower(*s);
		d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 99;
		if(d >= base || v > (1LL<<55))
			break;
		v = (v < 0 ? 0 : v)*base + d;
	}
	return v;
}

/* n bytes (or, -1, all there are) from b to out; how many weren't there */
static vlong
copy(Biobuf *b, int out, vlong n)
{
	static char buf[Bufsize];
	long k, want;

	while(n != 0){
		want = n < 0 || n > Bufsize ? Bufsize : n;
		k = Bread(b, buf, want);
		if(k <= 0)
			break;
		if(write(out, buf, k) != k)
			sysfatal("write: %r");
		if(n > 0)
			n -= k;
	}
	return n < 0 ? 0 : n;
}

static void
chunks(Biobuf *b, int out)
{
	vlong n;
	char *s;

	for(;;){
		if((s = line(b)) == nil || (n = number(s, 16)) < 0)
			sysfatal("the page stops short");
		if(n == 0)
			break;
		if(copy(b, out, n) > 0 || line(b) == nil)
			sysfatal("the page stops short");
	}
	while((s = line(b)) != nil && *s != 0)
		;
}

/* the page u names, to out: 1 if it's been moved, to what moved says */
static int
get(Url *u, int out)
{
	char addr[300], *s, *v, *port;
	int fd, tfd, code, chunked, i;
	vlong len;
	Biobuf b;

	snprint(addr, sizeof addr, "tcp!%s!%s", u->host, u->port);
	if((fd = dial(addr, nil, nil, nil)) < 0)
		sysfatal("%s: %r", u->host);
	if(u->tls){
		if((tfd = tlsclient(fd, u->host, nil)) < 0)
			sysfatal("%r");
		close(fd);
		fd = tfd;
	}
	port = strcmp(u->port, defport(u)) == 0 ? "" : u->port;
	fprint(fd, "GET %s HTTP/1.1\r\nHost: %s%s%s\r\nUser-Agent: hget\r\nAccept: */*\r\nConnection: close\r\n\r\n",
		u->path, u->host, *port != 0 ? ":" : "", port);
	Binit(&b, fd, OREAD);
	code = 0;
	for(;;){
		if((s = line(&b)) == nil)
			sysfatal("%s: no answer: %r", u->host);
		if((v = prefix(s, "HTTP/1.")) == nil || strlen(v) < 5)
			sysfatal("%s: that isn't http: %s", u->host, s);
		code = number(v+2, 10);
		s = strdup(s);
		len = -1;
		chunked = 0;
		moved[0] = 0;
		for(;;){
			char *h = line(&b);
			if(h == nil)
				sysfatal("%s: the header stops short", u->host);
			if(*h == 0)
				break;
			if((v = prefix(h, "content-length:")) != nil)
				len = number(v, 10);
			else if((v = prefix(h, "transfer-encoding:")) != nil)
				chunked = strstr(v, "chunked") != nil;
			else if((v = prefix(h, "location:")) != nil){
				while(*v == ' ' || *v == '\t')
					v++;
				strecpy(moved, moved + sizeof moved, v);
			}
		}
		if(code/100 != 1)
			break;
		free(s);			/* a 100, and its like: another comes */
	}
	if(code/100 == 3 && moved[0] != 0){
		close(fd);
		free(s);
		return 1;
	}
	if(code/100 != 2){
		for(i = 0; s[i] != 0 && s[i] != ' '; i++)
			;
		sysfatal("%s%s:%s", u->host, u->path, s+i);
	}
	if(chunked)
		chunks(&b, out);
	else if(copy(&b, out, len) > 0)
		sysfatal("the page stops short");
	close(fd);
	free(s);
	return 0;
}

/* where moved is, from u */
static void
relative(Url *u)
{
	char buf[2*Maxurl], *p, *scheme;

	if(strstr(moved, "://") != nil){
		parseurl(moved, u);
		return;
	}
	scheme = u->tls ? "https" : "http";
	if(moved[0] == '/' && moved[1] == '/')
		snprint(buf, sizeof buf, "%s:%s", scheme, moved);
	else if(moved[0] == '/')
		snprint(buf, sizeof buf, "%s://%s:%s%s", scheme, u->host, u->port, moved);
	else{
		if((p = strrchr(u->path, '/')) != nil)
			p[1] = 0;
		snprint(buf, sizeof buf, "%s://%s:%s%s%s", scheme, u->host, u->port, u->path, moved);
	}
	parseurl(buf, u);
}

void
main(int argc, char **argv)
{
	static Url u;
	char *file;
	int i, out;

	argv0 = "hget";
	file = nil;
	ARGBEGIN{
	case 'v':
		verbose = 1;
		break;
	case 'o':
		file = EARGF(usage());
		break;
	default:
		usage();
	}ARGEND
	if(argc != 1)
		usage();
	parseurl(argv[0], &u);
	out = 1;
	if(file != nil && (out = create(file, OWRITE, 0666)) < 0)
		sysfatal("%s: %r", file);
	for(i = 0; get(&u, out); i++){
		if(i == Maxmoves)
			sysfatal("%s: moved again and again", argv[0]);
		relative(&u);
	}
	exits(nil);
}
