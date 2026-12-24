//
// ps2disp.cpp - PS2CE display driver (ddi.dll), a GPE driver for the GS.
//
// The GS has its own video memory that the CPU cannot address, so GPE draws
// into a frame buffer in main RAM (reserved in CONFIG.BIB, see ps2gs.h) with
// the emulated blits and lines. Every drawing call notes the lines it
// changed; a refresh thread asks the OAL about 30 times a second to copy
// those lines to the GS (IOCTL_HAL_PS2_GS_PRESENT, a GIF DMA image transfer).
//
// The pixel format is RGB565, the usual 16-bit layout of GDI (masks in
// ps2gs.h); the OAL converts it to the GS's PSMCT16 during the upload. Based
// on the CEPC flat frame buffer sample (GPEFlat).
//
#include <windows.h>
#include <types.h>
#include <winddi.h>
#include <gpe.h>
#include <emul.h>
#include <winioctl.h>
#include <pkfuncs.h>

#include "ps2gs.h"
#include "ps2ce_boot.h"
#include "ps2disp.h"

INSTANTIATE_GPE_ZONES(0x3, "PS2 display", "unused1", "unused2")

#define PS2DISP_WIDTH       640         // without the OAL's frame buffer
#define PS2DISP_HEIGHT      480
#define PS2DISP_BPP         16
#define PS2DISP_REFRESH_MS  33          // longest wait for work in the refresh thread
#define PS2DISP_FRAME_MS    15          // pause after an upload: at most ~60 a second
#define PS2DISP_PROBE_MS    20000       // log sample pixels once, 20 s after the start

// Every thread runs in kernel mode (ROMFLAGS 0), so the driver reaches the
// reserved frame buffer through KSEG0, cached; the OAL writes the cache back
// before each upload.
#define PS2DISP_KSEG0(phys) ((BYTE *) ((phys) | 0x80000000))

static GPE *g_pGPE = NULL;

// This prototype avoids problems exporting from .lib
BOOL APIENTRY GPEEnableDriver(ULONG engineVersion, ULONG cj, DRVENABLEDATA *data,
                              PENGCALLBACKS engineCallbacks);

BOOL APIENTRY DrvEnableDriver(ULONG engineVersion, ULONG cj, DRVENABLEDATA *data,
                              PENGCALLBACKS engineCallbacks)
{
    return GPEEnableDriver(engineVersion, cj, data, engineCallbacks);
}


GPE *GetGPE(void)
{
    if (g_pGPE == NULL)
        g_pGPE = new PS2Display();
    return g_pGPE;
}


static DWORD WINAPI PS2RefreshThread(LPVOID pContext)
{
    ((PS2Display *) pContext)->RefreshLoop();
    return 0;
}


// A DWORD from HKLM\Drivers\Display\PS2 (PLATFORM.REG), or dwDefault.
static DWORD ReadDisplaySetting(LPCWSTR pszName, DWORD dwDefault)
{
    HKEY hKey;
    DWORD dwValue = dwDefault;
    DWORD dwType;
    DWORD cbValue = sizeof(dwValue);

    if (RegOpenKeyEx(HKEY_LOCAL_MACHINE, TEXT("Drivers\\Display\\PS2"), 0, 0, &hKey) == ERROR_SUCCESS) {
        if (RegQueryValueEx(hKey, pszName, NULL, &dwType, (BYTE *) &dwValue, &cbValue) != ERROR_SUCCESS ||
            dwType != REG_DWORD)
            dwValue = dwDefault;
        RegCloseKey(hKey);
    }
    return dwValue;
}


