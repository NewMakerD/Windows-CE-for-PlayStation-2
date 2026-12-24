//
// sif.s - EE -> IOP transfers over SIF1 (EE DMA channel 6) for oalsnd.c.
//
// Each loop has a second branch in it, so the R5900 short-loop erratum does
// not hit it (like PS2GifSend in gif.s).
//
#include "kxmips.h"
#include "ps2.h"

#define SYNC_L  .word 0x0000000F        // sync.l: drain loads and stores

        .text

//
// BOOL PS2Sif1Send(DWORD dwPhysical, DWORD dwQuadwords)
//
// Starts a normal-mode transfer of dwQuadwords 16-byte words at physical
// address dwPhysical (16-byte aligned) to the IOP. The data begins with an
// IOP DMA tag; the IOP's SIF1 channel, armed in chain mode, stores each part
// where its tag says. Waits (bounded) for an earlier transfer to end first,
// not for this one. Returns FALSE if the channel stayed busy.
//
LEAF_ENTRY(PS2Sif1Send)
        .set    noreorder
        li      t0, PS2_D6_CHCR
        li      t1, PS2_DMA_MAX_SPINS
S1_WaitIdle:
        lw      t2, 0(t0)
        addiu   t1, t1, -1
        andi    t2, t2, PS2_DMA_CHCR_STR
        beq     t2, zero, S1_Start
        nop
        bgtz    t1, S1_WaitIdle
        nop
        j       ra
        move    v0, zero                // still busy from an earlier transfer

S1_Start:
        SYNC_L                          // the uncached stores of the data reach RAM first
        li      t2, PS2_D6_MADR
        sw      a0, 0(t2)
        li      t2, PS2_D6_QWC
        sw      a1, 0(t2)
        li      t2, PS2_DMA_CHCR_SEND   // STR, from memory, normal mode
        sw      t2, 0(t0)
        SYNC_L
        j       ra
        li      v0, 1
        .end    PS2Sif1Send


//
// BOOL PS2Sif1Wait(void) - wait (bounded) for SIF1 to be idle; FALSE if not.
//
LEAF_ENTRY(PS2Sif1Wait)
        .set    noreorder
        li      t0, PS2_D6_CHCR
        li      t1, PS2_DMA_MAX_SPINS
S1W_Loop:
        lw      t2, 0(t0)
        addiu   t1, t1, -1
        andi    t2, t2, PS2_DMA_CHCR_STR
        beq     t2, zero, S1W_Idle
        nop
        bgtz    t1, S1W_Loop
        nop
        j       ra
        move    v0, zero
S1W_Idle:
        j       ra
        li      v0, 1
        .end    PS2Sif1Wait
