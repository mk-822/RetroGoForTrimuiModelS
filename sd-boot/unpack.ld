ENTRY(_start)
SECTIONS {
    . = 0x81000000;
    .text : { *(.text.start) *(.text*) *(.rodata*) }
    .payload : { *(.payload) }
    blob_end = .;
    ASSERT((blob_end - _start) <= 0x800000, "Packed application too large")
    ASSERT((blob_end & 31) == 0, "Unaligned relocation end")
}
