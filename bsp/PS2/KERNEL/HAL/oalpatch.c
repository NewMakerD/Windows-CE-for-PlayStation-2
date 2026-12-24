//
// oalpatch.c - adapt the R4100 kernel's MMU code to the R5900 before it runs.
//
// The kernel comes from the VR4100 library set. The VR4100 has 1 KB pages, so
// the page frame number in its TLB EntryLo values counts 1 KB units
// (EntryLo = PA >> 4), and it selects 4 KB pages with PageMask 0x1800. The
// R5900, like the R4000, counts 4 KB units (EntryLo = PA >> 6) and uses
// PageMask 0 for 4 KB pages. Left alone, every mapping points at a quarter of
// the intended physical address: the kernel data page at 0xFFFFD000, meant
// for physical 0x1000, lands on 0x4000.
//
// The kernel writes real page frames into the TLB in three places only:
//   - KernelStart: PageMask and the two wired entries of the kernel data page
//     (constants, fixed here in place);
//   - TLBMissHandler, which KernelStart copies to the refill vector: its
//     first four words become a jump to PS2TlbRefill (tlb.s);
//   - GeneralException, for invalid entries already in the TLB: its
//     "mtc0 t0, entrylo0" becomes a jump to PS2TlbWriteIndexed (tlb.s).
// StartUp calls PS2PatchKernel before KernelStart, while the kernel image in
// RAM is untouched. Every word is compared with the instruction it replaces
// first; nothing is changed unless all of them match. This code runs before
// the kernel copies its data sections, so it uses no global variables.
//
#include <windows.h>

// Kernel (nk.lib)
extern void KernelStart(void);
extern void TLBMissHandler(void);
extern void GeneralException(void);

// This OAL
extern void PS2TlbRefill(void);
extern void PS2TlbWriteIndexed(void);
extern void PS2EarlyPuts(const char *pszText);

#define TO_KSEG1(p)     ((volatile DWORD *) (((DWORD) (p) & 0x1FFFFFFF) | 0xA0000000))

#define MIPS_NOP        0x00000000
#define MIPS_LUI_K0     0x3C1A0000      // lui k0, imm
#define MIPS_ORI_K0_K0  0x375A0000      // ori k0, k0, imm
#define MIPS_JR_K0      0x03400008      // jr k0
#define MIPS_J          0x08000000      // j target

typedef struct {
    DWORD dwOffset;     // bytes from the start of the routine
    DWORD dwOld;        // instruction expected there
    DWORD dwNew;        // R5900 replacement (0 = computed at run time)
} PS2_CODE_PATCH;

// KernelStart: PageMask 0x1800 -> 0, wired entries with R5900 page frames.
static const PS2_CODE_PATCH s_KernelStartPatches[] = {
    { 0x0BC, 0x24021800, 0x24020000 },  // addiu v0, zero, 0x1800 -> 0     (PageMask)
    { 0x104, 0x24025000, 0x24024000 },  // addiu v0, zero, 0x5000 -> 0x4000 (EntryHi, user KData pair)
    { 0x110, 0x2403011B, 0x2403005B },  // addiu v1, zero, 0x11B -> 0x5B   (PA 0x1000 read-only)
    { 0x134, 0x2402D000, 0x2402C000 },  // addiu v0, zero, -0x3000 -> -0x4000 (EntryHi 0xFFFFC000)
    { 0x140, 0x2403011F, 0x2403005F },  // addiu v1, zero, 0x11F -> 0x5F   (PA 0x1000 read-write)
};

// TLBMissHandler: its first four words, replaced by a jump to PS2TlbRefill.
static const DWORD s_TlbMissHead[4] = {
    0x401A4000,                         // mfc0 k0, badvaddr
    0xAC08D888,                         // sw t0, -10104(zero)
    0xAC1BD88C,                         // sw k1, -10100(zero)
    0x001A45C2,                         // srl t0, k0, 23
};

