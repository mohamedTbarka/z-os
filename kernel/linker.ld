ENTRY(_start)

SECTIONS
{
    . = 0x10000;

    .text   : { *(.text.entry) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    __rodata_end = .;
    .data   : { *(.data .data.*) }

    __bss_start = .;
    .bss    : { *(.bss .bss.*) *(COMMON) }
    __bss_end = .;

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}

/* The boot sector loads 512 KiB starting at 0x10000. */
ASSERT(__bss_end < 0x90000, "kernel does not fit below 0x90000")
