//
// ps2pad.c - the PlayStation 2 controller as mouse and keyboard.
//
// Launched from HKLM\init after GWES (PLATFORM.REG). About sixty times a
// second it asks the OAL for the controller in port 1 (IOCTL_HAL_PS2_PAD_READ:
// the state rom0:PADMAN writes from the IOP, see ps2pad.h) and feeds GWES:
//
//   left stick (analog mode) or D-pad (digital mode)   pointer
//   Cross       left button             Circle      right button
//   Square      Enter                   Triangle    Esc
//   Start       Start menu (Ctrl+Esc)   Select      Alt+Tab
//   L1 / R1     Shift+Tab / Tab         L2 / R2     Page Up / Page Down
//   D-pad in analog mode                arrow keys
//   L3          on-screen keyboard (SIP) on and off, when released
//   L3+R3       nothing here: the OAL switches the TV between the desktop
//               and the text console (oalpad.c)
//
#include <windows.h>
#include <pkfuncs.h>
#include "ps2pad.h"
#include "ps2ce_boot.h"

#define POLL_MS             16
#define STICK_DEAD          24          // of 128: no movement near the centre
#define STICK_DIVISOR       48          // speed (1/16 pixel per poll) = excess^2 / divisor
#define DPAD_SPEED_START    (2 * 16)    // D-pad pointer speed, 1/16 pixel per poll
#define DPAD_SPEED_MAX      (10 * 16)
#define DPAD_SPEED_STEP     4
#define REPEAT_DELAY_MS     400
#define REPEAT_EVERY_MS     80
#define STALL_REPORT_MS     2000        // no new records from the IOP for this long: log it
#define BUTTON_LOG_CHANGES  16          // button changes logged after start (enough to see the pad work)

#define PAD_DPAD            (PS2PAD_UP | PS2PAD_DOWN | PS2PAD_LEFT | PS2PAD_RIGHT)

typedef struct {
    WORD  wButton;
    BYTE  bKey;
    BYTE  bModifier;                    // held around the key, 0 for none
    BOOL  fRepeat;
    DWORD dwNextRepeat;                 // tick count of the next repeat while held
} PADKEY;

static PADKEY s_Keys[] = {
    { PS2PAD_SQUARE,   VK_RETURN, 0,          TRUE,  0 },
    { PS2PAD_TRIANGLE, VK_ESCAPE, 0,          FALSE, 0 },
    { PS2PAD_START,    VK_ESCAPE, VK_CONTROL, FALSE, 0 },
    { PS2PAD_SELECT,   VK_TAB,    VK_MENU,    FALSE, 0 },
    { PS2PAD_L1,       VK_TAB,    VK_SHIFT,   TRUE,  0 },
    { PS2PAD_R1,       VK_TAB,    0,          TRUE,  0 },
    { PS2PAD_L2,       VK_PRIOR,  0,          TRUE,  0 },
    { PS2PAD_R2,       VK_NEXT,   0,          TRUE,  0 },
};

// The D-pad gives arrow keys only while the left stick moves the pointer.
static PADKEY s_Arrows[] = {
    { PS2PAD_UP,       VK_UP,     0,          TRUE,  0 },
    { PS2PAD_DOWN,     VK_DOWN,   0,          TRUE,  0 },
    { PS2PAD_LEFT,     VK_LEFT,   0,          TRUE,  0 },
    { PS2PAD_RIGHT,    VK_RIGHT,  0,          TRUE,  0 },
};

#define COUNT_OF(a)         (sizeof(a) / sizeof((a)[0]))

// Software input panel (on-screen keyboard), from coredll when the image has one.
typedef struct {
    DWORD cbSize;
    DWORD fdwFlags;
    RECT  rcVisibleDesktop;
    RECT  rcSipRect;
    DWORD dwImDataSize;
    VOID *pvImData;
} PS2SIPINFO;
#define PS2_SIPF_ON         0x00000001
typedef BOOL (WINAPI *PFN_SIPSHOWIM)(DWORD dwFlag);
typedef BOOL (WINAPI *PFN_SIPGETINFO)(PS2SIPINFO *pInfo);

