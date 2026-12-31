# hostrules.mk: what's made on the host alone: what Torch's Makefile compiles but can't make there (the font, awk's
# grammar, the changed QBE, cproc and cpp), root.tar and the images, the tests, and the host's own programs.

.PHONY: iso run run-uefi run-iso run-disk debug test test-all test-smp test-vbox vbox budget guide hosttest

iso: $(B)/torch.iso

# Hearth's shared code (kernel/port/hearth/) built for the host too
# (docs/storage.md, "In the kernel: #H"): mkhearth and hearthck, and the
# host test, with the sanitizers. tools/hosttest.py puts their runtime
# (beside HOSTCC) on the PATH where the host needs it (Windows).
HOSTCC	:= $(if $(LLVM_MINGW_DIR),$(LLVM_MINGW_DIR)/bin/)clang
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

# the kernel made flat: on AArch64 that's a Linux arm64 Image (kernel/arm64/head.S)
$(B)/Image: $(B)/torch
	$(OBJCOPY) -O binary $(B)/torch $@

$(B)/gen/font.c: tools/mkfont.py third_party/fonts/spleen-8x16.bdf third_party/fonts/spleen-16x32.bdf
	$(PYTHON) tools/mkfont.py $@ font8x16=third_party/fonts/spleen-8x16.bdf font16x32=third_party/fonts/spleen-16x32.bdf

# byacc, for the host (as YYPATCH says which it is, as its configure would); then awk's grammar and table
$(HB)/byacc$(EXE): $(wildcard third_party/byacc/*.c third_party/byacc/*.h)
	$(HOSTCC) -std=c17 -O1 -w -DYYPATCH=20260126 -o $@ $(wildcard third_party/byacc/*.c)

$(AWKGEN)/awkgram.tab.c $(AWKGEN)/awkgram.tab.h $(AWKGEN)/proctab.c &: tools/mkawk.py third_party/awk/awkgram.y third_party/awk/maketab.c $(HB)/byacc$(EXE)
	$(PYTHON) tools/mkawk.py --byacc $(HB)/byacc$(EXE) --cc $(HOSTCC) --out $(AWKGEN) third_party/awk

$(QBEDIR)/stamp: tools/patch.py ports/qbe/torch.diff $(wildcard third_party/qbe/*.c third_party/qbe/*.h third_party/qbe/*/*.c third_party/qbe/*/*.h)
	$(PYTHON) tools/patch.py third_party/qbe ports/qbe/torch.diff $(QBEDIR)

$(CPROCSRC)/stamp: tools/patch.py ports/cproc/torch.diff $(wildcard third_party/cproc/*.c third_party/cproc/*.h)
	$(PYTHON) tools/patch.py third_party/cproc ports/cproc/torch.diff $(CPROCSRC)

$(CPPDIR)/stamp: tools/patch.py ports/cpp/torch.diff $(wildcard third_party/cpp/*.c third_party/cpp/*.h)
	$(PYTHON) tools/patch.py third_party/cpp ports/cpp/torch.diff $(CPPDIR)


ROOTFILES := $(wildcard root/* root/*/* root/*/*/* root/*/*/*/*)

# the headers a C program on Torch includes (docs/files.md, "Standard directories"): libc's and the libraries' that
# stand alone in /sys/include, ape's in /sys/include/ape (mkroot.py puts them there)
SYSINCLUDE := lib/libc/include/u.h lib/libc/include/libc.h lib/libc/include/fcall.h lib/libbio/bio.h lib/lib9p/9p.h \
	lib/libthread/thread.h lib/libregexp/regexp.h lib/libflate/flate.h lib/libip/ip.h lib/libgfx/gfx.h lib/libfat/fat.h lib/libdisk/disk.h
APEINCLUDE := $(wildcard lib/ape/include/*.h lib/ape/include/*/*.h)
# each machine's own, in /$objtype/include, and every image has both machines' as Plan 9's tree had (it's what
# compiling for the other wants): musl's constants for ape's fenv.h
ARCHINCLUDE := third_party/musl/arch/x86_64/bits/fenv.h third_party/musl/arch/aarch64/bits/fenv.h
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

$(B)/root.tar: tools/mkroot.py $(ROOTFILES) $(CMDBIN) $(DIRBIN) $(PORTBIN) $(FONTSTAMP) $(SOUNDS) $(TLSROOTS) $(LICENCES) $(LIMINEROOT) $(SYSINCLUDE) $(APEINCLUDE) $(ARCHINCLUDE) $(SYSLIB) docs/ember.md
	$(PYTHON) tools/mkroot.py --objcopy $(OBJCOPY) $@ root $(B)/root $(addprefix sys/include=,$(SYSINCLUDE)) sys/include/ape=lib/ape/include x86_64/include/bits=third_party/musl/arch/x86_64/bits/fenv.h \
		arm64/include/bits=third_party/musl/arch/aarch64/bits/fenv.h $(addprefix $(ARCH)/lib=,$(SYSLIB)) sys/doc/ember.md=docs/ember.md

