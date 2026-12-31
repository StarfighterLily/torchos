# 3: nested too deeply
f = $(call f,$(1)x)
all: ; echo $(call f,)
