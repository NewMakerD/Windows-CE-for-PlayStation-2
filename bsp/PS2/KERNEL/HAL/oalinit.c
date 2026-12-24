//
// oalinit.c - OEMInit for PS2CE: boot info from ceboot, the R5900 interrupt
// vector, the EIE bit and the scheduler timer.
//
#include <windows.h>
#include <nkintr.h>
#include "ps2.h"
#include "ps2ce_boot.h"

// Kernel (nk.lib)
extern DWORD idleconv;

// This OAL
extern void FlushDCache(void);
extern void FlushICache(void);
extern void InitClock(void);
extern void PS2TickInit(void);
extern int  PS2IntcISR(void);
extern void PS2GsWrite64(DWORD dwAddress, DWORD dwLow, DWORD dwHigh);
extern void PS2CopyWords(DWORD *pDest, const DWORD *pSource, DWORD dwCount);
extern DWORD PS2ReadPRId(void);
extern BOOL PS2ConGetSize(LPDWORD pdwCols, LPDWORD pdwRows);
extern BOOL PS2KernelPatched(void);
extern BOOL PS2PadSelectHeld(void);

struct ps2ce_boot_info g_PS2BootInfo;
BOOL g_fPS2BootInfoValid;
BOOL g_fPS2DebugBoot;           // SELECT was held when the kernel started: the console stays on the TV


//------------------------------------------------------------------------------
// Copy the boot info ceboot left at a fixed page below the loader.
//------------------------------------------------------------------------------
static void PS2ReadBootInfo(void)
{
    const volatile struct ps2ce_boot_info *pSource =
        (const volatile struct ps2ce_boot_info *) PS2CE_BOOT_INFO_KSEG1;
    WCHAR szPath[PS2CE_BOOT_PATH_MAX];
    DWORD dwSize;
    DWORD i;

    if (pSource->magic != PS2CE_BOOT_MAGIC || pSource->version < 1) {
        RETAILMSG(1, (TEXT("PS2CE: no boot info from ceboot (magic %08X)\r\n"), pSource->magic));
        return;
    }

    // Older loaders send fewer fields; the rest stays zero.
    dwSize = pSource->size;
    if (dwSize > sizeof(g_PS2BootInfo))
        dwSize = sizeof(g_PS2BootInfo);
    PS2CopyWords((DWORD *) &g_PS2BootInfo, (const DWORD *) pSource, dwSize / sizeof(DWORD));
    g_PS2BootInfo.boot_path[PS2CE_BOOT_PATH_MAX - 1] = '\0';
    g_fPS2BootInfoValid = TRUE;

    for (i = 0; i < PS2CE_BOOT_PATH_MAX - 1 && g_PS2BootInfo.boot_path[i] != '\0'; i++)
        szPath[i] = (WCHAR)(BYTE) g_PS2BootInfo.boot_path[i];
    szPath[i] = 0;

    RETAILMSG(1, (TEXT("PS2CE: ceboot %u.%u, %s video, image %08X-%08X, entry %08X\r\n"),
                  g_PS2BootInfo.loader_version >> 8, g_PS2BootInfo.loader_version & 0xFF,
                  g_PS2BootInfo.video_mode == PS2CE_VIDEO_PAL ? TEXT("PAL") : TEXT("NTSC"),
                  g_PS2BootInfo.image_start, g_PS2BootInfo.image_end, g_PS2BootInfo.entry));
    RETAILMSG(1, (TEXT("PS2CE: image loaded from %s\r\n"), szPath));
    if (g_PS2BootInfo.pad_area != 0)
        RETAILMSG(1, (TEXT("PS2CE: controller records from the IOP at %08X%s\r\n"),
                      g_PS2BootInfo.pad_area,
                      (g_PS2BootInfo.pad_flags & PS2CE_PAD_ANALOG_LOCKED) ? TEXT(", DualShock analog mode locked") : TEXT("")));
    if (g_PS2BootInfo.snd_area != 0)
        RETAILMSG(1, (TEXT("PS2CE: sound status from the IOP at %08X%s\r\n"),
                      g_PS2BootInfo.snd_area,
                      (g_PS2BootInfo.snd_flags & PS2CE_SND_REPORTED) ? TEXT("") : TEXT(" (no record before the kernel started)")));
}


