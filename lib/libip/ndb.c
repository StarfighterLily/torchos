#include <u.h>
#include <libc.h>
#include <ip.h>

/*
 * ndb, the network database (ndb(6)): text, read whole. An entry is a line
 * of attr=value pairs, and the indented lines after it; # starts a comment;
 * a value with blanks in it is in double quotes. An attribute alone has an
 * empty value.
 */

enum {
	Maxfile	= 256*1024,
};

static void
freeentry(Ndbtuple *t)
{
	Ndbtuple *next;

	for(; t != nil; t = next){
		next = t->next;
		free(t);
	}
}

void
ndbclose(Ndb *db)
{
	int i;

	if(db == nil)
		return;
	for(i = 0; i < db->n; i++)
		freeentry(db->entry[i]);
	free(db->entry);
	free(db);
}

/* the file, with a 0 after it, or nil */
static char*
readfile(char *name)
{
	char *s;
	long n, k;
	int fd;

	if((fd = open(name, OREAD)) < 0)
		return nil;
	s = malloc(Maxfile+1);
	if(s == nil){
		close(fd);
		return nil;
	}
	for(n = 0; n < Maxfile && (k = read(fd, s+n, Maxfile-n)) > 0; n += k)
		;
	close(fd);
	s[n] = 0;
	return s;
}

/* the pair at p, after the tuple *l points at; what's left of the line */
static char*
pair(char *p, Ndbtuple ***l)
{
	Ndbtuple *t;
	char *e;
	int n;

	t = mallocz(sizeof *t, 1);
	if(t == nil)
		return nil;
	for(n = 0; *p != 0 && *p != '=' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '#'; p++)
		if(n < (int)sizeof t->attr - 1)
			t->attr[n++] = *p;
	if(*p == '='){
		p++;
		n = 0;
		if(*p == '"'){
			for(p++, e = p; *e != 0 && *e != '"' && *e != '\n'; e++)
				;
		}else
			for(e = p; *e != 0 && *e != ' ' && *e != '\t' && *e != '\n' && *e != '\r'; e++)
				;
		for(; p < e; p++)
			if(n < (int)sizeof t->val - 1)
				t->val[n++] = *p;
		if(*p == '"')
			p++;
	}
	if(t->attr[0] == 0){
		free(t);
		return *p != 0 && *p != '\n' ? p+1 : p;	/* a stray =, or some such */
	}
	**l = t;
	*l = &t->next;
	return p;
}

/* s's entries, added to db's: -1 if there's no memory */
static int
parse(Ndb *db, char *s)
{
	Ndbtuple **l, **e;
	int indent;

	l = nil;
	while(*s != 0){
		indent = *s == ' ' || *s == '\t';
		while(*s == ' ' || *s == '\t' || *s == '\r')
			s++;
		if(*s == '#' || *s == '\n'){
			while(*s != 0 && *s != '\n')
				s++;
			if(*s != 0)
				s++;
			continue;
		}
		if(*s == 0)
			break;
		if(!indent || l == nil){
			if((db->n & 15) == 0){
				e = realloc(db->entry, (db->n + 16) * sizeof db->entry[0]);
				if(e == nil)
					return -1;
				db->entry = e;
			}
			db->entry[db->n] = nil;
			l = &db->entry[db->n++];
		}
		while(*s != 0 && *s != '\n' && *s != '#'){
			if(*s == ' ' || *s == '\t' || *s == '\r'){
				s++;
				continue;
			}
			if((s = pair(s, &l)) == nil)
				return -1;
		}
		while(*s != 0 && *s != '\n')
			s++;
		if(*s != 0)
			s++;
	}
	return 0;
}

Ndb*
ndbopen(char **files)
{
	char *s;
	Ndb *db;
	int r;

	db = mallocz(sizeof *db, 1);
	if(db == nil)
		return nil;
	for(; *files != nil; files++){
		if((s = readfile(*files)) == nil)
			continue;
		r = parse(db, s);
		free(s);
		if(r < 0){
			ndbclose(db);
			return nil;
		}
	}
	return db;
}

char*
ndbget(Ndbtuple *t, char *attr)
{
	for(; t != nil; t = t->next)
		if(strcmp(t->attr, attr) == 0)
			return t->val;
	return nil;
}

Ndbtuple*
ndbsearch(Ndb *db, int *at, char *attr, char *val)
{
	Ndbtuple *t;

	while(*at < db->n)
		for(t = db->entry[(*at)++]; t != nil; t = t->next)
			if(strcmp(t->attr, attr) == 0 && (val == nil || strcmp(t->val, val) == 0))
				return db->entry[*at - 1];
	return nil;
}
