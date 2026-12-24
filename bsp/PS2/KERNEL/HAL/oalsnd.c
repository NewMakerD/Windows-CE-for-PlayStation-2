//
// oalsnd.c - sound: PCM into the ring of ps2snd.irx on the IOP (ps2snd.h).
//
// ceboot started rom0:LIBSD and ps2snd.irx on the IOP (ps2ce_boot.h). The
// module plays 48 kHz 16-bit stereo PCM from a ring in IOP RAM through SPU2
// core 1 and writes its status record into EE RAM over SIF0 after every
// block of 512 frames (ps2snd_proto.h); the read count in it tells how much
// room the ring has. This file writes the PCM over SIF1 - EE DMA channel 6
// in normal mode - as one transfer of
//
//     [IOP tag][PCM up to the end of the ring]([IOP tag][PCM from its start])
//     [IOP tag][control block with the new write count]
//
// so the IOP never sees a count ahead of its data. SIF1 moves 16-byte
// quadwords: up to 15 bytes of PCM wait in s_Tail for the next write.
//
// The wave driver has no hardware interrupt to wait for. While it plays, the
// tick interrupt raises SYSINTR_PS2_AUDIO every PS2_SND_IRQ_PERIOD_MS
// instead (PS2SoundTick), as a DMA "half buffer done" interrupt would.
//
#include <windows.h>
#include <nkintr.h>
#include "ps2.h"
#include "ps2ce_boot.h"
#include "ps2snd_proto.h"
#include "ps2snd.h"
#include "oalintr.h"

// This OAL
extern struct ps2ce_boot_info g_PS2BootInfo;
extern BOOL g_fPS2BootInfoValid;
extern DWORD PS2DisableInterrupts(void);
extern void PS2RestoreInterrupts(DWORD dwStatus);
extern BOOL PS2Sif1Send(DWORD dwPhysical, DWORD dwQuadwords);
extern BOOL PS2Sif1Wait(void);
extern void PS2Sif0Keep(void);

#define SND_TAG_BYTES       16
#define SND_MAX_WRITE       0x8000      // PCM bytes per write; one transfer stays well inside the DMA buffer
#define SND_MAX_FAILURES    8           // SIF1 stuck this often in a row: the IOP takes nothing, give up
#define SND_RING_MIN        0x1000
#define SND_IOP_RAM         0x00200000  // the IOP's 2 MB

#define SND_DMA_KSEG1       ((volatile BYTE *) (PS2_SND_DMA_PHYS | 0xA0000000))

static BOOL s_fAvailable;               // ps2snd.irx answered with a usable ring
static BOOL s_fBroken;                  // SIF1 stopped taking data
static BOOL s_fReported;                // a failure was logged
static DWORD s_dwRingAddr;              // IOP address of the ring
static DWORD s_dwRingSize;
static DWORD s_dwCtrlAddr;              // IOP address of struct ps2snd_ctrl
static DWORD s_dwWriteCount;            // bytes sent into the ring, a multiple of 16
static BYTE s_Tail[PS2SND_ALIGN];       // PCM held back until a quadword is full
static DWORD s_dwTailBytes;
static DWORD s_dwCtrlFlags;             // PS2SND_CTRL_*
static DWORD s_dwVolume = PS2SND_VOLUME_MAX;
static DWORD s_dwFlushSeq;
static DWORD s_dwFlushCount;
static DWORD s_dwDmaTimeouts;
static DWORD s_dwFailuresInRow;
static BOOL s_fBusy;                    // a thread is filling the DMA buffer

// The sound interrupt (PS2SoundTick runs in the tick interrupt).
static volatile BOOL s_fIrqOn;          // the driver plays: raise it
static volatile BOOL s_fIrqEnabled;     // InterruptInitialize enabled it
static volatile BOOL s_fIrqInService;   // raised, InterruptDone not yet called
static DWORD s_dwIrqPeriod = PS2_SND_IRQ_PERIOD_MS;
static DWORD s_dwIrqCountdown;
static DWORD s_dwInterrupts;


// The status record ps2snd.irx keeps writing; read through KSEG1, since the
// IOP writes RAM behind the D-cache.
static volatile struct ps2snd_status *SndStatus(void)
{
    return (volatile struct ps2snd_status *) ((g_PS2BootInfo.snd_area & 0x1FFFFFFF) | 0xA0000000);
}


static void SndReportOnce(const TCHAR *pszWhat, DWORD dwValue)
{
    if (s_fReported)
        return;
    s_fReported = TRUE;
    RETAILMSG(1, (TEXT("PS2CE: sound: %s (%08X), no sound\r\n"), pszWhat, dwValue));
}