PS2Display::PS2Display(void)
{
    PS2GS_INFO info;
    PS2GS_MODE mode;
    DWORD cbFrame;

    // The OAL knows the TV system and gives the screen size for it.
    memset(&info, 0, sizeof(info));
    if (!KernelIoControl(IOCTL_HAL_PS2_GS_INFO, NULL, 0, &info, sizeof(info), NULL) ||
        info.dwFramePhys == 0 || info.dwWidth == 0 || info.dwHeight == 0 ||
        info.dwWidth * 2 * info.dwHeight > info.dwFrameSize) {
        RETAILMSG(1, (TEXT("ddi_ps2: no GS frame buffer from the OAL\r\n")));
        info.dwFramePhys = 0;
        info.dwWidth = PS2DISP_WIDTH;
        info.dwHeight = PS2DISP_HEIGHT;
    }

    m_nScreenWidth = info.dwWidth;
    m_nScreenHeight = info.dwHeight;
    m_cbStride = info.dwWidth * 2;
    cbFrame = m_cbStride * info.dwHeight;

    if (info.dwFramePhys != 0) {
        m_dwFramePhys = info.dwFramePhys;
        m_pFrame = PS2DISP_KSEG0(info.dwFramePhys);
    } else {
        // Draw into the heap and show nothing.
        m_dwFramePhys = 0;
        m_pFrame = (BYTE *) LocalAlloc(LPTR, cbFrame);
    }

    m_ModeInfo.modeId = 0;
    m_ModeInfo.width = m_nScreenWidth;
    m_ModeInfo.height = m_nScreenHeight;
    m_ModeInfo.Bpp = PS2DISP_BPP;
    m_ModeInfo.frequency = info.dwVideoMode == PS2CE_VIDEO_PAL ? 50 : 60;
    m_ModeInfo.format = gpe16Bpp;
    m_pMode = &m_ModeInfo;

    memset(m_pFrame, 0, cbFrame);
    m_pPrimarySurface = new GPESurf(m_nScreenWidth, m_nScreenHeight, m_pFrame, m_cbStride, gpe16Bpp);

    InitializeCriticalSection(&m_csDirty);
    m_yDirtyTop = 0;
    m_yDirtyBottom = m_nScreenHeight;
    m_hRefreshEvent = CreateEvent(NULL, FALSE, FALSE, NULL);

    // No pointer until GWES sets a shape and the mouse moves.
    m_xHot = 0;
    m_yHot = 0;
    m_xPointer = m_nScreenWidth / 2;
    m_yPointer = m_nScreenHeight / 2;
    m_fCursorShape = FALSE;
    m_fCursorVisible = FALSE;

    if (m_dwFramePhys != 0) {
        mode.dwWidth = m_nScreenWidth;
        mode.dwHeight = m_nScreenHeight;
        mode.dwFlags = ReadDisplaySetting(TEXT("FlickerFilter"), 1) ? PS2GS_MODE_FLICKER_FILTER : 0;
        if (!KernelIoControl(IOCTL_HAL_PS2_GS_SETMODE, &mode, sizeof(mode), NULL, 0, NULL)) {
            RETAILMSG(1, (TEXT("ddi_ps2: the OAL refused %u x %u\r\n"), mode.dwWidth, mode.dwHeight));
            m_dwFramePhys = 0;
        }
    }

    // Above normal: the pointer keeps moving while applications are busy.
    m_hRefresh = CreateThread(NULL, 0, PS2RefreshThread, this, 0, NULL);
    if (m_hRefresh != NULL)
        SetThreadPriority(m_hRefresh, THREAD_PRIORITY_ABOVE_NORMAL);
    RETAILMSG(1, (TEXT("ddi_ps2: %u x %u x 16 frame buffer at %08X, uploads on change, at most every %u ms\r\n"),
                  m_nScreenWidth, m_nScreenHeight, m_dwFramePhys, PS2DISP_FRAME_MS));
}


void PS2Display::MarkDirty(LONG top, LONG bottom)
{
    if (top < 0)
        top = 0;
    if (bottom > m_nScreenHeight)
        bottom = m_nScreenHeight;
    if (top >= bottom)
        return;

    EnterCriticalSection(&m_csDirty);
    if (top < m_yDirtyTop)
        m_yDirtyTop = top;
    if (bottom > m_yDirtyBottom)
        m_yDirtyBottom = bottom;
    LeaveCriticalSection(&m_csDirty);
    SetEvent(m_hRefreshEvent);
}


// The lines under the pointer, where it is now (m_csDirty held or not).
void PS2Display::MarkCursorDirty(void)
{
    LONG top;

    EnterCriticalSection(&m_csDirty);
    if (m_fCursorVisible && m_fCursorShape) {
        top = m_yPointer - m_yHot;
        MarkDirty(top, top + (LONG) m_Cursor.dwHeight);
    }
    LeaveCriticalSection(&m_csDirty);
}


