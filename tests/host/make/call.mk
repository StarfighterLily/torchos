# call.mk: call, foreach and the two kinds of variable
rev = $(2) $(1)
twice = $(call rev,$(1)$(1),$(call rev,$(2),x))
count = $(words $(1)) of $(0)
map = $(foreach a,$(2),$(call $(1),$(a),$(a)))
late = $(when)
now := $(when)before
when = after
now += $(when)
late += more
new += $(when)
when = again
maybe ?= set
maybe ?= not
colon ::= $(when)
	 
all:
	echo $(call rev,a,b) $(call twice,p,q) $(call count,a b c) $(call map,rev,1 2) $(call nothing,1)
	echo $(late) $(now) $(new) $(maybe) $(colon)
