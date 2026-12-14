# AArch64: what the top Makefile needs to know about this architecture.

TARGET		:= aarch64-unknown-elf

# -mno-omit-leaf-frame-pointer: a frame record in every function, so a
# panic's backtrace has a leaf's caller (x86-64 keeps them anyway).
# -mgeneral-regs-only: no FP or SIMD registers in the kernel, so a trap
# needn't save them (the user's are saved when it leaves the CPU).
ARCHCFLAGS	:= -mgeneral-regs-only -mno-omit-leaf-frame-pointer

# no others' code in this architecture's kernel yet (uACPI is x86-64's)
THIRDSRC	:=

ARCHLDFLAGS	:= -m aarch64elf -z max-page-size=0x1000

# The drivers this architecture's kernel is built with, from kernel/drivers/.
DRIVERS		:= pl011.c pl031.c fb.c virtio.c virtio-blk.c virtio-net.c ahci.c e1000.c rtl8169.c virtio-gpu.c virtio-input.c xhci.c ehci.c ohci.c hda.c virtio-sound.c

# also made by `make`: the kernel as a Linux arm64 Image, for QEMU's -kernel and phones' boot loaders
ARCHALL		:= $(B)/Image

# Limine for UEFI, as the firmware names it here: what /lib/limine holds for inst
LIMINEEFI	:= BOOTAA64.EFI