$(B)/torch.img: tools/mkimage.py tools/licences.py $(LICENCES) $(B)/torch $(B)/root.tar
	$(PYTHON) tools/mkimage.py --arch $(ARCH) --out $@ --kernel $(B)/torch --module $(B)/root.tar --cmdline "root=rom"

# Torch's source, for its own make to build there (docs/design.md, D21), with what only the host can make made
SRCFILES := Makefile $(wildcard mk/* cmd/* cmd/*/* kernel/*/* kernel/*/*/* lib/*/* lib/*/*/* lib/*/*/*/* ports/*/*) tools/mksyms.awk
$(B)/src.tar: tools/mksrc.py $(SRCFILES) $(FONTC) $(AWKGEN)/awkgram.tab.c $(QBEDIR)/stamp $(CPROCSRC)/stamp $(CPPDIR)/stamp
	$(PYTHON) tools/mksrc.py --arch $(ARCH) --out $@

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

# make (D21), its -n compared with GNU make's by tools/makecheck.py: the host's stand-in for os.c runs nothing
MAKESRC	:= $(filter-out %/os.c,$(wildcard cmd/make/*.c))
$(HB)/make$(EXE): $(MAKESRC) tests/host/makeos.c cmd/make/make.h $(HB)/prog.o $(PROGDEP)
	$(HOSTCC) $(PROGFLAGS) -Icmd/make $(SANFLAGS) -c -o $(HB)/makeos.o tests/host/makeos.c
	$(HOSTCC) $(PROGFLAGS) -include tools/hostlib/prog.h $(SANFLAGS) -o $@ $(MAKESRC) lib/libc/utf.c tools/hostlib/host.c $(HB)/makeos.o $(HB)/prog.o

$(HB)/ar$(EXE): cmd/ar.c $(HB)/prog.o $(PROGDEP)
	$(HOSTCC) $(PROGFLAGS) -include tools/hostlib/prog.h $(SANFLAGS) -o $@ cmd/ar.c lib/libc/utf.c tools/hostlib/host.c $(HB)/prog.o

# nm (N14), checked against llvm-nm by tools/ccbuild.py's --check (hosttest's)
$(HB)/nm$(EXE): cmd/nm.c $(HB)/prog.o $(PROGDEP)
	$(HOSTCC) $(PROGFLAGS) -include tools/hostlib/prog.h $(SANFLAGS) -o $@ cmd/nm.c $(PROGSRC) $(HB)/prog.o

# Plan 9's cpp for the host, on tools/hostlib/cpp's few of Plan 9's calls (tools/ccbuild.py's preprocessor, as Torch's)
$(HB)/cpp$(EXE): $(CPPDIR)/stamp tools/hostlib/cpp/libc.h tools/hostlib/cpp/cpp.c tools/hostlib/u.h lib/libc/utf.c
	$(HOSTCC) -std=c17 -O1 -w -Itools/hostlib/cpp -Itools/hostlib -o $@ $(CPPSRC) tools/hostlib/cpp/cpp.c lib/libc/utf.c

hosttest: $(HB)/make$(EXE) $(B)/src.tar $(HB)/rctest$(EXE) $(HB)/sectest$(EXE) $(HB)/usbtest$(EXE) $(HB)/fonttest$(EXE) $(HB)/gfxtest$(EXE) $(HB)/tcptest$(EXE) $(HB)/netmsgtest$(EXE) $(PROGBIN) $(HB)/part$(EXE) $(HB)/sd$(EXE) $(HB)/as$(EXE) $(HB)/ld$(EXE) $(HB)/ar$(EXE) $(HB)/nm$(EXE) $(HB)/ec$(EXE) $(HB)/qbe$(EXE) $(HB)/cpp$(EXE) $(HB)/cproc-qbe$(EXE) $(HB)/retest$(EXE) $(HB)/flatetest$(EXE) $(HB)/zsize$(EXE) $(HB)/fattest$(EXE) $(HB)/hearthtest$(EXE) $(HB)/mkhearth-san$(EXE) $(HB)/hearthck-san$(EXE) $(HB)/mkhearth$(EXE) $(HB)/hearthck$(EXE) $(B)/root.tar
	$(PYTHON) tools/hosttest.py --hostcc $(HOSTCC) --dir $(HB) --fonts $(B)/root/lib/font --root $(B)/root.tar --seeds $(SEEDS)
