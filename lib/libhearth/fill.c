/*
 * fill.c: a file or directory put into a Hearth being made, its parents
 * made as needed: mkhearth's -r, on the host (tools/hearth/mkhearth.c)
 * and on Torch (cmd/mkhearth.c) alike (docs/storage.md, "Tools").
 *
 * The includes are <> so each side's hearthsys.h is found by its -I, not
 * Torch's beside this file.
 */
#include <hearthsys.h>
#include <hearth.h>

/*
 * The directory path names, made as needed: its inode, held. path is
 * cut at each slash and put back. An error leaves inodes held: the
 * file system is being made, and an error ends that.
 */
static Hinode*
walkdir(Hfs *fs, char *path, u32 uid)
{
	Hinode *dp, *ip;
	char *s, *e, c;
	u64 ino;

	dp = higet(fs, Iroot);
	for(s = path; *s != 0; s = e){
		while(*s == '/')
			s++;
		if(*s == 0)
			break;
		for(e = s; *e != 0 && *e != '/'; e++)
			;
		c = *e;
		*e = 0;
		ino = hlookup(fs, dp, s, e - s);
		if(ino != 0)
			ip = higet(fs, ino);
		else
			ip = hcreate(fs, dp, s, DMDIR|0755, uid);
		*e = c;
		hiput(fs, dp);
		dp = ip;
		if((dp->d.mode & DMDIR) == 0)
			error(Enotdir);
	}
	return dp;
}

/*
 * path made a file or directory with these contents, mode, time (seconds)
 * and owner (nil or "" is torch); one there already is changed to them.
 * A path ending in a slash is a directory, as tar writes them; "." and
 * "" are the root, left as it is.
 */
void
hfill(Hfs *fs, char *path, int isdir, u32 mode, u64 mtime, char *owner, uchar *data, u64 len)
{
	Hinode *dp, *ip;
	char *slash, *name;
	u32 uid;
	u64 ino, t;

	while(path[0] == '.' && path[1] == '/')
		path += 2;
	while(*path == '/')
		path++;
	if(path[0] == 0 || strcmp(path, ".") == 0)
		return;
	uid = hnameid(fs, owner != nil && owner[0] != 0 ? owner : "torch");
	slash = strrchr(path, '/');
	if(slash != nil && slash[1] == 0){
		*slash = 0;
		slash = strrchr(path, '/');
	}
	if(slash != nil){
		*slash = 0;
		dp = walkdir(fs, path, uid);
		*slash = '/';
		name = slash+1;
	}else{
		dp = higet(fs, Iroot);
		name = path;
	}
	ino = hlookup(fs, dp, name, strlen(name));
	if(ino != 0){
		ip = higet(fs, ino);
		if(((ip->d.mode & DMDIR) != 0) != (isdir != 0))
			error("a file and a directory");
	}else
		ip = hcreate(fs, dp, name, (isdir ? DMDIR : 0) | (mode & 0777), uid);
	if(!isdir){
		htrunc(fs, ip, 0);
		if(len > 0)
			hwrite(fs, ip, data, len, 0);
	}
	ip->d.mode = (ip->d.mode & DMDIR) | (mode & 0777);
	t = mtime * 1000000000ULL;
	ip->d.atime = ip->d.mtime = ip->d.ctime = ip->d.btime = t;
	hiupdate(fs, ip);
	hiput(fs, ip);
	hiput(fs, dp);
}
