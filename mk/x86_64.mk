# x86-64: what the top Makefile needs to know about this architecture.

TARGET		:= x86_64-unknown-elf

# -mcmodel=kernel: the kernel lives in the top 2 GB.
# -mno-red-zone: interrupts push onto the stack the kernel is using.
# -mgeneral-regs-only: no FPU or SSE in the kernel outside marked sections.
# UACPI_POINTER_SIZE: uACPI asks the compiler, but only GCC's and clang's say (cproc, D18).
ARCHCFLAGS	:= -mcmodel=kernel -mno-red-zone -mgeneral-regs-only -isystem third_party/uacpi/include -DUACPI_DEFAULT_LOG_LEVEL=UACPI_LOG_WARN \
	-DUACPI_DEFAULT_LOOP_TIMEOUT_SECONDS=10 -DUACPI_NATIVE_MMIO -DUACPI_POINTER_SIZE=8

# Others' code in this architecture's kernel, built without UBSan or our warnings (third_party/README).
THIRDSRC	:= $(wildcard third_party/uacpi/source/*.c)

ARCHLDFLAGS	:= -m elf_x86_64 -z max-page-size=0x1000

# The drivers this architecture's kernel is built with, from kernel/drivers/.
DRIVERS		:= uart16550.c fb.c i8042.c virtio.c virtio-blk.c virtio-net.c ahci.c e1000.c rtl8169.c bochsvga.c virtio-gpu.c virtio-input.c xhci.c ehci.c ohci.c hda.c virtio-sound.c ac97.c

# Limine for UEFI, as the firmware names it here: what /lib/limine holds for inst
LIMINEEFI	:= BOOTX64.EFI
