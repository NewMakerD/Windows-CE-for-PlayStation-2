//
// oalpad.c - the controller in port 1 (IOCTL_HAL_PS2_PAD_READ, ps2pad.h).
//
// ceboot opened the port with rom0:PADMAN on the IOP and a record area at a
// fixed physical address (ps2ce_boot.h). PADMAN keeps writing two 64-byte
// records there in turn over SIF DMA; this returns the newer one. The IOP's
// transfers arrive through EE DMA channel 5 in destination chain mode, which
// stays armed between them; a transfer that ends with an interrupt tag (IOP
// commands to the EE) stops it, and then it is armed again here.
//
// The tick interrupt also looks at the controller every 32 ms (PS2DebugPoll):
// L3+R3, both sticks pressed, switch the TV between the desktop and the text
// console. That needs no thread, so it also works when the desktop hangs.
//
#include <windows.h>
#include "ps2.h"
#include "ps2ce_boot.h"
#include "ps2pad.h"

// This OAL
extern struct ps2ce_boot_info g_PS2BootInfo;
extern BOOL g_fPS2BootInfoValid;
extern void PS2ViewToggle(void);

#define PAD_RECORD_FRAME    0x00
#define PAD_RECORD_STATE    0x04
#define PAD_RECORD_REQSTATE 0x05
#define PAD_RECORD_DATA     0x08
#define PAD_RECORD_LENGTH   0x28
#define PAD_READ_TRIES      4
#define PAD_SWITCH          (PS2PAD_L3 | PS2PAD_R3)

static DWORD s_dwSif0Restarts;
static BOOL s_fSwitchHeld;

// Ticks counted by PS2TickWork (oalintr.c) to call PS2DebugPoll every 32 ms.
DWORD g_dwPS2DebugTicks;


//------------------------------------------------------------------------------
// Keep the IOP -> EE channel receiving: the controller records (PADMAN) and
// the sound status (ps2snd.irx, oalsnd.c) both arrive through it.
//------------------------------------------------------------------------------
void PS2Sif0Keep(void)
{
    if ((*(volatile DWORD *) PS2_D5_CHCR & PS2_DMA_CHCR_STR) == 0) {
        *(volatile DWORD *) PS2_D5_QWC = 0;
        *(volatile DWORD *) PS2_D5_CHCR = PS2_D5_CHCR_SIF0_CHAIN;
        s_dwSif0Restarts++;
    }
}


static DWORD PadReadWord(const volatile BYTE *p)
{
    return *(const volatile DWORD *) p;
}


// The 32 data bytes as eight words, without a loop: the R5900 can run a
// loop of six instructions or fewer the wrong number of times.
static void PadCopyData(BYTE *pDest, const volatile BYTE *pSource)
{
    DWORD *pd = (DWORD *) pDest;
    const volatile DWORD *ps = (const volatile DWORD *) pSource;

    pd[0] = ps[0];
    pd[1] = ps[1];
    pd[2] = ps[2];
    pd[3] = ps[3];
    pd[4] = ps[4];
    pd[5] = ps[5];
    pd[6] = ps[6];
    pd[7] = ps[7];
}


BOOL PS2PadRead(PS2PAD_STATE *pState)
{
    const volatile BYTE *pArea;
    const volatile BYTE *pRecord;
    DWORD dwFrame0;
    DWORD dwFrame1;
    DWORD dwLength;
    int nTry;

    pState->dwFlags = 0;
    pState->dwFrame = 0;
    pState->dwLength = 0;
    pState->dwSif0Restarts = s_dwSif0Restarts;
    pState->bState = PS2PAD_STATE_DISCONN;
    pState->bReqState = 0;
    if (!g_fPS2BootInfoValid || g_PS2BootInfo.pad_area == 0 ||
        (g_PS2BootInfo.pad_flags & PS2CE_PAD_OPEN) == 0)
        return FALSE;

    PS2Sif0Keep();

    // Uncached: the IOP writes RAM behind the D-cache.
    pArea = (const volatile BYTE *) ((g_PS2BootInfo.pad_area & 0x1FFFFFFF) | 0xA0000000);
    for (nTry = 0; nTry < PAD_READ_TRIES; nTry++) {
        dwFrame0 = PadReadWord(pArea + PAD_RECORD_FRAME);
        dwFrame1 = PadReadWord(pArea + PS2CE_PAD_RECORD_SIZE + PAD_RECORD_FRAME);
        pRecord = ((LONG) (dwFrame1 - dwFrame0) > 0) ? pArea + PS2CE_PAD_RECORD_SIZE : pArea;

        pState->dwFrame = PadReadWord(pRecord + PAD_RECORD_FRAME);
        pState->bState = pRecord[PAD_RECORD_STATE];
        pState->bReqState = pRecord[PAD_RECORD_REQSTATE];
        dwLength = PadReadWord(pRecord + PAD_RECORD_LENGTH);
        if (dwLength > PS2PAD_DATA_MAX)
            dwLength = PS2PAD_DATA_MAX;
        pState->dwLength = dwLength;
        PadCopyData(pState->bData, pRecord + PAD_RECORD_DATA);

        // PADMAN did not rewrite this record while it was copied.
        if (PadReadWord(pRecord + PAD_RECORD_FRAME) == pState->dwFrame)
            break;
    }

    pState->dwFlags = g_PS2BootInfo.pad_flags;
    pState->dwSif0Restarts = s_dwSif0Restarts;
    return TRUE;
}


// Buttons held now (PS2PAD_*), 0 without a controller.
static WORD PadButtons(void)
{
    PS2PAD_STATE pad;

    if (!PS2PadRead(&pad) || pad.dwLength < 4 ||
        (pad.bState != PS2PAD_STATE_STABLE && pad.bState != PS2PAD_STATE_FINDCTP1))
        return 0;
    return (WORD) ~(pad.bData[2] | (pad.bData[3] << 8));
}


//------------------------------------------------------------------------------
// SELECT held: at start it keeps the text console on the TV (oalinit.c, oalgs.c).
//------------------------------------------------------------------------------
BOOL PS2PadSelectHeld(void)
{
    return (PadButtons() & PS2PAD_SELECT) != 0;
}


//------------------------------------------------------------------------------
// From the tick interrupt every 32 ms (intr.s, which keeps the registers the
// kernel did not save for the interrupt): L3+R3 pressed together switches
// the TV between the desktop and the text console.
//------------------------------------------------------------------------------
void PS2DebugPoll(void)
{
    BOOL fSwitch = (PadButtons() & PAD_SWITCH) == PAD_SWITCH;

    if (fSwitch && !s_fSwitchHeld)
        PS2ViewToggle();
    s_fSwitchHeld = fSwitch;
}
