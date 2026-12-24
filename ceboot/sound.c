/*
 * Sound for Windows CE.
 *
 * The loader starts rom0:LIBSD and ps2snd.irx (on the same medium as the OS image) on the IOP. The module plays a ring of PCM in IOP RAM through
 * SPU2 core 1 and writes its status record into a fixed page of EE RAM over
 * SIF DMA, also after the kernel took over; the kernel fills the ring over
 * SIF DMA channel 6 (ps2snd_proto.h). Nothing of this needs SIF RPC.
 *
 * Every step is printed before it starts, so that a hang on a console shows
 * where it stopped. From a USB stick the module is read the way NK.BIN was
 * (fileXio) and started from memory: the IOP's LOADFILE does not open a file
 * on mass: itself. Discs keep loading it by name.
 */

#include <tamtypes.h>
#include <kernel.h>
#include <loadfile.h>
#include <delaythread.h>
#include <stdio.h>
#include <string.h>

#include "console.h"
#include "files.h"
#include "sound.h"
#include "ps2snd_proto.h"

#define SOUND_WAIT_STEP_US 10000
#define SOUND_WAIT_STEPS   50          /* up to 0.5 s for the first record */
#define SOUND_MODULE_MAX   (64 * 1024) /* ps2snd.irx is about 4 KB */

static unsigned char g_module[SOUND_MODULE_MAX] __attribute__((aligned(64)));

/* Build a LOADFILE name in the directory the image was actually read from.
 * The file-based API works with the ROM LOADFILE service as well. */
static int module_path(const char *image, const char *name, char *path, int capacity)
{
    const char *s;
    unsigned int prefix = 0;
    const char *version = strncmp(image, "cdrom", 5) == 0 ? ";1" : "";
    for (s = image; *s; ++s) {
        if (*s == '/' || *s == '\\' || *s == ':')
            prefix = (unsigned int)(s + 1 - image);
    }
    if (!prefix || prefix + strlen(name) + strlen(version) + 1 > (unsigned int)capacity)
        return 0;
    memcpy(path, image, prefix);
    strcpy(path + prefix, name);
    strcat(path, version);
    return 1;
}

/* The whole module file through fileXio, as NK.BIN was read from the stick. */
static int read_module(const char *path, int *size)
{
    boot_file_t file;
    int total = 0;
    int got;

    if (!boot_file_open(&file, FILE_API_FILEXIO, path))
        return 0;
    while (total < SOUND_MODULE_MAX &&
           (got = boot_file_read(&file, g_module + total, SOUND_MODULE_MAX - total)) > 0)
        total += got;
    boot_file_close(&file);
    *size = total;
    return total > 0 && total < SOUND_MODULE_MAX;
}

/* The record through the uncached segment of user mode: the IOP writes RAM
   behind the D-cache. */
static volatile struct ps2snd_status *sound_status(void)
{
    return (volatile struct ps2snd_status *)(0x20000000u | PS2CE_SND_AREA_PHYS);
}

void sound_start(struct ps2ce_boot_info *info)
{
    volatile struct ps2snd_status *status = sound_status();
    volatile unsigned int *area = (volatile unsigned int *)status;
    char args[16];
    int args_length;
    char path[PS2CE_BOOT_PATH_MAX + 16];
    int id;
    int i;

    info->snd_area = 0;
    info->snd_flags = 0;

    /* A record left from an earlier run must not pass for a new one. */
    SyncDCache((void *)PS2CE_SND_AREA_PHYS, (void *)(PS2CE_SND_AREA_PHYS + PS2CE_SND_AREA_SIZE));
    for (i = 0; i < (int)(PS2CE_SND_AREA_SIZE / sizeof(unsigned int)); i++)
        area[i] = 0;

    console_printf("Sound: rom0:LIBSD ... ");
    if (SifLoadModule("rom0:LIBSD", 0, NULL) < 0) {
        console_printf("\n");
        console_error("Sound: could not load rom0:LIBSD\n");
        return;
    }
    console_printf("ok\n");

    /* One argument, the EE address of the status record; the length counts its NUL. */
    args_length = snprintf(args, sizeof(args), "0x%08X", PS2CE_SND_AREA_PHYS) + 1;
    if (!module_path(info->boot_path, "PS2SND.IRX", path, sizeof(path))) {
        console_error("Sound: no module directory on this medium\n");
        return;
    }
    if (strncmp(path, "mass", 4) == 0) {
        int size = 0;
        int result = 0;

        console_printf("Sound: reading %s ... ", path);
        if (!read_module(path, &size)) {
            console_printf("\n");
            console_error("Sound: could not read %s\n", path);
            return;
        }
        console_printf("%d bytes\nSound: starting it from memory ... ", size);
        id = SifExecModuleBuffer(g_module, (u32)size, (u32)args_length, args, &result);
        if (id < 0 || (result & 3) == 1) {
            console_printf("\n");
            console_error("Sound: the module did not start (id %d, result %d)\n", id, result);
            return;
        }
    } else {
        console_printf("Sound: %s ... ", path);
        id = SifLoadModule(path, args_length, args);
        if (id < 0) {
            console_printf("\n");
            console_error("Sound: could not load %s (%d)\n", path, id);
            return;
        }
    }
    console_printf("started\n");
    info->snd_area = PS2CE_SND_AREA_PHYS;
    info->snd_flags = PS2CE_SND_LOADED;

    for (i = 0; i < SOUND_WAIT_STEPS && status->magic != PS2SND_MAGIC; i++)
        DelayThread(SOUND_WAIT_STEP_US);
    if (status->magic != PS2SND_MAGIC) {
        console_error("Sound: no status from ps2snd.irx yet\n");
        return;
    }

    info->snd_flags |= PS2CE_SND_REPORTED;
    if (status->flags & PS2SND_STATUS_ERROR) {
        console_error("Sound: ps2snd.irx reports SPU2 error %u\n", status->error);
        return;
    }
    console_printf("Sound: SPU2 core 1 at %u Hz, ring of %u bytes at IOP 0x%06X\n",
                   status->rate, status->ring_size, status->ring_addr);
}
