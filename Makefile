# Torch: the build. docs/build.md is the manual for this file.
#
#	make                kernel, libc, the programs in cmd/, root.tar, torch.img, disk.img
#	make iso            torch.iso, the same as a hybrid ISO (builds xorriso first: needs Cygwin's gcc on Windows, then only its DLLs)
#	make test           the transcript tests in QEMU (BIOS)    ONLY=name  UPDATE=1
#	make test-all test-smp       the same on BIOS and UEFI
#	make test-smp       the same on 4 CPUs (SMP=n), BIOS    ONLY=name
#	make test-vbox      the same cases in VirtualBox, BIOS and EFI    ONLY=name
#	make run            QEMU with a window; run-uefi for OVMF; run-iso for the ISO; run-disk for disk.img;
#	                    debug to wait for a debugger
#	make vbox           boot in VirtualBox, BIOS and EFI: serial log and screen in build/vbox
#	make budget         line counts against docs/design.md §6
#	make guide          the user's guide's sessions against their transcripts (test and test-all run it too)
#	make hosttest       TCP's engine, Hearth's shared code, libfat, libregexp, libflate, libip's parsers, libsec, ed, diff, the text tools and as on the host,
#	                    with ASan and UBSan    SEEDS=n
#
# On Windows this is run as mingw32-make. Recipes are plain program
# invocations with no shell syntax, so it works the same from Git Bash,
# PowerShell and cmd; anything more than that belongs in a tools/*.py.

ARCH	?= x86_64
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
B	:= build/$(ARCH)
XORRISO	:= build/host/xorriso.exe

# sets TARGET, ARCHCFLAGS, ARCHLDFLAGS, DRIVERS
include mk/$(ARCH).mk

# DEBUG=1 (the default) builds the kernel with UBSan (kernel/port/ubsan.c). After changing it: make clean.
DEBUG	?= 1
DEBUGCFLAGS := $(if $(filter 1,$(DEBUG)),-fsanitize=undefined)

CFLAGS	:= --target=$(TARGET) -std=c17 -ffreestanding -fno-builtin -nostdlib -fno-stack-protector -fno-pic \
	-fno-omit-frame-pointer -fno-optimize-sibling-calls -fno-asynchronous-unwind-tables -O2 -g \
	-Wall -Wextra -Werror $(ARCHCFLAGS) $(DEBUGCFLAGS) \
	-Ikernel/include -Ikernel/$(ARCH) -isystem third_party/limine -MMD -MP

ASFLAGS	:= --target=$(TARGET) -g -Wall -Werror -Ikernel/include -Ikernel/$(ARCH) -MMD -MP

