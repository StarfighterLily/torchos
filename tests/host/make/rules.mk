# rules.mk: patterns, static patterns, several rules for a target, automatic variables, prerequisites for the order alone
O := out
all: $(O)/d/a.o $(O)/d/sub/c.o $(O)/prog $(O)/both.h | $(O)/dir
.PHONY: all
$(O)/%.o: %.c
	cc -c -o $@ $< [$*] [$(@D) $(@F) $(<D) $(<F) $(*D) $(*F)]
# more of $(O)/%.o that is a better one: a shorter $*
$(O)/d/sub/%.o: d/sub/%.c d/h.h
	cc -sub -c -o $@ $< [$*] $^
$(O)/d/a.o: d/h.h d/x.txt
$(O)/d/a.o: d/h.h
OBJ := $(O)/s1.o $(O)/s2.o
$(OBJ): $(O)/%.o: d/x.txt %.gen | $(O)/dir
	static $@ $* : $^ : $+ : $| : $<
%.gen:
	gen $@ $*
$(O)/prog: $(OBJ) $(OBJ) d/a.c | $(O)/dir
	ld -o $@ $^
	@echo quiet $?
	-false $+
	  @ - both
$(O)/dir:
	mkdir $@
$(O)/both.h $(O)/both.c &: d/x.txt
	both $@ from $<
