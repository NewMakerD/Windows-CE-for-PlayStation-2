/*
 * ps2snd - sound for Windows CE on the PlayStation 2 (IOP module).
 *
 * ceboot loads rom0:LIBSD and this module before it starts the kernel.
 * Windows CE cannot call the IOP - it has no SIF RPC - and does not need to:
 * the kernel writes 48 kHz 16-bit stereo PCM straight into the ring below
 * over SIF DMA, then its new write count into the control block
 * (ps2snd_proto.h).
 *
 * SPU2 core 1 plays a 4 KB buffer in a loop through its auto-DMA input, the
 * way audsrv does it. Each time it has played one half (512 frames, 10.7 ms)
 * the transfer interrupt wakes the play thread, which moves the next 512
 * frames from the ring into that half - split into the SPU2's blocks of 256
 * left and 256 right samples - and sends the status record to EE RAM, where
 * the read count tells the kernel how much room the ring has. With nothing
 * in the ring the SPU2 plays silence.
 *
 * Module argument: the EE physical address of the status record, e.g.
 *   ps2snd.irx 0x000FC000
 */

#include "irx_imports.h"
#include "ps2snd_proto.h"

#define MODNAME "ps2snd"
IRX_ID(MODNAME, 1, 0);

#define RING_SIZE        0x10000                /* 64 KB: 16384 frames, 341 ms */
#define SPU_CORE         1                      /* core 1 and its auto-DMA input, as audsrv */
#define SPU_HALF_BYTES   PS2SND_BLOCK_BYTES     /* 2048: L 256, R 256, L 256, R 256 samples */
#define SPU_BUFFER_BYTES (2 * SPU_HALF_BYTES)
#define SPU_SUB_SAMPLES  256                    /* samples in one SPU2 block of one channel */
#define PLAY_PRIORITY    39                     /* audsrv's play thread */
#define PLAY_STACK       0x800

static unsigned char g_ring[RING_SIZE] __attribute__((aligned(64)));
static unsigned char g_spu_buffer[SPU_BUFFER_BYTES] __attribute__((aligned(64)));
/* Written by the EE's DMA behind the compiler's back. */
static volatile struct ps2snd_ctrl g_ctrl __attribute__((aligned(16)));
/* Two status records take turns: the one a transfer still reads stays as it is. */
static struct ps2snd_status g_status[2] __attribute__((aligned(16)));
static int g_status_transfer[2];
static int g_status_next;

static u32 g_ee_status;                         /* EE physical address of the record, 0 = none */
static int g_transfer_sema = -1;
static u32 g_flags;
static u32 g_error;
static u32 g_read_count;
static u32 g_seen_write_count;
static u32 g_sequence;
static u32 g_blocks;
static u32 g_underruns;
static u32 g_silent_blocks;
static u32 g_flush_seq;
static u32 g_volume;

/* "0x000FC000" or "000FC000": the module argument. */
static u32 parse_hex(const char *text)
{
    u32 value = 0;

    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
        text += 2;
    for (; *text != '\0'; text++) {
        char c = *text;

        if (c >= '0' && c <= '9')
            value = (value << 4) | (u32)(c - '0');
        else if (c >= 'a' && c <= 'f')
            value = (value << 4) | (u32)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            value = (value << 4) | (u32)(c - 'A' + 10);
        else
            break;
    }
    return value;
}

/* SPU2 transfer interrupt: one half of the buffer has been played. */
static int transfer_done(void *arg)
{
    (void)arg;
    iSignalSema(g_transfer_sema);
    return 1;
}

/* Only core 1's auto-DMA input reaches the outputs, at the given volume
   (audsrv's update_volume). */