KSRC	:= $(wildcard kernel/port/*.c) $(wildcard kernel/port/hearth/*.c) $(wildcard kernel/port/ip/*.c) $(wildcard kernel/port/usb/*.c) $(wildcard kernel/$(ARCH)/*.c) $(wildcard kernel/$(ARCH)/*.S) \
	$(addprefix kernel/drivers/,$(DRIVERS))
KOBJ	:= $(patsubst %,$(B)/%.o,$(basename $(KSRC) $(THIRDSRC))) $(B)/gen/font.o

ROOTFILES := $(wildcard root/* root/*/* root/*/*/* root/*/*/*/*)

# The userland (docs/userland.md): libc, and a program for each cmd/*.c, linked
# static at 0x400000 (D6) into build/ARCH/root/bin, which root.tar adds to root/.
# Programs may use C's printf verbs and libc's %r, which takes no argument.
UCFLAGS	:= --target=$(TARGET) -std=c17 -ffreestanding -fno-builtin -nostdlib -fno-stack-protector -fno-pic \
	-fno-omit-frame-pointer -fno-asynchronous-unwind-tables -O2 -g \
	-Wall -Wextra -Werror -Wno-format-invalid-specifier -Ilib/libc/include -Ilib/libbio -Ilib/lib9p -Ilib/libthread \
	-Ilib/libhearth -Ikernel/port/hearth -Ilib/libfat -Ilib/libregexp -Ilib/libflate -Ilib/libip -Ilib/libgfx -Ilib/libusb -Ilib/libdisk -Ikernel/port/usb \
	-Ilib/libsec -Ithird_party/monocypher -MMD -MP
UASFLAGS := --target=$(TARGET) -g -Wall -Werror -Ilib/libc/include -MMD -MP
LIBCSRC	:= $(wildcard lib/libc/*.c) $(wildcard lib/libc/$(ARCH)/*.S)
LIBCOBJ	:= $(patsubst %,$(B)/%.o,$(basename $(filter-out %/start.S,$(LIBCSRC))))
CRT0	:= $(B)/lib/libc/$(ARCH)/start.o
LIBBIOOBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/libbio/*.c))
LIB9POBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/lib9p/*.c))
LIBTHREADOBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/libthread/*.c))
# libhearth: Hearth's shared code (kernel/port/hearth/) built for user mode, for mkhearth and hearthck
LIBHEARTHOBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/libhearth/*.c)) \
	$(patsubst kernel/port/hearth/%.c,$(B)/lib/hearth/%.o,$(wildcard kernel/port/hearth/*.c))
LIBFATOBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/libfat/*.c))
LIBREGEXPOBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/libregexp/*.c))
LIBFLATEOBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/libflate/*.c))
LIBIPOBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/libip/*.c))
LIBGFXOBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/libgfx/*.c))
# libdisk: partition tables, for disk/part and inst
LIBDISKOBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/libdisk/*.c))
# libusb: with the kernel's descriptors (kernel/port/usb/desc.c)
LIBUSBOBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/libusb/*.c)) $(B)/lib/usb/desc.o
# libsec: Torch's (the Noise handshakes, TLS), Monocypher's (third_party/monocypher) and BearSSL's
# (third_party/bearssl, TLS), D10
BEARSSLSRC := $(wildcard third_party/bearssl/src/*.c third_party/bearssl/src/*/*.c)
BEARSSLOBJ := $(patsubst third_party/bearssl/src/%.c,$(B)/lib/bearssl/%.o,$(BEARSSLSRC))
LIBSECOBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/libsec/*.c)) $(B)/lib/sec/monocypher.o $(BEARSSLOBJ)
# Ports (design.md, D17): built against ape (lib/ape: a POSIX subset over libc, and dtoa.c from third_party/dtoa
# for printf's and strtod's numbers) and libm (musl's math, third_party/musl: an architecture's own files
# over the generic ones, as musl's build takes them). Only ape's headers: no libc include path.
MUSLARCH := $(if $(filter arm64,$(ARCH)),aarch64,x86_64)
APECFLAGS := --target=$(TARGET) -std=c17 -ffreestanding -fno-builtin -nostdlib -fno-stack-protector -fno-pic \
	-fno-omit-frame-pointer -fno-asynchronous-unwind-tables -O2 -g -Ilib/ape/include -Ithird_party/musl/arch/$(MUSLARCH) -MMD -MP
LIBAPEOBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/ape/*.c)) $(B)/lib/ape/dtoa.o
MUSLARCHSRC := $(wildcard third_party/musl/src/math/$(MUSLARCH)/*.c)
MUSLSRC := $(filter-out $(subst /$(MUSLARCH)/,/,$(MUSLARCHSRC)),$(wildcard third_party/musl/src/math/*.c)) $(MUSLARCHSRC) \
	$(wildcard third_party/musl/src/fenv/*.c) third_party/musl/src/fenv/$(MUSLARCH)/fenv.s
LIBMOBJ := $(patsubst third_party/musl/src/%,$(B)/lib/m/%.o,$(basename $(MUSLSRC)))
APELIBS	:= $(B)/lib/libape.a $(B)/lib/libm.a $(B)/lib/libc.a
# Lua (third_party/lua): the interpreter, not luac
LUAOBJ	:= $(patsubst third_party/lua/src/%.c,$(B)/ports/lua/%.o,$(filter-out %/luac.c,$(wildcard third_party/lua/src/*.c)))
# awk (third_party/awk): its grammar through byacc (third_party/byacc, built for the host), and maketab's table
AWKGEN	:= $(B)/gen/awk
AWKOBJ	:= $(patsubst third_party/awk/%.c,$(B)/ports/awk/%.o,$(filter-out %/maketab.c,$(wildcard third_party/awk/*.c))) \
	$(B)/ports/awk/awkgram.tab.o $(B)/ports/awk/proctab.o
# QBE (third_party/qbe, N14): the compiler's back end, every target it has (-t); ports/qbe/config.h says the default.
# Built from build/src/qbe, QBE with Torch's change (ports/qbe/torch.diff, D18), for Torch and for the host alike
QBEDIR	:= build/src/qbe
QBESRC	:= $(patsubst third_party/qbe/%,$(QBEDIR)/%,$(wildcard third_party/qbe/*.c third_party/qbe/amd64/*.c third_party/qbe/arm64/*.c third_party/qbe/rv64/*.c))
QBEOBJ	:= $(patsubst $(QBEDIR)/%.c,$(B)/ports/qbe/%.o,$(QBESRC))
# cproc (third_party/cproc, N14): cproc-qbe, the compiler proper, C to QBE's language; driver.c is cproc, the driver
# that runs the passes (ports/cproc/config.h says which, and what it defines). Built from build/src/cproc, cproc with
# Torch's changes (ports/cproc/torch.diff, D18), for Torch and for the host alike
CPROCSRC := build/src/cproc
CPROCC	:= $(patsubst third_party/cproc/%,$(CPROCSRC)/%,$(filter-out %/driver.c,$(wildcard third_party/cproc/*.c)))
CPROCOBJ := $(patsubst $(CPROCSRC)/%.c,$(B)/ports/cproc/%.o,$(CPROCC))
# Plan 9's cpp (third_party/cpp, N14), on Torch's libc as it was on Plan 9's: ports/cpp has the little it wants besides.
# Built from build/src/cpp, cpp with Torch's changes (ports/cpp/torch.diff, D18), for Torch and for the host alike
CPPDIR	:= build/src/cpp
CPPSRC	:= $(patsubst third_party/cpp/%,$(CPPDIR)/%,$(wildcard third_party/cpp/*.c))
CPPOBJ	:= $(patsubst $(CPPDIR)/%.c,$(B)/ports/cpp/%.o,$(CPPSRC)) $(B)/ports/cpp/plan9.o
PORTBIN	:= $(B)/root/bin/lua $(B)/root/bin/awk $(B)/root/bin/qbe $(B)/root/bin/cproc-qbe $(B)/root/bin/cproc $(B)/root/bin/cpp
# the headers a C program on Torch includes (docs/files.md, "Standard directories"): libc's and the libraries' that
# stand alone in /sys/include, ape's in /sys/include/ape (mkroot.py puts them there)
SYSINCLUDE := lib/libc/include/u.h lib/libc/include/libc.h lib/libc/include/fcall.h lib/libbio/bio.h lib/lib9p/9p.h \
	lib/libthread/thread.h lib/libregexp/regexp.h lib/libflate/flate.h lib/libip/ip.h lib/libgfx/gfx.h lib/libfat/fat.h lib/libdisk/disk.h
APEINCLUDE := $(wildcard lib/ape/include/*.h lib/ape/include/*/*.h)
# each machine's own, in /$objtype/include, and every image has both machines' as Plan 9's tree had (it's what
# compiling for the other wants): musl's constants for ape's fenv.h
ARCHINCLUDE := third_party/musl/arch/x86_64/bits/fenv.h third_party/musl/arch/aarch64/bits/fenv.h
# libthread has main (a program using it has threadmain): only one without its own takes it
ULIBS	:= $(B)/lib/lib9p.a $(B)/lib/libbio.a $(B)/lib/libthread.a $(B)/lib/libhearth.a $(B)/lib/libfat.a \
	$(B)/lib/libregexp.a $(B)/lib/libgfx.a $(B)/lib/libdisk.a $(B)/lib/libflate.a $(B)/lib/libip.a $(B)/lib/libusb.a $(B)/lib/libsec.a \
	$(B)/lib/libc.a
