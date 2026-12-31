# second.mk: prerequisites expanded again for the target, and chains of patterns
one_SRC = d/a.c d/b.c
two_SRC = d/sub/c.c
all: bin/one bin/two bin/d page.html
.SECONDEXPANSION:
bin/one bin/two: bin/%: $$($$*_SRC) $$(wildcard d/*.h)
	ld -o $@ $(filter %.c,$^) $*
bin/d: $$(addprefix obj/,$$(notdir $$(wildcard $$(@F)/*.c)))
	ld $@ $^
obj/%: d/$$*
	copy $< $@
.SECONDARY: page.mid page.src
%.html: %.mid
	html $< $@
%.mid: %.src
	mid $< $@
%.src:
	src $@
