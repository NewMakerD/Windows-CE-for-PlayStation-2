//
// oalcon.c - kernel text console on the TV for PS2CE.
//
// Everything the kernel writes through OEMWriteDebugString also appears on
// the screen ceboot left on the TV. The loader's framebuffer (PSMCT32) is
// reused as it is, and the kernel's lines continue below the loader's last
// one (boot info version 2). Characters are the 8x8 MSX glyphs of oalfont.c
// on a 7-pixel pitch, like ps2sdk's debug screen. Each one is a small GS
// image transfer sent over GIF DMA (channel 2); the screen scrolls with a GS
// local-to-local copy.
//
// The console needs no interrupts, no kernel services and no memory but its
// own buffers, so it works from the first kernel message on. On a console
// without a serial cable it shows how far Windows CE gets.
//
// It keeps drawing after the desktop appears: the desktop's frame lies
// elsewhere in GS memory (oalgs.c), and the TV can be switched back to this
// screen at any time (L3+R3, or by itself on a kernel exception message).
//
#include <windows.h>
#include "ps2.h"
#include "ps2ce_boot.h"

// This OAL
extern const unsigned char g_PS2Font8x8[256 * 8];
extern BOOL  PS2GifSend(DWORD dwPhysical, DWORD dwQuadwords);
extern DWORD PS2DisableInterrupts(void);
extern void  PS2RestoreInterrupts(DWORD dwStatus);
extern void  FlushDCache(void);

#define CON_PITCH_X     7       // pixels from one character to the next
#define CON_CELL        8       // glyph size and text row height
#define CON_TAB         8       // tab stops, in characters
#define CON_MAX_WIDTH   720     // widest screen the blank-row buffer covers

#define HEADER_QWORDS   6       // A+D tag, BITBLTBUF, TRXPOS, TRXREG, TRXDIR, IMAGE tag
#define GLYPH_QWORDS    (CON_CELL * CON_CELL * 4 / 16)

// Buffers are written through KSEG1 (uncached) and sent from their physical
// address, so the GS sees them without any cache maintenance.
#define TO_KSEG1(p)     ((volatile DWORD *) (((DWORD) (p) & 0x1FFFFFFF) | 0xA0000000))
#define TO_PHYS(p)      ((DWORD) (p) & 0x1FFFFFFF)
#define ALIGN16(p)      (((DWORD) (p) + 15) & ~15)

typedef struct {
    BOOL  fReady;
    DWORD dwBuffer;             // BITBLTBUF half-word: base | width << 16 | PSMCT32 << 24
    DWORD dwWidth;              // visible pixels per line
    DWORD dwCols;
    DWORD dwRows;
    DWORD dwCol;
    DWORD dwRow;
    DWORD dwColor;              // colour of the current line
    volatile DWORD *pPacket;    // HEADER_QWORDS + GLYPH_QWORDS, KSEG1
    volatile DWORD *pBlank;     // one text row of background pixels, KSEG1
} PS2_CONSOLE;

static PS2_CONSOLE s_Con;
static DWORD s_PacketSpace[(HEADER_QWORDS + GLYPH_QWORDS) * 4 + 4];
static DWORD s_BlankSpace[CON_MAX_WIDTH * CON_CELL + 4];

static const unsigned short s_szStartUp[] =
    L"PS2CE: OAL StartUp on the Emotion Engine, entering KernelStart\r\n";


static void ConSetQword(volatile DWORD *p, DWORD dw0, DWORD dw1, DWORD dw2, DWORD dw3)
{
    p[0] = dw0;
    p[1] = dw1;
    p[2] = dw2;
    p[3] = dw3;
}


static void ConSend(volatile DWORD *p, DWORD dwQuadwords)
{
    // If the GIF stops answering, leave the GS alone from then on.
    if (!PS2GifSend(TO_PHYS(p), dwQuadwords))
        s_Con.fReady = FALSE;
}


// GIF header of a host-to-local transfer of a w x h rectangle at (x, y).
// The IMAGE tag at the end announces dwQuadwords of pixels.
static void ConImageHeader(volatile DWORD *p, DWORD x, DWORD y, DWORD w, DWORD h, DWORD dwQuadwords)
{
    ConSetQword(p + 0, 4, 0x10000000, 0x0E, 0);                         // GIFtag: NLOOP 4, PACKED, A+D
    ConSetQword(p + 4, 0, s_Con.dwBuffer, PS2_GS_REG_BITBLTBUF, 0);     // destination: the framebuffer
    ConSetQword(p + 8, 0, x | (y << 16), PS2_GS_REG_TRXPOS, 0);         // DSAX, DSAY
    ConSetQword(p + 12, w, h, PS2_GS_REG_TRXREG, 0);                    // RRW, RRH
    ConSetQword(p + 16, 0, 0, PS2_GS_REG_TRXDIR, 0);                    // host -> local
    ConSetQword(p + 20, dwQuadwords | 0x8000, 0x08000000, 0, 0);        // GIFtag: EOP, IMAGE
}


