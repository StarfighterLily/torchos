/*
 * The x86-64 kernel: linked in the top 2 GB (docs/kernel.md, "The address
 * spaces"), so -mcmodel=kernel addressing works. Three loadable parts,
 * each page-aligned, so the loader (and later mmu.c) can map text
 * read+execute, read-only data read, and data read+write.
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

	/DISCARD/ : {
		*(.eh_frame*)
		*(.note*)
		*(.comment)
	}
}
