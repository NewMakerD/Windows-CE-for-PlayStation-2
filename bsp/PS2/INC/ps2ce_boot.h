/*
 * PS2CE boot protocol: the contract between the loader (ceboot.elf) and the
 * kernel it starts (the test kernel today, the Windows CE OAL later).
 *
 * State on entry to the kernel:
 *   - CPU in kernel mode, interrupts disabled (Status.IE / Status.EIE clear)
 *   - D-cache written back, I-cache invalidated
 *   - INTC and DMAC interrupt masks cleared, pending status acknowledged
 *   - the BIOS kernel is no longer called; its TLB entries are still loaded
 *   - GS left in the loader's video mode (debug screen on read circuit 2)
 *   - a0 = PS2CE_BOOT_MAGIC
 *   - a1 = KSEG1 (uncached) pointer to struct ps2ce_boot_info
 *
 * The boot info lives in a fixed page below the loader. The kernel must copy
 * what it needs before it reuses that memory.
 *
 * Every field is 32 bits wide so the layout is identical for GCC and for the
 * Microsoft MIPS compiler used by Platform Builder.
 *
 * Versions only append fields; `size` tells the kernel which ones are there.
 *   1: ceboot 0.1
 *   2: ceboot 0.2, adds console_row
 *   3: ceboot 0.3, adds the controller (pad_area, pad_flags)
 *   4: ceboot 0.5, adds sound (snd_area, snd_flags)
 */

#ifndef PS2CE_BOOT_H
#define PS2CE_BOOT_H

#define PS2CE_BOOT_MAGIC        0x45433250u /* "P2CE" in memory */
#define PS2CE_BOOT_INFO_VERSION 4u

/* Physical page that receives the boot info (between the BIOS kernel and the loader). */
#define PS2CE_BOOT_INFO_PHYS    0x000FF000u
#define PS2CE_BOOT_INFO_KSEG1   (0xA0000000u | PS2CE_BOOT_INFO_PHYS)

/* The controller in port 1: the loader starts rom0:PADMAN on the IOP, which
   keeps writing the pad's state into this area over SIF DMA (channel 5), also
   after the kernel took over - the IOP runs on its own. Two 64-byte records
   in rom0:PADMAN's layout, written in turn; the one with the higher frame
   counter is the newer:
     +0x00 frame (32 bits)   +0x04 state   +0x05 request state
     +0x08 data[32]: the controller's reply - [1] mode (0x41 digital,
           0x73 analog), [2..3] buttons (bit clear = pressed), [4..7] sticks
           right X, right Y, left X, left Y (0x80 = centre)
     +0x28 length of data (32 bits)
   The page is below the kernel's start-up stack; the kernel never uses it. */
#define PS2CE_PAD_AREA_PHYS     0x000FD000u
#define PS2CE_PAD_AREA_SIZE     0x00000100u
#define PS2CE_PAD_RECORD_SIZE   0x00000040u

/* pad_flags */
#define PS2CE_PAD_OPEN          0x00000001u /* port 1 is open, records arrive */
#define PS2CE_PAD_ANALOG_LOCKED 0x00000002u /* the loader set DualShock mode and locked it */

/* Sound: the loader starts rom0:LIBSD and its own ps2snd.irx on the IOP. The
   module plays 48 kHz 16-bit stereo PCM from a ring in IOP RAM through SPU2
   core 1 and keeps writing its status record into this area over SIF DMA
   (channel 5), as PADMAN does for the controller; the kernel writes the PCM
   into the ring over SIF DMA channel 6. The protocol: ps2snd_proto.h.
   The page is below the controller records; the kernel never uses it. */
#define PS2CE_SND_AREA_PHYS     0x000FC000u
#define PS2CE_SND_AREA_SIZE     0x00000100u

/* snd_flags */
#define PS2CE_SND_LOADED        0x00000001u /* ps2snd.irx runs; its records arrive in snd_area */
#define PS2CE_SND_REPORTED      0x00000002u /* its first record arrived before the kernel started */

#define PS2CE_RAM_SIZE          0x02000000u /* 32 MB of EE main RAM */

#define PS2CE_VIDEO_NTSC        0u
#define PS2CE_VIDEO_PAL         1u

#define PS2CE_BOOT_PATH_MAX     128

struct ps2ce_boot_info
{
    unsigned int magic;          /* PS2CE_BOOT_MAGIC */
    unsigned int version;        /* PS2CE_BOOT_INFO_VERSION */
    unsigned int size;           /* sizeof(struct ps2ce_boot_info) */
    unsigned int loader_version; /* 0xMMmm: major in the high byte */
    unsigned int video_mode;     /* PS2CE_VIDEO_NTSC or PS2CE_VIDEO_PAL */
    unsigned int ram_size;       /* bytes of EE main RAM */
    unsigned int image_start;    /* lowest KSEG0 address loaded from NK.BIN */
    unsigned int image_end;      /* highest KSEG0 address loaded + 1 */
    unsigned int entry;          /* entry point from NK.BIN */
    unsigned int record_count;   /* number of data records loaded */
    unsigned int gs_dispfb;      /* DISPFB value of the loader's screen */
    unsigned int gs_display_lo;  /* DISPLAY value, low word */
    unsigned int gs_display_hi;  /* DISPLAY value, high word */
    char boot_path[PS2CE_BOOT_PATH_MAX]; /* where NK.BIN was read from */
    /* Version 2 */
    unsigned int console_row;    /* first free 8-pixel text row of the loader's screen */
    /* Version 3 */
    unsigned int pad_area;       /* physical address of the controller records, 0 = none */
    unsigned int pad_flags;      /* PS2CE_PAD_* */
    /* Version 4 */
    unsigned int snd_area;       /* physical address of the sound status record, 0 = no sound */
    unsigned int snd_flags;      /* PS2CE_SND_* */
};

#endif /* PS2CE_BOOT_H */
