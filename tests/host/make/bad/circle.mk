# 3: depends on itself
all: a
a: b
	x
b: a
	x