# A program is cmd/NAME.c, or every .c in cmd/NAME/ for one too big for a file (rc).
SUBDIRS	:= disk usb
CMDS	:= $(basename $(notdir $(wildcard cmd/*.c)))
CMDDIRS	:= $(filter-out $(SUBDIRS),$(patsubst cmd/%/,%,$(sort $(dir $(wildcard cmd/*/*.c)))))
# but in SUBDIRS each .c is a program, and the directory one of /bin's: usb/start
SUBCMDS	:= $(foreach d,$(SUBDIRS),$(patsubst cmd/%.c,%,$(wildcard cmd/$(d)/*.c)))
CMDBIN	:= $(addprefix $(B)/root/bin/,$(CMDS) $(SUBCMDS))
DIRBIN	:= $(addprefix $(B)/root/bin/,$(CMDDIRS))
DIROBJ	:= $(patsubst %.c,$(B)/%.o,$(wildcard cmd/*/*.c))
UOBJ	:= $(LIBCOBJ) $(LIBBIOOBJ) $(LIB9POBJ) $(LIBTHREADOBJ) $(LIBHEARTHOBJ) $(LIBFATOBJ) $(LIBREGEXPOBJ) $(LIBFLATEOBJ) $(LIBIPOBJ) $(LIBGFXOBJ) $(LIBUSBOBJ) $(LIBDISKOBJ) $(LIBSECOBJ) $(CRT0) \
	$(patsubst %,$(B)/cmd/%.o,$(CMDS)) $(DIROBJ) $(LIBAPEOBJ) $(LIBMOBJ) $(LUAOBJ) $(AWKOBJ) $(QBEOBJ) $(CPROCOBJ) $(CPPOBJ)

# Hearth's shared code (kernel/port/hearth/) built for the host too
# (docs/storage.md, "In the kernel: #H"): mkhearth and hearthck, and the
# host test, with the sanitizers. tools/hosttest.py puts their runtime
# (beside HOSTCC) on the PATH where the host needs it (Windows).
HOSTCC	:= $(if $(LLVM_MINGW_DIR),$(LLVM_MINGW_DIR)/bin/)clang
HB	:= build/hearth
EXE	:= $(if $(filter Windows_NT,$(OS)),.exe,)
HOSTCFLAGS := -std=c17 -O1 -g -Wall -Wextra -Werror -Itools/hearth -Ikernel/port/hearth
SANFLAGS := -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
HEARTHSRC := $(wildcard kernel/port/hearth/*.c) tools/hearth/host.c lib/libhearth/fill.c lib/libhearth/fix.c
HEARTHDEP := $(HEARTHSRC) kernel/port/hearth/hearth.h tools/hearth/hearthsys.h
SEEDS	?= 8
# libfat, libregexp and libflate the same way, with Torch's own libc replaced by tools/hostlib
HOSTLIB	:= lib/libc/utf.c tools/hostlib/host.c
HOSTLIBDEP := $(HOSTLIB) tools/hostlib/u.h tools/hostlib/libc.h
FATSRC	:= $(wildcard lib/libfat/*.c) $(HOSTLIB)
REGEXPSRC := $(wildcard lib/libregexp/*.c) $(HOSTLIB)
NETMSGSRC := lib/libip/ip.c lib/libip/dnsmsg.c lib/libip/dhcpmsg.c $(HOSTLIB)
TCPSRC	:= kernel/port/ip/tcb.c
USBSRC	:= kernel/port/usb/desc.c lib/libusb/hid.c lib/libusb/ncm.c $(HOSTLIB)
FLATESRC := $(wildcard lib/libflate/*.c) $(HOSTLIB)
SECSRC	:= lib/libsec/noise.c lib/libsec/check.c third_party/monocypher/monocypher.c $(HOSTLIB)
GFXSRC	:= lib/libgfx/image.c lib/libgfx/shape.c lib/libgfx/png.c $(FLATESRC)

# The output directories are made here, once, so no recipe needs mkdir.
$(shell $(PYTHON) -c "import os,sys;[os.makedirs(d,exist_ok=True) for d in sys.argv[1:]]" $(sort $(dir $(KOBJ) $(UOBJ) $(CMDBIN))) $(B)/test $(HB) $(AWKGEN))

.PHONY: all kernel iso run run-uefi run-iso run-disk debug test test-all test-smp test-vbox vbox budget guide hosttest clean

all: $(B)/torch.img $(B)/disk.img $(ARCHALL)

iso: $(B)/torch.iso

kernel: $(B)/torch

LINK	= $(LD) $(ARCHLDFLAGS) -nostdlib -static --build-id=none -T kernel/$(ARCH)/kernel.ld -o $@ $(KOBJ)

# Linked twice: once to fix the addresses, again with the symbol table made from them (tools/mksyms.py).
$(B)/torch.nosyms: $(KOBJ) $(B)/gen/nosyms.o kernel/$(ARCH)/kernel.ld
	$(LINK) $(B)/gen/nosyms.o

$(B)/gen/nosyms.c: tools/mksyms.py
	$(PYTHON) tools/mksyms.py --empty $@

$(B)/gen/syms.c: $(B)/torch.nosyms tools/mksyms.py
	$(PYTHON) tools/mksyms.py --nm $(NM) $(B)/torch.nosyms $@

$(B)/torch: $(KOBJ) $(B)/gen/syms.o kernel/$(ARCH)/kernel.ld
	$(LINK) $(B)/gen/syms.o

# the kernel made flat: on AArch64 that's a Linux arm64 Image (kernel/arm64/head.S)
$(B)/Image: $(B)/torch
	$(OBJCOPY) -O binary $(B)/torch $@

$(B)/%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

$(B)/%.o: %.S
	$(CC) $(ASFLAGS) -c -o $@ $<

$(B)/gen/font.c: tools/mkfont.py third_party/fonts/spleen-8x16.bdf third_party/fonts/spleen-16x32.bdf
	$(PYTHON) tools/mkfont.py $@ font8x16=third_party/fonts/spleen-8x16.bdf font16x32=third_party/fonts/spleen-16x32.bdf

$(B)/gen/%.o: $(B)/gen/%.c
	$(CC) $(CFLAGS) -c -o $@ $<

.SECONDARY: $(B)/gen/syms.c $(B)/gen/nosyms.c $(UOBJ)

$(B)/third_party/%.o: third_party/%.c
	$(CC) $(filter-out $(DEBUGCFLAGS) -Wall -Wextra -Werror,$(CFLAGS)) -w -c -o $@ $<

# user code: a more specific pattern than the kernel's, so these win
$(B)/lib/%.o: lib/%.c
	$(CC) $(UCFLAGS) -c -o $@ $<

$(B)/lib/%.o: lib/%.S
	$(CC) $(UASFLAGS) -c -o $@ $<

$(B)/cmd/%.o: cmd/%.c
	$(CC) $(UCFLAGS) -c -o $@ $<

$(B)/lib/hearth/%.o: kernel/port/hearth/%.c
	$(CC) $(UCFLAGS) -c -o $@ $<

$(B)/lib/usb/desc.o: kernel/port/usb/desc.c
	$(CC) $(UCFLAGS) -c -o $@ $<

# third-party, so without our warnings, as the kernel's; a function a section, so that a program
# links only what it uses of it (ULINK's --gc-sections), not all of it: 73 KB of text
$(B)/lib/sec/monocypher.o: third_party/monocypher/monocypher.c
	$(CC) $(filter-out -Wall -Wextra -Werror,$(UCFLAGS)) -w -ffunction-sections -fdata-sections -c -o $@ $<

# BearSSL the same way; what it would ask of an operating system (randomness from it, the time) left out:
# tls.c gives it both. lib/libsec/bearssl has the little of C's headers it includes that Torch's libc has.
BEARSSLFLAGS := -Ithird_party/bearssl/inc -Ilib/libsec/bearssl -DBR_USE_URANDOM=0 -DBR_USE_GETENTROPY=0 -DBR_USE_UNIX_TIME=0
$(B)/lib/bearssl/%.o: third_party/bearssl/src/%.c
	$(CC) $(filter-out -Wall -Wextra -Werror,$(UCFLAGS)) $(BEARSSLFLAGS) -Ithird_party/bearssl/src -w -ffunction-sections -fdata-sections -c -o $@ $<

$(B)/lib/libsec/tls.o: UCFLAGS += $(BEARSSLFLAGS)

$(B)/lib/libc.a: $(LIBCOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBCOBJ)

$(B)/lib/libbio.a: $(LIBBIOOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBBIOOBJ)

$(B)/lib/lib9p.a: $(LIB9POBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIB9POBJ)

$(B)/lib/libthread.a: $(LIBTHREADOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBTHREADOBJ)

$(B)/lib/libhearth.a: $(LIBHEARTHOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBHEARTHOBJ)

$(B)/lib/libfat.a: $(LIBFATOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBFATOBJ)

$(B)/lib/libregexp.a: $(LIBREGEXPOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBREGEXPOBJ)

$(B)/lib/libflate.a: $(LIBFLATEOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBFLATEOBJ)

$(B)/lib/libgfx.a: $(LIBGFXOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBGFXOBJ)

$(B)/lib/libusb.a: $(LIBUSBOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBUSBOBJ)

$(B)/lib/libdisk.a: $(LIBDISKOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBDISKOBJ)

$(B)/lib/libip.a: $(LIBIPOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBIPOBJ)

$(B)/lib/libsec.a: $(LIBSECOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBSECOBJ)

# ape is ours, with our warnings; dtoa.c and musl's math are third-party, without them
$(B)/lib/ape/%.o: lib/ape/%.c
	$(CC) $(APECFLAGS) -Wall -Wextra -Werror -c -o $@ $<

# IEEE doubles, least significant byte first; Long a 32-bit int (dtoa.c's own instructions)
$(B)/lib/ape/dtoa.o: third_party/dtoa/dtoa.c
	$(CC) $(APECFLAGS) -DIEEE_8087 -DLong=int -w -c -o $@ $<

# lib/libm has the three of musl's own headers its math wants (features.h, endian.h, atomic.h); musl's math.h
# includes features.h, ape's doesn't, so it is included first
LIBMFLAGS := -include lib/libm/features.h -Ilib/libm -Ithird_party/musl/src/internal -Ithird_party/musl/arch/generic
$(B)/lib/m/%.o: third_party/musl/src/%.c
	$(CC) $(APECFLAGS) $(LIBMFLAGS) -w -c -o $@ $<

$(B)/lib/m/%.o: third_party/musl/src/%.s
	$(CC) --target=$(TARGET) -c -o $@ $<

$(B)/lib/libape.a: $(LIBAPEOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBAPEOBJ)

$(B)/lib/libm.a: $(LIBMOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBMOBJ)

# Lua as POSIX has it: popen, mkstemp, isatty, sigaction (luaconf.h)
$(B)/ports/lua/%.o: third_party/lua/src/%.c
	$(CC) $(APECFLAGS) -DLUA_USE_POSIX -w -c -o $@ $<

# byacc, for the host (as YYPATCH says which it is, as its configure would); then awk's grammar and table
$(HB)/byacc$(EXE): $(wildcard third_party/byacc/*.c third_party/byacc/*.h)
	$(HOSTCC) -std=c17 -O1 -w -DYYPATCH=20260126 -o $@ $(wildcard third_party/byacc/*.c)

$(AWKGEN)/awkgram.tab.c $(AWKGEN)/awkgram.tab.h $(AWKGEN)/proctab.c &: tools/mkawk.py third_party/awk/awkgram.y third_party/awk/maketab.c $(HB)/byacc$(EXE)
	$(PYTHON) tools/mkawk.py --byacc $(HB)/byacc$(EXE) --cc $(HOSTCC) --out $(AWKGEN) third_party/awk

$(B)/ports/awk/%.o: third_party/awk/%.c $(AWKGEN)/awkgram.tab.h
	$(CC) $(APECFLAGS) -I$(AWKGEN) -Ithird_party/awk -w -c -o $@ $<

$(B)/ports/awk/%.o: $(AWKGEN)/%.c
	$(CC) $(APECFLAGS) -I$(AWKGEN) -Ithird_party/awk -w -c -o $@ $<

$(QBEDIR)/stamp: tools/patch.py ports/qbe/torch.diff $(wildcard third_party/qbe/*.c third_party/qbe/*.h third_party/qbe/*/*.c third_party/qbe/*/*.h)
	$(PYTHON) tools/patch.py third_party/qbe ports/qbe/torch.diff $(QBEDIR)

$(QBEOBJ): $(B)/ports/qbe/%.o: $(QBEDIR)/stamp
	$(CC) $(APECFLAGS) -Iports/qbe -w -c -o $@ $(QBEDIR)/$*.c

$(CPROCSRC)/stamp: tools/patch.py ports/cproc/torch.diff $(wildcard third_party/cproc/*.c third_party/cproc/*.h)
	$(PYTHON) tools/patch.py third_party/cproc ports/cproc/torch.diff $(CPROCSRC)

# a static pattern: a pattern rule with no source of its own would offer to make anything, the .d files too
$(CPROCOBJ) $(B)/ports/cproc/driver.o: $(B)/ports/cproc/%.o: $(CPROCSRC)/stamp
	$(CC) $(APECFLAGS) -Iports/cproc -w -c -o $@ $(CPROCSRC)/$*.c

$(B)/ports/cproc/driver.o: ports/cproc/config.h

# cpp is a Plan 9 program: libc's headers, ports/cpp's in front (its libc.h includes libc's as <include/libc.h>)
CPPCFLAGS := $(filter-out -Wall -Wextra -Werror -Wno-format-invalid-specifier -I%,$(UCFLAGS)) -Iports/cpp -Ilib/libc/include -Ilib/libc
$(CPPDIR)/stamp: tools/patch.py ports/cpp/torch.diff $(wildcard third_party/cpp/*.c third_party/cpp/*.h)
	$(PYTHON) tools/patch.py third_party/cpp ports/cpp/torch.diff $(CPPDIR)

$(patsubst $(CPPDIR)/%.c,$(B)/ports/cpp/%.o,$(CPPSRC)): $(B)/ports/cpp/%.o: $(CPPDIR)/stamp
	$(CC) $(CPPCFLAGS) -w -c -o $@ $(CPPDIR)/$*.c

$(B)/ports/cpp/plan9.o: ports/cpp/plan9.c
	$(CC) $(CPPCFLAGS) -Wall -Wextra -Werror -Wno-format-invalid-specifier -c -o $@ $<

ULINK	= $(LD) $(ARCHLDFLAGS) -nostdlib -static --build-id=none --gc-sections -T lib/libc/$(ARCH)/user.ld -o $@ $(CRT0)

$(CMDBIN): $(B)/root/bin/%: $(B)/cmd/%.o $(CRT0) $(ULIBS) lib/libc/$(ARCH)/user.ld
	$(ULINK) $< $(ULIBS)

# a port: libc's _start calls ape's __wrap_main, which calls the port's own main (lib/ape/main.c)
$(B)/root/bin/lua: $(LUAOBJ) $(CRT0) $(APELIBS) lib/libc/$(ARCH)/user.ld
	$(ULINK) --wrap=main $(LUAOBJ) $(APELIBS)

$(B)/root/bin/awk: $(AWKOBJ) $(CRT0) $(APELIBS) lib/libc/$(ARCH)/user.ld
	$(ULINK) --wrap=main $(AWKOBJ) $(APELIBS)

$(B)/root/bin/qbe: $(QBEOBJ) $(CRT0) $(APELIBS) lib/libc/$(ARCH)/user.ld
	$(ULINK) --wrap=main $(QBEOBJ) $(APELIBS)

$(B)/root/bin/cproc-qbe: $(CPROCOBJ) $(CRT0) $(APELIBS) lib/libc/$(ARCH)/user.ld
	$(ULINK) --wrap=main $(CPROCOBJ) $(APELIBS)

$(B)/root/bin/cproc: $(B)/ports/cproc/driver.o $(B)/ports/cproc/util.o $(CRT0) $(APELIBS) lib/libc/$(ARCH)/user.ld
	$(ULINK) --wrap=main $(B)/ports/cproc/driver.o $(B)/ports/cproc/util.o $(APELIBS)

# cpp's main is wrapped too, by ports/cpp/plan9.c, which takes the driver's -o and -
$(B)/root/bin/cpp: $(CPPOBJ) $(CRT0) $(B)/lib/libc.a lib/libc/$(ARCH)/user.ld
	$(ULINK) --wrap=main $(CPPOBJ) $(B)/lib/libc.a

# a directory's program: every object from it (secondary expansion finds them by the stem)
.SECONDEXPANSION:
$(DIRBIN): $(B)/root/bin/%: $$(subst .c,.o,$$(addprefix $(B)/,$$(wildcard cmd/$$*/*.c))) $(CRT0) $(ULIBS) lib/libc/$(ARCH)/user.ld
	$(ULINK) $(filter-out $(CRT0),$(filter %.o,$^)) $(ULIBS)

