//
// oaltime.c - system tick bookkeeping, performance counter, idle and a
// software real-time clock for PS2CE.
//
// The 1 ms tick is EE timer 0 through the INTC (PS2IntcISR in intr.s); the
// performance counter is COP0 Count at the EE clock.
//
#include <windows.h>
#include <nkintr.h>
#include "ps2.h"

// Kernel (nk.lib)
extern DWORD ticksleft;
extern DWORD curridlehigh, curridlelow;

// This OAL
extern DWORD R4000Count(void);
extern void  PS2WaitForFlag(volatile DWORD *pFlag);
extern BOOL  PS2WaitForFlagTimeout(volatile DWORD *pFlag, DWORD dwCounts);
extern DWORD PS2ReadCause(void);
extern DWORD PS2ReadStatus(void);
extern void  PS2SetStatusColor(DWORD dwColor);

// Number of TLB entries minus one, read by the kernel when it flushes the TLB.
const DWORD OEMTLBSize = PS2_TLB_ENTRIES - 1;

volatile PDWORD pCurMSec  = (volatile PDWORD) AddrCurMSec;
volatile PDWORD pDiffMSec = (volatile PDWORD) AddrDiffMSec;

unsigned long OEMClockFreq;
DWORD dwReschedIncrement;
DWORD OEMCount1ms;
volatile BOOL fInterruptFlag;
volatile DWORD dwTickCount;             // COP0 Count at the last tick (PS2IntcISR)

volatile ULARGE_INTEGER CurTicks = { 0, 0 };
volatile ULARGE_INTEGER *pCurTicks = &CurTicks;


void InitClock(void)
{
    dwReschedIncrement = RESCHED_INCREMENT;
    OEMCount1ms = OEM_COUNT_1MS;
    OEMClockFreq = OEM_CLOCK_FREQ;
}


//------------------------------------------------------------------------------
// Start EE timer 0 as the 1 ms scheduler tick and let the INTC pass it on.
// Called from OEMInit with interrupts off, after HookInterrupt.
//------------------------------------------------------------------------------
void PS2TickInit(void)
{
    volatile DWORD *pMode = (volatile DWORD *) PS2_T0_MODE;
    volatile DWORD *pIntcMask = (volatile DWORD *) PS2_INTC_MASK;

    *pMode = PS2_TMODE_EQUF | PS2_TMODE_OVFF;                  // stopped, flags cleared
    *(volatile DWORD *) PS2_T0_COMP = PS2_T0_COUNTS_PER_TICK;
    *(volatile DWORD *) PS2_T0_COUNT = 0;
    dwTickCount = R4000Count();
    *(volatile DWORD *) PS2_INTC_STAT = PS2_INTC_TIM0;          // drop a stale request
    if ((*pIntcMask & PS2_INTC_TIM0) == 0)
        *pIntcMask = PS2_INTC_TIM0;                             // writing 1 toggles the mask on
    *pMode = PS2_T0_TICK_MODE;
}


DWORD SC_GetTickCount(void)
{
    return *pCurMSec;
}


DWORD PerfCountSinceTick(void)
{
    return R4000Count() - dwTickCount;
}


DWORD PerfCountFreq(void)
{
    return OEMClockFreq;
}


BOOL OEMQueryPerformanceCounter(LARGE_INTEGER *lpliPerformanceCount)
{
    ULARGE_INTEGER liBase;
    DWORD dwCount;

    // Read CurTicks again if a tick arrived while the counter was sampled.
    do {
        liBase.LowPart = CurTicks.LowPart;
        liBase.HighPart = CurTicks.HighPart;
        dwCount = PerfCountSinceTick();
    } while (liBase.LowPart != CurTicks.LowPart);

    lpliPerformanceCount->QuadPart = liBase.QuadPart + dwCount;
    return TRUE;
}


BOOL OEMQueryPerformanceFrequency(LARGE_INTEGER *lpliPerformanceFreq)
{
    lpliPerformanceFreq->HighPart = 0;
    lpliPerformanceFreq->LowPart = PerfCountFreq();
    return TRUE;
}

BOOL (*pQueryPerformanceCounter)(LARGE_INTEGER *lpliPerformanceCount) = OEMQueryPerformanceCounter;
BOOL (*pQueryPerformanceFrequency)(LARGE_INTEGER *lpliPerformanceFreq) = OEMQueryPerformanceFrequency;


// Kernel call profiling: Count ticks to microseconds.
DWORD KCP_ScaleDown(DWORD dwTicks)
{
    return dwTicks / (OEM_CLOCK_FREQ / 1000000);
}


