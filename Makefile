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
#	make hosttest       TCP's engine, Hearth's shared code, libfat, libregexp, libflate, libip's parsers, libsec, ed and diff on the host,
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
	-Ilib/libhearth -Ikernel/port/hearth -Ilib/libfat -Ilib/libregexp -Ilib/libflate -Ilib/libip -Ilib/libgfx -Ilib/libusb -Ikernel/port/usb \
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
# libusb: with the kernel's descriptors (kernel/port/usb/desc.c)
LIBUSBOBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/libusb/*.c)) $(B)/lib/usb/desc.o
# libsec: Torch's (the Noise handshakes, TLS), Monocypher's (third_party/monocypher) and BearSSL's
# (third_party/bearssl, TLS), D10
BEARSSLSRC := $(wildcard third_party/bearssl/src/*.c third_party/bearssl/src/*/*.c)
BEARSSLOBJ := $(patsubst third_party/bearssl/src/%.c,$(B)/lib/bearssl/%.o,$(BEARSSLSRC))
LIBSECOBJ := $(patsubst %.c,$(B)/%.o,$(wildcard lib/libsec/*.c)) $(B)/lib/sec/monocypher.o $(BEARSSLOBJ)
# libthread has main (a program using it has threadmain): only one without its own takes it
ULIBS	:= $(B)/lib/lib9p.a $(B)/lib/libbio.a $(B)/lib/libthread.a $(B)/lib/libhearth.a $(B)/lib/libfat.a \
	$(B)/lib/libregexp.a $(B)/lib/libgfx.a $(B)/lib/libflate.a $(B)/lib/libip.a $(B)/lib/libusb.a $(B)/lib/libsec.a \
	$(B)/lib/libc.a
# A program is cmd/NAME.c, or every .c in cmd/NAME/ for one too big for a file (rc).
SUBDIRS	:= usb
CMDS	:= $(basename $(notdir $(wildcard cmd/*.c)))
CMDDIRS	:= $(filter-out $(SUBDIRS),$(patsubst cmd/%/,%,$(sort $(dir $(wildcard cmd/*/*.c)))))
# but in SUBDIRS each .c is a program, and the directory one of /bin's: usb/start
SUBCMDS	:= $(foreach d,$(SUBDIRS),$(patsubst cmd/%.c,%,$(wildcard cmd/$(d)/*.c)))
CMDBIN	:= $(addprefix $(B)/root/bin/,$(CMDS) $(SUBCMDS))
DIRBIN	:= $(addprefix $(B)/root/bin/,$(CMDDIRS))
DIROBJ	:= $(patsubst %.c,$(B)/%.o,$(wildcard cmd/*/*.c))
UOBJ	:= $(LIBCOBJ) $(LIBBIOOBJ) $(LIB9POBJ) $(LIBTHREADOBJ) $(LIBHEARTHOBJ) $(LIBFATOBJ) $(LIBREGEXPOBJ) $(LIBFLATEOBJ) $(LIBIPOBJ) $(LIBGFXOBJ) $(LIBUSBOBJ) $(LIBSECOBJ) $(CRT0) \
	$(patsubst %,$(B)/cmd/%.o,$(CMDS)) $(DIROBJ)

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
$(shell $(PYTHON) -c "import os,sys;[os.makedirs(d,exist_ok=True) for d in sys.argv[1:]]" $(sort $(dir $(KOBJ) $(UOBJ) $(CMDBIN))) $(B)/test $(HB))

.PHONY: all kernel iso run run-uefi run-iso run-disk debug test test-all test-smp test-vbox vbox budget hosttest clean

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

$(B)/lib/libip.a: $(LIBIPOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBIPOBJ)

$(B)/lib/libsec.a: $(LIBSECOBJ)
	$(PYTHON) tools/mkar.py $(AR) $@ $(LIBSECOBJ)

ULINK	= $(LD) $(ARCHLDFLAGS) -nostdlib -static --build-id=none --gc-sections -T lib/libc/$(ARCH)/user.ld -o $@ $(CRT0)

$(CMDBIN): $(B)/root/bin/%: $(B)/cmd/%.o $(CRT0) $(ULIBS) lib/libc/$(ARCH)/user.ld
	$(ULINK) $< $(ULIBS)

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
$(LICENCES): tools/licences.py $(wildcard third_party/limine/* third_party/uacpi/LICENSE third_party/fonts/LICENSE third_party/fonts/*/* third_party/bearssl/LICENSE.txt third_party/cacert/MPL-2.0.txt)
	$(PYTHON) tools/licences.py $(B)/root

# Limine's files, for inst to put on a disk (docs/storage.md, "Installing")
LIMINEROOT := $(B)/root/lib/limine/$(LIMINEEFI)
$(LIMINEROOT): tools/mklimine.py $(wildcard third_party/limine/*)
	$(PYTHON) tools/mklimine.py --arch $(ARCH) $(B)/root/lib/limine

$(B)/root.tar: tools/mkroot.py $(ROOTFILES) $(CMDBIN) $(DIRBIN) $(FONTSTAMP) $(SOUNDS) $(TLSROOTS) $(LICENCES) $(LIMINEROOT)
	$(PYTHON) tools/mkroot.py --objcopy $(OBJCOPY) $@ root $(B)/root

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

test: all $(HB)/mkhearth$(EXE) $(HB)/hearthck$(EXE) $(HB)/hearthls$(EXE)
	$(PYTHON) tools/torchrun.py --arch $(ARCH) $(if $(ONLY),--only $(ONLY)) $(if $(UPDATE),--update)

test-all: all $(HB)/mkhearth$(EXE) $(HB)/hearthck$(EXE) $(HB)/hearthls$(EXE)
	$(PYTHON) tools/torchrun.py --arch $(ARCH) --fw all $(if $(ONLY),--only $(ONLY))

SMP	?= 4
test-smp: all $(HB)/mkhearth$(EXE) $(HB)/hearthck$(EXE) $(HB)/hearthls$(EXE)
	$(PYTHON) tools/torchrun.py --arch $(ARCH) --smp $(SMP) -j 2 $(if $(ONLY),--only $(ONLY))

test-vbox: all $(HB)/mkhearth$(EXE) $(HB)/hearthck$(EXE) $(HB)/hearthls$(EXE)
	$(PYTHON) tools/torchrun.py --arch $(ARCH) --vm vbox --fw all $(if $(ONLY),--only $(ONLY))

vbox: all
	$(PYTHON) tools/vbox.py --arch $(ARCH)

budget:
	$(PYTHON) tools/budget.py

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

$(HB)/diff$(EXE) $(HB)/ed$(EXE): $(HB)/%$(EXE): cmd/%.c $(HB)/prog.o $(PROGDEP)
	$(HOSTCC) $(PROGFLAGS) -include tools/hostlib/prog.h $(SANFLAGS) -o $@ $< $(PROGSRC) $(HB)/prog.o

hosttest: $(HB)/sectest$(EXE) $(HB)/usbtest$(EXE)$(HB)/fonttest$(EXE) $(HB)/gfxtest$(EXE) $(HB)/tcptest$(EXE) $(HB)/netmsgtest$(EXE) $(HB)/diff$(EXE) $(HB)/ed$(EXE) $(HB)/retest$(EXE) $(HB)/flatetest$(EXE) $(HB)/zsize$(EXE) $(HB)/fattest$(EXE) $(HB)/hearthtest$(EXE) $(HB)/mkhearth-san$(EXE) $(HB)/hearthck-san$(EXE) $(HB)/mkhearth$(EXE) $(HB)/hearthck$(EXE) $(B)/root.tar
	$(PYTHON) tools/hosttest.py --hostcc $(HOSTCC) --dir $(HB) --fonts $(B)/root/lib/font --root $(B)/root.tar --seeds $(SEEDS)

clean:
	$(PYTHON) -c "import os,shutil;[shutil.rmtree(e.path,True) if e.is_dir() else os.remove(e.path) for e in os.scandir('build') if e.name!='host']"

-include $(KOBJ:.o=.d) $(UOBJ:.o=.d)
