/*
 * The controller for Windows CE.
 *
 * Windows CE cannot call the IOP (the kernel has no SIF RPC), and it does not
 * have to: once a port is open, rom0:PADMAN on the IOP reads the controller
 * every frame and writes its state into EE RAM over SIF DMA on its own. The
 * loader opens port 1 with the record area at a fixed physical address
 * (PS2CE_PAD_AREA_PHYS, see ps2ce_boot.h) and, for a DualShock, switches it
 * to analog mode and locks it there. The kernel then only reads the records.
 */

#include <tamtypes.h>
#include <kernel.h>
#include <loadfile.h>
#include <libpad.h>
#include <delaythread.h>

#include "console.h"
#include "files.h"
#include "pad.h"

#define PAD_PORT       0           /* "port 1" on the console */
#define PAD_SLOT       0
#define PAD_STEP_US    20000       /* poll the state every 20 ms */
#define PAD_FIND_STEPS 50          /* up to 1 s for a controller to answer */
#define PAD_MODE_STEPS 50          /* up to 1 s for the mode change */

static int pad_wait_ready(int steps)
{
    int state = PAD_STATE_DISCONN;
    int i;

    for (i = 0; i < steps; i++) {
        state = padGetState(PAD_PORT, PAD_SLOT);
        if (state == PAD_STATE_STABLE || state == PAD_STATE_FINDCTP1)
            break;
        DelayThread(PAD_STEP_US);
    }
    return state;
}

static int pad_has_dualshock_mode(void)
{
    int modes = padInfoMode(PAD_PORT, PAD_SLOT, PAD_MODETABLE, -1);
    int i;

    for (i = 0; i < modes; i++) {
        if (padInfoMode(PAD_PORT, PAD_SLOT, PAD_MODETABLE, i) == PAD_TYPE_DUALSHOCK)
            return 1;
    }
    return 0;
}

void pad_start(struct ps2ce_boot_info *info)
{
    void *area = (void *)PS2CE_PAD_AREA_PHYS;
    int state;
    int i;

    info->pad_area = 0;
    info->pad_flags = 0;

    if (!files_load_sio2man() || SifLoadModule("rom0:PADMAN", 0, NULL) < 0) {
        console_error("Controller: could not load rom0:SIO2MAN/PADMAN\n");
        return;
    }
    if (padInit(0) == 0) {
        console_error("Controller: PADMAN does not answer\n");
        return;
    }
    if (padPortOpen(PAD_PORT, PAD_SLOT, area) == 0) {
        console_error("Controller: could not open port 1\n");
        return;
    }
    /* libpad prepared the records through the D-cache; from now on only the IOP writes them. */
    SyncDCache(area, (u8 *)area + PS2CE_PAD_AREA_SIZE);

    info->pad_area = PS2CE_PAD_AREA_PHYS;
    info->pad_flags = PS2CE_PAD_OPEN;

    state = pad_wait_ready(PAD_FIND_STEPS);
    if (state != PAD_STATE_STABLE && state != PAD_STATE_FINDCTP1) {
        console_printf("Controller: none in port 1 yet (it can be plugged in later)\n");
        return;
    }

    if (!pad_has_dualshock_mode()) {
        console_printf("Controller: digital pad in port 1\n");
        return;
    }

    if (padSetMainMode(PAD_PORT, PAD_SLOT, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK) == 1) {
        for (i = 0; i < PAD_MODE_STEPS && padGetReqState(PAD_PORT, PAD_SLOT) == PAD_RSTAT_BUSY; i++)
            DelayThread(PAD_STEP_US);
        pad_wait_ready(PAD_MODE_STEPS);
        if (padInfoMode(PAD_PORT, PAD_SLOT, PAD_MODECURID, 0) == PAD_TYPE_DUALSHOCK) {
            info->pad_flags |= PS2CE_PAD_ANALOG_LOCKED;
            console_printf("Controller: DualShock in port 1, analog mode locked\n");
            return;
        }
    }
    console_printf("Controller: DualShock in port 1, digital mode\n");
}

unsigned int pad_buttons(void)
{
    struct padButtonStatus status;
    int state = padGetState(PAD_PORT, PAD_SLOT);

    if (state != PAD_STATE_STABLE && state != PAD_STATE_FINDCTP1)
        return 0;
    if (padRead(PAD_PORT, PAD_SLOT, &status) == 0)
        return 0;
    return 0xFFFFu ^ status.btns;
}
