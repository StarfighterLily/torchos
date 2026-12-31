# host.mk: the build's tools on the host (docs/build.md), and what only they're asked. mk/torch.mk is Torch's; the
# names they both set are what the Makefile goes by.

# none of GNU make's own rules, which this Makefile has no use for: looking through them for every file took a
# minute on a busy machine, where this takes two seconds
MAKEFLAGS += -r

PYTHON	?= python
# Two LLVMs (docs/build.md, "The host as it is"), neither on the PATH on Windows: LLVM_DIR (E:\LLVM, the
# official release) compiles Torch; LLVM_MINGW_DIR (E:\LLVM-MinGW-UCRT) builds the host's programs, and has
# the sanitizers' runtime for MinGW. Set either in the environment to move it; empty means the PATH's.
LLVM_DIR ?= $(if $(wildcard E:/LLVM/bin/clang.exe),E:/LLVM)
LLVM_MINGW_DIR ?= $(if $(wildcard E:/LLVM-MinGW-UCRT/bin/clang.exe),E:/LLVM-MinGW-UCRT)
LLVMBIN	:= $(if $(LLVM_DIR),$(LLVM_DIR)/bin/)
CC	:= $(LLVMBIN)clang
LD	:= $(LLVMBIN)ld.lld
AR	:= $(LLVMBIN)llvm-ar
OBJCOPY	:= $(LLVMBIN)llvm-objcopy
NM	:= $(LLVMBIN)llvm-nm
XORRISO	:= build/host/xorriso.exe

# DEBUG=1 (the default) builds the kernel with UBSan (kernel/port/ubsan.c). After changing it: make clean.
DEBUG	?= 1
DEBUGCFLAGS := $(if $(filter 1,$(DEBUG)),-fsanitize=undefined)

# clang's: the kernel's C, a program's, and assembly's
CCFLAGS	:= --target=$(TARGET) -std=c17 -ffreestanding -fno-builtin -nostdlib -fno-stack-protector -fno-pic -fno-omit-frame-pointer
KCCFLAGS := $(CCFLAGS) -fno-optimize-sibling-calls -fno-asynchronous-unwind-tables -O2 -g -Wall -Wextra -Werror
UCCFLAGS := $(CCFLAGS) -fno-asynchronous-unwind-tables -O2 -g
UWARNFLAGS := -Wall -Wextra -Werror -Wno-format-invalid-specifier
ASCCFLAGS := --target=$(TARGET) -g -Wall -Werror
TARGETFLAG := --target=$(TARGET)
# a function a section, so that a program links only what it uses of a library (ULD's --gc-sections)
SECTIONS := -ffunction-sections -fdata-sections

# the kernel's link and a program's
KLD	:= $(LD) $(ARCHLDFLAGS) -nostdlib -static --build-id=none -T kernel/$(ARCH)/kernel.ld
ULD	:= $(LD) $(ARCHLDFLAGS) -nostdlib -static --build-id=none --gc-sections -T lib/libc/$(ARCH)/user.ld
MKAR	:= $(PYTHON) tools/mkar.py $(AR)

# the kernel's table of its functions: an empty one, and the first link's
MKSYMS	:= tools/mksyms.py
NOSYMSC	= $(PYTHON) tools/mksyms.py --empty $@
SYMSC	= $(PYTHON) tools/mksyms.py --nm $(NM) $(B)/torch.nosyms $@

# What's made before it's compiled: the kernel's font, awk's grammar, and QBE, cproc and cpp with Torch's changes,
# which are copied from these trees (mk/hostrules.mk). On Torch they come made (tools/mksrc.py).
FONTC	:= $(B)/gen/font.c
AWKGEN	:= $(B)/gen/awk
QBETREE	:= third_party/qbe
CPROCTREE := third_party/cproc
CPPTREE	:= third_party/cpp

# all of it can be compiled, a machine's own files of musl's mathematics too
NOCMDS	:=
NOLIBM	:=
MUSLFP	:=
MUSLMACHINE = $(MUSLARCHSRC)

HB	:= build/hearth
MKDIRS	:= $(PYTHON) -c "import os,sys;[os.makedirs(d,exist_ok=True) for d in sys.argv[1:]]"
MOREDIRS = $(B)/test $(HB) $(AWKGEN)
ALL	= $(B)/torch.img $(B)/disk.img $(B)/src.tar $(ARCHALL)
CLEAN	= $(PYTHON) -c "import os,shutil;[shutil.rmtree(e.path,True) if e.is_dir() else os.remove(e.path) for e in os.scandir('build') if e.name!='host']"