# the fonts programs read (font(6)), made from the kernel's
FONTSTAMP := $(B)/root/lib/font/sans/14b.font
$(FONTSTAMP): tools/mksubfont.py $(wildcard third_party/fonts/*.bdf third_party/fonts/*/*.bdf third_party/fonts/*/*.gz)
	$(PYTHON) tools/mksubfont.py $(B)/root/lib/font

# the sounds in /lib/sound, made by a program
SOUNDS := $(B)/root/lib/sound/bell.wav
$(SOUNDS): tools/mksound.py
	$(PYTHON) tools/mksound.py $(B)/root/lib/sound

# the roots TLS trusts: Mozilla's, as curl publishes them (third_party/cacert), as they are
TLSROOTS := $(B)/root/lib/tls/roots
$(TLSROOTS): third_party/cacert/cacert.pem
	$(PYTHON) -c "import os,shutil,sys; os.makedirs(os.path.dirname(sys.argv[2]), exist_ok=True); shutil.copyfile(sys.argv[1], sys.argv[2])" $< $@

# what the licences of the fonts and of Limine want said wherever they go (third_party/README)
LICENCES := $(B)/root/sys/licence/third-party
$(LICENCES): tools/licences.py $(wildcard third_party/limine/* third_party/uacpi/LICENSE third_party/fonts/LICENSE third_party/fonts/*/* third_party/bearssl/LICENSE.txt third_party/cacert/MPL-2.0.txt third_party/musl/COPYRIGHT third_party/dtoa/dtoa.c third_party/lua/src/lua.h third_party/awk/LICENSE third_party/qbe/LICENSE third_party/cproc/LICENSE third_party/cpp/LICENSE)
	$(PYTHON) tools/licences.py $(B)/root

