# x86-64: what the top Makefile needs to know about this architecture.

TARGET		:= x86_64-unknown-elf

# -mcmodel=kernel: the kernel lives in the top 2 GB.
# -mno-red-zone: interrupts push onto the stack the kernel is using.
# -mgeneral-regs-only: no FPU or SSE in the kernel outside marked sections.
ARCHCFLAGS	:= -mcmodel=kernel -mno-red-zone -mgeneral-regs-only

ARCHLDFLAGS	:= -m elf_x86_64 -z max-page-size=0x1000

# The drivers this architecture's kernel is built with, from kernel/drivers/.
DRIVERS		:= uart16550.c fb.c i8042.c virtio.c virtio-blk.c virtio-net.c ahci.c e1000.c bochsvga.c virtio-gpu.c virtio-input.c xhci.c
