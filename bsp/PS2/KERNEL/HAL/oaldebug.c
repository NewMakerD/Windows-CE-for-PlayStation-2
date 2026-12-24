//
// oaldebug.c - kernel debug output on the EE serial port (EE SIO) and on the
// TV (oalcon.c).
//
// PCSX2 shows this output in its log when "EE Console" logging is enabled.
// On a console it comes out of the EE UART test points, and the same text is
// drawn on the screen ceboot left behind. There is no debug input yet, so
// reads always report "no data".
//
// When the kernel reports an exception ("Exception ..." with PC, RA and the
// faulting address; before "Halting system" also every register and the
// stack) the TV switches to the text console by itself, so a crash on a
// console without a serial cable can be read off the screen.
//
#include <windows.h>
#include <nkintr.h>
#include "ps2.h"

#define SIO_ISR     (*(volatile DWORD *) PS2_SIO_ISR)
#define SIO_TXFIFO  (*(volatile BYTE *) PS2_SIO_TXFIFO)

// This OAL
extern void PS2ConInit(void);
extern void PS2ConWrite(const unsigned short *pText);
extern void PS2ViewConsole(void);


void OEMInitDebugSerial(void)
{
    // The BIOS has already set up the EE UART; the TV console takes over
    // ceboot's screen.
    PS2ConInit();
}


void OEMWriteDebugByte(UCHAR ch)
{
    DWORD dwSpins = 0;

    // Wait while the 8-entry TX FIFO is full, but never forever.
    while ((SIO_ISR & PS2_SIO_TX_FULL_MASK) == PS2_SIO_TX_FULL && dwSpins < PS2_SIO_MAX_SPINS)
        dwSpins++;

    SIO_TXFIFO = ch;
}


static BOOL PS2StartsWith(const unsigned short *pText, const char *pPrefix)
{
    while (*pPrefix != '\0') {
        if (*pText != (unsigned char) *pPrefix)
            return FALSE;
        pText++;
        pPrefix++;
    }
    return TRUE;
}


// A line of the kernel's exception report (ExceptionDispatch, DumpFrame).
static BOOL PS2IsCrashReport(const unsigned short *pText)
{
    while (*pText == '\r' || *pText == '\n')
        pText++;
    return PS2StartsWith(pText, "Exception ") || PS2StartsWith(pText, "Halting system");
}


void OEMWriteDebugString(unsigned short *str)
{
    unsigned short *p;

    for (p = str; *p != 0; p++)
        OEMWriteDebugByte((UCHAR) *p);
    if (PS2IsCrashReport(str))
        PS2ViewConsole();
    PS2ConWrite(str);
}


int OEMReadDebugByte(void)
{
    return OEM_DEBUG_READ_NODATA;
}


void OEMClearDebugCommError(void)
{
}


void OEMWriteDebugLED(WORD wIndex, DWORD dwPattern)
{
}