static void set_volume(u32 volume)
{
    sceSdSetParam(1 | SD_PARAM_AVOLL, 0x7FFF);
    sceSdSetParam(1 | SD_PARAM_AVOLR, 0x7FFF);
    sceSdSetParam(0 | SD_PARAM_BVOLL, 0);
    sceSdSetParam(0 | SD_PARAM_BVOLR, 0);
    sceSdSetParam(1 | SD_PARAM_BVOLL, (u16)volume);
    sceSdSetParam(1 | SD_PARAM_BVOLR, (u16)volume);
    sceSdSetParam(0 | SD_PARAM_MVOLL, 0);
    sceSdSetParam(0 | SD_PARAM_MVOLR, 0);
    sceSdSetParam(1 | SD_PARAM_MVOLL, PS2SND_VOLUME_MAX);
    sceSdSetParam(1 | SD_PARAM_MVOLR, PS2SND_VOLUME_MAX);
}

static void update_volume(void)
{
    u32 volume = g_ctrl.volume;

    if (volume > PS2SND_VOLUME_MAX)
        volume = PS2SND_VOLUME_MAX;
    if (volume != g_volume) {
        g_volume = volume;
        set_volume(volume);
    }
}

/* The status record to EE RAM over SIF0. Skipped while the record from the
   same slot is still queued: the next block sends a newer one anyway. */
static void send_status(void)
{
    SifDmaTransfer_t transfer;
    struct ps2snd_status *status;
    int slot = g_status_next;
    int state;
    int id;

    if (g_ee_status == 0)
        return;
    if (g_status_transfer[slot] != 0 && sceSifDmaStat(g_status_transfer[slot]) >= 0)
        return;

    status = &g_status[slot];
    g_sequence++;
    status->magic = PS2SND_MAGIC;
    status->version = PS2SND_VERSION;
    status->sequence = g_sequence;
    status->flags = g_flags;
    status->ring_addr = (u32)g_ring;
    status->ring_size = RING_SIZE;
    status->ctrl_addr = (u32)&g_ctrl;
    status->rate = PS2SND_RATE;
    status->read_count = g_read_count;
    status->write_count = g_seen_write_count;
    status->underruns = g_underruns;
    status->blocks = g_blocks;
    status->flush_seq = g_flush_seq;
    status->error = g_error;
    status->silent_blocks = g_silent_blocks;
    status->sequence_end = g_sequence;

    transfer.src = status;
    transfer.dest = (void *)g_ee_status;
    transfer.size = sizeof(*status);
    transfer.attr = 0;              /* no EE interrupt: the EE's channel keeps receiving */

    CpuSuspendIntr(&state);
    id = sceSifSetDma(&transfer, 1);
    CpuResumeIntr(state);

    g_status_transfer[slot] = id;   /* 0: the queue was full and the slot stays free */
    g_status_next = slot ^ 1;
}

/* The next 512 frames from the ring into one half of the SPU2 buffer, laid
   out as the SPU2 reads it: 256 left samples, 256 right, 256 left, 256 right.
   A short ring plays what it has, then silence. */
static void fill_half(int half)
{
    s16 *out = (s16 *)(g_spu_buffer + half * SPU_HALF_BYTES);
    u32 write_count = g_ctrl.write_count;
    u32 flags = g_ctrl.flags;
    u32 flush_seq = g_ctrl.flush_seq;
    u32 flush_count = g_ctrl.flush_count;
    u32 available;
    u32 frames;
    u32 i;

    g_seen_write_count = write_count;
    if (flush_seq != g_flush_seq) {
        /* Drop what was written before the flush; data written after it,
           which may have arrived with the same control block, stays. */
        g_flush_seq = flush_seq;
        if (flush_count - g_read_count <= write_count - g_read_count)
            g_read_count = flush_count;
    }

    available = write_count - g_read_count;
    if (available > RING_SIZE) {
        /* Not a count this module can follow: drop it and start from there. */
        g_read_count = write_count;
        available = 0;
    }

    if (flags & PS2SND_CTRL_PAUSE) {
        g_flags |= PS2SND_STATUS_PAUSED;
        frames = 0;
    } else {
        g_flags &= ~PS2SND_STATUS_PAUSED;
        frames = available / PS2SND_FRAME_BYTES;
        if (frames > PS2SND_BLOCK_FRAMES)
            frames = PS2SND_BLOCK_FRAMES;
        if (frames == 0)
            g_silent_blocks++;
        else if (frames < PS2SND_BLOCK_FRAMES)
            g_underruns++;
    }

    for (i = 0; i < PS2SND_BLOCK_FRAMES; i++) {
        u32 sub = i / SPU_SUB_SAMPLES;
        u32 index = i % SPU_SUB_SAMPLES;
        s16 left = 0;
        s16 right = 0;

        if (i < frames) {
            const s16 *frame =
                (const s16 *)(g_ring + ((g_read_count + i * PS2SND_FRAME_BYTES) & (RING_SIZE - 1)));
            left = frame[0];
            right = frame[1];
        }
        out[sub * 2 * SPU_SUB_SAMPLES + index] = left;
        out[sub * 2 * SPU_SUB_SAMPLES + SPU_SUB_SAMPLES + index] = right;
    }
    g_read_count += frames * PS2SND_FRAME_BYTES;
}

