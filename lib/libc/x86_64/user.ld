/*
 * How a Torch program is laid out (docs/abi.md, "Executables"): text and
 * read-only data from 0x400000, readable and executable; then, page-
 * aligned, data and BSS, readable and writable. Each segment is at a
 * file offset congruent to its address, so exec can read it a page at a
 * time.
 */
ENTRY(_start)

PHDRS
{
	text	PT_LOAD FLAGS(5);	/* r-x */
	data	PT_LOAD FLAGS(6);	/* rw- */
}

SECTIONS
{
	. = 0x400000;
	.text : {
		*(.text .text.*)
	} :text
	.rodata : {
		*(.rodata .rodata.*)
	} :text
	etext = .;

	. = ALIGN(4096);
	.data : {
		*(.data .data.*)
	} :data
	edata = .;
	.bss : {
		*(.bss .bss.* COMMON)
	} :data
	end = .;

	/DISCARD/ : {
		*(.comment) *(.note .note.*) *(.eh_frame .eh_frame_hdr)
	}
}
