# cond.mk: conditionals, inside each other and inside a recipe, and lines that go on
A = 1
EMPTY =
V = $(EMPTY)
R :=
ifeq ($(A),1)
R += eq
else
R += WRONG
endif
ifeq "$(A)" '2'
R += WRONG
else ifeq ($(A), 1)
R += elseif
else ifneq ($(A),7)
R += WRONG
else
R += WRONG
endif
ifneq ($(A),)
  ifdef EMPTY
    R += WRONG
  else
    R += notdef
  endif
  ifdef V
    R += V-is-something
  endif
  ifndef NOTHING
    R += ndef
  endif
else
  ifeq (what,ever
  R += WRONG
  endif
endif
ifeq ($(subst b,a,b),a)
R += comma
endif
LONG = a \
	b \
   c   \
d # and a comment \
that goes on
HASH = a\#b
all: one two   \
     three
	echo $(R) [$(LONG)] $(HASH)
ifeq ($(A),1)
	echo in
else
	echo WRONG
endif
	echo a line \
	that goes on \
and on
	# rc's comment

	echo last
one two: ; echo $@ ; echo done $@
three: one
three:
	echo $@: $<
