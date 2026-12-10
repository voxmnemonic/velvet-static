/* Bare-metal entry for the Thumb-2 (Cortex-M3) benchmark. */
    .syntax unified
    .thumb
    .section .text.start
    .globl _start
    .thumb_func
_start:
    ldr r0, =__stack_top
    mov sp, r0
    bl bench_main
    bkpt #0

/* ARM EABI 64-bit division helpers, on top of the C ones in host/rv32/main.c:
 * quotient in r0:r1, remainder in r2:r3. Control code only. */
    .text
    .globl __aeabi_uldivmod
    .thumb_func
__aeabi_uldivmod:
    push {r4, lr}
    sub sp, sp, #16
    add r4, sp, #8
    str r4, [sp]
    bl __udivmoddi4
    ldrd r2, r3, [sp, #8]
    add sp, sp, #16
    pop {r4, pc}

    .globl __aeabi_ldivmod
    .thumb_func
__aeabi_ldivmod:
    push {r4, lr}
    sub sp, sp, #16
    add r4, sp, #8
    str r4, [sp]
    bl __divmoddi4
    ldrd r2, r3, [sp, #8]
    add sp, sp, #16
    pop {r4, pc}
