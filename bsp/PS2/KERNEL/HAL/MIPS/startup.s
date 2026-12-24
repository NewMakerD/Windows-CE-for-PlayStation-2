//
// startup.s - PS2CE OAL entry point and kernel tables for the Emotion Engine.
//
// ceboot jumps to StartUp in kernel mode with interrupts disabled, caches
// written back and the BIOS out of the way (see ps2ce_boot.h).
//
#include "kxmips.h"
#include "ps2.h"

#define SYNC_P  .word 0x0000040F        // R5900 sync.p: wait for the pipeline
#define SYNC_L  .word 0x0000000F        // sync.l: drain loads and stores

        .text

//
// Interrupt priority tables read by the kernel's interrupt dispatcher.
// Same layout as the ODO reference platform: hardware interrupt 0 (IP2) has
// the highest priority, hardware interrupt 5 (IP7, the COP0 timer) the lowest.
//
        .globl  IntrPriority
        .globl  IntrMask
IntrPriority:
        .byte   -4, 0, 4, 0, 8, 0, 4, 0
        .byte   12, 0, 4, 0, 8, 0, 4, 0
        .byte   16, 0, 4, 0, 8, 0, 4, 0
        .byte   12, 0, 4, 0, 8, 0, 4, 0
        .byte   20, 0, 4, 0, 8, 0, 4, 0
        .byte   12, 0, 4, 0, 8, 0, 4, 0
        .byte   16, 0, 4, 0, 8, 0, 4, 0
        .byte   12, 0, 4, 0, 8, 0, 4, 0
IntrMask:
        .byte   0x00, 0x3f, 0x3e, 0x3c, 0x38, 0x30, 0x20, 0x00

PS2StartupMsg:
        .ascii  "PS2CE: OAL StartUp on the Emotion Engine, entering KernelStart"
        .byte   13, 10, 0
        .align  2


LEAF_ENTRY(StartUp)
        .set    noreorder

        // Kernel mode, every interrupt masked. EIE stays set from here on.
        li      t0, PS2_STATUS_STARTUP
        mtc0    t0, psr
        SYNC_P
        nop

        // Quiet the interrupt sources the BIOS may have left enabled.
        li      t1, PS2_INTC_MASK
        lw      t2, 0(t1)
        nop
        sw      t2, 0(t1)               // writing a 1 toggles that mask bit off
        li      t1, PS2_INTC_STAT
        lw      t2, 0(t1)
        nop
        sw      t2, 0(t1)               // writing a 1 clears that pending bit
        li      t1, PS2_D_STAT
        lw      t2, 0(t1)
        nop
        sw      t2, 0(t1)               // clears channel status, toggles masks off
        li      t0, -1
        mtc0    t0, compare             // move the timer match far away (and ack it)
        SYNC_P

        // Drop every TLB entry the BIOS left behind (the R5900 has 48).
        // TX79: every MTC0 is followed by SYNC.P.
        mtc0    zero, wired
        SYNC_P
        mtc0    zero, pagemask
        SYNC_P
        mtc0    zero, entrylo0
        SYNC_P
        mtc0    zero, entrylo1
        SYNC_P
        li      t0, 0x80000000          // KSEG0 page numbers never match a lookup
        li      t1, PS2_TLB_ENTRIES - 1
SU_TlbLoop:
        mtc0    t0, entryhi
        SYNC_P
        mtc0    t1, index
        addiu   t0, t0, 0x2000
        SYNC_P
        tlbwi
        SYNC_P
        addiu   t1, t1, -1
        bgez    t1, SU_TlbLoop
        nop
        mtc0    zero, entryhi
        SYNC_P

        // Adapt the R4100 kernel's MMU code to the R5900 (oalpatch.c) while
        // the kernel image is still untouched. It writes through KSEG1; the
        // cache flushes below drop any stale copies of the patched words.
        // ceboot's stack is a kuseg address the TLB no longer maps, so the
        // C call gets a KSEG0 stack of its own (KernelStart sets its own sp).
        li      sp, PS2_STARTUP_STACK
        jal     PS2PatchKernel
        nop

        // Write back and invalidate the caches with R5900 cache operations.
        jal     FlushDCache
        nop
        jal     FlushICache
        nop

        la      a0, PS2StartupMsg
        jal     PS2EarlyPuts
        nop

        la      t0, KernelStart
        j       t0
        nop

        .end    StartUp


//
// void PS2EarlyPuts(const char *text) - write an ASCII string to the EE SIO.
// Usable before the kernel runs: touches only the registers it is given.
//
LEAF_ENTRY(PS2EarlyPuts)
        .set    noreorder
        li      t1, PS2_SIO_TXFIFO
        li      t3, PS2_SIO_ISR
EP_Next:
        lbu     t0, 0(a0)
        nop
        beq     t0, zero, EP_Done
        nop
        li      t4, PS2_SIO_MAX_SPINS
EP_Wait:
        lw      t2, 0(t3)
        addiu   t4, t4, -1
        andi    t2, t2, PS2_SIO_TX_FULL_MASK
        xori    t2, t2, PS2_SIO_TX_FULL
        bne     t2, zero, EP_Send       // FIFO not full: send
        nop
        bgtz    t4, EP_Wait
        nop
EP_Send:
        sb      t0, 0(t1)
        addiu   a0, a0, 1
        b       EP_Next
        nop
EP_Done:
        j       ra
        nop
        .end    PS2EarlyPuts
