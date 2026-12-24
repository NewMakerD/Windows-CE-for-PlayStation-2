/*
 * Loader for Windows CE ".bin" images, the format Platform Builder's makeimg
 * writes as NK.BIN:
 *
 *   "B000FF\n"                          7-byte signature
 *   image start, image length           2 x u32
 *   records: address, length, checksum  3 x u32, followed by `length` bytes
 *   last record: address 0, length = entry point, checksum 0
 *
 * The checksum is the 32-bit sum of the record's data bytes.
 * Every record is validated before it is copied, and nothing may land on the
 * loader's own code, heap or stack.
 */

#include <tamtypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "binfile.h"
#include "console.h"
#include "ps2ce_boot.h"

#define BIN_SIGNATURE     "B000FF\n"
#define BIN_SIGNATURE_LEN 7
#define BIN_HEADER_LEN    (BIN_SIGNATURE_LEN + 8)
#define BIN_RECORD_LEN    12
#define CHUNK_SIZE        (64 * 1024)
#define PROGRESS_STEP     (256 * 1024)

static unsigned char g_chunk[CHUNK_SIZE] __attribute__((aligned(64)));

static unsigned int read_le32(const unsigned char *bytes)
{
    return (unsigned int)bytes[0] |
           ((unsigned int)bytes[1] << 8) |
           ((unsigned int)bytes[2] << 16) |
           ((unsigned int)bytes[3] << 24);
}

static int read_exact(boot_file_t *file, void *buffer, unsigned int size)
{
    unsigned char *cursor = buffer;

    while (size > 0) {
        int got = boot_file_read(file, cursor, (int)size);

        if (got <= 0)
            return 0;

        cursor += got;
        size -= (unsigned int)got;
    }

    return 1;
}

static int is_kseg01(unsigned int address)
{
    return address >= 0x80000000u && address < 0xC0000000u;
}

int bin_load(boot_file_t *file, const bin_window_t *window, bin_info_t *info, char *error, int error_size)
{
    unsigned char header[BIN_HEADER_LEN];
    unsigned int next_progress = PROGRESS_STEP;
    unsigned int entry_phys;

    memset(info, 0, sizeof(*info));
    info->phys_lowest = 0xFFFFFFFFu;

    if (!read_exact(file, header, sizeof(header))) {
        snprintf(error, error_size, "file is shorter than a BIN header");
        return -1;
    }
    if (memcmp(header, BIN_SIGNATURE, BIN_SIGNATURE_LEN) != 0) {
        snprintf(error, error_size, "not a Windows CE BIN image (no B000FF signature)");
        return -1;
    }
    info->header_start = read_le32(header + 7);
    info->header_length = read_le32(header + 11);

    for (;;) {
        unsigned char record[BIN_RECORD_LEN];
        unsigned int address;
        unsigned int length;
        unsigned int checksum;
        unsigned int physical;
        unsigned int remaining;
        unsigned int sum = 0;
        unsigned char *destination;

        if (!read_exact(file, record, sizeof(record))) {
            snprintf(error, error_size, "unexpected end of file after %u records", info->record_count);
            return -1;
        }
        address = read_le32(record);
        length = read_le32(record + 4);
        checksum = read_le32(record + 8);

        if (address == 0) {
            /* The terminating record carries the entry point in its length field. */
            info->entry = length;
            break;
        }
        if (length == 0)
            continue;

        if (!is_kseg01(address)) {
            snprintf(error, error_size, "record at 0x%08X is not in KSEG0/KSEG1", address);
            return -1;
        }
        physical = address & 0x1FFFFFFFu;
        if (length > PS2CE_RAM_SIZE || physical > PS2CE_RAM_SIZE - length) {
            snprintf(error, error_size, "record 0x%08X (+0x%X) is outside the 32 MB of RAM", address, length);
            return -1;
        }
        if (physical < window->lo || physical + length > window->hi) {
            snprintf(error, error_size,
                     "record 0x%08X-0x%08X overlaps loader memory (free: 0x%08X-0x%08X physical)",
                     address, address + length, window->lo, window->hi);
            return -1;
        }

        /* While the BIOS TLB is active, KUSEG maps physical RAM one to one. */
        destination = (unsigned char *)(uintptr_t)physical;
        remaining = length;

        while (remaining > 0) {
            unsigned int part = remaining < CHUNK_SIZE ? remaining : CHUNK_SIZE;
            unsigned int i;

            if (!read_exact(file, g_chunk, part)) {
                snprintf(error, error_size, "file ends inside record 0x%08X", address);
                return -1;
            }
            for (i = 0; i < part; i++)
                sum += g_chunk[i];

            memcpy(destination, g_chunk, part);
            destination += part;
            remaining -= part;

            info->byte_count += part;
            if (info->byte_count >= next_progress) {
                console_printf(".");
                next_progress += PROGRESS_STEP;
            }
        }

        if (sum != checksum) {
            snprintf(error, error_size, "checksum mismatch in record 0x%08X (file 0x%08X, data 0x%08X)",
                     address, checksum, sum);
            return -1;
        }

        info->record_count++;
        if (physical < info->phys_lowest)
            info->phys_lowest = physical;
        if (physical + length > info->phys_highest)
            info->phys_highest = physical + length;
    }

    if (info->record_count == 0) {
        snprintf(error, error_size, "image contains no data records");
        return -1;
    }

    entry_phys = info->entry & 0x1FFFFFFFu;
    if (!is_kseg01(info->entry) || entry_phys < info->phys_lowest || entry_phys >= info->phys_highest) {
        snprintf(error, error_size, "entry point 0x%08X is outside the loaded image", info->entry);
        return -1;
    }

    return 0;
}
