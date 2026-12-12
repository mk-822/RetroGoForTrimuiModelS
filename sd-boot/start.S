.syntax unified
.arm
.section .text.start,"ax"
.global _start
_start:
    b start
    .ascii "eGON.BT0"
    .word 0, 0                  // Filled by the SD image builder.
    .space 0x60 - (. - _start)   // 0x5c is used by sys_dram_init.
start:
    msr cpsr_c, #0xd3
    ldr sp, =0x00007000
    ldr r0, =__bss_start
    ldr r1, =__bss_end
    mov r2, #0
1:  cmp r0, r1
    strlo r2, [r0], #4
    blo 1b
    bl sd_boot
    b jump_to_bootrom_fel
.section .note.GNU-stack,"",%progbits
