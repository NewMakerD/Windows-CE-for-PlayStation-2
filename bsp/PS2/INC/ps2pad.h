//
// ps2pad.h - the controller in port 1 for applications (ps2pad.exe): the OAL
// returns the latest state rom0:PADMAN wrote over SIF DMA (oalpad.c).
//
#ifndef __PS2PAD_H_
#define __PS2PAD_H_

// KernelIoControl code (OEM range of FILE_DEVICE_HAL, next to ps2gs.h).
#define IOCTL_HAL_PS2_PAD_READ      CTL_CODE(FILE_DEVICE_HAL, 2096, METHOD_BUFFERED, FILE_ANY_ACCESS)

// PADMAN's state of the port (libpad PAD_STATE_*).
#define PS2PAD_STATE_DISCONN        0
#define PS2PAD_STATE_FINDPAD        1
#define PS2PAD_STATE_FINDCTP1       2
#define PS2PAD_STATE_EXECCMD        5
#define PS2PAD_STATE_STABLE         6
#define PS2PAD_STATE_ERROR          7

// bData[1], the controller's mode: high nibble type, low nibble halfwords of data.
#define PS2PAD_MODE_DIGITAL         0x41
#define PS2PAD_MODE_ANALOG          0x73
#define PS2PAD_MODE_PRESSURE        0x79
#define PS2PAD_MODE_TYPE(m)         ((m) >> 4)
#define PS2PAD_TYPE_DUALSHOCK       7

// Buttons: ~(bData[2] | bData[3] << 8), a set bit is a pressed button (libpad PAD_*).
#define PS2PAD_SELECT               0x0001
#define PS2PAD_L3                   0x0002
#define PS2PAD_R3                   0x0004
#define PS2PAD_START                0x0008
#define PS2PAD_UP                   0x0010
#define PS2PAD_RIGHT                0x0020
#define PS2PAD_DOWN                 0x0040
#define PS2PAD_LEFT                 0x0080
#define PS2PAD_L2                   0x0100
#define PS2PAD_R2                   0x0200
#define PS2PAD_L1                   0x0400
#define PS2PAD_R1                   0x0800
#define PS2PAD_TRIANGLE             0x1000
#define PS2PAD_CIRCLE               0x2000
#define PS2PAD_CROSS                0x4000
#define PS2PAD_SQUARE               0x8000

// Sticks in analog mode: bData[4..7] = right X, right Y, left X, left Y;
// 0x00 left/up, 0xFF right/down, about 0x80 at rest.
#define PS2PAD_RIGHT_X              4
#define PS2PAD_RIGHT_Y              5
#define PS2PAD_LEFT_X               6
#define PS2PAD_LEFT_Y               7

#define PS2PAD_DATA_MAX             32

typedef struct {
    DWORD dwFlags;                  // PS2CE_PAD_* from ceboot (ps2ce_boot.h); 0 = no controller support
    DWORD dwFrame;                  // PADMAN's frame counter of this record
    DWORD dwLength;                 // valid bytes in bData
    DWORD dwSif0Restarts;           // times the OAL restarted the IOP -> EE DMA channel
    BYTE  bState;                   // PS2PAD_STATE_*
    BYTE  bReqState;                // 0 complete, 1 failed, 2 busy
    BYTE  bReserved[2];
    BYTE  bData[PS2PAD_DATA_MAX];   // the controller's reply, see above
} PS2PAD_STATE;

#endif // __PS2PAD_H_