// Is ps2snd.irx there? Its first record gives the ring and the control block.
static BOOL SndCheck(void)
{
    volatile struct ps2snd_status *pStatus;
    DWORD dwRingSize;
    DWORD dwRingAddr;
    DWORD dwCtrlAddr;

    if (s_fAvailable)
        return !s_fBroken;
    if (!g_fPS2BootInfoValid || g_PS2BootInfo.snd_area == 0)
        return FALSE;

    PS2Sif0Keep();
    pStatus = SndStatus();
    if (pStatus->magic != PS2SND_MAGIC || pStatus->version != PS2SND_VERSION)
        return FALSE;
    if (pStatus->flags & PS2SND_STATUS_ERROR) {
        SndReportOnce(TEXT("ps2snd.irx reports an SPU2 error"), pStatus->error);
        return FALSE;
    }

    dwRingSize = pStatus->ring_size;
    dwRingAddr = pStatus->ring_addr & PS2SND_IOP_ADDR_MASK;
    dwCtrlAddr = pStatus->ctrl_addr & PS2SND_IOP_ADDR_MASK;
    if (dwRingSize < SND_RING_MIN || (dwRingSize & (dwRingSize - 1)) != 0 ||
        (dwRingAddr & (PS2SND_ALIGN - 1)) != 0 || (dwCtrlAddr & (PS2SND_ALIGN - 1)) != 0 ||
        dwRingAddr + dwRingSize > SND_IOP_RAM || dwCtrlAddr >= SND_IOP_RAM) {
        SndReportOnce(TEXT("unusable ring from ps2snd.irx"), dwRingAddr);
        return FALSE;
    }

    s_dwRingAddr = dwRingAddr;
    s_dwRingSize = dwRingSize;
    s_dwCtrlAddr = dwCtrlAddr;
    s_dwWriteCount = pStatus->write_count & ~(PS2SND_ALIGN - 1);
    s_dwFlushSeq = pStatus->flush_seq;
    s_dwFlushCount = s_dwWriteCount;
    s_fAvailable = TRUE;
    RETAILMSG(1, (TEXT("PS2CE: sound: SPU2 core 1 at %u Hz, ring of %u bytes at IOP %06X, control at %06X\r\n"),
                  pStatus->rate, dwRingSize, dwRingAddr, dwCtrlAddr));
    return TRUE;
}


// One writer at a time uses the DMA buffer.
static BOOL SndLock(void)
{
    DWORD dwStatus = PS2DisableInterrupts();
    BOOL fFree = !s_fBusy;

    s_fBusy = TRUE;
    PS2RestoreInterrupts(dwStatus);
    return fFree;
}


static void SndUnlock(void)
{
    s_fBusy = FALSE;
}


static void SndDmaFailed(void)
{
    s_dwDmaTimeouts++;
    if (++s_dwFailuresInRow >= SND_MAX_FAILURES && !s_fBroken) {
        s_fBroken = TRUE;
        RETAILMSG(1, (TEXT("PS2CE: sound: SIF1 takes no data (D6_CHCR %08X), sound off\r\n"),
                      *(volatile DWORD *) PS2_D6_CHCR));
    }
}


// The previous transfer still reads the DMA buffer until SIF1 is idle.
static BOOL SndWaitIdle(void)
{
    if (PS2Sif1Wait())
        return TRUE;
    SndDmaFailed();
    return FALSE;
}


static BOOL SndSend(volatile BYTE *pEnd)
{
    DWORD dwBytes = (DWORD) (pEnd - SND_DMA_KSEG1);

    if (!PS2Sif1Send(PS2_SND_DMA_PHYS, dwBytes / 16)) {
        SndDmaFailed();
        return FALSE;
    }
    s_dwFailuresInRow = 0;
    return TRUE;
}


// The IOP DMA tag in front of one part of the transfer. Neither the interrupt
// nor the end bit: the IOP's SIF1 channel stays armed and SIFCMD never sees it.
static volatile BYTE *SndPutTag(volatile BYTE *p, DWORD dwIopAddr, DWORD dwBytes)
{
    volatile DWORD *pTag = (volatile DWORD *) p;

    pTag[0] = dwIopAddr & PS2SND_IOP_ADDR_MASK;
    pTag[1] = dwBytes / 4;
    pTag[2] = 0;
    pTag[3] = 0;
    return p + SND_TAG_BYTES;
}