static void ConClearRow(DWORD dwRow)
{
    DWORD dwQuadwords = s_Con.dwWidth * CON_CELL * 4 / 16;

    ConImageHeader(s_Con.pPacket, 0, dwRow * CON_CELL, s_Con.dwWidth, CON_CELL, dwQuadwords);
    ConSend(s_Con.pPacket, HEADER_QWORDS);
    if (s_Con.fReady)
        ConSend(s_Con.pBlank, dwQuadwords);
}


// Move every text row but the first one row up, then clear the last row.
static void ConScroll(void)
{
    volatile DWORD *p = s_Con.pPacket;

    ConSetQword(p + 0, 4 | 0x8000, 0x10000000, 0x0E, 0);                // GIFtag: NLOOP 4, EOP, A+D
    ConSetQword(p + 4, s_Con.dwBuffer, s_Con.dwBuffer, PS2_GS_REG_BITBLTBUF, 0);
    ConSetQword(p + 8, CON_CELL << 16, 0, PS2_GS_REG_TRXPOS, 0);        // (0, 8) -> (0, 0), top to bottom
    ConSetQword(p + 12, s_Con.dwWidth, (s_Con.dwRows - 1) * CON_CELL, PS2_GS_REG_TRXREG, 0);
    ConSetQword(p + 16, 2, 0, PS2_GS_REG_TRXDIR, 0);                    // local -> local
    ConSend(p, 5);
    if (s_Con.fReady)
        ConClearRow(s_Con.dwRows - 1);
}


static void ConNewLine(void)
{
    s_Con.dwCol = 0;
    if (s_Con.dwRow + 1 < s_Con.dwRows) {
        s_Con.dwRow++;
        ConClearRow(s_Con.dwRow);
    } else {
        ConScroll();
    }
}


static void ConDrawGlyph(DWORD dwCol, DWORD dwRow, DWORD dwChar, DWORD dwColor)
{
    volatile DWORD *pPacket = s_Con.pPacket;
    volatile DWORD *pPixel = pPacket + HEADER_QWORDS * 4;
    const unsigned char *pGlyph = &g_PS2Font8x8[(dwChar & 0xFF) * CON_CELL];
    DWORD dwBack = PS2_CON_COLOR_BACKGROUND;
    DWORD dwBits;
    DWORD y;

    ConImageHeader(pPacket, dwCol * CON_PITCH_X, dwRow * CON_CELL, CON_CELL, CON_CELL, GLYPH_QWORDS);
    for (y = 0; y < CON_CELL; y++) {
        dwBits = pGlyph[y];
        pPixel[0] = (dwBits & 0x80) ? dwColor : dwBack;
        pPixel[1] = (dwBits & 0x40) ? dwColor : dwBack;
        pPixel[2] = (dwBits & 0x20) ? dwColor : dwBack;
        pPixel[3] = (dwBits & 0x10) ? dwColor : dwBack;
        pPixel[4] = (dwBits & 0x08) ? dwColor : dwBack;
        pPixel[5] = (dwBits & 0x04) ? dwColor : dwBack;
        pPixel[6] = (dwBits & 0x02) ? dwColor : dwBack;
        pPixel[7] = (dwBits & 0x01) ? dwColor : dwBack;
        pPixel += CON_CELL;
    }
    ConSend(pPacket, HEADER_QWORDS + GLYPH_QWORDS);
}


static BOOL ConStartsWith(const unsigned short *pText, const char *pPrefix)
{
    while (*pPrefix != '\0') {
        if (*pText != (unsigned char) *pPrefix)
            return FALSE;
        pText++;
        pPrefix++;
    }
    return TRUE;
}


// Colour of a new line, from its first characters.
static DWORD ConLineColor(const unsigned short *pText)
{
    if (ConStartsWith(pText, "Exception") || ConStartsWith(pText, "Halting system"))
        return PS2_CON_COLOR_ERROR;
    if (ConStartsWith(pText, "PS2CE:"))
        return PS2_CON_COLOR_OAL;
    if (ConStartsWith(pText, "Windows CE"))
        return PS2_CON_COLOR_BANNER;
    if (ConStartsWith(pText, "Hello"))
        return PS2_CON_COLOR_APP;
    return PS2_CON_COLOR_TEXT;
}


//------------------------------------------------------------------------------
// Write a kernel debug string to the TV. Safe to call from any context: the
// GIF packet buffer and the cursor are only touched with interrupts off.
//------------------------------------------------------------------------------
void PS2ConWrite(const unsigned short *pText)
{
    DWORD dwStatus;
    DWORD dwChar;

    if (!s_Con.fReady || pText == NULL)
        return;

    dwStatus = PS2DisableInterrupts();
    for (; *pText != 0 && s_Con.fReady; pText++) {
        dwChar = *pText;
        if (s_Con.dwCol == 0 && dwChar != '\r' && dwChar != '\n')
            s_Con.dwColor = ConLineColor(pText);

        switch (dwChar) {
        case '\r':
            s_Con.dwCol = 0;
            break;
        case '\n':
            ConNewLine();
            break;
        case '\t':
            s_Con.dwCol = (s_Con.dwCol + CON_TAB) & ~(CON_TAB - 1);
            if (s_Con.dwCol >= s_Con.dwCols)
                ConNewLine();
            break;
        default:
            if (dwChar > 0xFF)
                dwChar = '?';
            if (s_Con.dwCol >= s_Con.dwCols)
                ConNewLine();
            if (s_Con.fReady) {
                ConDrawGlyph(s_Con.dwCol, s_Con.dwRow, dwChar, s_Con.dwColor);
                s_Con.dwCol++;
            }
            break;
        }
    }
    PS2RestoreInterrupts(dwStatus);
}


