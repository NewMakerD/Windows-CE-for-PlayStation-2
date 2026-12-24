//
// gif.s - GIF DMA for the PS2CE text console (oalcon.c) and small CPU helpers.
//
// Every loop here either has a second branch in it or is padded past six
// instructions, so none of them is hit by the R5900 short-loop erratum.
//
#include "kxmips.h"
#include "ps2.h"

#define SYNC_P  .word 0x0000040F        // R5900 sync.p: wait for the pipeline
#define SYNC_L  .word 0x0000000F        // sync.l: drain loads and stores

        .text

//
// BOOL PS2GifSend(DWORD dwPhysical, DWORD dwQuadwords)
//
// Sends dwQuadwords 16-byte words at physical address dwPhysical (16-byte
// aligned) to the GIF over DMA channel 2 in normal mode and waits for the
// transfer to finish. Returns FALSE if the channel stays busy, before or
// after the transfer; the console then stops using the GS.
//
LEAF_ENTRY(PS2GifSend)
        .set    noreorder
        li      t0, PS2_D2_CHCR
        li      t1, PS2_DMA_MAX_SPINS
GS_WaitIdle:
        lw      t2, 0(t0)
        addiu   t1, t1, -1
        andi    t2, t2, PS2_DMA_CHCR_STR
        beq     t2, zero, GS_Start
        nop
        bgtz    t1, GS_WaitIdle
        nop
        j       ra
        move    v0, zero                // still busy from an earlier transfer

GS_Start:
        SYNC_L                          // the packet's uncached stores reach RAM first
        li      t2, PS2_D2_MADR
        sw      a0, 0(t2)
        li      t2, PS2_D2_QWC
        sw      a1, 0(t2)
        li      t2, PS2_DMA_CHCR_SEND
        sw      t2, 0(t0)
        SYNC_L
        li      t1, PS2_DMA_MAX_SPINS
GS_WaitDone:
        lw      t2, 0(t0)
        addiu   t1, t1, -1
        andi    t2, t2, PS2_DMA_CHCR_STR
        beq     t2, zero, GS_Done
        nop
        bgtz    t1, GS_WaitDone
        nop
        j       ra
        move    v0, zero                // the transfer did not finish

GS_Done:
        j       ra
        li      v0, 1
        .end    PS2GifSend


//
// DWORD PS2DisableInterrupts(void) - clear Status.IE, return the old Status.
//
LEAF_ENTRY(PS2DisableInterrupts)
        .set    noreorder
        mfc0    v0, psr
        li      t0, 0xFFFFFFFE
        and     t0, v0, t0
        mtc0    t0, psr
        SYNC_P
        j       ra
        nop
        .end    PS2DisableInterrupts


//
// void PS2RestoreInterrupts(DWORD dwStatus) - put back Status.IE from dwStatus.
//
LEAF_ENTRY(PS2RestoreInterrupts)
        .set    noreorder
        mfc0    t0, psr
        li      t1, 0xFFFFFFFE
        and     t0, t0, t1
        andi    a0, a0, 1
        or      t0, t0, a0
        mtc0    t0, psr
        SYNC_P
        j       ra
        nop
        .end    PS2RestoreInterrupts


//
// DWORD PS2ReadPRId(void) - COP0 PRId: implementation 0x2E for the R5900,
// revision in the low byte.
//
LEAF_ENTRY(PS2ReadPRId)
        .set    noreorder
        mfc0    v0, $15
        j       ra
        nop
        .end    PS2ReadPRId


// DWORD PS2ReadCause(void), DWORD PS2ReadStatus(void) - for diagnostics.
LEAF_ENTRY(PS2ReadCause)
        .set    noreorder
        mfc0    v0, cause
        j       ra
        nop
        .end    PS2ReadCause


LEAF_ENTRY(PS2ReadStatus)
        .set    noreorder
        mfc0    v0, psr
        j       ra
        nop
        .end    PS2ReadStatus


//
// void PS2CopyWords(DWORD *pDest, const DWORD *pSource, DWORD dwCount)
//
// Word copy for OAL code that runs before the C library's short loops are
// patched: the loop is nine instructions long with a NOP in the delay slot.
//
LEAF_ENTRY(PS2CopyWords)
        .set    noreorder
        beq     a2, zero, CW_Done
        nop
CW_Loop:
        lw      t0, 0(a1)
        addiu   a1, a1, 4
        addiu   a2, a2, -1
        sw      t0, 0(a0)
        addiu   a0, a0, 4
        nop
        nop
        bne     a2, zero, CW_Loop
        nop
CW_Done:
        j       ra
        nop
        .end    PS2CopyWords
