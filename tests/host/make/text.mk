# text.mk: every function for text, and the ways to name a variable
S := one two.c  three.c two.c dir/four.c /five
E :=
SP := $(E) $(E)
COMMA := ,
L = $(S)
define_not = 1
A.B = dotted
N = B
all:
	echo 1 $(patsubst %.c,%.o,$(S)) $(patsubst two.c,TWO,$(S)) $(patsubst %,[%],$(S)) $(patsubst d%.c,x%y,$(S))
	echo 2 $(S:.c=.o) $(S:%.c=o/%.o) $(L:two.c=2) ${S:.c=}
	echo 3 $(subst o,0,$(S)) $(subst two,,$(S)) $(subst $(SP),$(COMMA),$(strip $(S)))
	echo 4 $(filter %.c,$(S)) $(filter one two.c,$(S)) $(filter-out %.c one,$(S)) $(filter-out dir/%,$(S))
	echo 5 $(sort $(S) b a a) $(words $(S)) $(words $(E)) $(word 2,$(S)) $(word 9,$(S)) $(wordlist 2,3,$(S)) $(wordlist 5,99,$(S))
	echo 6 $(firstword $(S)) $(lastword $(S)) $(firstword $(E)) $(lastword) x
	echo 7 $(dir $(S) a/b/ .) $(notdir $(S) a/b/) $(suffix $(S) a.b/c a.tar.gz) $(basename $(S) a.b/c a.tar.gz .x)
	echo 8 $(addprefix p/,$(S)) $(addsuffix .s,$(S)) $(join a b c,1 2) $(join a,1 2 3) $(join $(S),$(S))
	echo 9 $(findstring a,b a c) $(findstring x,b a c) $(strip   a   b  ) $($(N)) $(A.$(N)) $(A$(E).B)
	echo 10 $(if $(E),yes,no) $(if x,yes,no) $(if ,yes) $(if   ,a,b,c) $(or $(E),b,c) $(or ,) $(and a,b) $(and a,$(E),b) end
	echo 11 $(foreach x,a b c,<$(x)>) $(foreach x,1 2,$(foreach y,3 4,$(x)$(y))) x$(x)x
	echo 12 $(value L) $(COMMA) $$$$ $$(x) $(call define_not,1) \# '#'
