ENTRY(_start)

PHDRS {
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}

SECTIONS {
    . = 0x40080000;

    .text : {
        KEEP(*(.text.boot))
        *(.text .text.*)
    } :text

    .rodata : ALIGN(16) {
        *(.rodata .rodata.*)
    } :text

    .data : ALIGN(4096) {
        *(.data .data.*)
        . = ALIGN(16);
    } :data

    .bss : ALIGN(16) {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(16);
        __bss_end = .;
    } :data

    . = ALIGN(4096);
    . += 0x40000;               /* 256 KiB kernel stack */
    _stack_top = .;
    _heap_start = .;

    /DISCARD/ : {
        *(.interp) *(.dynamic) *(.note*) *(.comment) *(.eh_frame*) *(.gnu.hash)
    }
}
