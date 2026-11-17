/*
 * error.h: the kernel's error strings (docs/kernel.md, "Errors in the
 * kernel"). A program sees them through errstr, so they are words for
 * people, and they're compared by tests: change one and its transcripts.
 */
#define Enomem		"out of memory"
#define Eintr		"interrupted"
#define Enonexist	"file does not exist"
#define Eperm		"permission denied"
#define Einuse		"file in use"
#define Ehungup		"i/o on hungup channel"
#define Ebadfd		"fd out of range or not open"
#define Ebadarg		"bad arg in system call"
#define Ebadusefd	"inappropriate use of fd"
#define Eisdir		"file is a directory"
#define Enotdir		"not a directory"
#define Etoolong	"name too long"
#define Ebadexec	"bad executable"
#define Enochild	"no living children"
#define Ebadsys		"bad system call"
#define Erdonly		"file system read-only"
#define Eexist		"file already exists"
#define Eshortstat	"stat buffer too small"
#define Ebadstat	"malformed stat buffer"
#define Enotnoted	"not in a note handler"
#define Egreg		"no such file in the device"
#define Etoobig	"write too long for a control file"
#define Ebadaddr	"bad address in system call"
#define Enotyet	"not in this kernel yet"
