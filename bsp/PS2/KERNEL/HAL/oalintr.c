//
// oalintr.c - device interrupt routing for PS2CE.
//
// The only device interrupt so far is the sound driver's: no hardware raises
// it, the scheduler tick does, every few milliseconds while the wave driver
// plays (oalsnd.c). PS2TickWork is the C side of the tick interrupt.
//
#include <windows.h>
#include <nkintr.h>
#include "ps2.h"
#include "oalintr.h"

// This OAL (oalpad.c, oalsnd.c)
extern DWORD g_dwPS2DebugTicks;
extern void PS2DebugPoll(void);
extern DWORD PS2SoundTick(void);
extern void PS2SoundIrqEnable(BOOL fEnable);
extern void PS2SoundIrqDone(void);


//------------------------------------------------------------------------------
// Called by PS2IntcISR (intr.s) at every 1 ms tick, in interrupt context on
// the kernel's small exception stack: nothing here may block or need much
// stack. Returns a device SYSINTR to raise, or SYSINTR_NOP.
//------------------------------------------------------------------------------
DWORD PS2TickWork(void)
{
    // Every 32 ms: L3+R3 switches between the desktop and the text console.
    g_dwPS2DebugTicks++;
    if ((g_dwPS2DebugTicks & PS2_DEBUG_POLL_MASK) == 0)
        PS2DebugPoll();

    return PS2SoundTick();
}


BOOL OEMInterruptEnable(DWORD idInt, LPVOID pvData, DWORD cbData)
{
    if (idInt == SYSINTR_PS2_AUDIO) {
        PS2SoundIrqEnable(TRUE);
        return TRUE;
    }
    RETAILMSG(1, (TEXT("PS2CE: OEMInterruptEnable(%u) - no such device interrupt\r\n"), idInt));
    return FALSE;
}


void OEMInterruptDisable(DWORD idInt)
{
    if (idInt == SYSINTR_PS2_AUDIO)
        PS2SoundIrqEnable(FALSE);
}


void OEMInterruptDone(DWORD idInt)
{
    if (idInt == SYSINTR_PS2_AUDIO)
        PS2SoundIrqDone();
}
