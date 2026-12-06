/* The player's choice of lights (docs/lgt-spec.md, paragraph 7), apart from port/lightpc.h so that the frontend needs
   none of the game's headers. */
#ifndef NW_PORT_LIGHTPC_OPTION_H
#define NW_PORT_LIGHTPC_OPTION_H

#include <stdbool.h>

/* [video] pc_lights; NUWORLD_LIGHTPC=pc, =retail or =off overrides it. Any thread. */
void nw_lightpc_set_option(bool pc);
/* [video] pc_shadows: 0 off, 1 low (maps of 1024 at most), 2 high; NUWORLD_PCSHADOW=off overrides it. Any thread. */
void nw_lightpc_set_shadows(int quality);
/* [video] pc_hdr: linear light, exposure and the tone curve also on converted levels (a mode pc file has them unless
   it says hdr off); NUWORLD_PCHDR=on or =off overrides it. Any thread. */
void nw_lightpc_set_hdr(bool on);
/* Optional HDR effects, also on converted levels; explicit LGT words and environment switches override. */
void nw_lightpc_set_bloom(bool on);
void nw_lightpc_set_auto_exposure(bool on);
/* [video] pc_indirect: a converted scene's irradiance volume lights too (a new scene's always does unless its level
   says indirect off); NUWORLD_PCINDIRECT=on or =off overrides it. Any thread. */
void nw_lightpc_set_indirect(bool on);

#endif
