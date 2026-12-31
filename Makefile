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

# The machine built for: this one on Torch, which says which it is in $objtype
ARCH	?= $(or $(objtype),x86_64)
B	:= build/$(ARCH)
# what the build runs on: Torch's own make says OS is torch (docs/design.md, D21)
HOST	:= $(if $(filter torch,$(OS)),torch,host)

# sets TARGET, ARCHCFLAGS, ARCHLDFLAGS, DRIVERS
include mk/$(ARCH).mk
# the tools: LLVM's and Python's (mk/host.mk) or Torch's (mk/torch.mk), and what they're asked besides
include mk/$(HOST).mk

CFLAGS	:= $(KCCFLAGS) $(ARCHCFLAGS) $(DEBUGCFLAGS) -Ikernel/include -Ikernel/$(ARCH) -isystem third_party/limine -MMD -MP

ASFLAGS	:= $(ASCCFLAGS) -Ikernel/include -Ikernel/$(ARCH) -MMD -MP

KSRC	:= $(wildcard kernel/port/*.c) $(wildcard kernel/port/hearth/*.c) $(wildcard kernel/port/ip/*.c) $(wildcard kernel/port/usb/*.c) $(wildcard kernel/$(ARCH)/*.c) $(wildcard kernel/$(ARCH)/*.S) \
	$(addprefix kernel/drivers/,$(DRIVERS))
KOBJ	:= $(patsubst %,$(B)/%.o,$(basename $(KSRC) $(THIRDSRC))) $(B)/gen/font.o

# The userland (docs/userland.md): libc, and a program for each cmd/*.c, linked
# static at 0x400000 (D6) into build/ARCH/root/bin, which root.tar adds to root/.
# Programs may use C's printf verbs and libc's %r, which takes no argument.
UCFLAGS	:= $(UCCFLAGS) $(UWARNFLAGS) -Ilib/libc/include -Ilib/libbio -Ilib/lib9p -Ilib/libthread \
	-Ilib/libhearth -Ikernel/port/hearth -Ilib/libfat -Ilib/libregexp -Ilib/libflate -Ilib/libip -Ilib/libgfx -Ilib/libusb -Ilib/libdisk -Ikernel/port/usb \
	-Ilib/libsec -Ithird_party/monocypher -MMD -MP
UASFLAGS := $(ASCCFLAGS) -Ilib/libc/include -MMD -MP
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
APECFLAGS := $(UCCFLAGS) -Ilib/ape/include $(MUSLFP) -Ithird_party/musl/arch/$(MUSLARCH) -MMD -MP
LIBAPEOBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/ape/*.c)) $(B)/lib/ape/dtoa.o
MUSLARCHSRC := $(wildcard third_party/musl/src/math/$(MUSLARCH)/*.c)
MUSLSRC := $(filter-out $(NOLIBM) $(subst /$(MUSLARCH)/,/,$(MUSLARCHSRC)),$(wildcard third_party/musl/src/math/*.c)) $(MUSLMACHINE) \
	$(wildcard third_party/musl/src/fenv/*.c) third_party/musl/src/fenv/$(MUSLARCH)/fenv.s
LIBMOBJ := $(patsubst third_party/musl/src/%,$(B)/lib/m/%.o,$(basename $(MUSLSRC)))
APELIBS	:= $(B)/lib/libape.a $(B)/lib/libm.a $(B)/lib/libc.a
# Lua (third_party/lua): the interpreter, not luac
LUAOBJ	:= $(patsubst third_party/lua/src/%.c,$(B)/ports/lua/%.o,$(filter-out %/luac.c,$(wildcard third_party/lua/src/*.c)))
# awk (third_party/awk): its grammar through byacc (third_party/byacc, built for the host), and maketab's table
AWKOBJ	:= $(patsubst third_party/awk/%.c,$(B)/ports/awk/%.o,$(filter-out %/maketab.c,$(wildcard third_party/awk/*.c))) \
	$(B)/ports/awk/awkgram.tab.o $(B)/ports/awk/proctab.o
# QBE (third_party/qbe, N14): the compiler's back end, every target it has (-t); ports/qbe/config.h says the default.
# Built from build/src/qbe, QBE with Torch's change (ports/qbe/torch.diff, D18), for Torch and for the host alike
QBEDIR	:= build/src/qbe
QBESRC	:= $(patsubst $(QBETREE)/%,$(QBEDIR)/%,$(wildcard $(QBETREE)/*.c $(QBETREE)/amd64/*.c $(QBETREE)/arm64/*.c $(QBETREE)/rv64/*.c))
QBEOBJ	:= $(patsubst $(QBEDIR)/%.c,$(B)/ports/qbe/%.o,$(QBESRC))
# cproc (third_party/cproc, N14): cproc-qbe, the compiler proper, C to QBE's language; driver.c is cproc, the driver
# that runs the passes (ports/cproc/config.h says which, and what it defines). Built from build/src/cproc, cproc with
# Torch's changes (ports/cproc/torch.diff, D18), for Torch and for the host alike
CPROCSRC := build/src/cproc
CPROCC	:= $(patsubst $(CPROCTREE)/%,$(CPROCSRC)/%,$(filter-out %/driver.c,$(wildcard $(CPROCTREE)/*.c)))
CPROCOBJ := $(patsubst $(CPROCSRC)/%.c,$(B)/ports/cproc/%.o,$(CPROCC))
# Plan 9's cpp (third_party/cpp, N14), on Torch's libc as it was on Plan 9's: ports/cpp has the little it wants besides.
# Built from build/src/cpp, cpp with Torch's changes (ports/cpp/torch.diff, D18), for Torch and for the host alike
CPPDIR	:= build/src/cpp
CPPSRC	:= $(patsubst $(CPPTREE)/%,$(CPPDIR)/%,$(wildcard $(CPPTREE)/*.c))
CPPOBJ	:= $(patsubst $(CPPDIR)/%.c,$(B)/ports/cpp/%.o,$(CPPSRC)) $(B)/ports/cpp/plan9.o
PORTBIN	:= $(B)/root/bin/lua $(B)/root/bin/awk $(B)/root/bin/qbe $(B)/root/bin/cproc-qbe $(B)/root/bin/cproc $(B)/root/bin/cpp
# libthread has main (a program using it has threadmain): only one without its own takes it
ULIBS	:= $(B)/lib/lib9p.a $(B)/lib/libbio.a $(B)/lib/libthread.a $(B)/lib/libhearth.a $(B)/lib/libfat.a \
	$(B)/lib/libregexp.a $(B)/lib/libgfx.a $(B)/lib/libdisk.a $(B)/lib/libflate.a $(B)/lib/libip.a $(B)/lib/libusb.a $(B)/lib/libsec.a \
	$(B)/lib/libc.a
# A program is cmd/NAME.c, or every .c in cmd/NAME/ for one too big for a file (rc).
SUBDIRS	:= disk usb
CMDS	:= $(filter-out $(NOCMDS),$(basename $(notdir $(wildcard cmd/*.c))))
CMDDIRS	:= $(filter-out $(SUBDIRS),$(patsubst cmd/%/,%,$(sort $(dir $(wildcard cmd/*/*.c)))))
# but in SUBDIRS each .c is a program, and the directory one of /bin's: usb/start
SUBCMDS	:= $(foreach d,$(SUBDIRS),$(patsubst cmd/%.c,%,$(wildcard cmd/$(d)/*.c)))
CMDBIN	:= $(addprefix $(B)/root/bin/,$(CMDS) $(SUBCMDS))
DIRBIN	:= $(addprefix $(B)/root/bin/,$(CMDDIRS))
DIROBJ	:= $(patsubst %.c,$(B)/%.o,$(wildcard cmd/*/*.c))
UOBJ	:= $(LIBCOBJ) $(LIBBIOOBJ) $(LIB9POBJ) $(LIBTHREADOBJ) $(LIBHEARTHOBJ) $(LIBFATOBJ) $(LIBREGEXPOBJ) $(LIBFLATEOBJ) $(LIBIPOBJ) $(LIBGFXOBJ) $(LIBUSBOBJ) $(LIBDISKOBJ) $(LIBSECOBJ) $(CRT0) \
	$(patsubst %,$(B)/cmd/%.o,$(CMDS)) $(DIROBJ) $(LIBAPEOBJ) $(LIBMOBJ) $(LUAOBJ) $(AWKOBJ) $(QBEOBJ) $(CPROCOBJ) $(CPPOBJ)

# The output directories are made here, once, so no recipe needs mkdir.
$(shell $(MKDIRS) $(sort $(dir $(KOBJ) $(UOBJ) $(CMDBIN))) $(MOREDIRS))

# the machine's own libraries and start.o in /$(ARCH)/lib, for ld (cproc's driver names them: ports/cproc/config.h)
SYSLIB	:= $(CRT0) $(sort $(ULIBS) $(APELIBS))

.PHONY: all kernel clean

all: $(ALL)

kernel: $(B)/torch

LINK	= $(KLD) -o $@ $(KOBJ)

# Linked twice: once to fix the addresses, again with the symbol table made from them ($(MKSYMS)).
$(B)/torch.nosyms: $(KOBJ) $(B)/gen/nosyms.o kernel/$(ARCH)/kernel.ld
	$(LINK) $(B)/gen/nosyms.o

$(B)/gen/nosyms.c: $(MKSYMS)
	$(NOSYMSC)

$(B)/gen/syms.c: $(B)/torch.nosyms $(MKSYMS)
	$(SYMSC)

$(B)/torch: $(KOBJ) $(B)/gen/syms.o kernel/$(ARCH)/kernel.ld
	$(LINK) $(B)/gen/syms.o

$(B)/%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

$(B)/%.o: %.S
	$(CC) $(ASFLAGS) -c -o $@ $<

$(B)/gen/font.o: $(FONTC)
	$(CC) $(CFLAGS) -c -o $@ $<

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
	$(CC) $(filter-out -Wall -Wextra -Werror,$(UCFLAGS)) -w $(SECTIONS) -c -o $@ $<

# BearSSL the same way; what it would ask of an operating system (randomness from it, the time) left out:
# tls.c gives it both. lib/libsec/bearssl has the little of C's headers it includes that Torch's libc has.
BEARSSLFLAGS := -Ithird_party/bearssl/inc -Ilib/libsec/bearssl -DBR_USE_URANDOM=0 -DBR_USE_GETENTROPY=0 -DBR_USE_UNIX_TIME=0
$(B)/lib/bearssl/%.o: third_party/bearssl/src/%.c
	$(CC) $(filter-out -Wall -Wextra -Werror,$(UCFLAGS)) $(BEARSSLFLAGS) -Ithird_party/bearssl/src -w $(SECTIONS) -c -o $@ $<

$(B)/lib/libsec/tls.o: UCFLAGS += $(BEARSSLFLAGS)

$(B)/lib/libc.a: $(LIBCOBJ)
	$(MKAR) $@ $(LIBCOBJ)

$(B)/lib/libbio.a: $(LIBBIOOBJ)
	$(MKAR) $@ $(LIBBIOOBJ)

$(B)/lib/lib9p.a: $(LIB9POBJ)
	$(MKAR) $@ $(LIB9POBJ)

$(B)/lib/libthread.a: $(LIBTHREADOBJ)
	$(MKAR) $@ $(LIBTHREADOBJ)

$(B)/lib/libhearth.a: $(LIBHEARTHOBJ)
	$(MKAR) $@ $(LIBHEARTHOBJ)

$(B)/lib/libfat.a: $(LIBFATOBJ)
	$(MKAR) $@ $(LIBFATOBJ)

$(B)/lib/libregexp.a: $(LIBREGEXPOBJ)
	$(MKAR) $@ $(LIBREGEXPOBJ)

$(B)/lib/libflate.a: $(LIBFLATEOBJ)
	$(MKAR) $@ $(LIBFLATEOBJ)

$(B)/lib/libgfx.a: $(LIBGFXOBJ)
	$(MKAR) $@ $(LIBGFXOBJ)

$(B)/lib/libusb.a: $(LIBUSBOBJ)
	$(MKAR) $@ $(LIBUSBOBJ)

$(B)/lib/libdisk.a: $(LIBDISKOBJ)
	$(MKAR) $@ $(LIBDISKOBJ)

$(B)/lib/libip.a: $(LIBIPOBJ)
	$(MKAR) $@ $(LIBIPOBJ)

$(B)/lib/libsec.a: $(LIBSECOBJ)
	$(MKAR) $@ $(LIBSECOBJ)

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
	$(CC) $(TARGETFLAG) -c -o $@ $<

$(B)/lib/libape.a: $(LIBAPEOBJ)
	$(MKAR) $@ $(LIBAPEOBJ)

$(B)/lib/libm.a: $(LIBMOBJ)
	$(MKAR) $@ $(LIBMOBJ)

# Lua as POSIX has it: popen, mkstemp, isatty, sigaction (luaconf.h)
$(B)/ports/lua/%.o: third_party/lua/src/%.c
	$(CC) $(APECFLAGS) -DLUA_USE_POSIX -w -c -o $@ $<

$(B)/ports/awk/%.o: third_party/awk/%.c $(AWKGEN)/awkgram.tab.h
	$(CC) $(APECFLAGS) -I$(AWKGEN) -Ithird_party/awk -w -c -o $@ $<

$(B)/ports/awk/%.o: $(AWKGEN)/%.c
	$(CC) $(APECFLAGS) -I$(AWKGEN) -Ithird_party/awk -w -c -o $@ $<

$(QBEOBJ): $(B)/ports/qbe/%.o: $(QBEDIR)/stamp
	$(CC) $(APECFLAGS) -Iports/qbe -w -c -o $@ $(QBEDIR)/$*.c

# a static pattern: a pattern rule with no source of its own would offer to make anything, the .d files too
$(CPROCOBJ) $(B)/ports/cproc/driver.o: $(B)/ports/cproc/%.o: $(CPROCSRC)/stamp
	$(CC) $(APECFLAGS) -Iports/cproc -w -c -o $@ $(CPROCSRC)/$*.c

$(B)/ports/cproc/driver.o: ports/cproc/config.h

# cpp is a Plan 9 program: libc's headers, ports/cpp's in front (its libc.h includes libc's as <include/libc.h>)
CPPCFLAGS := $(filter-out -Wall -Wextra -Werror -Wno-format-invalid-specifier -I%,$(UCFLAGS)) -Iports/cpp -Ilib/libc/include -Ilib/libc
$(patsubst $(CPPDIR)/%.c,$(B)/ports/cpp/%.o,$(CPPSRC)): $(B)/ports/cpp/%.o: $(CPPDIR)/stamp
	$(CC) $(CPPCFLAGS) -w -c -o $@ $(CPPDIR)/$*.c

$(B)/ports/cpp/plan9.o: ports/cpp/plan9.c
	$(CC) $(CPPCFLAGS) -Wall -Wextra -Werror -Wno-format-invalid-specifier -c -o $@ $<

ULINK	= $(ULD) -o $@ $(CRT0)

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

clean:
	$(CLEAN)

# images, tests and the host's tools
ifeq ($(HOST),host)
include mk/hostrules.mk
endif

-include $(KOBJ:.o=.d) $(UOBJ:.o=.d)
