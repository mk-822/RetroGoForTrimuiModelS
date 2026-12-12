.section .rodata.jfdot12x10,"a",%progbits
.balign 4
.global font_glyphs, font_glyphs_end
font_glyphs:
.incbin "jfdot12x10.bin"
font_glyphs_end:
.section .note.GNU-stack,"",%progbits