// GeneralException: the TLB write for an invalid entry already in the TLB.
#define GE_TLB_WRITE_OFFSET     0x4FC
static const DWORD s_GeneralTlbWrite[5] = {
    0x40881000,                         // mtc0 t0, entrylo0   -> j PS2TlbWriteIndexed
    0x409A1800,                         // mtc0 k0, entrylo1   -> nop (delay slot)
    MIPS_NOP,
    MIPS_NOP,
    0x42000002,                         // tlbwi
};


static BOOL PS2WordsMatch(const DWORD *pCode, const DWORD *pExpected, DWORD dwCount)
{
    DWORD i;

    for (i = 0; i < dwCount; i++) {
        if (TO_KSEG1(pCode)[i] != pExpected[i])
            return FALSE;
    }
    return TRUE;
}


static BOOL PS2KernelStartMatches(BOOL fPatched)
{
    const DWORD *pCode = (const DWORD *) KernelStart;
    DWORD i;

    for (i = 0; i < sizeof(s_KernelStartPatches) / sizeof(s_KernelStartPatches[0]); i++) {
        DWORD dwWant = fPatched ? s_KernelStartPatches[i].dwNew : s_KernelStartPatches[i].dwOld;

        if (TO_KSEG1(pCode)[s_KernelStartPatches[i].dwOffset / 4] != dwWant)
            return FALSE;
    }
    return TRUE;
}


static DWORD PS2JumpTo(void (*pfnTarget)(void))
{
    return MIPS_J | (((DWORD) pfnTarget >> 2) & 0x03FFFFFF);
}


//------------------------------------------------------------------------------
// Called by StartUp before KernelStart, with the caches written back. Returns
// TRUE when the kernel was patched (or already was).
//------------------------------------------------------------------------------
BOOL PS2PatchKernel(void)
{
    volatile DWORD *pStart = TO_KSEG1(KernelStart);
    volatile DWORD *pMiss = TO_KSEG1(TLBMissHandler);
    volatile DWORD *pGeneral = TO_KSEG1((DWORD) GeneralException + GE_TLB_WRITE_OFFSET);
    DWORD dwRefill = (DWORD) PS2TlbRefill;
    DWORD i;

    if (PS2KernelStartMatches(TRUE)) {
        PS2EarlyPuts("PS2CE: kernel MMU code already adapted to the R5900\r\n");
        return TRUE;
    }

    if (!PS2KernelStartMatches(FALSE) ||
        !PS2WordsMatch((const DWORD *) TLBMissHandler, s_TlbMissHead, 4) ||
        !PS2WordsMatch((const DWORD *) ((DWORD) GeneralException + GE_TLB_WRITE_OFFSET), s_GeneralTlbWrite, 5)) {
        PS2EarlyPuts("PS2CE: unexpected kernel MMU code, R5900 patches NOT applied\r\n");
        return FALSE;
    }

    for (i = 0; i < sizeof(s_KernelStartPatches) / sizeof(s_KernelStartPatches[0]); i++)
        pStart[s_KernelStartPatches[i].dwOffset / 4] = s_KernelStartPatches[i].dwNew;

    pMiss[0] = MIPS_LUI_K0 | (dwRefill >> 16);
    pMiss[1] = MIPS_ORI_K0_K0 | (dwRefill & 0xFFFF);
    pMiss[2] = MIPS_JR_K0;
    pMiss[3] = MIPS_NOP;

    pGeneral[0] = PS2JumpTo(PS2TlbWriteIndexed);
    pGeneral[1] = MIPS_NOP;

    PS2EarlyPuts("PS2CE: kernel MMU code adapted to the R5900 (VR4100 page frames, PageMask)\r\n");
    return TRUE;
}


//------------------------------------------------------------------------------
// For OEMInit: TRUE if all patches are in place.
//------------------------------------------------------------------------------
BOOL PS2KernelPatched(void)
{
    const DWORD *pMiss = (const DWORD *) TLBMissHandler;
    const DWORD *pGeneral = (const DWORD *) ((DWORD) GeneralException + GE_TLB_WRITE_OFFSET);

    return PS2KernelStartMatches(TRUE) &&
           TO_KSEG1(pMiss)[2] == MIPS_JR_K0 &&
           TO_KSEG1(pGeneral)[0] == PS2JumpTo(PS2TlbWriteIndexed);
}
