/* Loader status output: ps2sdk debug screen plus the EE SIO log. */

#include <debug.h>
#include <stdarg.h>
#include <stdio.h>

#include "console.h"
#include "ee_sio.h"

/* The debug screen takes GS colours: 0x00BBGGRR. */
#define FONT_COLOR_NORMAL 0x00FFFFFFu
#define FONT_COLOR_ERROR  0x004040FFu

static void console_vprint(const char *format, va_list args)
{
    char line[512];

    vsnprintf(line, sizeof(line), format, args);
    scr_printf("%s", line);
    ee_sio_puts(EE_SIO_USER_BASE, line);
}

void console_init(void)
{
    init_scr();
    scr_setfontcolor(FONT_COLOR_NORMAL);
}

void console_printf(const char *format, ...)
{
    va_list args;

    va_start(args, format);
    console_vprint(format, args);
    va_end(args);
}

void console_error(const char *format, ...)
{
    va_list args;

    scr_setfontcolor(FONT_COLOR_ERROR);
    va_start(args, format);
    console_vprint(format, args);
    va_end(args);
    scr_setfontcolor(FONT_COLOR_NORMAL);
}

unsigned int console_row(void)
{
    return (unsigned int)scr_getY();
}