void PS2Display::RefreshLoop(void)
{
    PS2GS_PRESENT present;
    LONG top;
    LONG bottom;
    DWORD dwStart = GetTickCount();
    BOOL fProbed = FALSE;

    for (;;) {
        WaitForSingleObject(m_hRefreshEvent, PS2DISP_REFRESH_MS);

        if (!fProbed && GetTickCount() - dwStart >= PS2DISP_PROBE_MS) {
            fProbed = TRUE;
            LogSamplePixels();
        }

        EnterCriticalSection(&m_csDirty);
        top = m_yDirtyTop;
        bottom = m_yDirtyBottom;
        m_yDirtyTop = m_nScreenHeight;
        m_yDirtyBottom = 0;
        present.xCursor = m_xPointer - m_xHot;
        present.yCursor = m_yPointer - m_yHot;
        present.fCursor = (m_fCursorVisible && m_fCursorShape) ? 1 : 0;
        LeaveCriticalSection(&m_csDirty);

        if (m_dwFramePhys != 0 && top < bottom) {
            present.dwFramePhys = m_dwFramePhys;
            present.dwTop = (DWORD) top;
            present.dwBottom = (DWORD) bottom;
            KernelIoControl(IOCTL_HAL_PS2_GS_PRESENT, &present, sizeof(present), NULL, 0, NULL);
            Sleep(PS2DISP_FRAME_MS);
        }
    }
}


// Diagnostics: a few RGB565 pixels of the frame (desktop, taskbar), once.
void PS2Display::LogSamplePixels(void)
{
    const WORD *pPixels = (const WORD *) m_pFrame;
    LONG bottom = m_nScreenHeight - 10;
    LONG points[6][2] = {
        { 600, 20 }, { 320, 240 }, { 100, 100 }, { 20, 0 }, { 300, 0 }, { 630, 0 },
    };
    WORD values[6];
    int i;

    for (i = 3; i < 6; i++)
        points[i][1] = bottom;          // the taskbar
    for (i = 0; i < 6; i++)
        values[i] = pPixels[points[i][1] * (m_cbStride / 2) + points[i][0]];
    RETAILMSG(1, (TEXT("ddi_ps2: pixels (600,20) %04X (320,240) %04X (100,100) %04X, taskbar line %d: %04X %04X %04X\r\n"),
                  values[0], values[1], values[2], bottom, values[3], values[4], values[5]));
}


SCODE PS2Display::SetMode(INT modeId, HPALETTE *pPalette)
{
    if (modeId != 0)
        return E_INVALIDARG;

    if (pPalette != NULL)
        *pPalette = EngCreatePalette(PAL_BITFIELDS, 0, NULL,
                                     PS2GS_RED_MASK, PS2GS_GREEN_MASK, PS2GS_BLUE_MASK);
    return S_OK;
}


SCODE PS2Display::GetModeInfo(GPEMode *pMode, INT modeNumber)
{
    if (modeNumber != 0)
        return E_INVALIDARG;

    *pMode = m_ModeInfo;
    return S_OK;
}


INT PS2Display::NumModes(void)
{
    return 1;
}


INT PS2Display::InVBlank(void)
{
    return 0;
}


SCODE PS2Display::SetPalette(const PALETTEENTRY *pSource, USHORT firstEntry, USHORT numEntries)
{
    // 16 bits per pixel: no palette.
    return S_OK;
}


// The mouse pointer. GPE gives a one-bit mask surface, cx wide and 2 * cy
// high: the AND mask above the XOR mask. It goes to the OAL in GS colours;
// the OAL lays it over the lines it uploads (the frame never contains it).
SCODE PS2Display::SetPointerShape(GPESurf *pMask, GPESurf *pColorSurface,
                                  INT xHot, INT yHot, INT cx, INT cy)
{
    const BYTE *pBits;
    LONG lStride;
    LONG x;
    LONG y;
    BYTE bBit;

    EnterCriticalSection(&m_csDirty);
    MarkCursorDirty();                  // where the old shape was
    m_fCursorShape = FALSE;

    if (pMask != NULL && cx > 0 && cy > 0) {
        if (cx > PS2GS_CURSOR_MAX)
            cx = PS2GS_CURSOR_MAX;
        if (cy > PS2GS_CURSOR_MAX)
            cy = PS2GS_CURSOR_MAX;

        pBits = (const BYTE *) pMask->Buffer();
        lStride = pMask->Stride();
        m_Cursor.dwWidth = cx;
        m_Cursor.dwHeight = cy;
        for (y = 0; y < cy; y++) {
            for (x = 0; x < cx; x++) {
                bBit = (BYTE) (0x80 >> (x & 7));
                m_Cursor.wAnd[y * PS2GS_CURSOR_MAX + x] =
                    (pBits[y * lStride + (x >> 3)] & bBit) ? 0xFFFF : 0x0000;
                m_Cursor.wXor[y * PS2GS_CURSOR_MAX + x] =
                    (pBits[(y + cy) * lStride + (x >> 3)] & bBit) ? 0x7FFF : 0x0000;
            }
        }
        m_xHot = xHot;
        m_yHot = yHot;
        m_fCursorShape = KernelIoControl(IOCTL_HAL_PS2_GS_CURSOR, &m_Cursor, sizeof(m_Cursor), NULL, 0, NULL);
        MarkCursorDirty();
    }
    LeaveCriticalSection(&m_csDirty);
    return S_OK;
}


