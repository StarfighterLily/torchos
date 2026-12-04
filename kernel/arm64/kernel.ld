/*
 * The AArch64 kernel: linked in the top 2 GB as x86-64's is (docs/kernel.md, "The address
 * spaces"), in TTBR1_EL1's half. Three loadable parts and the symbol
 * table, each page-aligned, so the loader (and later mmu.c) can map text
 * read+execute, read-only data read, and data read+write; and since
 * they're contiguous, the file made flat (llvm-objcopy -O binary) is a
 * Linux Image, the header first (head.S).
 */
ENTRY(_start)

PHDRS
{
	text	PT_LOAD FLAGS(5);	/* r-x */
	rodata	PT_LOAD FLAGS(4);	/* r-- */
	data	PT_LOAD FLAGS(6);	/* rw- */
	syms	PT_LOAD FLAGS(4);	/* r-- */
}

SECTIONS
{
	. = 0xffffffff80000000;

	text = .;
	.text : {
		KEEP(*(.text.head))	/* first: the Linux Image header (head.S) */
		*(.text .text.*)
	} :text
	etext = .;

	. = ALIGN(4096);
	.rodata : {
		*(.rodata .rodata.*)
	} :rodata
	erodata = .;

	. = ALIGN(4096);
	.data : {
		*(.data .data.*)
		KEEP(*(.limine_requests_start))
		KEEP(*(.limine_requests))
		KEEP(*(.limine_requests_end))
	} :data
	edata = .;

	.bss : {
		*(.bss .bss.*)
		*(COMMON)
	} :data
	end = .;

	/*
	 * The symbol table (tools/mksyms.py). It must stay last: the kernel is
	 * linked once without it to learn the addresses it records, and again
	 * with it, and nothing before it may move between the two.
	 */
	. = ALIGN(4096);
	.syms : {
		KEEP(*(.syms))
	} :syms
	esyms = .;
	imagesize = esyms - text;	/* the Image's, head.S's image_size */

	/DISCARD/ : {
		*(.eh_frame*)
		*(.note*)
		*(.comment)
	}
}
