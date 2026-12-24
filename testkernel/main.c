/*
 * PS2CE test kernel - stands in for the Windows CE kernel while the loader
 * is being developed. It proves that:
 *   - ceboot loaded NK.BIN correctly and jumped to its entry point,
 *   - the boot protocol (a0/a1 and the boot info page) works,
 *   - code runs in kernel mode with interrupts off and the BIOS out of the way,
 *   - the GS can be driven directly: the screen is tinted and blinks.
 *
 * Text goes to EE SIO (PCSX2 log with "EE Console" logging enabled).
 */

#include <stdint.h>

#include "ee_sio.h"
#include "ps2ce_boot.h"

typedef unsigned int u32;
typedef unsigned long long u64;

#define SIO_BASE EE_SIO_KSEG1_BASE

/* GS privileged registers through KSEG1. */
#define GS_REG(offset) (*(volatile u64 *)(uintptr_t)(0xB2000000u + (offset)))
#define GS_PMODE       GS_REG(0x0000u)
#define GS_DISPFB1     GS_REG(0x0070u)
#define GS_DISPLAY1    GS_REG(0x0080u)
#define GS_BGCOLOR     GS_REG(0x00E0u)

/* PMODE: read circuit 1 on, CRTMD 1, alpha from ALP, blend with BGCOLOR (SLBG), ALP 0x80. */
#define PMODE_TINT ((1u << 0) | (1u << 2) | (1u << 5) | (1u << 7) | (0x80u << 8))

/* BGCOLOR is 0x00BBGGRR. */
#define COLOR_GREEN 0x0000C000u
#define COLOR_BLUE  0x00C00000u

#define STATUS_KSU_MASK 0x18u
#define STATUS_IE_EIE   0x10001u

#define EE_CLOCK_HZ 294912000u /* COP0 Count runs at the EE core clock */
#define HALF_SECOND (EE_CLOCK_HZ / 2u)

extern char _bss_start[];
extern char _bss_end[];

void kernel_main(u32 magic, const volatile struct ps2ce_boot_info *info);

static inline u32 read_cop0_prid(void)
{
    u32 value;

    __asm__ volatile("mfc0 %0, $15" : "=r"(value));
    return value;
}

static inline u32 read_cop0_status(void)
{
    u32 value;

    __asm__ volatile("mfc0 %0, $12" : "=r"(value));
    return value;
}

static inline u32 read_cop0_config(void)
{
    u32 value;

    __asm__ volatile("mfc0 %0, $16" : "=r"(value));
    return value;
}

static inline u32 read_cop0_count(void)
{
    u32 value;

    __asm__ volatile("mfc0 %0, $9" : "=r"(value));
    return value;
}

static void clear_bss(void)
{
    volatile char *cursor;

    for (cursor = _bss_start; cursor < _bss_end; cursor++)
        *cursor = 0;
}

static void put_text(const char *text)
{
    ee_sio_puts(SIO_BASE, text);
}

static void put_hex(u32 value)
{
    static const char digits[] = "0123456789ABCDEF";
    char text[11];
    int i;

    text[0] = '0';
    text[1] = 'x';
    for (i = 0; i < 8; i++)
        text[2 + i] = digits[(value >> (28 - 4 * i)) & 0xFu];
    text[10] = '\0';

    put_text(text);
}

static void put_dec(u32 value)
{
    char text[11];
    int position = 10;

    text[position] = '\0';
    do {
        text[--position] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value != 0);

    put_text(&text[position]);
}

static void put_field(const char *name, u32 value)
{
    put_text("  ");
    put_text(name);
    put_hex(value);
    put_text("\n");
}

void kernel_main(u32 magic, const volatile struct ps2ce_boot_info *info)
{
    u32 status;
    u32 last_tick;
    u32 half_seconds = 0;
    int info_ok;

    clear_bss();

    put_text("\n=== PS2CE test kernel: control received ===\n");

    info_ok = magic == PS2CE_BOOT_MAGIC &&
              info->magic == PS2CE_BOOT_MAGIC &&
              info->version == PS2CE_BOOT_INFO_VERSION;

    if (info_ok) {
        put_text("Boot info from ceboot:\n");
        put_field("loader version ", info->loader_version);
        put_field("video mode     ", info->video_mode);
        put_field("image start    ", info->image_start);
        put_field("image end      ", info->image_end);
        put_field("entry point    ", info->entry);
        put_field("records        ", info->record_count);
        put_text("  boot path      ");
        put_text((const char *)info->boot_path);
        put_text("\n");
    } else {
        put_text("WARNING: unexpected boot magic or version, a0 = ");
        put_hex(magic);
        put_text("\n");
    }

    status = read_cop0_status();
    put_text("CPU state:\n");
    put_field("PRId           ", read_cop0_prid());
    put_field("Status         ", status);
    put_field("Config         ", read_cop0_config());
    put_text((status & STATUS_KSU_MASK) == 0 ? "  mode: kernel\n" : "  mode: NOT kernel\n");
    put_text((status & STATUS_IE_EIE) == STATUS_IE_EIE ? "  interrupts: ON\n" : "  interrupts: off\n");

    /* Show the loader's last screen through read circuit 1, blended with BGCOLOR. */
    if (info_ok) {
        GS_DISPFB1 = info->gs_dispfb;
        GS_DISPLAY1 = ((u64)info->gs_display_hi << 32) | info->gs_display_lo;
    }
    GS_BGCOLOR = COLOR_GREEN;
    GS_PMODE = PMODE_TINT;
    put_text("GS: screen tinted, blinking green/blue every 0.5 s\n");

    last_tick = read_cop0_count();
    for (;;) {
        u32 now = read_cop0_count();

        if (now - last_tick < HALF_SECOND)
            continue;

        last_tick += HALF_SECOND;
        half_seconds++;
        GS_BGCOLOR = (half_seconds & 1u) ? COLOR_BLUE : COLOR_GREEN;

        if ((half_seconds & 1u) == 0) {
            put_text("[testkernel] alive ");
            put_dec(half_seconds / 2u);
            put_text(" s\n");
        }
    }
}
