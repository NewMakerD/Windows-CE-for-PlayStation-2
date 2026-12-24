#ifndef CEBOOT_SOUND_H
#define CEBOOT_SOUND_H

#include "ps2ce_boot.h"

/* Starts rom0:LIBSD and ps2snd.irx on the IOP and fills in snd_area/snd_flags. */
void sound_start(struct ps2ce_boot_info *info);

#endif /* CEBOOT_SOUND_H */
