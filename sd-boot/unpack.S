.syntax unified
.arm
.section .text.start,"ax"
.global _start
_start:
    msr cpsr_c, #0xd3
    // SPL stopped timer 0. Charge relocation and decompression to loader_ms.
    ldr r0, =0x01c20c10
    mvn r1, #0
    str r1, [r0, #4]
    mov r1, #7
    str r1, [r0]

    // This prefix runs at 0x80000000. Move the whole, padded blob to
    // temporary DRAM above the output and SD_BOOT_INFO before expanding.
    adr r0, _start
    ldr r1, =_start
    ldr r2, =blob_end
1:  ldmia r0!, {r3-r10}
    stmia r1!, {r3-r10}
    cmp r1, r2
    blo 1b
    mov r0, #0
    mcr p15, 0, r0, c7, c10, 4
    mcr p15, 0, r0, c7, c5, 0
    ldr pc, =relocated
relocated:
    ldr sp, =0x81000000
    bl sys_mmu_init
    bl unpack
    cmp r0, #0
    beq jump_to_bootrom_fel
2:  mrc p15, 0, apsr_nzcv, c7, c14, 3
    bne 2b
    mov r0, #0
    mcr p15, 0, r0, c7, c10, 4
    mrc p15, 0, r1, c1, c0, 0
    bic r1, r1, #5
    mcr p15, 0, r1, c1, c0, 0
    mcr p15, 0, r0, c7, c5, 0
    mcr p15, 0, r0, c8, c7, 0
    bl finish_timer
    ldr pc, =0x80000000
.section .payload,"a"
.global packed, packed_end
packed:
    .incbin "build/sd-boot/app.lz4"
packed_end:
    .balign 32
.section .note.GNU-stack,"",%progbits
