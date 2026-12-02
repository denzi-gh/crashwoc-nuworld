/* The port's .TER loader (src/port/terrain.c): what the PC collision's bridge shares with it. */
#ifndef NUWORLD_PORT_TERRAIN_H
#define NUWORLD_PORT_TERRAIN_H

#include "nu_types.h"
#include "gamelib/terrain.h"

#define NW_TER_SITUS 0x800       /* terraininit's terr[] */
#define NW_TER_PICKUPS 128
#define NW_TER_BVH_SITUS (32767 - NW_TER_PICKUPS) /* packed hit headers and list indices are signed 16-bit */
#define NW_TER_NO_BOX 2147483648.0f /* a wall stretch the scan reads without its box (the file's 2147483647.0) */

/* ReadTerrain's last pass over the walls: every 16 points, the box of the stretch into the y of its first four. */
void nw_ter_wall_boxes(TerrainSetType *terrset);

#endif
