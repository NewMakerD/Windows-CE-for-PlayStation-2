//
// oalintr.h - System interrupt IDs defined by the PS2CE OAL.
//
// SYSINTR_FIRMWARE is defined in nkintr.h; the OAL may use the range
// SYSINTR_FIRMWARE .. SYSINTR_MAXIMUM. The only one routed to a driver so far
// is the sound interrupt, which the scheduler tick raises (oalsnd.c).
//
#ifndef __OALINTR_H_
#define __OALINTR_H_

// Reserved for the first PS2 drivers (GS vertical blank, SIF/IOP, pad).
#define SYSINTR_PS2_VBLANK          (SYSINTR_FIRMWARE+0)
#define SYSINTR_PS2_SIF             (SYSINTR_FIRMWARE+1)
// The wave driver (wavedev.dll): every PS2_SND_IRQ_PERIOD_MS while it plays.
#define SYSINTR_PS2_AUDIO           (SYSINTR_FIRMWARE+2)

#endif // __OALINTR_H_
