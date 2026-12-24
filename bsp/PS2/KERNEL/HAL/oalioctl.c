//
// oalioctl.c - OEMIoControl and the platform strings for PS2CE.
//
#include <windows.h>
#include <nkintr.h>
#include <pkfuncs.h>
#include "ps2gs.h"
#include "ps2pad.h"
#include "ps2snd.h"

// This OAL (oalgs.c)
extern BOOL PS2GsInfo(PS2GS_INFO *pInfo);
extern BOOL PS2GsSetMode(const PS2GS_MODE *pMode);
extern BOOL PS2GsPresent(const PS2GS_PRESENT *pPresent);
extern BOOL PS2GsSetCursor(const PS2GS_CURSOR *pCursor);
// (oalpad.c)
extern BOOL PS2PadRead(PS2PAD_STATE *pState);
// (oalsnd.c)
extern BOOL PS2SoundInfo(PS2SND_INFO *pInfo);
extern DWORD PS2SoundWrite(const BYTE *pData, DWORD dwBytes);
extern BOOL PS2SoundControl(const PS2SND_CONTROL *pControl);

const WCHAR HALPlatformStr[] = L"PS2CE";
const WCHAR HALOEMStr[] = L"Sony PlayStation 2 (Emotion Engine, MIPS R5900)";

#define PS2_MAX_STRING  256     // the bound also keeps the length loop clear of the R5900 short-loop erratum


static BOOL PS2CopyString(const WCHAR *pString, LPVOID lpOutBuf, DWORD nOutBufSize,
                          LPDWORD lpBytesReturned)
{
    DWORD dwLength = 0;

    while (dwLength < PS2_MAX_STRING && pString[dwLength] != 0)
        dwLength++;
    dwLength = (dwLength + 1) * sizeof(WCHAR);

    if (lpOutBuf == NULL || nOutBufSize < dwLength) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }

    memcpy(lpOutBuf, pString, dwLength);
    if (lpBytesReturned != NULL)
        *lpBytesReturned = dwLength;
    return TRUE;
}


BOOL OEMIoControl(DWORD dwIoControlCode, LPVOID lpInBuf, DWORD nInBufSize,
                  LPVOID lpOutBuf, DWORD nOutBufSize, LPDWORD lpBytesReturned)
{
    switch (dwIoControlCode) {
    case IOCTL_HAL_GET_DEVICE_INFO:
        if (lpInBuf == NULL || nInBufSize != sizeof(DWORD)) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        switch (*(LPDWORD) lpInBuf) {
        case SPI_GETPLATFORMTYPE:
            return PS2CopyString(HALPlatformStr, lpOutBuf, nOutBufSize, lpBytesReturned);
        case SPI_GETOEMINFO:
            return PS2CopyString(HALOEMStr, lpOutBuf, nOutBufSize, lpBytesReturned);
        default:
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }

    case IOCTL_HAL_PS2_GS_INFO:
        if (lpOutBuf == NULL || nOutBufSize < sizeof(PS2GS_INFO)) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return FALSE;
        }
        PS2GsInfo((PS2GS_INFO *) lpOutBuf);
        if (lpBytesReturned != NULL)
            *lpBytesReturned = sizeof(PS2GS_INFO);
        return TRUE;

    case IOCTL_HAL_PS2_GS_SETMODE:
        if (lpInBuf == NULL || nInBufSize < sizeof(PS2GS_MODE) ||
            !PS2GsSetMode((const PS2GS_MODE *) lpInBuf)) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        return TRUE;

    case IOCTL_HAL_PS2_GS_PRESENT:
        if (lpInBuf == NULL || nInBufSize < sizeof(PS2GS_PRESENT) ||
            !PS2GsPresent((const PS2GS_PRESENT *) lpInBuf)) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        return TRUE;

    case IOCTL_HAL_PS2_GS_CURSOR:
        if (lpInBuf == NULL || nInBufSize < sizeof(PS2GS_CURSOR) ||
            !PS2GsSetCursor((const PS2GS_CURSOR *) lpInBuf)) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        return TRUE;

    case IOCTL_HAL_PS2_PAD_READ:
        if (lpOutBuf == NULL || nOutBufSize < sizeof(PS2PAD_STATE)) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return FALSE;
        }
        if (!PS2PadRead((PS2PAD_STATE *) lpOutBuf)) {
            SetLastError(ERROR_NOT_SUPPORTED);
            return FALSE;
        }
        if (lpBytesReturned != NULL)
            *lpBytesReturned = sizeof(PS2PAD_STATE);
        return TRUE;

    case IOCTL_HAL_PS2_SND_INFO:
        if (lpOutBuf == NULL || nOutBufSize < sizeof(PS2SND_INFO)) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return FALSE;
        }
        if (!PS2SoundInfo((PS2SND_INFO *) lpOutBuf)) {
            SetLastError(ERROR_NOT_SUPPORTED);
            return FALSE;
        }
        if (lpBytesReturned != NULL)
            *lpBytesReturned = sizeof(PS2SND_INFO);
        return TRUE;

    case IOCTL_HAL_PS2_SND_WRITE:
        if (lpOutBuf == NULL || nOutBufSize < sizeof(DWORD)) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return FALSE;
        }
        *(LPDWORD) lpOutBuf = lpInBuf != NULL ? PS2SoundWrite((const BYTE *) lpInBuf, nInBufSize) : 0;
        if (lpBytesReturned != NULL)
            *lpBytesReturned = sizeof(DWORD);
        return TRUE;

    case IOCTL_HAL_PS2_SND_CONTROL:
        if (lpInBuf == NULL || nInBufSize < sizeof(PS2SND_CONTROL) ||
            !PS2SoundControl((const PS2SND_CONTROL *) lpInBuf)) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        return TRUE;

    default:
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }
}
