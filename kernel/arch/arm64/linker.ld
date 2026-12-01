/* C2O kernel layout. Linked at KERNEL_VBASE + 0x40200000 (the linear map,
 * vm.h); loaded at physical 0x40200000 (RAM 0x40000000 + text_offset).
 * Sections are page-aligned so each gets its own permissions (W^X). */
ENTRY(_start)
SECTIONS
{
    . = 0xffff000040200000;
    __kernel_start = .;
    __text_start = .;
    .text : { KEEP(*(.text.head)) *(.text .text.*) }
    . = ALIGN(4096);
    __text_end = .;
    __rodata_start = .;
    .rodata : { *(.rodata .rodata.*) }
    .init_array : ALIGN(8) {
        __init_array_start = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
    }
    . = ALIGN(4096);
    __rodata_end = .;
    __data_start = .;
    .data : { *(.data .data.*) }
    .bss (NOLOAD) : ALIGN(4096) {
        __bss_start = .;
        *(.bss .bss.*) *(COMMON)
        . = ALIGN(4096);
        __stack_guard = .;          /* left unmapped: a stack overflow faults */
        . += 4096;
        __stack_bottom = .;
        . += 16384;
        __stack_top = .;
        __bss_end = .;
    }
    __kernel_end = .;
    __image_size = __kernel_end - __kernel_start;
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
