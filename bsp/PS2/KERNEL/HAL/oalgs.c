//
// oalgs.c - the GS for the display driver: video mode and frame upload.
//
// The display driver (ddi_ps2.dll) draws into a frame buffer in main RAM,
// reserved in CONFIG.BIB, and asks through KernelIoControl (ps2gs.h):
//   IOCTL_HAL_PS2_GS_INFO     where the frame buffer is;
//   IOCTL_HAL_PS2_GS_SETMODE  switch the TV to the GUI mode, interlaced field
//                             mode with the frame 1 MB up in GS memory in
//                             PSMCT16, clear of the text console's screen;
//   IOCTL_HAL_PS2_GS_PRESENT  copy lines of the frame to the GS: an image
//                             transfer over GIF DMA (channel 2) per band.
//
// The driver draws RGB565 (red in the high bits, what GDI expects); the GS
// shows PSMCT16 with red in the low bits. Each band is converted into a
// staging area behind the frame, in the same reserved RAM, and sent from there.
//
// The text console (oalcon.c) keeps drawing into ceboot's screen at GS
// address 0 while the desktop is shown, so either picture can be put on the
// TV at any moment by writing the display registers (PS2ViewConsole,
// PS2ViewDesktop): L3+R3 on the controller (oalpad.c), a kernel exception
// message (oaldebug.c), SELECT held at start (the console stays).
//
#include <windows.h>
#include <nkintr.h>
#include <pkfuncs.h>
#include "ps2.h"
#include "ps2ce_boot.h"
#include "ps2gs.h"

// This OAL
extern struct ps2ce_boot_info g_PS2BootInfo;
extern BOOL g_fPS2BootInfoValid;
extern BOOL g_fPS2DebugBoot;
extern void PS2GsWrite64(DWORD dwAddress, DWORD dwLow, DWORD dwHigh);
extern BOOL PS2GifSend(DWORD dwPhysical, DWORD dwQuadwords);
extern DWORD PS2DisableInterrupts(void);
extern void PS2RestoreInterrupts(DWORD dwStatus);
extern BOOL PS2PadSelectHeld(void);
extern void FlushDCache(void);
extern DWORD R4000Count(void);
extern void PS2CopyWords(DWORD *pDest, const DWORD *pSource, DWORD dwCount);

#define TO_KSEG1(p)     ((volatile DWORD *) (((DWORD) (p) & 0x1FFFFFFF) | 0xA0000000))
#define TO_PHYS(p)      ((DWORD) (p) & 0x1FFFFFFF)
#define ALIGN16(p)      (((DWORD) (p) + 15) & ~15)

#define GS_HEADER_QWORDS    6
#define GS_MAX_WIDTH        1024
#define GS_MAX_HEIGHT       512
#define GS_STAGE_BYTES      0x10000     // one converted band; a GIF IMAGE tag holds at most 0x7FFF quadwords

// Picture position on the TV in interlaced FIELD mode, from ps2sdk's graph
// library (graph_mode.c): DX in VCK, DY in frame lines (twice the field
// offset), and the height of the visible picture.
#define GS_PAL_DX           680
#define GS_PAL_DY           72
#define GS_PAL_LINES        512
#define GS_NTSC_DX          652
#define GS_NTSC_DY          50
#define GS_NTSC_LINES       448
#define GS_SCREEN_WIDTH     640

#define ALIGN64(n)          (((DWORD) (n) + 63) & ~63)

// Set once the display driver owns the GS: boot progress colours stop.
BOOL g_fPS2GsGui;

static DWORD s_GsPacketSpace[GS_HEADER_QWORDS * 4 + 4];
static DWORD s_dwGsWidth;
static DWORD s_dwGsHeight;
static DWORD s_dwGsBuffer;              // BITBLTBUF half-word of the displayed frame
static DWORD s_dwStagePhys;             // staging band, behind the frame
static BOOL s_fPresentTimed;            // the first whole-frame upload was measured
static PS2GS_CURSOR s_Cursor;           // the mouse pointer, laid over uploaded lines
static BOOL s_fCursorShape;

// The desktop's display registers, kept for PS2ViewDesktop.
static DWORD s_dwGuiPmode;
static DWORD s_dwGuiDispfb;
static DWORD s_dwGuiDisplayLo;
static DWORD s_dwGuiDisplayHi;
static DWORD s_dwGuiDisplay2Hi;         // circuit 2 of the flicker filter: one line shorter
static BOOL s_fGuiFilter;
static volatile BOOL s_fDesktopShown;   // what the TV shows now


static void GsSetQword(volatile DWORD *p, DWORD dw0, DWORD dw1, DWORD dw2, DWORD dw3)
{
    p[0] = dw0;
    p[1] = dw1;
    p[2] = dw2;
    p[3] = dw3;
}


