/* C2O user programs: static ELF64, one segment per permission (W^X), all
 * page-aligned so each page has exactly one set of permissions. */
ENTRY(_start)
PHDRS
{
    note   PT_LOAD FLAGS(4);
    text   PT_LOAD FLAGS(5);
    rodata PT_LOAD FLAGS(4);
    data   PT_LOAD FLAGS(6);
    notes  PT_NOTE FLAGS(4);
}
SECTIONS
{
    . = 0x400000;
    .note.c2o : { KEEP(*(.note.c2o)) } :note :notes
    . = ALIGN(4096);
    .text : { *(.text.start) *(.text .text.*) } :text
    . = ALIGN(4096);
    .rodata : { *(.rodata .rodata.*) } :rodata
    . = ALIGN(4096);
    .data : { *(.data .data.*) } :data
    .bss : { *(.bss .bss.*) *(COMMON) } :data
    /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note.GNU-stack) *(.ARM.attributes) }
}
