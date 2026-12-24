//
// intr.s - scheduler tick and small CPU helpers for the PS2CE OAL.
//
// The system tick is EE timer 0 through the EE interrupt controller (INTC,
// hardware interrupt 0 = IP2): BUSCLK / 16 with a compare match every 9216
// counts, one millisecond. Emulators deliver it the way games expect, which
// is not true of the COP0 Count/Compare interrupt. COP0 Count still runs the
// performance counter.
//
#include "kxmips.h"
#include "nkintr.h"
#include "ps2.h"

#define SYNC_P  .word 0x0000040F
#define SYNC_L  .word 0x0000000F

// 64-bit instructions the R4100 assembler mode treats as 32-bit macros,
// emitted as raw MIPS III encodings (all of them run on the R5900).
#define DSLL32_A2_A2_0  .word 0x0006303C    // dsll32 a2, a2, 0
#define DSLL32_A1_A1_0  .word 0x0005283C    // dsll32 a1, a1, 0
#define DSRL32_A1_A1_0  .word 0x0005283E    // dsrl32 a1, a1, 0
#define SD_A1_0_A0      .word 0xFC850000    // sd     a1, 0(a0)


//
// int PS2IntcISR(void) - EE interrupt controller. Uses only v0 and a0-a3.
// Timer 0 is the scheduler tick. Nothing else is enabled yet, so any other
// pending source is acknowledged and ignored.
//
// Before this ISR the kernel saves at, v0, a0-a3 and ra only, on the stack of
// its data page (a wired TLB entry). At every tick the ISR calls the C
// function PS2TickWork (oalintr.c) and keeps the other registers C code may
// change - v1, t0-t9, hi, lo and its own ra - on that stack around the call.
// PS2TickWork looks at the controller every 32 ms (L3+R3) and returns the
// sound driver's interrupt when it is due (oalsnd.c), else SYSINTR_NOP.
// A device interrupt makes the kernel run the scheduler as well.
//
LEAF_ENTRY(PS2IntcISR)
        .set    noreorder
        li      a0, PS2_INTC_STAT
        lw      a1, 0(a0)
        li      a2, PS2_INTC_MASK
        lw      a2, 0(a2)
        nop
        and     a1, a1, a2              // pending and enabled sources
        andi    a2, a1, PS2_INTC_TIM0
        bne     a2, zero, II_Tick
        nop
        sw      a1, 0(a0)               // writing 1 clears a pending bit
        SYNC_L
        j       ra
        li      v0, SYSINTR_NOP

II_Tick:
        li      a3, PS2_T0_MODE
        li      a2, PS2_T0_TICK_MODE
        sw      a2, 0(a3)               // EQUF written with 1 is cleared
        li      a2, PS2_INTC_TIM0
        sw      a2, 0(a0)
        SYNC_L

        // Let a waiting OEMIdle know that an interrupt happened.
        li      v0, 1
        la      a0, fInterruptFlag
        sw      v0, 0(a0)

        // COP0 Count at this tick: the base of the performance counter.
        mfc0    a1, count
        la      a0, dwTickCount
        sw      a1, 0(a0)

        // CurMSec and DiffMSec live in the kernel data page.
        lw      a2, AddrCurMSec
        lw      a3, AddrDiffMSec
        addiu   a2, a2, RESCHED_PERIOD
        addiu   a3, a3, RESCHED_PERIOD
        sw      a2, AddrCurMSec
        sw      a3, AddrDiffMSec

        // 64-bit CurTicks += dwReschedIncrement (performance counter units)
        la      a0, CurTicks
        lw      a1, 0(a0)
        lw      a2, 4(a0)
        lw      a3, dwReschedIncrement
        addu    a1, a1, a3
        sltu    a3, a1, a3
        addu    a2, a2, a3
        sw      a1, 0(a0)
        sw      a2, 4(a0)

        // C work of the tick: controller (every 32 ms) and sound interrupt.
        addiu   sp, sp, -80             // 16 bytes of argument space for the callee
        sw      ra, 16(sp)
        sw      v1, 20(sp)
        sw      t0, 24(sp)
        sw      t1, 28(sp)
        sw      t2, 32(sp)
        sw      t3, 36(sp)
        sw      t4, 40(sp)
        sw      t5, 44(sp)
        sw      t6, 48(sp)
        sw      t7, 52(sp)
        sw      t8, 56(sp)
        sw      t9, 60(sp)
        mfhi    a0
        sw      a0, 64(sp)
        mflo    a0
        sw      a0, 68(sp)
        jal     PS2TickWork             // v0: a device SYSINTR or SYSINTR_NOP
        nop
        lw      a0, 64(sp)
        lw      a1, 68(sp)
        mthi    a0
        mtlo    a1
        lw      ra, 16(sp)
        lw      v1, 20(sp)
        lw      t0, 24(sp)
        lw      t1, 28(sp)
        lw      t2, 32(sp)
        lw      t3, 36(sp)
        lw      t4, 40(sp)
        lw      t5, 44(sp)
        lw      t6, 48(sp)
        lw      t7, 52(sp)
        lw      t8, 56(sp)
        lw      t9, 60(sp)
        addiu   sp, sp, 80
        li      a0, SYSINTR_NOP
        bne     v0, a0, TI_Device
        nop