static BOOL GsIsPal(void)
{
    return g_fPS2BootInfoValid && g_PS2BootInfo.video_mode == PS2CE_VIDEO_PAL;
}


BOOL PS2GsInfo(PS2GS_INFO *pInfo)
{
    pInfo->dwFramePhys = PS2_FRAMEBUFFER_PHYS;
    pInfo->dwFrameSize = PS2_FRAMEBUFFER_SIZE - PS2_SND_DMA_SIZE;   // the top belongs to the sound DMA (oalsnd.c)
    pInfo->dwVideoMode = GsIsPal() ? PS2CE_VIDEO_PAL : PS2CE_VIDEO_NTSC;
    pInfo->dwWidth = GS_SCREEN_WIDTH;
    pInfo->dwHeight = GsIsPal() ? GS_PAL_LINES : GS_NTSC_LINES;
    return TRUE;
}


//------------------------------------------------------------------------------
// Put the text console on the TV: ceboot's screen, read by circuit 2 as
// ps2sdk's init_scr set it up. Register writes only, so it is safe from any
// context - the tick interrupt, an exception message, a hung desktop.
//------------------------------------------------------------------------------
void PS2ViewConsole(void)
{
    if (!g_fPS2BootInfoValid || g_PS2BootInfo.gs_dispfb == 0)
        return;
    PS2GsWrite64(PS2_GS_PMODE, 0, 0);                   // both circuits off while they change
    PS2GsWrite64(PS2_GS_DISPFB2, g_PS2BootInfo.gs_dispfb, 0);
    PS2GsWrite64(PS2_GS_DISPLAY2, g_PS2BootInfo.gs_display_lo, g_PS2BootInfo.gs_display_hi);
    PS2GsWrite64(PS2_GS_BGCOLOR, 0, 0);
    PS2GsWrite64(PS2_GS_PMODE, PS2_PMODE_CONSOLE, 0);
    s_fDesktopShown = FALSE;
}


//------------------------------------------------------------------------------
// Put the desktop on the TV, once the display driver has set its mode.
//------------------------------------------------------------------------------
void PS2ViewDesktop(void)
{
    if (s_dwGsWidth == 0)
        return;
    PS2GsWrite64(PS2_GS_PMODE, 0, 0);
    PS2GsWrite64(PS2_GS_DISPFB1, s_dwGuiDispfb, 0);
    PS2GsWrite64(PS2_GS_DISPLAY1, s_dwGuiDisplayLo, s_dwGuiDisplayHi);
    if (s_fGuiFilter) {
        // Circuit 2: the same frame from line 1 (DBY), one line shorter.
        PS2GsWrite64(PS2_GS_DISPFB2, s_dwGuiDispfb, 1 << 11);
        PS2GsWrite64(PS2_GS_DISPLAY2, s_dwGuiDisplayLo, s_dwGuiDisplay2Hi);
    }
    PS2GsWrite64(PS2_GS_BGCOLOR, 0, 0);
    PS2GsWrite64(PS2_GS_PMODE, s_dwGuiPmode, 0);
    s_fDesktopShown = TRUE;
}


//------------------------------------------------------------------------------
// L3+R3: the other picture (from the tick interrupt, oalpad.c).
//------------------------------------------------------------------------------
void PS2ViewToggle(void)
{
    if (s_fDesktopShown)
        PS2ViewConsole();
    else
        PS2ViewDesktop();
}


