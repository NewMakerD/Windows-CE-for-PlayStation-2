/*
 * Entry point of the PS2CE test kernel.
 * ceboot jumps here in kernel mode with interrupts disabled:
 *   a0 = PS2CE_BOOT_MAGIC, a1 = boot info (KSEG1 pointer).
 */

    .set noreorder
    .section .text.entry, "ax", @progbits
    .globl  _start
    .type   _start, @function
_start:
    /* 32-bit sign-extended stack address in KSEG0. */
    lui     $sp, %hi(_stack_top)
    addiu   $sp, $sp, %lo(_stack_top)

    jal     kernel_main             /* a0/a1 pass through unchanged */
    nop

    /* kernel_main never returns; park the CPU just in case.
       The loop is padded beyond six instructions on purpose: shorter loops
       can misbehave because of the R5900 short-loop erratum. */
1:
    nop
    nop
    nop
    nop
    nop
    nop
    b       1b
    nop

    .size   _start, . - _start