TI_Decide:
        // Reschedule only when needed:
        //   ticksleft || (dwSleepMin && DiffMSec >= dwSleepMin)
        //             || (dwPreempt && DiffMSec >= dwPreempt)
        lw      a0, ticksleft
        nop
        bne     a0, zero, TI_Resched
        nop
        lw      a3, AddrDiffMSec
        lw      a0, dwSleepMin
        nop
        beq     a0, zero, TI_Preempt
        nop
        sltu    a1, a3, a0
        beq     a1, zero, TI_Resched
        nop
TI_Preempt:
        lw      a0, dwPreempt
        nop
        beq     a0, zero, TI_Nop
        nop
        sltu    a1, a3, a0
        beq     a1, zero, TI_Resched
        nop
TI_Nop:
        j       ra
        li      v0, SYSINTR_NOP
TI_Resched:
        j       ra
        li      v0, SYSINTR_RESCHED
TI_Device:
        j       ra                      // v0 = the device SYSINTR from PS2TickWork
        nop

        .end    PS2IntcISR


LEAF_ENTRY(R4000Count)
        .set    noreorder
        mfc0    v0, count
        j       ra
        nop
        .end    R4000Count


LEAF_ENTRY(R4000Compare)
        .set    noreorder
        mfc0    v0, compare
        j       ra
        nop
        .end    R4000Compare


// Kernel call profiling timer (used by profiling kernels only).
LEAF_ENTRY(KCP_GetStartTime)
        .set    noreorder
        mfc0    v0, count
        j       ra
        nop
        .end    KCP_GetStartTime


LEAF_ENTRY(KCP_GetElapsedTime)
        .set    noreorder
        mfc0    t1, count
        j       ra
        subu    v0, t1, a0
        .end    KCP_GetElapsedTime


//
// void PS2WaitForFlag(volatile DWORD *pFlag) - spin until *pFlag != 0.
// The loop is padded beyond six instructions (R5900 short-loop erratum).
//
LEAF_ENTRY(PS2WaitForFlag)
        .set    noreorder
WF_Loop:
        lw      t0, 0(a0)
        nop
        nop
        nop
        nop
        nop
        beq     t0, zero, WF_Loop
        nop
        j       ra
        nop
        .end    PS2WaitForFlag


//
// BOOL PS2WaitForFlagTimeout(volatile DWORD *pFlag, DWORD dwCounts) - spin
// until *pFlag != 0 (TRUE) or COP0 Count has advanced by dwCounts (FALSE).
//
LEAF_ENTRY(PS2WaitForFlagTimeout)
        .set    noreorder
        mfc0    t2, count
WT_Loop:
        lw      t0, 0(a0)
        nop
        bne     t0, zero, WT_Set
        nop
        mfc0    t1, count
        subu    t1, t1, t2
        sltu    t1, t1, a1
        bne     t1, zero, WT_Loop
        nop
        j       ra
        move    v0, zero
WT_Set:
        j       ra
        li      v0, 1
        .end    PS2WaitForFlagTimeout


//
// void PS2GsWrite64(DWORD dwAddress, DWORD dwLow, DWORD dwHigh)
// 64-bit store for the GS privileged registers. Interrupts are held off so
// the upper register halves cannot be lost to a 32-bit context switch.
//
LEAF_ENTRY(PS2GsWrite64)
        .set    noreorder
        mfc0    t0, psr
        li      t1, 0xFFFFFFFE
        and     t1, t0, t1
        mtc0    t1, psr
        SYNC_P
        DSLL32_A2_A2_0                  // high word to bits 63..32
        DSLL32_A1_A1_0                  // low word, zero-extended
        DSRL32_A1_A1_0
        or      a1, a1, a2
        SD_A1_0_A0
        SYNC_L
        mtc0    t0, psr
        SYNC_P
        j       ra
        nop
        .end    PS2GsWrite64
