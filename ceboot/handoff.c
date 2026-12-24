/*
 * Final step of the loader: quiesce what the BIOS left running, publish the
 * boot info and jump to the kernel entry point in kernel mode.
 */

#include <tamtypes.h>
#include <kernel.h>
#include <stdint.h>

#include "handoff.h"

/* KSEG1 (uncached, untranslated) views of the EE registers used here.
   They are only touched after ee_kmode_enter(). */
#define R_D2_CHCR   ((volatile u32 *)(uintptr_t)0xB000A000u) /* GIF DMA channel control */
#define R_D_STAT    ((volatile u32 *)(uintptr_t)0xB000E010u) /* DMAC status / channel masks */
#define R_INTC_STAT ((volatile u32 *)(uintptr_t)0xB000F000u) /* INTC pending interrupts */
#define R_INTC_MASK ((volatile u32 *)(uintptr_t)0xB000F010u) /* INTC interrupt masks */

#define DMA_CHCR_STR     0x100u
#define GIF_IDLE_SPINS   10000000u

static void wait_for_gif_dma(void)
{
    unsigned int spins = 0;

    while ((*R_D2_CHCR & DMA_CHCR_STR) != 0 && spins < GIF_IDLE_SPINS)
        spins++;
}

void handoff_start_kernel(const struct ps2ce_boot_info *info)
{
    volatile unsigned int *published = (volatile unsigned int *)(uintptr_t)PS2CE_BOOT_INFO_KSEG1;
    const unsigned int *source = (const unsigned int *)info;
    unsigned int entry = info->entry;
    unsigned int i;

    /* Make the freshly copied image visible to instruction fetch. */
    FlushCache(WRITEBACK_DCACHE);
    FlushCache(INVALIDATE_ICACHE);

    /* From here on the BIOS is not called again. */
    ee_kmode_enter();
    DI();

    /* The debug screen may still have a GIF transfer in flight. */
    wait_for_gif_dma();

    /* INTC_MASK bits toggle when written with 1: writing the current value clears them all. */
    *R_INTC_MASK = *R_INTC_MASK;
    *R_INTC_STAT = *R_INTC_STAT;
    /* D_STAT: high half are channel masks (toggle on 1), low half are status bits (clear on 1). */
    *R_D_STAT = *R_D_STAT;

    /* Publish the boot info through the uncached segment, so no cache flush is needed. */
    for (i = 0; i < sizeof(*info) / sizeof(unsigned int); i++)
        published[i] = source[i];

    __asm__ volatile(
        ".set push\n"
        ".set noreorder\n"
        "move $a0, %0\n"
        "move $a1, %1\n"
        "jr   %2\n"
        "nop\n"
        ".set pop\n"
        :
        : "r"(PS2CE_BOOT_MAGIC), "r"(PS2CE_BOOT_INFO_KSEG1), "r"(entry)
        : "a0", "a1", "memory");

    __builtin_unreachable();
}
