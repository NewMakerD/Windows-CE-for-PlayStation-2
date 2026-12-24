#ifndef CEBOOT_FILES_H
#define CEBOOT_FILES_H

/*
 * File access for the loader.
 *   FILE_API_FIO     - BIOS FILEIO over ioman: host: (PCSX2), mc0:, cdrom0:
 *   FILE_API_FILEXIO - iomanX + fileXio after an IOP reboot: mass: (USB via BDM)
 *   FILE_API_MEMORY  - an image built into the ELF (ps2ce.elf)
 */

typedef enum
{
    FILE_API_FIO,
    FILE_API_FILEXIO,
    FILE_API_MEMORY,
} file_api_t;

typedef struct
{
    file_api_t api;
    int fd;
    const unsigned char *data; /* FILE_API_MEMORY only */
    unsigned int size;
    unsigned int offset;
} boot_file_t;

int files_init(void);
int files_load_sio2man(void);
int files_load_memory_card_modules(void);
int files_start_usb(void);

int boot_file_open(boot_file_t *file, file_api_t api, const char *path);
void boot_file_open_memory(boot_file_t *file, const unsigned char *data, unsigned int size);
int boot_file_read(boot_file_t *file, void *buffer, int size);
void boot_file_close(boot_file_t *file);

#endif /* CEBOOT_FILES_H */