static LONG s_cxScreen;
static LONG s_cyScreen;
static LONG s_x16;                      // pointer position, 1/16 pixel
static LONG s_y16;


static const TCHAR *StateName(BYTE bState)
{
    switch (bState) {
    case PS2PAD_STATE_DISCONN:  return TEXT("disconnected");
    case PS2PAD_STATE_FINDPAD:  return TEXT("looking for a controller");
    case PS2PAD_STATE_FINDCTP1: return TEXT("connected (basic)");
    case PS2PAD_STATE_EXECCMD:  return TEXT("busy");
    case PS2PAD_STATE_STABLE:   return TEXT("connected");
    case PS2PAD_STATE_ERROR:    return TEXT("error");
    default:                    return TEXT("?");
    }
}


static void SendKey(BYTE bKey, BOOL fDown)
{
    keybd_event(bKey, 0, fDown ? 0 : KEYEVENTF_KEYUP, 0);
}


// Press, repeat and release the keys of pKeys for the buttons in wButtons.
static void UpdateKeys(PADKEY *pKeys, int nKeys, WORD wButtons, WORD wPrevious, DWORD dwNow)
{
    PADKEY *pKey;
    BOOL fDown;
    BOOL fWasDown;
    int i;

    for (i = 0; i < nKeys; i++) {
        pKey = &pKeys[i];
        fDown = (wButtons & pKey->wButton) != 0;
        fWasDown = (wPrevious & pKey->wButton) != 0;

        if (fDown && !fWasDown) {
            if (pKey->bModifier != 0)
                SendKey(pKey->bModifier, TRUE);
            SendKey(pKey->bKey, TRUE);
            pKey->dwNextRepeat = dwNow + REPEAT_DELAY_MS;
        } else if (fDown && pKey->fRepeat && (LONG) (dwNow - pKey->dwNextRepeat) >= 0) {
            SendKey(pKey->bKey, TRUE);
            pKey->dwNextRepeat = dwNow + REPEAT_EVERY_MS;
        } else if (!fDown && fWasDown) {
            SendKey(pKey->bKey, FALSE);
            if (pKey->bModifier != 0)
                SendKey(pKey->bModifier, FALSE);
        }
    }
}


static void UpdateMouseButton(WORD wButton, WORD wButtons, WORD wPrevious, DWORD dwDown, DWORD dwUp)
{
    if ((wButtons & wButton) && !(wPrevious & wButton))
        mouse_event(dwDown, 0, 0, 0, 0);
    else if (!(wButtons & wButton) && (wPrevious & wButton))
        mouse_event(dwUp, 0, 0, 0, 0);
}


// Stick value (0x00..0xFF, centre about 0x80) to pointer speed in 1/16 pixel per poll.
static LONG StickSpeed(BYTE bRaw)
{
    LONG lOffset = (LONG) bRaw - 128;
    LONG lExcess = lOffset < 0 ? -lOffset : lOffset;

    if (lExcess <= STICK_DEAD)
        return 0;
    lExcess -= STICK_DEAD;
    lExcess = lExcess * lExcess / STICK_DIVISOR + 4;
    return lOffset < 0 ? -lExcess : lExcess;
}


static void MovePointerBy(LONG dx16, LONG dy16)
{
    LONG xMax = (s_cxScreen - 1) * 16;
    LONG yMax = (s_cyScreen - 1) * 16;

    s_x16 += dx16;
    s_y16 += dy16;
    if (s_x16 < 0)
        s_x16 = 0;
    if (s_x16 > xMax)
        s_x16 = xMax;
    if (s_y16 < 0)
        s_y16 = 0;
    if (s_y16 > yMax)
        s_y16 = yMax;

    // Absolute coordinates are normalised to 0..65535 across the screen.
    mouse_event(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE,
                (DWORD) ((s_x16 / 16) * 65535 / (s_cxScreen - 1)),
                (DWORD) ((s_y16 / 16) * 65535 / (s_cyScreen - 1)), 0, 0);
}


