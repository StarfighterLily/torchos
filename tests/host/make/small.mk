# small.mk: a program by the rules nobody wrote, with our own CC so both makes say the same
CC = cc
CFLAGS = -O
CPPFLAGS =
LDFLAGS =
TARGET_ARCH =
all: d/a.o prog
prog: d/a.o d/b.o
	$(CC) -o $@ $^
d/a.o d/b.o: d/h.h
.c.o:
	$(CC) $(CFLAGS) -c -o $@ $<
clean:
	rm -f prog d/*.o
.PHONY: all clean
