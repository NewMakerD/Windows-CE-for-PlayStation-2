/*
 * File access for the loader.
 *
 * Phase A uses the modules the BIOS leaves on the IOP (FILEIO over ioman),
 * which covers PCSX2's host: device and memory cards.
 * Phase B reboots the IOP and loads the USB mass storage stack (BDM) from
 * modules embedded in this ELF, then reads through fileXio.
 *
 * The loader calls fio/fileXio directly on purpose: it has to choose the IOP
 * backend itself (BIOS FILEIO before the reboot, fileXio after it) and never
 * uses newlib file I/O, so the POSIX layer cannot get out of sync.
 */

#define NEWLIB_PORT_AWARE

#include <tamtypes.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <iopcontrol.h>
#include <sbv_patches.h>
#include <fileio.h>
#include <fileXio_rpc.h>
#include <io_common.h>
#include <delaythread.h>
#include <stddef.h>
#include <string.h>

#include "console.h"
#include "files.h"

#define USB_WAIT_STEP_US 250000
#define USB_WAIT_STEPS   24 /* about six seconds for the stick to enumerate */

/* Modules embedded by bin2c (see the Makefile). */
#define DECLARE_IRX(name)              \
    extern unsigned char name##_irx[]; \
    extern unsigned int size_##name##_irx

DECLARE_IRX(iomanX);
DECLARE_IRX(fileXio);
DECLARE_IRX(bdm);
DECLARE_IRX(bdmfs_fatfs);
DECLARE_IRX(usbd_mini);
DECLARE_IRX(usbmass_bd_mini);

static int g_fio_ready = 0;
static int g_sio2man_ready = 0;
static int g_mc_ready = 0;
static int g_usb_ready = 0;

int files_init(void)
{
    if (!g_fio_ready)
        g_fio_ready = (fioInit() >= 0);

    return g_fio_ready;
}

/* SIO2MAN serves both the memory cards and the controllers; load it once per IOP boot. */
int files_load_sio2man(void)
{
    if (!g_sio2man_ready)
        g_sio2man_ready = (SifLoadModule("rom0:SIO2MAN", 0, NULL) >= 0);

    return g_sio2man_ready;
}

int files_load_memory_card_modules(void)
{
    if (g_mc_ready)
        return 1;

    if (!files_load_sio2man() || SifLoadModule("rom0:MCMAN", 0, NULL) < 0) {
        console_error("Could not load memory card modules from rom0:\n");
        return 0;
    }

    g_mc_ready = 1;
    return 1;
}

static int exec_irx(const char *name, unsigned char *module, unsigned int size)
{
    int start_result = 0;
    int id = SifExecModuleBuffer(module, size, 0, NULL, &start_result);

    /* A start result of 1 (NO_RESIDENT_END) means the module did not stay loaded. */
    if (id < 0 || (start_result & 3) == 1) {
        console_error("  %s failed (id %d, result %d)\n", name, id, start_result);
        return 0;
    }

    console_printf("  %s loaded\n", name);
    return 1;
}

int files_start_usb(void)
{
    int step;

    if (g_usb_ready)
        return 1;

    console_printf("Rebooting IOP for USB mass storage...\n");

    if (g_fio_ready)
        fioExit();
    g_fio_ready = 0;
    g_sio2man_ready = 0;
    g_mc_ready = 0;

    while (!SifIopReset("", 0))
        ;
    while (!SifIopSync())
        ;
    SifInitRpc(0);

    sbv_patch_enable_lmb();
    sbv_patch_disable_prefix_check();

    if (!exec_irx("iomanX", iomanX_irx, size_iomanX_irx) ||
        !exec_irx("fileXio", fileXio_irx, size_fileXio_irx) ||
        !exec_irx("bdm", bdm_irx, size_bdm_irx) ||
        !exec_irx("bdmfs_fatfs", bdmfs_fatfs_irx, size_bdmfs_fatfs_irx) ||
        !exec_irx("usbd_mini", usbd_mini_irx, size_usbd_mini_irx) ||
        !exec_irx("usbmass_bd_mini", usbmass_bd_mini_irx, size_usbmass_bd_mini_irx))
        return 0;

    if (fileXioInit() < 0) {
        console_error("fileXio RPC init failed\n");
        return 0;
    }

    console_printf("Waiting for USB storage");
    for (step = 0; step < USB_WAIT_STEPS; step++) {
        int dir = fileXioDopen("mass:/");

        if (dir >= 0) {
            fileXioDclose(dir);
            console_printf(" ready\n");
            g_usb_ready = 1;
            return 1;
        }

        console_printf(".");
        DelayThread(USB_WAIT_STEP_US);
    }

    console_printf("\n");
    console_error("No USB storage device found\n");
    return 0;
}

int boot_file_open(boot_file_t *file, file_api_t api, const char *path)
{
    file->api = api;
    file->data = NULL;

    if (api == FILE_API_FIO)
        file->fd = fioOpen(path, FIO_O_RDONLY);
    else
        file->fd = fileXioOpen(path, FIO_O_RDONLY);

    return file->fd >= 0;
}

void boot_file_open_memory(boot_file_t *file, const unsigned char *data, unsigned int size)
{
    file->api = FILE_API_MEMORY;
    file->fd = 0;
    file->data = data;
    file->size = size;
    file->offset = 0;
}

int boot_file_read(boot_file_t *file, void *buffer, int size)
{
    if (file->api == FILE_API_MEMORY) {
        unsigned int left = file->size - file->offset;
        unsigned int count = (unsigned int)size < left ? (unsigned int)size : left;

        memcpy(buffer, file->data + file->offset, count);
        file->offset += count;
        return (int)count;
    }

    if (file->api == FILE_API_FIO)
        return fioRead(file->fd, buffer, size);

    return fileXioRead(file->fd, buffer, size);
}

void boot_file_close(boot_file_t *file)
{
    if (file->fd < 0)
        return;

    if (file->api == FILE_API_MEMORY)
        file->data = NULL;
    else if (file->api == FILE_API_FIO)
        fioClose(file->fd);
    else
        fileXioClose(file->fd);

    file->fd = -1;
}
