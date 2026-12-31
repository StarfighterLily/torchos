# scope.mk: a target's own variables, which what it depends on has too
F = all
G := gall
all: a b c
a: F = a's
a: G += own
a: a1
	echo $@ $(F) $(G)
a1: a2
	echo $@ $(F) $(G)
a2: F += more
a2:
	echo $@ $(F) $(G)
b: F := b $(G)
b: b1 a1
	echo $@ $(F)
b1:
	echo $@ $(F) $(G)
c: H ?= first
c: F ?= WRONG
c:
	echo $@ $(F) $(H)
