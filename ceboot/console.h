#ifndef CEBOOT_CONSOLE_H
#define CEBOOT_CONSOLE_H

/* Loader status output: ps2sdk debug screen plus the EE SIO log. */

void console_init(void);
void console_printf(const char *format, ...) __attribute__((format(printf, 1, 2)));
void console_error(const char *format, ...) __attribute__((format(printf, 1, 2)));
/* Text row (8 pixels high) where the next line of the debug screen goes. */
unsigned int console_row(void);

#endif /* CEBOOT_CONSOLE_H */
