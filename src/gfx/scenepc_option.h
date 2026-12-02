/* The player's choice of water for the PC scenes (docs/gsp-spec.md), apart from gfx/scenepc.h so that the frontend
   needs none of the renderer's headers. */
#ifndef NW_GFX_SCENEPC_OPTION_H
#define NW_GFX_SCENEPC_OPTION_H

#include <stdbool.h>

/* [video] water; NUWORLD_WATER=enhanced or =retail overrides it. Any thread. */
void nw_scenepc_set_water(bool enhanced);

#endif