# Limine's files, for inst to put on a disk (docs/storage.md, "Installing")
LIMINEROOT := $(B)/root/lib/limine/$(LIMINEEFI)
$(LIMINEROOT): tools/mklimine.py tools/mkimage.py $(wildcard third_party/limine/*)
	$(PYTHON) tools/mklimine.py --arch $(ARCH) $(B)/root/lib/limine

# the machine's own libraries and start.o in /$(ARCH)/lib, for ld (cproc's driver names them: ports/cproc/config.h)
SYSLIB	:= $(CRT0) $(sort $(ULIBS) $(APELIBS))
$(B)/root.tar: tools/mkroot.py $(ROOTFILES) $(CMDBIN) $(DIRBIN) $(PORTBIN) $(FONTSTAMP) $(SOUNDS) $(TLSROOTS) $(LICENCES) $(LIMINEROOT) $(SYSINCLUDE) $(APEINCLUDE) $(ARCHINCLUDE) $(SYSLIB) docs/ember.md
	$(PYTHON) tools/mkroot.py --objcopy $(OBJCOPY) $@ root $(B)/root $(addprefix sys/include=,$(SYSINCLUDE)) sys/include/ape=lib/ape/include x86_64/include/bits=third_party/musl/arch/x86_64/bits/fenv.h \
		arm64/include/bits=third_party/musl/arch/aarch64/bits/fenv.h $(addprefix $(ARCH)/lib=,$(SYSLIB)) sys/doc/ember.md=docs/ember.md

$(B)/torch.img: tools/mkimage.py tools/licences.py $(LICENCES) $(B)/torch $(B)/root.tar
	$(PYTHON) tools/mkimage.py --arch $(ARCH) --out $@ --kernel $(B)/torch --module $(B)/root.tar --cmdline "root=rom"

# GPT: the ESP and a Hearth partition made by the host's mkhearth from root.tar (root=hearth:UUID)
$(B)/disk.img: tools/mkdisk.py tools/licences.py $(LICENCES) tools/mkimage.py tools/mkpart.py $(B)/torch $(B)/root.tar $(HB)/mkhearth$(EXE)
	$(PYTHON) tools/mkdisk.py --arch $(ARCH) --out $@ --kernel $(B)/torch --module $(B)/root.tar --mkhearth $(HB)/mkhearth$(EXE)

# xorriso is third-party source built for the host, once: make clean leaves build/host alone.
$(XORRISO):
	$(PYTHON) tools/mkxorriso.py --out $@

$(B)/torch.iso: tools/mkiso.py tools/licences.py $(LICENCES) tools/mkimage.py $(B)/torch $(B)/root.tar | $(XORRISO)
	$(PYTHON) tools/mkiso.py --out $@ --kernel $(B)/torch --module $(B)/root.tar --cmdline "root=rom" --xorriso $(XORRISO)

# DEVHOST=1 serves build/share to it, at /n/host
run: all
	$(PYTHON) tools/qemu.py --arch $(ARCH) $(if $(DEVHOST),--devhost)

run-uefi: all
	$(PYTHON) tools/qemu.py --arch $(ARCH) --fw uefi

run-iso: iso
	$(PYTHON) tools/qemu.py --arch $(ARCH) --image $(B)/torch.iso

run-disk: all
	$(PYTHON) tools/qemu.py --arch $(ARCH) --image $(B)/disk.img

debug: all
	$(PYTHON) tools/qemu.py --arch $(ARCH) --debug

# what the cases want of the host: Hearth's tools, and the compiler's answers (cc_, tools/ccshare.py), and lld's
# of some of the machine's programs (ld_link, tools/ldcheck.py --share), and the userland by cproc (cc_rebuild)
TESTHOST := $(HB)/mkhearth$(EXE) $(HB)/hearthck$(EXE) $(HB)/hearthls$(EXE) $(HB)/ccshare/stamp $(B)/ldshare/stamp $(B)/ccshare/cc/stamp

test: all $(TESTHOST)
	$(PYTHON) tools/torchrun.py --arch $(ARCH) $(if $(ONLY),--only $(ONLY)) $(if $(UPDATE),--update)
	$(PYTHON) tools/guidecheck.py

test-all: all $(TESTHOST)
	$(PYTHON) tools/torchrun.py --arch $(ARCH) --fw all $(if $(ONLY),--only $(ONLY))
	$(PYTHON) tools/guidecheck.py

SMP	?= 4
test-smp: all $(TESTHOST)
	$(PYTHON) tools/torchrun.py --arch $(ARCH) --smp $(SMP) -j 2 $(if $(ONLY),--only $(ONLY))

test-vbox: all $(TESTHOST)
	$(PYTHON) tools/torchrun.py --arch $(ARCH) --vm vbox --fw all $(if $(ONLY),--only $(ONLY))

vbox: all
	$(PYTHON) tools/vbox.py --arch $(ARCH)

budget:
	$(PYTHON) tools/budget.py

# the user's guide's sessions against their transcripts (docs/userguide, section 19)
guide:
	$(PYTHON) tools/guidecheck.py

# QBE for the host, from the same changed tree as Torch's (ports/qbe/torch.diff), with Torch's qsort (lib/libc/qsort.c, a heapsort) in place of the host's: how a sort
# orders ties changes which temporaries QBE spills, so it's what makes the host's QBE answer as Torch's does; and its
# floats read as ape reads them (tools/hostlib/qbefloat.h: the host's reads nan as other bits), by dtoa.c's strtod
$(HB)/qbe$(EXE): $(QBEDIR)/stamp ports/qbe/config.h lib/libc/qsort.c tools/hostlib/qbefloat.h tools/hostlib/qbefloat.c $(HB)/dtoa.o
	$(HOSTCC) -std=c99 -O1 -w -Iports/qbe -include tools/hostlib/qbefloat.h -o $@ $(QBESRC) -x c -std=c17 -Itools/hostlib lib/libc/qsort.c tools/hostlib/qbefloat.c -x none $(HB)/dtoa.o

$(HB)/dtoa.o: third_party/dtoa/dtoa.c
	$(HOSTCC) -O1 -w -DIEEE_8087 -DLong=int -Dstrtod=torch_strtod -c -o $@ $<

# cproc-qbe for the host, from the same changed tree as Torch's (ports/cproc/torch.diff)
$(HB)/cproc-qbe$(EXE): $(CPROCSRC)/stamp
	$(HOSTCC) -std=c11 -O1 -w -o $@ $(CPROCC)

$(HB)/ccshare/stamp: tools/ccshare.py $(HB)/qbe$(EXE) $(wildcard third_party/qbe/test/* third_party/cproc/test/* third_party/cproc/test/constraint/*)
	$(PYTHON) tools/ccshare.py --qbe $(HB)/qbe$(EXE) --cc $(CC) --out $(HB)/ccshare

$(B)/ldshare/stamp: tools/ldcheck.py $(SYSLIB) $(CMDBIN) $(DIRBIN) $(PORTBIN)
	$(PYTHON) tools/ldcheck.py --make $(MAKE) --share $(B)/ldshare --machine $(ARCH)

# the userland and the kernel built on the host by cproc's passes (cc_kernel boots that kernel), and the rc that
# builds them again on Torch (cc_rebuild, N14)
$(B)/ccshare/cc/stamp: tools/ccbuild.py tools/mksyms.py tools/mksyms.awk ports/cproc/config.h $(HB)/cpp$(EXE) $(HB)/cproc-qbe$(EXE) $(HB)/qbe$(EXE) $(SYSLIB) $(CMDBIN) $(DIRBIN) $(PORTBIN) $(B)/torch
	$(PYTHON) tools/ccbuild.py --make $(MAKE) --machine $(ARCH) --cpp $(HB)/cpp$(EXE) --cproc $(HB)/cproc-qbe$(EXE) --qbe $(HB)/qbe$(EXE) --cc $(CC) --ar $(AR) --lld $(LD) --out $(B)/ccshare

$(HB)/mkhearth$(EXE): tools/hearth/mkhearth.c $(HEARTHDEP)
	$(HOSTCC) $(HOSTCFLAGS) -o $@ tools/hearth/mkhearth.c $(HEARTHSRC)

$(HB)/hearthck$(EXE): tools/hearth/hearthck.c $(HEARTHDEP)
	$(HOSTCC) $(HOSTCFLAGS) -o $@ tools/hearth/hearthck.c $(HEARTHSRC)

$(HB)/hearthtest$(EXE): tests/host/hearthtest.c $(HEARTHDEP)
	$(HOSTCC) $(HOSTCFLAGS) $(SANFLAGS) -o $@ tests/host/hearthtest.c $(HEARTHSRC)

$(HB)/hearthls$(EXE): tests/host/hearthls.c $(HEARTHDEP)
	$(HOSTCC) $(HOSTCFLAGS) -o $@ tests/host/hearthls.c $(HEARTHSRC)

$(HB)/mkhearth-san$(EXE): tools/hearth/mkhearth.c $(HEARTHDEP)
	$(HOSTCC) $(HOSTCFLAGS) $(SANFLAGS) -o $@ tools/hearth/mkhearth.c $(HEARTHSRC)

$(HB)/hearthck-san$(EXE): tools/hearth/hearthck.c $(HEARTHDEP)
	$(HOSTCC) $(HOSTCFLAGS) $(SANFLAGS) -o $@ tools/hearth/hearthck.c $(HEARTHSRC)

$(HB)/fattest$(EXE): tests/host/fattest.c $(FATSRC) lib/libfat/fat.h $(HOSTLIBDEP)
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -Itools/hostlib -Ilib/libfat $(SANFLAGS) -o $@ tests/host/fattest.c $(FATSRC)

$(HB)/retest$(EXE): tests/host/retest.c $(REGEXPSRC) $(wildcard lib/libregexp/*.h) $(HOSTLIBDEP)
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -Itools/hostlib -Ilib/libregexp $(SANFLAGS) -o $@ tests/host/retest.c $(REGEXPSRC)

$(HB)/flatetest$(EXE): tests/host/flatetest.c $(FLATESRC) $(wildcard lib/libflate/*.h) $(HOSTLIBDEP)
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -Itools/hostlib -Ilib/libflate $(SANFLAGS) -o $@ tests/host/flatetest.c $(FLATESRC)

# classic zlib's deflate, flatetest's yardstick for size (the host's Python may have zlib-ng); third-party, so plain
ZLIBSRC	:= $(addprefix third_party/zlib/,adler32.c crc32.c deflate.c trees.c zutil.c)
$(HB)/zsize$(EXE): tests/host/zsize.c $(ZLIBSRC)
	$(HOSTCC) -std=c17 -O2 -g -Ithird_party/zlib -o $@ tests/host/zsize.c $(ZLIBSRC)

$(HB)/gfxtest$(EXE): tests/host/gfxtest.c $(GFXSRC) $(wildcard lib/libgfx/*.h) $(wildcard lib/libflate/*.h) $(HOSTLIBDEP)
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -Itools/hostlib -Ilib/libflate -Ilib/libgfx $(SANFLAGS) -o $@ tests/host/gfxtest.c $(GFXSRC)

# font.c with the test's own open, read and close in front of it, and Torch's getfields and tokenize, which the host hasn't got
$(HB)/fonttest$(EXE): tests/host/fonttest.c lib/libgfx/font.c $(GFXSRC) $(wildcard lib/libgfx/*.h) tools/hostlib/font.h $(HOSTLIBDEP)
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -Itools/hostlib -Ilib/libflate -Ilib/libgfx -include tools/hostlib/font.h $(SANFLAGS) -o $@ tests/host/fonttest.c lib/libgfx/font.c lib/libgfx/image.c $(HOSTLIB)

$(HB)/netmsgtest$(EXE): tests/host/netmsgtest.c $(NETMSGSRC) lib/libip/ip.h $(HOSTLIBDEP)
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -Itools/hostlib -Ilib/libip $(SANFLAGS) -o $@ tests/host/netmsgtest.c $(NETMSGSRC)

$(HB)/tcptest$(EXE): tests/host/tcptest.c $(TCPSRC) kernel/port/ip/tcb.h tools/hostlib/u.h tools/hostlib/tcpsys.h
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -Itools/hostlib -Ikernel/port/ip $(SANFLAGS) -o $@ tests/host/tcptest.c $(TCPSRC)

$(HB)/usbtest$(EXE): tests/host/usbtest.c $(USBSRC) lib/libusb/usb.h kernel/port/usb/desc.h $(HOSTLIBDEP)
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -Itools/hostlib -Ilib/libusb -Ikernel/port/usb $(SANFLAGS) -o $@ tests/host/usbtest.c $(USBSRC)

# the test is genrandom (random.c is Torch's /dev/random), so its keys come from the seed
$(HB)/sectest$(EXE): tests/host/sectest.c $(SECSRC) lib/libsec/sec.h third_party/monocypher/monocypher.h $(HOSTLIBDEP)
	$(HOSTCC) -std=c17 -O1 -g -Wall -Wextra -Werror -Itools/hostlib -Ilib/libsec -Ithird_party/monocypher $(SANFLAGS) -o $@ tests/host/sectest.c $(SECSRC)

# programs of Torch's, on the host: tools/hostlib/prog.h in front of them
PROGFLAGS := -std=c17 -O1 -g -Wall -Wextra -Werror -Wno-format-invalid-specifier -Itools/hostlib -Ilib/libbio -Ilib/libregexp
PROGSRC	:= lib/libbio/bio.c $(REGEXPSRC)
PROGDEP	:= $(PROGSRC) lib/libbio/bio.h lib/libregexp/regexp.h tools/hostlib/prog.h $(HOSTLIBDEP)

$(HB)/prog.o: tools/hostlib/prog.c tools/hostlib/prog.h $(HOSTLIBDEP)
	$(HOSTCC) $(PROGFLAGS) $(SANFLAGS) -c -o $@ tools/hostlib/prog.c

# diff, ed and the text tools, checked by tools/progcheck.py and textcheck.py
PROGS	:= cal cut diff ed fmt grep head join sed seq sort tail tee tr uniq xd
PROGBIN	:= $(patsubst %,$(HB)/%$(EXE),$(PROGS))
$(PROGBIN): $(HB)/%$(EXE): cmd/%.c $(HB)/prog.o $(PROGDEP)
	$(HOSTCC) $(PROGFLAGS) -include tools/hostlib/prog.h $(SANFLAGS) -o $@ $< $(PROGSRC) $(HB)/prog.o

# disk/part, on images of disks, checked by tools/partcheck.py
PARTSRC	:= cmd/disk/part.c $(wildcard lib/libdisk/*.c) lib/libflate/crc.c
$(HB)/part$(EXE): $(PARTSRC) lib/libdisk/disk.h $(HB)/prog.o $(PROGDEP)
	$(HOSTCC) $(PROGFLAGS) -Ilib/libdisk -Ilib/libflate -include tools/hostlib/prog.h $(SANFLAGS) -o $@ $(PARTSRC) $(PROGSRC) $(HB)/prog.o

# disk/sd, on directories with a disk's answers in them, checked by tools/sdcheck.py
$(HB)/sd$(EXE): cmd/disk/sd.c $(PARTSRC) lib/libdisk/disk.h $(HB)/prog.o $(PROGDEP)
	$(HOSTCC) $(PROGFLAGS) -Ilib/libdisk -Ilib/libflate -include tools/hostlib/prog.h $(SANFLAGS) -o $@ cmd/disk/sd.c $(filter lib/%,$(PARTSRC)) $(PROGSRC) $(HB)/prog.o

# as (N14), checked against clang's assembler by tools/ascheck.py
ASSRC	:= $(wildcard cmd/as/*.c)
$(HB)/as$(EXE): $(ASSRC) cmd/as/as.h $(HB)/prog.o $(PROGDEP)
	$(HOSTCC) $(PROGFLAGS) -include tools/hostlib/prog.h $(SANFLAGS) -o $@ $(ASSRC) $(PROGSRC) $(HB)/prog.o

# ld (N14), checked against lld by tools/ldcheck.py
LDSRC	:= $(wildcard cmd/ld/*.c)
$(HB)/ld$(EXE): $(LDSRC) cmd/ld/ld.h $(HB)/prog.o $(PROGDEP)
	$(HOSTCC) $(PROGFLAGS) -include tools/hostlib/prog.h $(SANFLAGS) -o $@ $(LDSRC) $(PROGSRC) $(HB)/prog.o

# ec (N14), Ember's compiler: on the host, -emit-qbe of what the host's cpp made (tools/hosttest.py's ec);
# with the host C library's setjmp (PROG_HOSTJMP, prog.h): ASan and the builtin one don't mix on Windows
ECSRC	:= $(wildcard cmd/ec/*.c)
$(HB)/ec$(EXE): $(ECSRC) cmd/ec/ec.h $(HB)/prog.o $(PROGDEP)
	$(HOSTCC) $(PROGFLAGS) -include tools/hostlib/prog.h $(SANFLAGS) -DPROG_HOSTJMP -o $@ $(ECSRC) $(PROGSRC) $(HB)/prog.o

# rc's functions as text (cmd/rc/text.c), read back; ec's setjmp for the same reason
RCTESTSRC := tests/host/rctest.c cmd/rc/lex.c cmd/rc/syn.c cmd/rc/text.c
$(HB)/rctest$(EXE): $(RCTESTSRC) cmd/rc/rc.h $(HB)/prog.o $(PROGDEP)
	$(HOSTCC) $(PROGFLAGS) -Icmd/rc -include tools/hostlib/prog.h $(SANFLAGS) -DPROG_HOSTJMP -o $@ $(RCTESTSRC) lib/libc/utf.c tools/hostlib/host.c $(HB)/prog.o

$(HB)/ar$(EXE): cmd/ar.c $(HB)/prog.o $(PROGDEP)
	$(HOSTCC) $(PROGFLAGS) -include tools/hostlib/prog.h $(SANFLAGS) -o $@ cmd/ar.c lib/libc/utf.c tools/hostlib/host.c $(HB)/prog.o

# nm (N14), checked against llvm-nm by tools/ccbuild.py's --check (hosttest's)
$(HB)/nm$(EXE): cmd/nm.c $(HB)/prog.o $(PROGDEP)
	$(HOSTCC) $(PROGFLAGS) -include tools/hostlib/prog.h $(SANFLAGS) -o $@ cmd/nm.c $(PROGSRC) $(HB)/prog.o

# Plan 9's cpp for the host, on tools/hostlib/cpp's few of Plan 9's calls (tools/ccbuild.py's preprocessor, as Torch's)
$(HB)/cpp$(EXE): $(CPPDIR)/stamp tools/hostlib/cpp/libc.h tools/hostlib/cpp/cpp.c tools/hostlib/u.h lib/libc/utf.c
	$(HOSTCC) -std=c17 -O1 -w -Itools/hostlib/cpp -Itools/hostlib -o $@ $(CPPSRC) tools/hostlib/cpp/cpp.c lib/libc/utf.c

hosttest: $(HB)/rctest$(EXE) $(HB)/sectest$(EXE) $(HB)/usbtest$(EXE) $(HB)/fonttest$(EXE) $(HB)/gfxtest$(EXE) $(HB)/tcptest$(EXE) $(HB)/netmsgtest$(EXE) $(PROGBIN) $(HB)/part$(EXE) $(HB)/sd$(EXE) $(HB)/as$(EXE) $(HB)/ld$(EXE) $(HB)/ar$(EXE) $(HB)/nm$(EXE) $(HB)/ec$(EXE) $(HB)/qbe$(EXE) $(HB)/cpp$(EXE) $(HB)/cproc-qbe$(EXE) $(HB)/retest$(EXE) $(HB)/flatetest$(EXE) $(HB)/zsize$(EXE) $(HB)/fattest$(EXE) $(HB)/hearthtest$(EXE) $(HB)/mkhearth-san$(EXE) $(HB)/hearthck-san$(EXE) $(HB)/mkhearth$(EXE) $(HB)/hearthck$(EXE) $(B)/root.tar
	$(PYTHON) tools/hosttest.py --hostcc $(HOSTCC) --dir $(HB) --fonts $(B)/root/lib/font --root $(B)/root.tar --seeds $(SEEDS)

clean:
	$(PYTHON) -c "import os,shutil;[shutil.rmtree(e.path,True) if e.is_dir() else os.remove(e.path) for e in os.scandir('build') if e.name!='host']"

-include $(KOBJ:.o=.d) $(UOBJ:.o=.d)
