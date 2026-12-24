#ifndef CEBOOT_PAD_H
#define CEBOOT_PAD_H

#include "ps2ce_boot.h"

/* Start rom0:PADMAN for the controller in port 1 and fill in the boot info's
   pad_area and pad_flags (both stay 0 if the controller modules fail). */
void pad_start(struct ps2ce_boot_info *info);

/* Buttons held now on the controller in port 1 (libpad PAD_* bits), 0 if
   none or no controller. Valid after pad_start. */
unsigned int pad_buttons(void);

#endif /* CEBOOT_PAD_H */
