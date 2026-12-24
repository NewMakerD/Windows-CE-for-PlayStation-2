#ifndef CEBOOT_HANDOFF_H
#define CEBOOT_HANDOFF_H

#include "ps2ce_boot.h"

/* Hands the machine to the loaded kernel (see ps2ce_boot.h). Never returns. */
void handoff_start_kernel(const struct ps2ce_boot_info *info) __attribute__((noreturn));

#endif /* CEBOOT_HANDOFF_H */