// The control block (struct ps2snd_ctrl), always all of it.
static volatile BYTE *SndPutCtrl(volatile BYTE *p)
{
    volatile DWORD *pCtrl;

    p = SndPutTag(p, s_dwCtrlAddr, sizeof(struct ps2snd_ctrl));
    pCtrl = (volatile DWORD *) p;
    pCtrl[0] = s_dwWriteCount;
    pCtrl[1] = s_dwCtrlFlags;
    pCtrl[2] = s_dwVolume;
    pCtrl[3] = s_dwFlushSeq;
    pCtrl[4] = s_dwFlushCount;
    pCtrl[5] = 0;
    pCtrl[6] = 0;
    pCtrl[7] = 0;
    return p + sizeof(struct ps2snd_ctrl);
}


// Bytes [dwOffset, dwOffset + dwLength) of the PCM stream - the held-back
// tail, then the caller's data - into the uncached DMA buffer.
static volatile BYTE *SndPutStream(volatile BYTE *p, DWORD dwOffset, DWORD dwLength, const BYTE *pData)
{
    while (dwLength > 0 && dwOffset < s_dwTailBytes) {
        *p++ = s_Tail[dwOffset++];
        dwLength--;
    }
    if (dwLength > 0) {
        memcpy((void *) p, pData + (dwOffset - s_dwTailBytes), dwLength);
        p += dwLength;
    }
    return p;
}


// Bytes in the ring not played yet (the IOP's last record may be a little
// behind, which only makes this larger).
static DWORD SndInRing(void)
{
    DWORD dwInRing = s_dwWriteCount - SndStatus()->read_count;

    return dwInRing > s_dwRingSize ? s_dwRingSize : dwInRing;
}


static DWORD SndFree(void)
{
    DWORD dwFree = s_dwRingSize - SndInRing();

    return dwFree > s_dwTailBytes ? (dwFree - s_dwTailBytes) & ~(PS2SND_FRAME_BYTES - 1) : 0;
}


//------------------------------------------------------------------------------
// IOCTL_HAL_PS2_SND_WRITE: as much of the PCM (48 kHz 16-bit stereo) as the
// ring has room for; returns the bytes taken, whole frames.
//------------------------------------------------------------------------------
DWORD PS2SoundWrite(const BYTE *pData, DWORD dwBytes)
{
    volatile BYTE *p;
    DWORD dwTake;
    DWORD dwFree;
    DWORD dwTotal;
    DWORD dwSend;
    DWORD dwPos;
    DWORD dwFirst;
    DWORD dwNewTail;
    DWORD dwOffset;
    DWORD i;

    if (pData == NULL || !SndCheck() || !SndLock())
        return 0;

    dwFree = SndFree();
    dwTake = dwBytes & ~(PS2SND_FRAME_BYTES - 1);
    if (dwTake > dwFree)
        dwTake = dwFree;
    if (dwTake > SND_MAX_WRITE)
        dwTake = SND_MAX_WRITE;
    dwTotal = s_dwTailBytes + dwTake;
    dwSend = dwTotal & ~(PS2SND_ALIGN - 1);

    if (dwSend > 0) {
        if (!SndWaitIdle()) {
            SndUnlock();
            return 0;
        }

        dwPos = s_dwWriteCount & (s_dwRingSize - 1);
        dwFirst = s_dwRingSize - dwPos;
        if (dwFirst > dwSend)
            dwFirst = dwSend;

        p = SndPutTag(SND_DMA_KSEG1, s_dwRingAddr + dwPos, dwFirst);
        p = SndPutStream(p, 0, dwFirst, pData);
        if (dwSend > dwFirst) {
            p = SndPutTag(p, s_dwRingAddr, dwSend - dwFirst);
            p = SndPutStream(p, dwFirst, dwSend - dwFirst, pData);
        }
        s_dwWriteCount += dwSend;
        p = SndPutCtrl(p);
        if (!SndSend(p)) {
            s_dwWriteCount -= dwSend;   // nothing went out
            SndUnlock();
            return 0;
        }
    }

    // What does not fill a quadword waits for the next write. With dwSend 0
    // the old tail stays where it is and the new bytes go behind it.
    dwNewTail = dwTotal - dwSend;
    for (i = 0; i < dwNewTail; i++) {
        dwOffset = dwSend + i;
        if (dwOffset >= s_dwTailBytes)
            s_Tail[i] = pData[dwOffset - s_dwTailBytes];
    }
    s_dwTailBytes = dwNewTail;

    SndUnlock();
    return dwTake;
}