//------------------------------------------------------------------------------
// The tick did not come for 100 ms: show what the interrupt path looks like.
//------------------------------------------------------------------------------
static void PS2ReportMissingTick(void)
{
    RETAILMSG(1, (TEXT("PS2CE: no tick for 100 ms: INTC stat %04X mask %04X, T0 count %04X mode %04X comp %04X, Cause %08X Status %08X\r\n"),
                  *(volatile DWORD *) PS2_INTC_STAT, *(volatile DWORD *) PS2_INTC_MASK,
                  *(volatile DWORD *) PS2_T0_COUNT, *(volatile DWORD *) PS2_T0_MODE,
                  *(volatile DWORD *) PS2_T0_COMP, PS2ReadCause(), PS2ReadStatus()));
}


//------------------------------------------------------------------------------
// Called by the kernel with interrupts off when no thread is ready. Waits for
// the next interrupt; the 1 ms tick is never stretched (no tickless idle yet).
//------------------------------------------------------------------------------
void OEMIdle(DWORD dwIdleParam)
{
    static BOOL fFirstIdle = TRUE;
    static BOOL fReported = FALSE;
    ULARGE_INTEGER liIdle;

    if (fFirstIdle) {
        fFirstIdle = FALSE;
        PS2SetStatusColor(PS2_COLOR_IDLE);
        lpWriteDebugStringFunc(TEXT("PS2CE: first OEMIdle - the scheduler is running\r\n"));
    }

    if (ticksleft)
        return;

    fInterruptFlag = FALSE;
    INTERRUPTS_ON();
    if (!PS2WaitForFlagTimeout((volatile DWORD *) &fInterruptFlag, PS2_IDLE_REPORT_COUNTS)) {
        if (!fReported) {
            fReported = TRUE;
            PS2ReportMissingTick();
        }
        PS2WaitForFlag((volatile DWORD *) &fInterruptFlag);
    }
    INTERRUPTS_OFF();

    liIdle.LowPart = curridlelow;
    liIdle.HighPart = curridlehigh;
    liIdle.QuadPart += RESCHED_PERIOD;
    curridlelow = liIdle.LowPart;
    curridlehigh = liIdle.HighPart;
}


//------------------------------------------------------------------------------
// Real-time clock. The PS2 clock chip sits behind the IOP, which the OAL does
// not talk to yet, so time is kept in software from CurMSec. It starts at
// 15 June 2000 12:00, the day Windows CE 3.0 was released.
//------------------------------------------------------------------------------
static BOOL g_fClockValid;
static __int64 g_i64ClockBase;          // FILETIME units (100 ns) at CurMSec == 0

static __int64 PS2MSecToFileTime(DWORD dwMSec)
{
    return (__int64) dwMSec * 10000;
}

static void PS2InitClockBase(void)
{
    SYSTEMTIME st;
    FILETIME ft;

    memset(&st, 0, sizeof(st));
    st.wYear = 2000;
    st.wMonth = 6;
    st.wDayOfWeek = 4;
    st.wDay = 15;
    st.wHour = 12;

    if (KSystemTimeToFileTime(&st, &ft)) {
        g_i64ClockBase = ((__int64) ft.dwHighDateTime << 32) | ft.dwLowDateTime;
        g_fClockValid = TRUE;
    }
}

BOOL OEMGetRealTime(LPSYSTEMTIME lpst)
{
    FILETIME ft;
    __int64 i64Now;

    if (!g_fClockValid)
        PS2InitClockBase();

    i64Now = g_i64ClockBase + PS2MSecToFileTime(*pCurMSec);
    ft.dwLowDateTime = (DWORD) i64Now;
    ft.dwHighDateTime = (DWORD) (i64Now >> 32);
    return KFileTimeToSystemTime(&ft, lpst);
}

BOOL OEMSetRealTime(LPSYSTEMTIME lpst)
{
    FILETIME ft;

    if (!KSystemTimeToFileTime(lpst, &ft))
        return FALSE;

    g_i64ClockBase = (((__int64) ft.dwHighDateTime << 32) | ft.dwLowDateTime)
                     - PS2MSecToFileTime(*pCurMSec);
    g_fClockValid = TRUE;
    return TRUE;
}

BOOL OEMSetAlarmTime(LPSYSTEMTIME lpst)
{
    // No alarm source yet; the kernel keeps working without RTC alarms.
    return TRUE;
}
