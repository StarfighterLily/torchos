# glob.mk: file names by pattern
all: d/*.c no*thing.x
	echo $(wildcard d/*) : $(wildcard d/*.c d/*.h) : $(wildcard d/*/*.c) : $(wildcard d/[ab].c) : $(wildcard d/[!a].c) : $(wildcard d/?.txt)
	echo $(wildcard d) $(wildcard none) $(wildcard d/a.c none d/b.c) $(wildcard */sub/*.c) $(sort $(dir $(wildcard d/*/*)))
	echo $^
no*thing.x: ; echo $@