//------------------------------------------------------------------------------
// IOCTL_HAL_PS2_SND_CONTROL
//------------------------------------------------------------------------------
BOOL PS2SoundControl(const PS2SND_CONTROL *pControl)
{
    volatile BYTE *p;
    BOOL fResult;

    switch (pControl->dwCommand) {
    case PS2SND_CMD_IRQ_ON:
        s_dwIrqPeriod = pControl->dwValue != 0 ? pControl->dwValue : PS2_SND_IRQ_PERIOD_MS;
        s_dwIrqCountdown = s_dwIrqPeriod;
        s_fIrqOn = TRUE;
        return TRUE;

    case PS2SND_CMD_IRQ_OFF:
        s_fIrqOn = FALSE;
        return TRUE;
    }

    if (!SndCheck() || !SndLock())
        return FALSE;

    switch (pControl->dwCommand) {
    case PS2SND_CMD_PAUSE:
        s_dwCtrlFlags |= PS2SND_CTRL_PAUSE;
        break;
    case PS2SND_CMD_RESUME:
        s_dwCtrlFlags &= ~PS2SND_CTRL_PAUSE;
        break;
    case PS2SND_CMD_FLUSH:
        // The IOP drops the ring up to here; whatever comes later plays.
        s_dwTailBytes = 0;
        s_dwFlushSeq++;
        s_dwFlushCount = s_dwWriteCount;
        break;
    case PS2SND_CMD_VOLUME:
        s_dwVolume = pControl->dwValue > PS2SND_VOLUME_MAX ? PS2SND_VOLUME_MAX : pControl->dwValue;
        break;
    default:
        SndUnlock();
        return FALSE;
    }

    fResult = SndWaitIdle();
    if (fResult) {
        p = SndPutCtrl(SND_DMA_KSEG1);
        fResult = SndSend(p);
    }
    SndUnlock();
    return fResult;
}


//------------------------------------------------------------------------------
// IOCTL_HAL_PS2_SND_INFO: FALSE without a working ps2snd.irx.
//------------------------------------------------------------------------------
BOOL PS2SoundInfo(PS2SND_INFO *pInfo)
{
    volatile struct ps2snd_status *pStatus;
    BOOL fAvailable;

    memset(pInfo, 0, sizeof(*pInfo));
    pInfo->dwRate = PS2SND_RATE;
    pInfo->dwDmaTimeouts = s_dwDmaTimeouts;
    pInfo->dwInterrupts = s_dwInterrupts;
    if (s_fIrqOn)
        pInfo->dwFlags |= PS2SND_INFO_IRQ;

    fAvailable = SndCheck();
    if (s_fBroken)
        pInfo->dwFlags |= PS2SND_INFO_ERROR;
    if (!fAvailable)
        return s_fAvailable;    // broken after it worked: the caller sees the flag

    PS2Sif0Keep();
    pStatus = SndStatus();
    pInfo->dwFlags |= PS2SND_INFO_AVAILABLE;
    if (s_dwCtrlFlags & PS2SND_CTRL_PAUSE)
        pInfo->dwFlags |= PS2SND_INFO_PAUSED;
    pInfo->dwRingSize = s_dwRingSize;
    pInfo->dwWritten = s_dwWriteCount + s_dwTailBytes;
    pInfo->dwPlayed = pStatus->read_count;
    pInfo->dwQueued = SndInRing() + s_dwTailBytes;
    pInfo->dwFree = SndFree();
    pInfo->dwUnderruns = pStatus->underruns;
    pInfo->dwSilentBlocks = pStatus->silent_blocks;
    pInfo->dwBlocks = pStatus->blocks;
    pInfo->dwSequence = pStatus->sequence;
    pInfo->dwError = pStatus->error;
    return TRUE;
}


//------------------------------------------------------------------------------
// From the tick interrupt (PS2TickWork, oalintr.c): SYSINTR_PS2_AUDIO every
// s_dwIrqPeriod ms while the driver plays, once it has called InterruptDone
// for the last one.
//------------------------------------------------------------------------------
DWORD PS2SoundTick(void)
{
    if (!s_fIrqOn || !s_fIrqEnabled || s_fIrqInService)
        return SYSINTR_NOP;
    if (s_dwIrqCountdown > 1) {
        s_dwIrqCountdown--;
        return SYSINTR_NOP;
    }
    s_dwIrqCountdown = s_dwIrqPeriod;
    s_fIrqInService = TRUE;
    s_dwInterrupts++;
    return SYSINTR_PS2_AUDIO;
}


// OEMInterruptEnable/Disable/Done for SYSINTR_PS2_AUDIO (oalintr.c).
void PS2SoundIrqEnable(BOOL fEnable)
{
    s_fIrqEnabled = fEnable;
    s_fIrqInService = FALSE;
}


void PS2SoundIrqDone(void)
{
    s_fIrqInService = FALSE;
}
