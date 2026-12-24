/*
 * ceboot - PS2CE stage 1 loader.
 *
 * Finds NK.BIN (a Windows CE BIN image), loads it into RAM with full
 * validation and starts it in kernel mode with the BIOS out of the way.
 */

#include <tamtypes.h>
#include <kernel.h>
#include <sifrpc.h>
#include <graph.h>
#include <gs_privileged.h>
#include <delaythread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "binfile.h"
#include "console.h"
#include <libpad.h>
#include "pad.h"
#include "files.h"
#include "handoff.h"
#include "sound.h"
#include "ps2ce_boot.h"

#define CEBOOT_VERSION   0x0006u     /* 0.6 */
#define NK_NAME          "NK.BIN"
#define ISO_VERSION      ";1"        /* ISO 9660 file names carry a version on cdrom0: */
#define HEAP_HEADROOM    0x00100000u /* room left for the loader's heap to grow */
#define STACK_HEADROOM   0x00030000u /* kept free below the stack pointer */
#define HANDOFF_DELAY_US 1500000     /* time to read the screen before the jump */

/* Values ps2sdk's debug screen writes to DISPFB2/DISPLAY2 (ee/debug/src/scr_printf.c). */
#define DEBUG_SCREEN_DISPFB  0x00001400u
#define DEBUG_SCREEN_DISPLAY 0x001BF9FF0983227Cull
/* The debug screen keeps that NTSC position on PAL too, where its top lines
   are above the picture. PAL starts at DX 680, DY 72 (ps2sdk graph_mode.c);
   the same 448 lines centred in PAL's 512: DX 664, DY 104, MAGH 3, MAGV 1,
   DW 2559, DH 447. */
#define PAL_SCREEN_DISPLAY   0x001BF9FF09868298ull

extern char _end[]; /* end of the loader image, from the ps2sdk link script */

/* NK.BIN built into ps2ce.elf by bin2c (see the Makefile). The symbols are
   weak, so in the plain ceboot.elf they resolve to NULL. */
extern unsigned char nk_bin[] __attribute__((weak));
extern unsigned int size_nk_bin __attribute__((weak));

