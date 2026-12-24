//
// oalmisc.c - OAL entry points PS2CE does not use yet.
//
#include <windows.h>
#include <nkintr.h>

// Read by the kernel's PPFS code: TRUE = no parallel-port file system.
BOOL NoPPFS = TRUE;


BOOL OEMGetExtensionDRAM(LPDWORD lpMemStart, LPDWORD lpMemLen)
{
    // All RAM is described in config.bib.
    return FALSE;
}


void OEMPowerOff(void)
{
    // The PS2 has no suspend state; just return to the kernel.
}


// No parallel-port file system (PPFS) on the PS2.
int OEMParallelPortGetByte(void)
{
    return OEM_DEBUG_READ_NODATA;
}


void OEMParallelPortSendByte(BYTE ch)
{
}
