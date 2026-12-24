.syntax unified
.arm
.text
.global jump_to_bootrom_fel
.type jump_to_bootrom_fel, %function
jump_to_bootrom_fel:
    // The application maps peripherals and DRAM at their physical addresses.
    // Enter SVC mode with IRQ and FIQ masked before taking down the MMU.
    msr cpsr_c, #0xd3
    ldr r0, =0x01c202c0
    ldr r1, [r0]
    bic r1, r1, #(1 << 24)
    str r1, [r0]
    ldr r0, =0x01c200cc
    ldr r1, [r0]
    bic r1, r1, #3
    str r1, [r0]

    // ARM926EJ-S test, clean and invalidate D-cache, then drain writes.
1:  mrc p15, 0, apsr_nzcv, c7, c14, 3
    bne 1b
    mov r0, #0
    mcr p15, 0, r0, c7, c10, 4
    mrc p15, 0, r1, c1, c0, 0
    bic r1, r1, #5
    bic r1, r1, #(1 << 12)
    orr r1, r1, #(1 << 13)
    mcr p15, 0, r1, c1, c0, 0
    mcr p15, 0, r0, c7, c5, 0
    mcr p15, 0, r0, c8, c7, 0

    // F1C100S/F1C200S Boot ROM FEL entry and SRAM stack.
    ldr sp, =0x00007c00
    ldr r1, =0xffff0020
    bx r1
.size jump_to_bootrom_fel, . - jump_to_bootrom_fel
.balign 4
.global linux_stub, linux_stub_end
linux_stub:
    msr cpsr_c, #0xd3
    mov r4, r0
    mov r5, r1
    mov r6, #0x80000000
    add r6, r6, #0x8000
    mov r7, r6
1:  mrc p15, 0, apsr_nzcv, c7, c14, 3
    bne 1b
    mov r0, #0
    mcr p15, 0, r0, c7, c10, 4
    mrc p15, 0, r1, c1, c0, 0
    bic r1, r1, #5
    bic r1, r1, #(1 << 12)
    bic r1, r1, #(1 << 13)
    mcr p15, 0, r1, c1, c0, 0
    mcr p15, 0, r0, c7, c5, 0
    mcr p15, 0, r0, c8, c7, 0
2:  ldr r3, [r4], #4
    str r3, [r6], #4
    subs r5, r5, #4
    bne 2b
    mcr p15, 0, r0, c7, c10, 4
    mvn r1, #0
    bx r7
linux_stub_end:
.section .note.GNU-stack,"",%progbits