static unsigned int align_up(unsigned int value, unsigned int alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

/* Physical RAM the image may use: above the loader's heap, below its stack. */
static void compute_load_window(bin_window_t *window)
{
    unsigned int heap_top = (unsigned int)(uintptr_t)sbrk(0);
    unsigned int image_end = (unsigned int)(uintptr_t)_end;
    unsigned int used_top = heap_top > image_end ? heap_top : image_end;
    unsigned int stack_pointer;

    __asm__ volatile("move %0, $sp" : "=r"(stack_pointer));

    window->lo = align_up((used_top & 0x1FFFFFFFu) + HEAP_HEADROOM, 0x10000u);
    window->hi = ((stack_pointer & 0x1FFFFFFFu) - STACK_HEADROOM) & ~0xFFFFu;
}

/* Copies everything up to the last '/', '\' or ':' of `path` into `out`,
   leaving room for NK_NAME and ISO_VERSION behind it. */
static int directory_of(const char *path, char *out, unsigned int out_size)
{
    const char *cut = NULL;
    const char *cursor;
    unsigned int length;

    for (cursor = path; *cursor != '\0'; cursor++) {
        if (*cursor == '/' || *cursor == '\\' || *cursor == ':')
            cut = cursor;
    }
    if (cut == NULL)
        return 0;

    length = (unsigned int)(cut - path) + 1;
    if (length + sizeof(NK_NAME) + sizeof(ISO_VERSION) > out_size)
        return 0;

    memcpy(out, path, length);
    out[length] = '\0';
    return 1;
}

static int starts_with(const char *text, const char *prefix)
{
    return strncmp(text, prefix, strlen(prefix)) == 0;
}

static int try_open(boot_file_t *file, file_api_t api, const char *path, char *found_path)
{
    console_printf("  %s ... ", path);

    if (!boot_file_open(file, api, path)) {
        console_printf("no\n");
        return 0;
    }

    console_printf("found\n");
    snprintf(found_path, PS2CE_BOOT_PATH_MAX, "%s", path);
    return 1;
}

static int find_nk_bin(const char *boot_elf, boot_file_t *file, char *found_path)
{
    char launch_dir_nk[PS2CE_BOOT_PATH_MAX] = "";
    int launched_from_usb = 0;
    int launched_from_cd = 0;

    if (boot_elf != NULL && directory_of(boot_elf, launch_dir_nk, sizeof(launch_dir_nk))) {
        launched_from_usb = starts_with(boot_elf, "mass");
        launched_from_cd = starts_with(boot_elf, "cdrom");
        strcat(launch_dir_nk, NK_NAME);
        if (launched_from_cd)
            strcat(launch_dir_nk, ISO_VERSION);
    }

    console_printf("Looking for %s:\n", NK_NAME);

    /* ps2ce.elf carries the image itself: nothing to look for. */
    if (&size_nk_bin != NULL && size_nk_bin > 0) {
        console_printf("  built into this ELF ... found\n");
        boot_file_open_memory(file, nk_bin, size_nk_bin);
        snprintf(found_path, PS2CE_BOOT_PATH_MAX, "built-in %s", NK_NAME);
        return 1;
    }

    /* Phase A: modules the BIOS already loaded (host:, mc0:). */
    if (files_init()) {
        if (launch_dir_nk[0] != '\0' && !launched_from_usb &&
            try_open(file, FILE_API_FIO, launch_dir_nk, found_path))
            return 1;
        /* A disc booted through SYSTEM.CNF (modchip): the image next to the loader. */
        if (launched_from_cd &&
            try_open(file, FILE_API_FIO, "cdrom0:\\" NK_NAME ISO_VERSION, found_path))
            return 1;
        if (try_open(file, FILE_API_FIO, "host:" NK_NAME, found_path))
            return 1;
        if (files_load_memory_card_modules() &&
            try_open(file, FILE_API_FIO, "mc0:/PS2CE/" NK_NAME, found_path))
            return 1;
    }

    /* Phase B: USB mass storage through the embedded BDM drivers. */
    if (files_start_usb()) {
        if (launched_from_usb && try_open(file, FILE_API_FILEXIO, launch_dir_nk, found_path))
            return 1;
        if (try_open(file, FILE_API_FILEXIO, "mass:/PS2CE/" NK_NAME, found_path))
            return 1;
        if (try_open(file, FILE_API_FILEXIO, "mass:/" NK_NAME, found_path))
            return 1;
    }

    return 0;
}

static void report_not_found(void)
{
    console_error("\n%s was not found.\n", NK_NAME);
    console_printf("PCSX2: enable Host Filesystem in the settings and keep\n"
                   "       NK.BIN next to ceboot.elf.\n"
                   "PS2:   copy NK.BIN to mass:/PS2CE/ on a FAT32 USB stick\n"
                   "       or to mc0:/PS2CE/ on a memory card, or burn\n"
                   "       out/PS2CE.iso (tools/mkiso.py) for a modchip.\n");
}

int main(int argc, char *argv[])
{
    struct ps2ce_boot_info boot_info;
    bin_window_t window;
    bin_info_t image;
    boot_file_t file;
    char found_path[PS2CE_BOOT_PATH_MAX];
    char error[192];
    int pal;
    u64 display;

    SifInitRpc(0);
    console_init();

    pal = (graph_get_region() == GRAPH_MODE_PAL);
    display = pal ? PAL_SCREEN_DISPLAY : DEBUG_SCREEN_DISPLAY;
    *GS_REG_DISPLAY2 = display;
    console_printf("PS2CE loader (ceboot) %u.%u\n", CEBOOT_VERSION >> 8, CEBOOT_VERSION & 0xFFu);
    console_printf("Region: %s\n", pal ? "PAL" : "NTSC");
    console_printf("Started as: %s\n", argc > 0 ? argv[0] : "(no argv)");
#ifndef CEBOOT_NO_SOUND
    console_printf("Hold TRIANGLE to start without sound, SELECT to keep the console.\n");
#endif
    console_printf("\n");

    if (!find_nk_bin(argc > 0 ? argv[0] : NULL, &file, found_path)) {
        report_not_found();
        SleepThread();
    }

    compute_load_window(&window);
    console_printf("\nFree RAM for the image: 0x%08X-0x%08X (physical)\n", window.lo, window.hi);
    console_printf("Loading %s ", found_path);

    if (bin_load(&file, &window, &image, error, sizeof(error)) != 0) {
        boot_file_close(&file);
        console_printf("\n");
        console_error("Load failed: %s\n", error);
        SleepThread();
    }
    boot_file_close(&file);

    console_printf("\nLoaded %u records, %u bytes at 0x%08X-0x%08X\n",
                   image.record_count, image.byte_count,
                   0x80000000u | image.phys_lowest, 0x80000000u | image.phys_highest);
    console_printf("Entry point: 0x%08X\n", image.entry);

    memset(&boot_info, 0, sizeof(boot_info));
    boot_info.magic = PS2CE_BOOT_MAGIC;
    boot_info.version = PS2CE_BOOT_INFO_VERSION;
    boot_info.size = sizeof(boot_info);
    boot_info.loader_version = CEBOOT_VERSION;
    boot_info.video_mode = pal ? PS2CE_VIDEO_PAL : PS2CE_VIDEO_NTSC;
    boot_info.ram_size = PS2CE_RAM_SIZE;
    boot_info.image_start = 0x80000000u | image.phys_lowest;
    boot_info.image_end = 0x80000000u | image.phys_highest;
    boot_info.entry = image.entry;
    boot_info.record_count = image.record_count;
    boot_info.gs_dispfb = DEBUG_SCREEN_DISPFB;
    boot_info.gs_display_lo = (unsigned int)(display & 0xFFFFFFFFu);
    boot_info.gs_display_hi = (unsigned int)(display >> 32);
    snprintf(boot_info.boot_path, sizeof(boot_info.boot_path), "%s", found_path);

    /* The IOP goes on reading the controller for Windows CE after the jump. */
    pad_start(&boot_info);

    /* ... and plays what the kernel writes into ps2snd's ring. TRIANGLE held
       here starts Windows CE without sound; CEBOOT_NO_SOUND builds a loader
       that never starts it (cebootns.elf, for tests on a console). */
#ifdef CEBOOT_NO_SOUND
    console_printf("Sound: off in this loader\n");
#else
    if (pad_buttons() & PAD_TRIANGLE)
        console_printf("Sound: skipped (TRIANGLE held)\n");
    else
        sound_start(&boot_info);
#endif

    console_printf("Starting kernel...\n");
    /* The kernel's console on the TV continues below the loader's last line. */
    boot_info.console_row = console_row();
    DelayThread(HANDOFF_DELAY_US);

    handoff_start_kernel(&boot_info);
}