//------------------------------------------------------------------------------
// Size of the console in characters; FALSE when there is no console.
//------------------------------------------------------------------------------
BOOL PS2ConGetSize(LPDWORD pdwCols, LPDWORD pdwRows)
{
    if (!s_Con.fReady)
        return FALSE;
    *pdwCols = s_Con.dwCols;
    *pdwRows = s_Con.dwRows;
    return TRUE;
}


//------------------------------------------------------------------------------
// Take over ceboot's screen. Called from OEMInitDebugSerial, before the first
// kernel message, while the boot info page is still intact.
//------------------------------------------------------------------------------
void PS2ConInit(void)
{
    const volatile struct ps2ce_boot_info *pInfo =
        (const volatile struct ps2ce_boot_info *) PS2CE_BOOT_INFO_KSEG1;
    DWORD dwDispfb;
    DWORD dwDisplayLo;
    DWORD dwDisplayHi;
    DWORD dwMagh;
    DWORD dwMagv;
    DWORD dwHeight;
    DWORD dwWords;
    DWORD dwRow;
    DWORD i;

    if (pInfo->magic != PS2CE_BOOT_MAGIC || pInfo->version < 1)
        return;

    dwDispfb = pInfo->gs_dispfb;
    if (dwDispfb == 0 || ((dwDispfb >> 15) & 0x1F) != PS2_GS_PSMCT32)
        return;                                 // only 32-bit framebuffers

    // Visible size from DISPLAY: DW and DH count video clocks and lines.
    dwDisplayLo = pInfo->gs_display_lo;
    dwDisplayHi = pInfo->gs_display_hi;
    dwMagh = (dwDisplayLo >> 23) & 0x0F;
    dwMagv = (dwDisplayLo >> 27) & 0x03;
    s_Con.dwWidth = (((dwDisplayHi & 0xFFF) + 1) / (dwMagh + 1)) & ~1;
    dwHeight = (((dwDisplayHi >> 12) & 0x7FF) + 1) / (dwMagv + 1);
    if (s_Con.dwWidth < 8 * CON_CELL || s_Con.dwWidth > CON_MAX_WIDTH || dwHeight < 2 * CON_CELL)
        return;

    s_Con.dwBuffer = ((dwDispfb & 0x1FF) * 32)              // FBP (2048 words) -> DBP (64 words)
                   | (((dwDispfb >> 9) & 0x3F) << 16)       // FBW -> DBW
                   | (PS2_GS_PSMCT32 << 24);
    s_Con.dwCols = (s_Con.dwWidth - CON_CELL) / CON_PITCH_X + 1;
    s_Con.dwRows = dwHeight / CON_CELL;
    s_Con.pPacket = TO_KSEG1(ALIGN16(s_PacketSpace));
    s_Con.pBlank = TO_KSEG1(ALIGN16(s_BlankSpace));

    // Nothing may stay dirty in the D-cache over these buffers: a later
    // write-back would land on top of the uncached packet data.
    FlushDCache();

    dwWords = s_Con.dwWidth * CON_CELL;
    for (i = 0; i < dwWords; i += 4) {
        s_Con.pBlank[i + 0] = PS2_CON_COLOR_BACKGROUND;
        s_Con.pBlank[i + 1] = PS2_CON_COLOR_BACKGROUND;
        s_Con.pBlank[i + 2] = PS2_CON_COLOR_BACKGROUND;
        s_Con.pBlank[i + 3] = PS2_CON_COLOR_BACKGROUND;
    }

    s_Con.fReady = TRUE;
    s_Con.dwColor = PS2_CON_COLOR_TEXT;

    // Continue below the loader's last line, or start on a clean screen.
    dwRow = s_Con.dwRows;
    if (pInfo->version >= 2 && pInfo->size >= sizeof(struct ps2ce_boot_info))
        dwRow = pInfo->console_row;
    if (dwRow >= s_Con.dwRows) {
        for (i = 0; i < s_Con.dwRows && s_Con.fReady; i++)
            ConClearRow(i);
        dwRow = 0;
    }
    s_Con.dwRow = dwRow;
    s_Con.dwCol = 0;
    if (s_Con.fReady)
        ConClearRow(dwRow);

    // StartUp could only tell the serial port; repeat its line on the TV.
    PS2ConWrite(s_szStartUp);
}
