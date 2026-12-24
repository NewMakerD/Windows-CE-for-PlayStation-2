//
// tlb.s - R5900 versions of the R4100 kernel's TLB writes (see oalpatch.c).
//
// The kernel's page tables hold EntryLo values in the VR4100 format, whose
// page frame number counts 1 KB units (EntryLo = PA >> 4). The R5900 counts
// 4 KB units (EntryLo = PA >> 6), so before an entry goes into the TLB its
// PFN is shifted right by two and the six flag bits are kept:
//
//     EntryLo(R5900) = ((EntryLo(VR4100) >> 8) << 6) | (EntryLo(VR4100) & 0x3F)
//
// The kernel scratch words and tables live in its data page (0xFFFFD000,
// wired TLB entry 1): 0xFFFFD888 saved t0, 0xFFFFD88C saved k1,
// 0xFFFFD89C current access key, 0xFFFFD8C0 section table.
//
#include "kxmips.h"

#define SYNC_P  .word 0x0000040F        // R5900 sync.p: wait for the pipeline

// TX79: every MTC0 is followed by SYNC.P, and so is every TLB write.

#define KD_SAVE_T0      -10104          // 0xFFFFD888
#define KD_SAVE_K1      -10100          // 0xFFFFD88C
#define KD_CUR_AKEY     -10084          // 0xFFFFD89C
#define KD_SECTIONS     -10048          // 0xFFFFD8C0

        .text

//
// PS2TlbRefill - TLB refill handler. The kernel's own handler, copied to the
// refill vector at 0x80000000, starts with a jump here (oalpatch.c). Same
// page table walk as the kernel's TLBMissHandler, plus the PFN conversion.
//
LEAF_ENTRY(PS2TlbRefill)
        .set    noreorder
        .set    noat
        mfc0    k0, badvaddr
        sw      t0, KD_SAVE_T0(zero)
        sw      k1, KD_SAVE_K1(zero)
        srl     t0, k0, 23
        bltz    k0, TR_General          // kernel addresses: general exception
        andi    t0, t0, 0xFC
        lw      t0, KD_SECTIONS(t0)     // section of the 32 MB slot
        srl     k1, k0, 14
        andi    k1, k1, 0x7FC
        addu    t0, t0, k1
        lw      t0, 0(t0)               // memory block of the 64 KB region
        srl     k0, k0, 10
        andi    k0, k0, 0x38
        bgez    t0, TR_General          // no block: general exception
        addu    k0, k0, t0
        lw      k1, 0(t0)               // block access lock
        lw      t0, KD_CUR_AKEY(zero)
        and     k1, k1, t0
        lw      t0, 12(k0)              // even page entry (VR4100 format)
        beq     zero, k1, TR_General    // no access: general exception
        lw      k0, 16(k0)              // odd page entry (VR4100 format)

        andi    k1, t0, 0x3F            // EntryLo0 -> R5900 format
        srl     t0, t0, 8
        sll     t0, t0, 6
        or      t0, t0, k1
        andi    k1, k0, 0x3F            // EntryLo1 -> R5900 format
        srl     k0, k0, 8
        sll     k0, k0, 6
        or      k0, k0, k1
        mtc0    t0, entrylo0
        SYNC_P
        mtc0    k0, entrylo1
        lw      t0, KD_SAVE_T0(zero)
        lw      k1, KD_SAVE_K1(zero)
        SYNC_P
        tlbwr
        SYNC_P
        eret

TR_General:
        lw      k1, KD_SAVE_K1(zero)
        li      k0, 0x80000180          // the kernel's general exception vector
        jr      k0
        lw      t0, KD_SAVE_T0(zero)
        .set    at
        .end    PS2TlbRefill


//
// PS2TlbWriteIndexed - tail of GeneralException's path for an invalid TLB
// entry that is already in the TLB (oalpatch.c jumps here instead of its
// "mtc0 t0, entrylo0"). t0 and k0 hold the page pair in the VR4100 format,
// Index points at the entry and k1 is free. The kernel's tail follows.
//
LEAF_ENTRY(PS2TlbWriteIndexed)
        .set    noreorder
        .set    noat
        andi    k1, t0, 0x3F            // EntryLo0 -> R5900 format
        srl     t0, t0, 8
        sll     t0, t0, 6
        or      t0, t0, k1
        andi    k1, k0, 0x3F            // EntryLo1 -> R5900 format
        srl     k0, k0, 8
        sll     k0, k0, 6
        or      k0, k0, k1
        mtc0    t0, entrylo0
        SYNC_P
        mtc0    k0, entrylo1
        SYNC_P
        tlbwi
        SYNC_P
        or      k1, zero, zero
        lw      t0, KD_SAVE_T0(zero)
        eret
        .set    at
        .end    PS2TlbWriteIndexed
