/*
 * P4-DOS program layout: one image linked at address 0, relocations kept
 * (-Wl,--emit-relocs) so the loader can place it anywhere in PSRAM.
 */
OUTPUT_ARCH(riscv)
ENTRY(_start)

SECTIONS
{
	. = 0;
	.note.p4dos : ALIGN(4) {
		KEEP(*(.note.p4dos))
		KEEP(*(.note.p4dos.default))
	}
	.text : ALIGN(4) {
		KEEP(*(.text.start))
		*(.text .text.* .gnu.linkonce.t.*)
	}
	.rodata : ALIGN(8) {
		*(.rodata .rodata.* .srodata .srodata.* .gnu.linkonce.r.*)
	}
	.eh_frame : ALIGN(4) { KEEP(*(.eh_frame)) }
	.gcc_except_table : { *(.gcc_except_table .gcc_except_table.*) }
	.preinit_array : ALIGN(4) {
		PROVIDE_HIDDEN(__preinit_array_start = .);
		KEEP(*(.preinit_array))
		PROVIDE_HIDDEN(__preinit_array_end = .);
	}
	.init_array : ALIGN(4) {
		PROVIDE_HIDDEN(__init_array_start = .);
		KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*) SORT_BY_INIT_PRIORITY(.ctors.*)))
		KEEP(*(.init_array .ctors))
		PROVIDE_HIDDEN(__init_array_end = .);
	}
	.fini_array : ALIGN(4) {
		PROVIDE_HIDDEN(__fini_array_start = .);
		KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*) SORT_BY_INIT_PRIORITY(.dtors.*)))
		KEEP(*(.fini_array .dtors))
		PROVIDE_HIDDEN(__fini_array_end = .);
	}
	.data : ALIGN(8) {
		*(.data .data.* .sdata .sdata.* .gnu.linkonce.d.*)
	}
	.bss (NOLOAD) : ALIGN(8) {
		__bss_start = .;
		*(.bss .bss.* .sbss .sbss.* .gnu.linkonce.b.* COMMON)
		. = ALIGN(8);
		__bss_end = .;
	}
	_end = .;
	PROVIDE(end = .);

	/DISCARD/ : { *(.comment) *(.note.GNU-stack) }
}