// x == -1 hides the pointer.
SCODE PS2Display::MovePointer(INT x, INT y)
{
    EnterCriticalSection(&m_csDirty);
    MarkCursorDirty();
    if (x == -1) {
        m_fCursorVisible = FALSE;
    } else {
        m_xPointer = x;
        m_yPointer = y;
        m_fCursorVisible = TRUE;
        MarkCursorDirty();
    }
    LeaveCriticalSection(&m_csDirty);
    return S_OK;
}


void PS2Display::WaitForNotBusy(void)
{
}


INT PS2Display::IsBusy(void)
{
    return 0;
}


void PS2Display::GetPhysicalVideoMemory(unsigned long *pPhysicalBase, unsigned long *pSize)
{
    *pPhysicalBase = m_dwFramePhys;
    *pSize = m_cbStride * m_nScreenHeight;
}


SCODE PS2Display::AllocSurface(GPESurf **ppSurface, INT width, INT height,
                               EGPEFormat format, INT surfaceFlags)
{
    if (surfaceFlags & GPE_REQUIRE_VIDEO_MEMORY)
        return E_OUTOFMEMORY;

    // Off-screen surfaces live in system memory.
    *ppSurface = new GPESurf(width, height, format);
    if (*ppSurface != NULL) {
        if ((*ppSurface)->Buffer() != NULL)
            return S_OK;
        delete *ppSurface;
        *ppSurface = NULL;
    }
    return E_OUTOFMEMORY;
}


SCODE PS2Display::DirtyLine(GPELineParms *pParms)
{
    SCODE sc = EmulatedLine(pParms);

    // A line never leaves the square of its length around the start point.
    MarkDirty(pParms->yStart - pParms->cPels - 1, pParms->yStart + pParms->cPels + 2);
    return sc;
}


SCODE PS2Display::Line(GPELineParms *pParms, EGPEPhase phase)
{
    if (phase == gpeSingle || phase == gpePrepare) {
        if (pParms->pDst != m_pPrimarySurface)
            pParms->pLine = EmulatedLine;
        else
            pParms->pLine = (SCODE (GPE::*)(struct GPELineParms *)) DirtyLine;
    }
    return S_OK;
}


SCODE PS2Display::BltPrepare(GPEBltParms *pParms)
{
    pParms->pBlt = EmulatedBlt;

    // Optimized software blits for 16 bits per pixel where they apply.
    EmulatedBltSelect16(pParms);
    return S_OK;
}


SCODE PS2Display::BltComplete(GPEBltParms *pParms)
{
    if (pParms->pDst == m_pPrimarySurface) {
        if (pParms->prclDst != NULL)
            MarkDirty(pParms->prclDst->top, pParms->prclDst->bottom);
        else
            MarkDirty(0, m_nScreenHeight);
    }
    return S_OK;
}


ULONG PS2Display::GetGraphicsCaps(void)
{
    // No GCAPS_GRAY16: anti-aliased text assumes the usual 16-bit layouts.
    return 0;
}


void RegisterDDHALAPI(void)
{
    // No DirectDraw HAL.
}


static ULONG s_BitMasks[] = { PS2GS_RED_MASK, PS2GS_GREEN_MASK, PS2GS_BLUE_MASK };

ULONG *APIENTRY DrvGetMasks(DHPDEV dhpdev)
{
    return s_BitMasks;
}
