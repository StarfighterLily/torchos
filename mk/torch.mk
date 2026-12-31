# torch.mk: the build's tools on Torch (docs/design.md, D21; make(1)), as mk/host.mk is the host's: the libraries, the
# programs and the kernel by Torch's own compiler, the same bytes as tools/ccbuild.py makes on the host.

# cproc finds ape's headers where clang finds its own: last, and nothing of the running system's
CC	:= cproc -nostdinc -idirafter lib/ape/include
AR	:= ar
LD	:= ld
NM	:= nm

# cproc has none of clang's options for the CPU, warnings, sections or UBSan
ARCHCFLAGS := $(filter-out -m%,$(ARCHCFLAGS))
DEBUGCFLAGS :=
KCCFLAGS :=
UCCFLAGS :=
UWARNFLAGS :=
TARGETFLAG :=
SECTIONS :=
# assembly without cpp's #line
ASCCFLAGS := -P

# ld has the kernel's layout and a program's in it
KLD	:= ld -k
ULD	:= ld
MKAR	:= ar rcs

MKSYMS	:= tools/mksyms.awk
NOSYMSC	= awk -f tools/mksyms.awk /dev/null >$@
SYMSC	= nm -n $(B)/torch.nosyms | awk -f tools/mksyms.awk >$@

# these came made with the source: there's no Python or byacc here (tools/mksrc.py)
FONTC	:= build/src/font.c
AWKGEN	:= build/src/awk
QBETREE	:= build/src/qbe
CPROCTREE := build/src/cproc
CPPTREE	:= build/src/cpp

# What cproc can't compile, inline assembly: three test programs, and a machine's own files of musl's mathematics,
# whose generic ones are used in their place. Its long double is double, so ape's nexttoward is nextafter (D18).
NOCMDS	:= calls fault spin
NOLIBM	:= third_party/musl/src/math/nexttoward.c third_party/musl/src/math/nexttowardf.c
MUSLFP	:= -Ithird_party/musl/arch/generic
MUSLMACHINE = $(subst /$(MUSLARCH)/,/,$(MUSLARCHSRC))

MKDIRS	:= mkdir -p
MOREDIRS :=
ALL	= $(SYSLIB) $(CMDBIN) $(DIRBIN) $(PORTBIN) $(B)/torch
CLEAN	= rm -rf $(B)
