/*
 * PS2CE sound: the contract between ps2snd.irx on the IOP (iop/ps2snd) and
 * the Windows CE kernel on the EE (bsp/PS2/KERNEL/HAL/oalsnd.c).
 *
 * Windows CE has no SIF RPC, and this needs none: both sides only move
 * memory with SIF DMA.
 *
 *   EE -> IOP (SIF1, EE DMA channel 6 in normal mode): PCM into the ring,
 *       then the control block with the new write count, in one transfer
 *       of [IOP tag][data] parts. The IOP's DMA stores each part at the
 *       address in its tag; the control block comes last, so the IOP never
 *       sees a write count ahead of its data. The tags carry neither the
 *       interrupt nor the end bit, so the IOP's SIF1 channel stays armed and
 *       SIFCMD on the IOP never sees these transfers.
 *   IOP -> EE (SIF0, EE DMA channel 5 in destination chain mode): the status
 *       record after every block the SPU2 takes, into a fixed page of EE RAM
 *       (PS2CE_SND_AREA_PHYS, ps2ce_boot.h), as PADMAN sends the controller.
 *
 * The ring holds 48 kHz 16-bit stereo PCM, left/right interleaved, little
 * endian: the sample format of a WAVE file. Counts are bytes since the
 * module started, modulo 2^32; the ring position is count & (ring_size - 1).
 * The EE writes whole quadwords only (PS2SND_ALIGN), so its count and every
 * position it writes to stay 16-byte aligned.
 *
 * Every field is 32 bits wide, so GCC (IOP) and the Microsoft compiler
 * (Windows CE) lay the structures out the same way.
 */

#ifndef PS2SND_PROTO_H
#define PS2SND_PROTO_H

#define PS2SND_MAGIC            0x444E5350u /* "PSND" in memory */
#define PS2SND_VERSION          1u
#define PS2SND_RATE             48000u
#define PS2SND_FRAME_BYTES      4u          /* 16-bit stereo */
#define PS2SND_BLOCK_FRAMES     512u        /* half of the SPU2's auto-DMA buffer: 10.7 ms */
#define PS2SND_BLOCK_BYTES      (PS2SND_BLOCK_FRAMES * PS2SND_FRAME_BYTES)
#define PS2SND_ALIGN            16u         /* SIF DMA moves 16-byte quadwords */
#define PS2SND_VOLUME_MAX       0x3FFFu     /* SPU2 input volume */

/* IOP DMA tag at the head of every part of an EE -> IOP transfer (16 bytes):
   word 0 the IOP address (bits 0-23), bit 30 interrupt the IOP, bit 31 end
   of the transfer; word 1 the number of 32-bit words that follow; words 2-3
   zero. */
#define PS2SND_IOP_ADDR_MASK    0x00FFFFFFu

/* struct ps2snd_ctrl.flags */
#define PS2SND_CTRL_PAUSE       0x00000001u /* play silence, keep what the ring holds */

/* In IOP RAM. Only the EE writes it (SIF1), always all eight words. */
struct ps2snd_ctrl
{
    unsigned int write_count;   /* bytes the EE has put into the ring */
    unsigned int flags;         /* PS2SND_CTRL_* */
    unsigned int volume;        /* SPU2 core 1 input volume, 0..PS2SND_VOLUME_MAX */
    unsigned int flush_seq;     /* changed by the EE: drop the ring up to flush_count */
    unsigned int flush_count;   /* the EE's write count when it asked for the flush */
    unsigned int reserved[3];
};

/* struct ps2snd_status.flags */
#define PS2SND_STATUS_RUNNING   0x00000001u /* the SPU2 plays the ring */
#define PS2SND_STATUS_PAUSED    0x00000002u /* the EE asked for a pause */
#define PS2SND_STATUS_ERROR     0x80000000u /* libsd failed: see error */

/* ps2snd_status.error */
#define PS2SND_ERROR_NONE       0u
#define PS2SND_ERROR_SEMA       1u          /* CreateSema failed */
#define PS2SND_ERROR_SDINIT     2u          /* sceSdInit failed */
#define PS2SND_ERROR_BLOCKTRANS 3u          /* sceSdBlockTrans failed */
#define PS2SND_ERROR_THREAD     4u          /* the play thread did not start */

/* In EE RAM at the address given to the module. Only the IOP writes it
   (SIF0), 64 bytes at a time. */
struct ps2snd_status
{
    unsigned int magic;         /* PS2SND_MAGIC */
    unsigned int version;       /* PS2SND_VERSION */
    unsigned int sequence;      /* +1 for every record sent */
    unsigned int flags;         /* PS2SND_STATUS_* */
    unsigned int ring_addr;     /* IOP address of the ring */
    unsigned int ring_size;     /* bytes, a power of two */
    unsigned int ctrl_addr;     /* IOP address of struct ps2snd_ctrl */
    unsigned int rate;          /* PS2SND_RATE */
    unsigned int read_count;    /* bytes the IOP has taken from the ring */
    unsigned int write_count;   /* the EE's count as the IOP last read it */
    unsigned int underruns;     /* blocks that found some data, but less than a block */
    unsigned int blocks;        /* blocks handed to the SPU2 since the start */
    unsigned int flush_seq;     /* the last flush the IOP carried out */
    unsigned int error;         /* PS2SND_ERROR_* */
    unsigned int silent_blocks; /* blocks that found no data at all */
    unsigned int sequence_end;  /* = sequence, written last: differs in a torn read */
};

#endif /* PS2SND_PROTO_H */
