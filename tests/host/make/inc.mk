default: all
.PHONY: default
# inc.mk: other makefiles in this one
X = before
include d/one.inc
-include d/none.inc d/two.inc
sinclude d/none2.inc
all: from-inc
	echo $(X) $(INC)