BOOL PS2GsSetMode(const PS2GS_MODE *pMode)
{
    DWORD dwDisplayLo;
    DWORD dwDisplayHi;
    DWORD dwDispfb;
    DWORD dwDx = GsIsPal() ? GS_PAL_DX : GS_NTSC_DX;
    DWORD dwDy = GsIsPal() ? GS_PAL_DY : GS_NTSC_DY;
    DWORD dwVisible = GsIsPal() ? GS_PAL_LINES : GS_NTSC_LINES;
    DWORD dwFrameBytes;
    BOOL fFilter = (pMode->dwFlags & PS2GS_MODE_FLICKER_FILTER) != 0;
    BOOL fConsole;

    if (pMode->dwWidth == 0 || (pMode->dwWidth & 63) != 0 || pMode->dwWidth > GS_MAX_WIDTH ||
        pMode->dwHeight < 2 || pMode->dwHeight > GS_MAX_HEIGHT)
        return FALSE;
    dwFrameBytes = ALIGN64(pMode->dwWidth * pMode->dwHeight * 2);
    if (dwFrameBytes + GS_STAGE_BYTES > PS2_FRAMEBUFFER_SIZE - PS2_SND_DMA_SIZE)
        return FALSE;

    // SELECT held now or when the kernel started: the console stays on the TV.
    fConsole = g_fPS2DebugBoot || PS2PadSelectHeld();
    RETAILMSG(1, (TEXT("PS2CE: GS display %u x %u, RGB565 -> PSMCT16, interlaced field mode, flicker filter %s\r\n"),
                  pMode->dwWidth, pMode->dwHeight, fFilter ? TEXT("on") : TEXT("off")));
    RETAILMSG(1, (fConsole ? TEXT("PS2CE: SELECT held: this console stays on the TV, L3+R3 shows the desktop\r\n")
                           : TEXT("PS2CE: desktop on the TV; L3+R3 brings this console back\r\n")));
    g_fPS2GsGui = TRUE;

    // A smaller picture sits in the middle; an even offset keeps the fields.
    if (pMode->dwHeight < dwVisible)
        dwDy += ((dwVisible - pMode->dwHeight) / 2) & ~1;
    dwDisplayLo = dwDx | (dwDy << 12) | ((2560 / pMode->dwWidth - 1) << 23);     // MAGH, MAGV 0
    dwDisplayHi = 2559 | ((pMode->dwHeight - 1) << 12);                            // DW, DH

    s_dwGsWidth = pMode->dwWidth;
    s_dwGsHeight = pMode->dwHeight;
    s_dwGsBuffer = PS2_GS_GUI_DBP | ((pMode->dwWidth / 64) << 16) | (PS2_GS_PSMCT16 << 24);   // DBP, DBW, DPSM
    s_dwStagePhys = PS2_FRAMEBUFFER_PHYS + dwFrameBytes;
    dwDispfb = PS2_GS_GUI_FBP | ((pMode->dwWidth / 64) << 9) | (PS2_GS_PSMCT16 << 15);      // FBP, FBW, PSM

    PS2GsWrite64(PS2_GS_SMODE2, PS2_SMODE2_FIELD, 0);
    s_dwGuiDispfb = dwDispfb;
    s_dwGuiDisplayLo = dwDisplayLo;
    s_dwGuiDisplayHi = dwDisplayHi;
    s_dwGuiDisplay2Hi = 2559 | ((pMode->dwHeight - 2) << 12);
    s_fGuiFilter = fFilter;
    s_dwGuiPmode = fFilter ? PS2_PMODE_FILTERED : PS2_PMODE_CIRCUIT1;
    if (fConsole)
        PS2ViewConsole();
    else
        PS2ViewDesktop();
    return TRUE;
}


// RGB565 to GS PSMCT16 (A1 B5 G5 R5), two pixels in each word: red from bits
// 11-15 to 0-4, the top five bits of green from 6-10 to 5-9, blue from 0-4 to
// 10-14. dwWords is a multiple of 4 (lines are multiples of 64 pixels), so
// there is no short tail loop.
#define GS_CONVERT(w)   ((((w) >> 11) & 0x001F001F) | (((w) >> 1) & 0x03E003E0) | (((w) << 10) & 0x7C007C00))

static void GsConvertWords(DWORD *pDest, const DWORD *pSource, DWORD dwWords)
{
    DWORD w0;
    DWORD w1;
    DWORD w2;
    DWORD w3;

    for (; dwWords >= 4; dwWords -= 4) {
        w0 = pSource[0];
        w1 = pSource[1];
        w2 = pSource[2];
        w3 = pSource[3];
        pDest[0] = GS_CONVERT(w0);
        pDest[1] = GS_CONVERT(w1);
        pDest[2] = GS_CONVERT(w2);
        pDest[3] = GS_CONVERT(w3);
        pSource += 4;
        pDest += 4;
    }
}


// The mouse pointer's shape from the display driver (PS2GS_CURSOR, ps2gs.h).
BOOL PS2GsSetCursor(const PS2GS_CURSOR *pCursor)
{
    if (pCursor->dwWidth == 0 || pCursor->dwWidth > PS2GS_CURSOR_MAX ||
        pCursor->dwHeight == 0 || pCursor->dwHeight > PS2GS_CURSOR_MAX) {
        s_fCursorShape = FALSE;
        return FALSE;
    }
    PS2CopyWords((DWORD *) &s_Cursor, (const DWORD *) pCursor, sizeof(s_Cursor) / sizeof(DWORD));
    s_fCursorShape = TRUE;
    return TRUE;
}


