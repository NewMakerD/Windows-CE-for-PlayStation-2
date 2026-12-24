//
// cache.s - cache maintenance for the Emotion Engine (MIPS R5900).
//
// The kernel calls FlushDCache/FlushICache from the OAL. The R4000 cache
// operation codes mean something else on the R5900, so these routines use
// the R5900 encodings and geometry:
//   I-cache 16 KB, D-cache 8 KB, both 2-way with 64-byte lines.
//   Index operations select the way with bit 0 of the address.
// Like ps2sdk's _SyncDCache, every data cache operation sits between two
// sync.l, and every instruction cache operation between two sync.p.
// PCSX2 does not emulate the caches, so this matters on a console only.
// Every loop is longer than six instructions (R5900 short-loop erratum).
//
#include "kxmips.h"

#define SYNC_P          .word 0x0000040F
#define SYNC_L          .word 0x0000000F

#define CACHE_LINE      64
#define ICACHE_SETS     128
#define DCACHE_SETS     64

#define OP_IXIN         0x07            // index invalidate, instruction cache
#define OP_DXWBIN       0x14            // index write back and invalidate, data cache


//
// void FlushDCache(void) - write back and invalidate the whole data cache.
//
LEAF_ENTRY(FlushDCache)
        .set    noreorder
        li      t0, 0x80000000
        li      t1, 0x80000000 + DCACHE_SETS * CACHE_LINE
FDC_Loop:
        SYNC_L
        cache   OP_DXWBIN, 0(t0)        // way 0
        SYNC_L
        cache   OP_DXWBIN, 1(t0)        // way 1
        SYNC_L
        addiu   t0, t0, CACHE_LINE
        bne     t0, t1, FDC_Loop
        nop
        j       ra
        nop
        .end    FlushDCache


//
// void FlushICache(void) - invalidate the whole instruction cache.
//
LEAF_ENTRY(FlushICache)
        .set    noreorder
        li      t0, 0x80000000
        li      t1, 0x80000000 + ICACHE_SETS * CACHE_LINE
FIC_Loop:
        SYNC_P
        cache   OP_IXIN, 0(t0)          // way 0
        SYNC_P
        cache   OP_IXIN, 1(t0)          // way 1
        SYNC_P
        addiu   t0, t0, CACHE_LINE
        bne     t0, t1, FIC_Loop
        nop
        j       ra
        nop
        .end    FlushICache


//
// Cache error handler the R4100-class kernel copies to its cache error
// vector. The R5900 has no cache error exception (0x100 is its debug vector,
// unused here), so this only traps into the debugger if it ever runs.
//
LEAF_ENTRY(CacheErrorHandler)
        .set    noreorder
        nop
        nop
        break   1
        eret
        .globl  CacheErrorHandler_End
CacheErrorHandler_End:
        .end    CacheErrorHandler
