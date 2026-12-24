//
// ps2gs.h - the interface between the PS2CE display driver (ddi_ps2.dll) and
// the OAL (oalgs.c). The driver draws into a frame buffer in main RAM; the
// OAL owns the GS and uploads the frame over GIF DMA on request.
//
#ifndef __PS2GS_H_
#define __PS2GS_H_

// KernelIoControl codes (OEM range of FILE_DEVICE_HAL).
#define PS2GS_IOCTL(n)              CTL_CODE(FILE_DEVICE_HAL, 2080 + (n), METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_HAL_PS2_GS_INFO       PS2GS_IOCTL(0)  // out: PS2GS_INFO
#define IOCTL_HAL_PS2_GS_SETMODE    PS2GS_IOCTL(1)  // in:  PS2GS_MODE
#define IOCTL_HAL_PS2_GS_PRESENT    PS2GS_IOCTL(2)  // in:  PS2GS_PRESENT
#define IOCTL_HAL_PS2_GS_CURSOR     PS2GS_IOCTL(3)  // in:  PS2GS_CURSOR

// The frame the driver draws is RGB565, the 16-bit layout GDI and GPE handle
// everywhere (as on CEPC). The GS shows PSMCT16 (A1 B5 G5 R5, red in the low
// bits), so the OAL converts each band on its way to the GS.
#define PS2GS_RED_MASK              0xF800
#define PS2GS_GREEN_MASK            0x07E0
#define PS2GS_BLUE_MASK             0x001F

typedef struct {
    DWORD dwFramePhys;              // physical address of the frame buffer RAM (16-byte aligned)
    DWORD dwFrameSize;              // its size in bytes
    DWORD dwVideoMode;              // PS2CE_VIDEO_NTSC or PS2CE_VIDEO_PAL
    DWORD dwWidth;                  // the screen for this TV system: 640 x 512 (PAL)
    DWORD dwHeight;                 // or 640 x 448 (NTSC), the whole visible picture
} PS2GS_INFO;

typedef struct {
    DWORD dwWidth;                  // pixels, multiple of 64
    DWORD dwHeight;                 // lines
    DWORD dwFlags;                  // PS2GS_MODE_*
} PS2GS_MODE;

// Mix each line with the next on the TV (both GS read circuits), against the
// interlace flicker of one-pixel lines; a little softer vertically.
#define PS2GS_MODE_FLICKER_FILTER   0x00000001

typedef struct {
    DWORD dwFramePhys;              // frame to show, RGB565, dwWidth * 2 bytes per line
    DWORD dwTop;                    // first line to upload
    DWORD dwBottom;                 // last line + 1
    LONG  xCursor;                  // top left corner of the pointer image on the screen
    LONG  yCursor;
    DWORD fCursor;                  // nonzero: lay the pointer (PS2GS_CURSOR) over these lines
} PS2GS_PRESENT;

// The mouse pointer. It is never drawn into the frame: the OAL lays it over
// the lines it uploads, so the driver only has to upload the lines under the
// old and the new position when it moves. Per pixel, as for Windows cursors:
// screen = (screen AND wAnd) XOR wXor, in GS colours (PSMCT16).
#define PS2GS_CURSOR_MAX            32

typedef struct {
    DWORD dwWidth;                  // 1..PS2GS_CURSOR_MAX
    DWORD dwHeight;
    WORD  wAnd[PS2GS_CURSOR_MAX * PS2GS_CURSOR_MAX];   // 0xFFFF keeps the screen pixel, 0 clears it
    WORD  wXor[PS2GS_CURSOR_MAX * PS2GS_CURSOR_MAX];   // then XORed in: 0x7FFF white, 0 nothing
} PS2GS_CURSOR;

#endif // __PS2GS_H_