// Lays the pointer (top left at x0, y0) over the band of dwLines lines from
// line dwFirst, already converted to GS colours in pStage.
static void GsDrawCursor(WORD *pStage, DWORD dwFirst, DWORD dwLines, LONG x0, LONG y0)
{
    LONG yTop = y0;
    LONG yEnd = y0 + (LONG) s_Cursor.dwHeight;
    LONG xLeft = x0;
    LONG xEnd = x0 + (LONG) s_Cursor.dwWidth;
    LONG x;
    LONG y;
    WORD *pRow;
    const WORD *pAnd;
    const WORD *pXor;

    if (yTop < (LONG) dwFirst)
        yTop = (LONG) dwFirst;
    if (yEnd > (LONG) (dwFirst + dwLines))
        yEnd = (LONG) (dwFirst + dwLines);
    if (xLeft < 0)
        xLeft = 0;
    if (xEnd > (LONG) s_dwGsWidth)
        xEnd = (LONG) s_dwGsWidth;

    for (y = yTop; y < yEnd; y++) {
        pRow = pStage + (y - (LONG) dwFirst) * (LONG) s_dwGsWidth;
        pAnd = s_Cursor.wAnd + (y - y0) * PS2GS_CURSOR_MAX;
        pXor = s_Cursor.wXor + (y - y0) * PS2GS_CURSOR_MAX;
        for (x = xLeft; x < xEnd; x++)
            pRow[x] = (WORD) ((pRow[x] & pAnd[x - x0]) ^ pXor[x - x0]);
    }
}


// Lines [dwTop, dwBottom) of the frame at dwFramePhys to the displayed frame,
// with the pointer over them if fCursor is set.
BOOL PS2GsPresent(const PS2GS_PRESENT *pPresent)
{
    volatile DWORD *p = TO_KSEG1(ALIGN16(s_GsPacketSpace));
    DWORD dwStride = s_dwGsWidth * 2;
    DWORD dwBandLines;
    DWORD dwBottom = pPresent->dwBottom;
    DWORD dwLine;
    DWORD dwLines;
    DWORD dwQuadwords;
    DWORD *pStage;
    const BYTE *pFrame;
    DWORD dwStart = 0;
    DWORD dwCycles;
    DWORD dwStatus;
    BOOL fTime;
    BOOL fSent;

    if (s_dwGsWidth == 0 || (pPresent->dwFramePhys & 15) != 0)
        return FALSE;
    if (dwBottom > s_dwGsHeight)
        dwBottom = s_dwGsHeight;

    // Diagnostics: how long the first whole frame takes (CPU clock cycles).
    fTime = !s_fPresentTimed && pPresent->dwTop == 0 && dwBottom == s_dwGsHeight;
    if (fTime)
        dwStart = R4000Count();

    // The driver drew through the cache, and the conversion reads it the same
    // way (KSEG0); only the staging band goes to RAM for the DMA.
    dwBandLines = GS_STAGE_BYTES / dwStride;
    pStage = (DWORD *) (s_dwStagePhys | 0x80000000);
    pFrame = (const BYTE *) ((pPresent->dwFramePhys & 0x1FFFFFFF) | 0x80000000);

    for (dwLine = pPresent->dwTop; dwLine < dwBottom; dwLine += dwLines) {
        dwLines = dwBottom - dwLine;
        if (dwLines > dwBandLines)
            dwLines = dwBandLines;
        dwQuadwords = dwLines * dwStride / 16;

        GsConvertWords(pStage, (const DWORD *) (pFrame + dwLine * dwStride), dwLines * dwStride / 4);
        if (pPresent->fCursor && s_fCursorShape)
            GsDrawCursor((WORD *) pStage, dwLine, dwLines, pPresent->xCursor, pPresent->yCursor);
        FlushDCache();

        GsSetQword(p + 0, 4, 0x10000000, 0x0E, 0);                       // GIFtag: NLOOP 4, PACKED, A+D
        GsSetQword(p + 4, 0, s_dwGsBuffer, PS2_GS_REG_BITBLTBUF, 0);
        GsSetQword(p + 8, 0, dwLine << 16, PS2_GS_REG_TRXPOS, 0);       // DSAX 0, DSAY dwLine
        GsSetQword(p + 12, s_dwGsWidth, dwLines, PS2_GS_REG_TRXREG, 0);
        GsSetQword(p + 16, 0, 0, PS2_GS_REG_TRXDIR, 0);                  // host -> local
        GsSetQword(p + 20, dwQuadwords | 0x8000, 0x08000000, 0, 0);      // GIFtag: EOP, IMAGE

        // Header and pixels in one go: the console's transfers (any thread,
        // any interrupt) must not come in between and redirect the image.
        dwStatus = PS2DisableInterrupts();
        fSent = PS2GifSend(TO_PHYS(p), GS_HEADER_QWORDS) &&
                PS2GifSend(s_dwStagePhys, dwQuadwords);
        PS2RestoreInterrupts(dwStatus);
        if (!fSent)
            return FALSE;
    }

    if (fTime) {
        s_fPresentTimed = TRUE;
        dwCycles = R4000Count() - dwStart;
        RETAILMSG(1, (TEXT("PS2CE: whole frame converted and sent to the GS in %u.%03u ms\r\n"),
                      dwCycles / (OEM_CLOCK_FREQ / 1000),
                      (dwCycles % (OEM_CLOCK_FREQ / 1000)) * 1000 / (OEM_CLOCK_FREQ / 1000)));
    }
    return TRUE;
}
