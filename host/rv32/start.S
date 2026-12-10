/* Bare-metal entry for the RV32 benchmark: set a stack, run, stop. */
    .section .text.start
    .globl _start
_start:
    la sp, __stack_top
    call bench_main
    ebreak