//------------------------------------------------------------------------------
// The R5900 sends interrupts to their own vector at 0x200. The R4000-class
// kernel only fills in the common vector at 0x180, with a stub that jumps to
// GeneralException ("nop, nop, lui k0, ori k0, jr k0, nop" in the R4100
// kernel). Copy that stub, delay slot included.
//------------------------------------------------------------------------------
static void PS2InstallInterruptVector(void)
{
    volatile DWORD *pCommon = (volatile DWORD *) PS2_VECTOR_COMMON_KSEG1;
    volatile DWORD *pInterrupt = (volatile DWORD *) PS2_VECTOR_INTERRUPT_KSEG1;
    DWORD dwJump;

    for (dwJump = 2; dwJump < PS2_VECTOR_SCAN_WORDS - 1; dwJump++) {
        if (pCommon[dwJump] == PS2_JR_K0 &&
            (pCommon[dwJump - 1] & PS2_OPCODE_HI_MASK) == PS2_ORI_K0_K0 &&
            (pCommon[dwJump - 2] & PS2_OPCODE_HI_MASK) == PS2_LUI_K0)
            break;
    }
    if (dwJump >= PS2_VECTOR_SCAN_WORDS - 1) {
        RETAILMSG(1, (TEXT("PS2CE: unexpected common vector %08X %08X %08X %08X, interrupts left unrouted\r\n"),
                      pCommon[0], pCommon[1], pCommon[2], pCommon[3]));
        return;
    }

    FlushDCache();
    PS2CopyWords((DWORD *) pInterrupt, (const DWORD *) pCommon, dwJump + 2);
    FlushICache();

    RETAILMSG(1, (TEXT("PS2CE: interrupt vector 0x200 <- %u words, jump %08X %08X\r\n"),
                  dwJump + 2, pInterrupt[dwJump - 2], pInterrupt[dwJump - 1]));
}


//------------------------------------------------------------------------------
// What this console is: CPU revision and the TV console.
//------------------------------------------------------------------------------
static void PS2ReportHardware(void)
{
    DWORD dwPRId = PS2ReadPRId();
    DWORD dwCols;
    DWORD dwRows;

    RETAILMSG(1, (TEXT("PS2CE: CPU PRId %08X: implementation %02X%s, revision %u.%u\r\n"),
                  dwPRId, (dwPRId >> 8) & 0xFF,
                  ((dwPRId >> 8) & 0xFF) == 0x2E ? TEXT(" (R5900)") : TEXT(""),
                  (dwPRId >> 4) & 0x0F, dwPRId & 0x0F));
    if (PS2ConGetSize(&dwCols, &dwRows))
        RETAILMSG(1, (TEXT("PS2CE: kernel console on the TV, %u x %u characters\r\n"), dwCols, dwRows));
    RETAILMSG(1, (TEXT("PS2CE: R5900 MMU patches %s\r\n"),
                  PS2KernelPatched() ? TEXT("in place (page frames in 4 KB units, PageMask 0)")
                                     : TEXT("MISSING: the TLB maps wrong physical pages")));

    // The controller is read already: ceboot started rom0:PADMAN on the IOP.
    if (g_fPS2BootInfoValid && g_PS2BootInfo.pad_area != 0) {
        g_fPS2DebugBoot = PS2PadSelectHeld();
        RETAILMSG(1, (g_fPS2DebugBoot
                      ? TEXT("PS2CE: SELECT held - this console stays on the TV; L3+R3 switches to the desktop\r\n")
                      : TEXT("PS2CE: SELECT held at start keeps this console; L3+R3 switches it and the desktop\r\n")));
    }
}


//------------------------------------------------------------------------------
// Show boot progress on the TV: ceboot's last screen blended with a colour.
//------------------------------------------------------------------------------
void PS2SetStatusColor(DWORD dwColor)
{
    extern BOOL g_fPS2GsGui;

    // Once the display driver shows the desktop, the GS registers are its own.
    if (!g_fPS2BootInfoValid || g_PS2BootInfo.gs_dispfb == 0 || g_fPS2GsGui)
        return;

    PS2GsWrite64(PS2_GS_DISPFB1, g_PS2BootInfo.gs_dispfb, 0);
    PS2GsWrite64(PS2_GS_DISPLAY1, g_PS2BootInfo.gs_display_lo, g_PS2BootInfo.gs_display_hi);
    PS2GsWrite64(PS2_GS_BGCOLOR, dwColor, 0);
    PS2GsWrite64(PS2_GS_PMODE, PS2_PMODE_TINT, 0);
}


//------------------------------------------------------------------------------
// Called by the kernel with interrupts disabled; only HookInterrupt is
// available from the kernel at this point.
//------------------------------------------------------------------------------
void OEMInit(void)
{
    lpWriteDebugStringFunc(TEXT("PS2CE: OEMInit on the Emotion Engine\r\n"));

    PS2ReadBootInfo();
    PS2ReportHardware();
    PS2InstallInterruptVector();

    // Every Status value the kernel builds starts from BasePSR: keep EIE in it.
    *(volatile DWORD *) PS2_KDATA_BASEPSR |= PS2_STATUS_EIE;

    idleconv = 1;               // idle time is counted in milliseconds
    InitClock();
    HookInterrupt(PS2_HWINT_INTC, (FARPROC) PS2IntcISR);   // hardware interrupt 0 = IP2 = INTC
    PS2TickInit();                                          // EE timer 0: the 1 ms tick

    PS2SetStatusColor(PS2_COLOR_OEMINIT);
    RETAILMSG(1, (TEXT("PS2CE: OEMInit done, %u ms tick from EE timer 0, performance counter %u Hz\r\n"),
                  RESCHED_PERIOD, OEM_CLOCK_FREQ));
}
