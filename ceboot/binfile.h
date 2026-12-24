#ifndef CEBOOT_BINFILE_H
#define CEBOOT_BINFILE_H

#include "files.h"

/* Physical RAM range NK.BIN records may occupy, half-open: [lo, hi). */
typedef struct
{
    unsigned int lo;
    unsigned int hi;
} bin_window_t;

typedef struct
{
    unsigned int header_start;  /* image start from the BIN header */
    unsigned int header_length; /* image length from the BIN header */
    unsigned int phys_lowest;   /* lowest physical address loaded */
    unsigned int phys_highest;  /* highest physical address loaded + 1 */
    unsigned int entry;         /* entry point from the terminating record */
    unsigned int record_count;
    unsigned int byte_count;
} bin_info_t;

/*
 * Reads a Windows CE BIN image from an open file into RAM.
 * Returns 0 on success, -1 with a message in `error` otherwise.
 */
int bin_load(boot_file_t *file, const bin_window_t *window, bin_info_t *info, char *error, int error_size);

#endif /* CEBOOT_BINFILE_H */