static void ToggleSip(void)
{
    HMODULE hCoredll = GetModuleHandle(TEXT("coredll.dll"));
    PFN_SIPSHOWIM pfnShow;
    PFN_SIPGETINFO pfnGetInfo;
    PS2SIPINFO info;

    if (hCoredll == NULL)
        return;
    pfnShow = (PFN_SIPSHOWIM) GetProcAddress(hCoredll, TEXT("SipShowIM"));
    pfnGetInfo = (PFN_SIPGETINFO) GetProcAddress(hCoredll, TEXT("SipGetInfo"));
    if (pfnShow == NULL || pfnGetInfo == NULL)
        return;

    memset(&info, 0, sizeof(info));
    info.cbSize = sizeof(info);
    if (pfnGetInfo(&info))
        pfnShow((info.fdwFlags & PS2_SIPF_ON) ? 0 : PS2_SIPF_ON);
}


int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPTSTR pszCmdLine, int nCmdShow)
{
    PS2PAD_STATE pad;
    WORD wButtons;
    WORD wPrevious = 0;
    WORD wArrows;
    WORD wArrowsPrevious = 0;
    BYTE bMode;
    BYTE bLastState = 0xFF;
    BYTE bLastMode = 0;
    BOOL fConnected;
    BOOL fAnalog;
    LONG lDpadSpeed = DPAD_SPEED_START;
    LONG dx16;
    LONG dy16;
    DWORD dwNow;
    DWORD dwLastFrame = 0;
    DWORD dwFrameTime;
    BOOL fStallReported = FALSE;
    BOOL fL3WithR3 = FALSE;
    DWORD dwButtonLogs = 0;
    WORD wIgnore = 0;                   // held when ps2pad started: ignored until released

    if (!KernelIoControl(IOCTL_HAL_PS2_PAD_READ, NULL, 0, &pad, sizeof(pad), NULL)) {
        RETAILMSG(1, (TEXT("ps2pad: the loader opened no controller port, exiting\r\n")));
        return 0;
    }

    s_cxScreen = GetSystemMetrics(SM_CXSCREEN);
    s_cyScreen = GetSystemMetrics(SM_CYSCREEN);
    if (s_cxScreen < 2 || s_cyScreen < 2) {
        RETAILMSG(1, (TEXT("ps2pad: no screen, exiting\r\n")));
        return 0;
    }
    s_x16 = s_cxScreen / 2 * 16;
    s_y16 = s_cyScreen / 2 * 16;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    RETAILMSG(1, (TEXT("ps2pad: controller in port 1 as mouse and keyboard, screen %d x %d%s\r\n"),
                  s_cxScreen, s_cyScreen,
                  (pad.dwFlags & PS2CE_PAD_ANALOG_LOCKED) ? TEXT(", analog mode locked by ceboot") : TEXT("")));

    // Buttons already held now - SELECT, which keeps the text console on the
    // TV at start, for one - do nothing until they come up again.
    if ((pad.bState == PS2PAD_STATE_STABLE || pad.bState == PS2PAD_STATE_FINDCTP1) && pad.dwLength >= 4)
        wIgnore = (WORD) ~(pad.bData[2] | (pad.bData[3] << 8));

    dwFrameTime = GetTickCount();
    for (;;) {
        Sleep(POLL_MS);
        dwNow = GetTickCount();
        if (!KernelIoControl(IOCTL_HAL_PS2_PAD_READ, NULL, 0, &pad, sizeof(pad), NULL))
            continue;

        // Records keep coming while PADMAN runs on the IOP.
        if (pad.dwFrame != dwLastFrame) {
            dwLastFrame = pad.dwFrame;
            dwFrameTime = dwNow;
            if (fStallReported) {
                fStallReported = FALSE;
                RETAILMSG(1, (TEXT("ps2pad: records from the IOP again (frame %u)\r\n"), pad.dwFrame));
            }
        } else if (!fStallReported && dwNow - dwFrameTime > STALL_REPORT_MS) {
            fStallReported = TRUE;
            RETAILMSG(1, (TEXT("ps2pad: no new records from the IOP for %u ms (frame %u, SIF0 restarts %u)\r\n"),
                          dwNow - dwFrameTime, pad.dwFrame, pad.dwSif0Restarts));
        }

        fConnected = (pad.bState == PS2PAD_STATE_STABLE || pad.bState == PS2PAD_STATE_FINDCTP1) &&
                     pad.dwLength >= 4;
        bMode = fConnected ? pad.bData[1] : 0;
        if (pad.bState != bLastState || bMode != bLastMode) {
            RETAILMSG(1, (TEXT("ps2pad: port 1 %s, mode %02X, frame %u\r\n"),
                          StateName(pad.bState), bMode, pad.dwFrame));
            bLastState = pad.bState;
            bLastMode = bMode;
        }

        // Without a controller every button counts as released.
        wButtons = 0;
        if (fConnected)
            wButtons = (WORD) ~(pad.bData[2] | (pad.bData[3] << 8));
        wIgnore &= wButtons;
        wButtons &= (WORD) ~wIgnore;
        fAnalog = fConnected && PS2PAD_MODE_TYPE(bMode) == PS2PAD_TYPE_DUALSHOCK && pad.dwLength >= 8;
        if (wButtons != wPrevious && dwButtonLogs < BUTTON_LOG_CHANGES) {
            dwButtonLogs++;
            RETAILMSG(1, (TEXT("ps2pad: buttons %04X%s\r\n"), wButtons,
                          dwButtonLogs == BUTTON_LOG_CHANGES ? TEXT(" (no more button logs)") : TEXT("")));
        }

        // Pointer.
        dx16 = 0;
        dy16 = 0;
        if (fAnalog) {
            dx16 = StickSpeed(pad.bData[PS2PAD_LEFT_X]);
            dy16 = StickSpeed(pad.bData[PS2PAD_LEFT_Y]);
        } else if (wButtons & PAD_DPAD) {
            if (wButtons & PS2PAD_LEFT)
                dx16 = -lDpadSpeed;
            if (wButtons & PS2PAD_RIGHT)
                dx16 = lDpadSpeed;
            if (wButtons & PS2PAD_UP)
                dy16 = -lDpadSpeed;
            if (wButtons & PS2PAD_DOWN)
                dy16 = lDpadSpeed;
            if (lDpadSpeed < DPAD_SPEED_MAX)
                lDpadSpeed += DPAD_SPEED_STEP;
        }
        if (!(wButtons & PAD_DPAD))
            lDpadSpeed = DPAD_SPEED_START;
        if (dx16 != 0 || dy16 != 0)
            MovePointerBy(dx16, dy16);

        // Buttons.
        UpdateMouseButton(PS2PAD_CROSS, wButtons, wPrevious, MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP);
        UpdateMouseButton(PS2PAD_CIRCLE, wButtons, wPrevious, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP);
        UpdateKeys(s_Keys, COUNT_OF(s_Keys), wButtons, wPrevious, dwNow);
        wArrows = fAnalog ? (WORD) (wButtons & PAD_DPAD) : 0;
        UpdateKeys(s_Arrows, COUNT_OF(s_Arrows), wArrows, wArrowsPrevious, dwNow);
        wArrowsPrevious = wArrows;

        // L3 on its own toggles the keyboard when it comes up again; pressed
        // together with R3 it belongs to the OAL's console switch.
        if (wButtons & PS2PAD_L3) {
            if (wButtons & PS2PAD_R3)
                fL3WithR3 = TRUE;
        } else if (wPrevious & PS2PAD_L3) {
            if (!fL3WithR3)
                ToggleSip();
            fL3WithR3 = FALSE;
        }

        wPrevious = wButtons;
    }
    return 0;
}
