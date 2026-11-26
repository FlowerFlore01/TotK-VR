/* TotK VR code module (exefs/subsdk9). Trimmed from libnx's switch.ld: three PT_LOAD segments
   (text, rodata, data) for elf2nso, plus PT_DYNAMIC for rtld. */
OUTPUT_ARCH(aarch64)
ENTRY(__module_start)

PHDRS
{
	code   PT_LOAD FLAGS(5);
	rodata PT_LOAD FLAGS(4);
	data   PT_LOAD FLAGS(6);
	dyn    PT_DYNAMIC;
}

SECTIONS
{
	. = 0;
	.text : { KEEP (*(.crt0)) *(.text .text.*) . = ALIGN(8); } :code
	.plt  : { *(.plt) *(.iplt) . = ALIGN(8); } :code

	. = ALIGN(0x1000);
	.rela.dyn : { *(.rela.*) } :rodata
	.hash     : { *(.hash) } :rodata
	.gnu.hash : { *(.gnu.hash) } :rodata
	.dynsym   : { *(.dynsym) } :rodata
	.dynstr   : { *(.dynstr) } :rodata
	.rodata   : { *(.rodata .rodata.*) . = ALIGN(8); } :rodata
	.eh_frame_hdr : { *(.eh_frame_hdr) } :rodata
	.eh_frame     : { KEEP (*(.eh_frame)) } :rodata
	PROVIDE_HIDDEN( __eh_frame_hdr_start = ADDR(.eh_frame_hdr) );
	PROVIDE_HIDDEN( __eh_frame_hdr_end   = ADDR(.eh_frame_hdr) + SIZEOF(.eh_frame_hdr) );
	.gnu.version   : { *(.gnu.version) } :rodata
	.gnu.version_d : { *(.gnu.version_d) } :rodata
	.note.gnu.build-id : { *(.note.gnu.build-id) } :rodata

	. = ALIGN(0x1000);
	.data.rel.ro : { *(.data.rel.ro .data.rel.ro.*) . = ALIGN(8); } :data
	.dynamic : { *(.dynamic) } :data :dyn
	.got     : { *(.got) *(.igot) } :data
	.got.plt : { *(.got.plt) *(.igot.plt) } :data
	.data    : { *(.data .data.*) . = ALIGN(8); } :data
	.bss :
	{
		PROVIDE_HIDDEN( __bss_start__ = . );
		*(.bss .bss.*) *(COMMON)
		. = ALIGN(8);
		PROVIDE_HIDDEN( __bss_end__ = . );
	} :data

	/DISCARD/ : { *(.group .comment .note.GNU-stack) }
}
