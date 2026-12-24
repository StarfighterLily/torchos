# mksyms.awk: the kernel's symbol table, for panic's backtraces, as tools/mksyms.py makes it, on Torch, where the
# kernel is linked by Torch's ld (tools/ccbuild.py's build, N14): nm -n's lines in, syms.c out, the same bytes.
#
#	nm -n torch.nosyms | awk -f mksyms.awk >syms.c	the table for that kernel's functions
#	awk -f mksyms.awk /dev/null >nosyms.c		a table with nothing in it, for the first link
#
# A function is a symbol of code, T or t; nm -n has them by address then name, as mksyms.py sorts them. The
# addresses stay text: awk's numbers are doubles, which a kernel's 64-bit addresses don't fit.
BEGIN {
	n = 0
}
NF == 3 && ($2 == "T" || $2 == "t") {
	addr[n] = $1
	name[n] = $3
	n++
}
END {
	print "/* the kernel's symbol table, made from its first link's functions (tools/mksyms.py; mksyms.awk on Torch): do not edit */"
	print "#include \"u.h\""
	print ""
	print "#define SYMS __attribute__((section(\".syms\"), used))"
	print ""
	print "SYMS const u32 nsym = " n ";"
	print "SYMS const u64 symaddr[] = {"
	for(i = 0; i < n; i++)
		print "\t0x" addr[i] "ULL,"
	if(n == 0)
		print "\t0,"
	print "};"
	print "SYMS const u32 symname[] = {"
	off = 0
	for(i = 0; i < n; i++){
		print "\t" off ","
		off += length(name[i]) + 1
	}
	if(n == 0)
		print "\t0,"
	print "};"
	print "SYMS const char symnames[] ="
	for(i = 0; i < n; i++)
		print "\t\"" name[i] "\\0\""
	if(n == 0)
		print "\t\"\""
	print ";"
}