static void play_thread(void *arg)
{
    u32 status;
    int state;
    int half;

    (void)arg;
    for (;;) {
        WaitSema(g_transfer_sema);
        update_volume();

        /* The half the SPU2 is not playing now. */
        CpuSuspendIntr(&state);
        status = sceSdBlockTransStatus(SPU_CORE, 0);
        CpuResumeIntr(state);
        half = 1 - (int)((status >> 24) & 1);

        fill_half(half);
        g_blocks++;
        send_status();
    }
}

/* Reports the failure to the EE and stays resident: the record may still be
   on its way out of this module's memory. */
static int fail(u32 error)
{
    g_flags |= PS2SND_STATUS_ERROR;
    g_error = error;
    send_status();
    printf(MODNAME ": failed, error %u\n", (unsigned int)error);
    return MODULE_RESIDENT_END;
}

int _start(int argc, char *argv[])
{
    iop_sema_t sema;
    iop_thread_t thread;
    int thread_id;

    if (argc > 1)
        g_ee_status = parse_hex(argv[1]) & 0x1FFFFFF0u;
    g_ctrl.volume = PS2SND_VOLUME_MAX;

    FlushDcache();
    CpuEnableIntr();

    sema.attr = 0;
    sema.option = 0;
    sema.initial = 0;
    sema.max = 1;
    g_transfer_sema = CreateSema(&sema);
    if (g_transfer_sema < 0)
        return fail(PS2SND_ERROR_SEMA);

    if (sceSdInit(0) < 0)
        return fail(PS2SND_ERROR_SDINIT);
    g_volume = PS2SND_VOLUME_MAX;
    set_volume(g_volume);

    memset(g_spu_buffer, 0, sizeof(g_spu_buffer));
    sceSdSetTransCallback(SPU_CORE, (void *)transfer_done);
    if (sceSdBlockTrans(SPU_CORE, SD_TRANS_LOOP, g_spu_buffer, sizeof(g_spu_buffer), 0) < 0)
        return fail(PS2SND_ERROR_BLOCKTRANS);

    thread.attr = TH_C;
    thread.option = 0;
    thread.thread = play_thread;
    thread.stacksize = PLAY_STACK;
    thread.priority = PLAY_PRIORITY;
    thread_id = CreateThread(&thread);
    if (thread_id <= 0 || StartThread(thread_id, NULL) < 0)
        return fail(PS2SND_ERROR_THREAD);

    g_flags = PS2SND_STATUS_RUNNING;
    send_status();
    printf(MODNAME ": SPU2 core %d plays the ring at %p (%u bytes), control at %p, status to EE %08x\n",
           SPU_CORE, g_ring, (unsigned int)RING_SIZE, (void *)&g_ctrl, (unsigned int)g_ee_status);
    return MODULE_RESIDENT_END;
}
