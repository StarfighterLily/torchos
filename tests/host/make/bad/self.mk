# 2: refers to itself
A = $(B) x
B = $(A)
all: ; echo $(A)
