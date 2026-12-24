/*
 * Minimal EE SIO (serial) output shared by the loader and the kernel side.
 *
 * PCSX2 copies everything written to SIO_TXFIFO into its log when
 * "EE Console" logging is enabled; on a real console the text appears on the
 * EE UART test points.
 *
 * base: EE_SIO_USER_BASE while the BIOS TLB mapping is active (user mode),
 *       EE_SIO_KSEG1_BASE in kernel mode once the BIOS is gone.
 */

#ifndef PS2CE_EE_SIO_H
#define PS2CE_EE_SIO_H

#include <stdint.h>

#define EE_SIO_USER_BASE     0x10000000u
#define EE_SIO_KSEG1_BASE    0xB0000000u

#define EE_SIO_ISR_OFFSET    0xF130u
#define EE_SIO_TXFIFO_OFFSET 0xF180u

#define EE_SIO_TX_FULL_MASK  0xF000u
#define EE_SIO_TX_FULL       0x8000u
#define EE_SIO_MAX_SPINS     100000u

static inline void ee_sio_putc(unsigned int base, char c)
{
    volatile unsigned int *isr = (volatile unsigned int *)(uintptr_t)(base + EE_SIO_ISR_OFFSET);
    volatile unsigned char *txfifo = (volatile unsigned char *)(uintptr_t)(base + EE_SIO_TXFIFO_OFFSET);
    unsigned int spins = 0;

    /* Wait while the 8-entry TX FIFO is full, but never forever. */
    while ((*isr & EE_SIO_TX_FULL_MASK) == EE_SIO_TX_FULL && spins < EE_SIO_MAX_SPINS)
        spins++;

    *txfifo = (unsigned char)c;
}

static inline void ee_sio_puts(unsigned int base, const char *text)
{
    while (*text != '\0')
        ee_sio_putc(base, *text++);
}

#endif /* PS2CE_EE_SIO_H */
