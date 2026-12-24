//
// ps2snd.h - sound for the wave driver (wavedev.dll) and applications: the
// OAL (oalsnd.c) writes PCM into the ring of ps2snd.irx on the IOP, which
// plays it through SPU2 core 1 (ps2snd_proto.h).
//
#ifndef __PS2SND_H_
#define __PS2SND_H_

// KernelIoControl codes (OEM range of FILE_DEVICE_HAL, after ps2pad.h).
#define PS2SND_IOCTL(n)             CTL_CODE(FILE_DEVICE_HAL, 2112 + (n), METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_HAL_PS2_SND_INFO      PS2SND_IOCTL(0)     // out: PS2SND_INFO
#define IOCTL_HAL_PS2_SND_WRITE     PS2SND_IOCTL(1)     // in: PCM; out: DWORD bytes taken
#define IOCTL_HAL_PS2_SND_CONTROL   PS2SND_IOCTL(2)     // in: PS2SND_CONTROL

// The one format the IOP plays: 48 kHz, 16-bit, stereo, left/right
// interleaved. WRITE takes whole frames (4 bytes) and as many as fit.
#define PS2SND_OUT_RATE             48000
#define PS2SND_OUT_FRAME_BYTES      4
#define PS2SND_OUT_VOLUME_MAX       0x3FFF

// PS2SND_INFO.dwFlags
#define PS2SND_INFO_AVAILABLE       0x00000001  // ps2snd.irx reports; WRITE works
#define PS2SND_INFO_PAUSED          0x00000002  // PS2SND_CMD_PAUSE is in force
#define PS2SND_INFO_IRQ             0x00000004  // the sound interrupt is raised
#define PS2SND_INFO_ERROR           0x80000000  // the IOP module failed (dwError) or SIF1 stopped

typedef struct {
    DWORD dwFlags;                  // PS2SND_INFO_*
    DWORD dwRate;                   // PS2SND_OUT_RATE
    DWORD dwRingSize;               // bytes in the IOP's ring
    DWORD dwQueued;                 // bytes written and not played yet
    DWORD dwFree;                   // bytes WRITE takes now
    DWORD dwWritten;                // bytes written since start (modulo 2^32)
    DWORD dwPlayed;                 // bytes the IOP has played (modulo 2^32)
    DWORD dwUnderruns;              // IOP blocks of 512 frames that ran short
    DWORD dwSilentBlocks;           // IOP blocks with nothing to play
    DWORD dwBlocks;                 // IOP blocks since the start
    DWORD dwSequence;               // status records from the IOP
    DWORD dwError;                  // error code from the IOP (ps2snd_proto.h)
    DWORD dwDmaTimeouts;            // SIF1 transfers that could not start
    DWORD dwInterrupts;             // sound interrupts raised
} PS2SND_INFO;

// PS2SND_CONTROL.dwCommand
#define PS2SND_CMD_IRQ_ON           1   // raise SYSINTR_PS2_AUDIO every dwValue ms (0: PS2_SND_IRQ_PERIOD_MS)
#define PS2SND_CMD_IRQ_OFF          2
#define PS2SND_CMD_PAUSE            3   // the IOP plays silence and keeps the ring
#define PS2SND_CMD_RESUME           4
#define PS2SND_CMD_FLUSH            5   // drop what the ring holds
#define PS2SND_CMD_VOLUME           6   // dwValue 0..PS2SND_OUT_VOLUME_MAX: SPU2 input volume

typedef struct {
    DWORD dwCommand;                // PS2SND_CMD_*
    DWORD dwValue;
} PS2SND_CONTROL;

#endif // __PS2SND_H_
