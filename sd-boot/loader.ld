ENTRY(_start)
MEMORY { sram (rwx) : ORIGIN = 0, LENGTH = 16K }
SECTIONS
{
    .text : { KEEP(*(.text.start)) *(.text*) *(.rodata*) } > sram
    .data : { *(.data*) } > sram
    .bss (NOLOAD) : ALIGN(4)
    {
        __bss_start = .;
        *(.bss*) *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > sram
}
