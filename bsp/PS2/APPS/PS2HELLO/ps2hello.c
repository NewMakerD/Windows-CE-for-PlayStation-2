//
// ps2hello.c - the first PS2CE user process.
//
// Launched from HKLM\init (PLATFORM.REG). Everything it prints goes through
// the kernel's debug output, so it appears on the TV console and on EE SIO.
// It shows that processes, coredll, the scheduler (Sleep) and the system tick
// work.
//
// Crash test: for a minute after start, holding L1+R1 on the controller makes
// it write to address 0. The kernel reports the access violation (PC, RA,
// faulting address) and the TV switches to the text console by itself
// (oaldebug.c); L3+R3 goes back to the desktop.
//
#include <windows.h>
#include <pkfuncs.h>
#include "ps2pad.h"

#define CRASH_TEST_MS       60000       // how long L1+R1 is watched after the ticks
#define CRASH_TEST_POLL_MS  100
#define CRASH_TEST_BUTTONS  (PS2PAD_L1 | PS2PAD_R1)


// TRUE while L1 and R1 are both held.
static BOOL CrashTestRequested(void)
{
    PS2PAD_STATE pad;
    WORD wButtons;

    if (!KernelIoControl(IOCTL_HAL_PS2_PAD_READ, NULL, 0, &pad, sizeof(pad), NULL))
        return FALSE;
    if (pad.dwLength < 4 ||
        (pad.bState != PS2PAD_STATE_STABLE && pad.bState != PS2PAD_STATE_FINDCTP1))
        return FALSE;
    wButtons = (WORD) ~(pad.bData[2] | (pad.bData[3] << 8));
    return (wButtons & CRASH_TEST_BUTTONS) == CRASH_TEST_BUTTONS;
}


int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPTSTR pszCmdLine, int nCmdShow)
{
    OSVERSIONINFO version;
    MEMORYSTATUS memory;
    SYSTEM_INFO system;
    SYSTEMTIME now;
    DWORD dwStart;
    int i;

    version.dwOSVersionInfoSize = sizeof(version);
    GetVersionEx(&version);
    memory.dwLength = sizeof(memory);
    GlobalMemoryStatus(&memory);
    GetSystemInfo(&system);
    GetLocalTime(&now);

    RETAILMSG(1, (TEXT("Hello from Windows CE %u.%02u (build %u) on the PlayStation 2!\r\n"),
                  version.dwMajorVersion, version.dwMinorVersion, version.dwBuildNumber));
    RETAILMSG(1, (TEXT("ps2hello: RAM %u KB free of %u KB, page %u bytes, processor type %u\r\n"),
                  memory.dwAvailPhys / 1024, memory.dwTotalPhys / 1024,
                  system.dwPageSize, system.dwProcessorType));
    RETAILMSG(1, (TEXT("ps2hello: clock %02u.%02u.%04u %02u:%02u:%02u\r\n"),
                  now.wDay, now.wMonth, now.wYear, now.wHour, now.wMinute, now.wSecond));

    dwStart = GetTickCount();
    for (i = 1; i <= 5; i++) {
        Sleep(1000);
        RETAILMSG(1, (TEXT("ps2hello: tick %d, %u ms since start\r\n"), i, GetTickCount() - dwStart));
    }

    RETAILMSG(1, (TEXT("ps2hello: hold L1+R1 within a minute for a crash test\r\n")));
    dwStart = GetTickCount();
    while (GetTickCount() - dwStart < CRASH_TEST_MS) {
        if (CrashTestRequested()) {
            RETAILMSG(1, (TEXT("ps2hello: L1+R1 held - crash test, writing to address 0\r\n")));
            *(volatile DWORD *) 0 = 0x50533243;         // "PS2C": an access violation
            RETAILMSG(1, (TEXT("ps2hello: the write to address 0 did not fault\r\n")));
            break;
        }
        Sleep(CRASH_TEST_POLL_MS);
    }

    RETAILMSG(1, (TEXT("ps2hello: done, exiting\r\n")));
    return 0;
}
