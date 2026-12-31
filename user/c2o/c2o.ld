/* /bin/c2o's layout: as user.ld (static, one page-aligned segment for each
 * permission), but the headers, the note and the constants share one
 * read-only segment. A program's file is read and mapped whole when it
 * starts: this one stands for eight that were small, so its pages count. */
ENTRY(_start)
PHDRS
{
    rodata PT_LOAD FILEHDR PHDRS FLAGS(4);
    text   PT_LOAD FLAGS(5);
    data   PT_LOAD FLAGS(6);
    notes  PT_NOTE FLAGS(4);
}
SECTIONS
{
    . = 0x400000 + SIZEOF_HEADERS;
    .note.c2o : { KEEP(*(.note.c2o)) } :rodata :notes
    .rodata : { *(.rodata .rodata.*) } :rodata
    . = ALIGN(4096);
    .text : { *(.text.start) *(.text .text.*) } :text
    . = ALIGN(4096);
    .data : { *(.data .data.*) } :data
    .bss : { *(.bss .bss.*) *(COMMON) } :data
    /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note.GNU-stack) *(.ARM.attributes) }
}
