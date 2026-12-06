/* Phase 5 (docs/formats/lgt.md): the level's lights for what is lit per pixel by all of them, the new scenes' `lit`
   shading and the lit objects (gfx/pclit.c). Render thread. Each frame the lights of NwPacket.pcworld go to a buffer
   texture, and a grid of cells around the camera, in the world's x and z, lists the lights that reach each cell: a
   fragment loops over its cell's lights only. A grid in the world, not tiles of the screen: it needs nothing of the
   projection, holds for every view, and OpenGL 3.3 builds it without compute shaders. assets/shaders/pcworld.glsl
   reads it. */
#ifndef NUWORLD_GFX_PCWORLD_H
#define NUWORLD_GFX_PCWORLD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gfx/pclit.h"

#define NW_PCWORLD_GRID 64       /* cells a side */
#define NW_PCWORLD_CELL 4.0f     /* game units a cell: the grid covers 256 x 256 around the camera */
/* Lights a cell lists, the strongest at its centre when more reach it. A cell is a column through every height: the
   disc's levels put 25 in one at most (the hub; no other passes 11). pcworld.glsl has the stride as 32. */
#define NW_PCWORLD_PER_CELL 31
#define NW_PCWORLD_STRIDE (1 + NW_PCWORLD_PER_CELL)

struct NwPacket;

/* Pure: the grid for w around centre (x, z of the camera; snapped to whole cells into origin). cells gets, per
   cell row-major from (origin x, origin z), the count then the lights' indices. Lights outside the grid's square
   do not light it; a pixel outside the grid takes ambient and sun only. */
void nw_pcworld_bin(const NwPcWorld *w, const float centre[3], float origin[2],
                    uint16_t cells[NW_PCWORLD_GRID * NW_PCWORLD_GRID * NW_PCWORLD_STRIDE]);

/* Before the frame's commands: uploads the packet's world lights; false when there are none this frame. */
/* The view the level's lights are laid out around and its shadows are cast for: that of the first draw the PC
   lights light, as the level is drawn before what is laid over it; in a frame where no object is lit, the view most
   of the PC scene is drawn in (a sky's own view draws a few meshes, the level's the rest). UINT32_MAX: neither.
   pcworld_bin.c: pure. */
uint32_t nw_pcworld_view(const struct NwPacket *p);
bool nw_pcworld_frame(const struct NwPacket *p);
bool nw_pcworld_active(void);

/* The uniforms of a program that includes pcworld.glsl, located once per program. */
typedef struct NwPcWorldLocations {
    int lights, cells, grid, ambient, sun_dir, sun_col, shading;
} NwPcWorldLocations;
void nw_pcworld_locate(unsigned program, NwPcWorldLocations *loc);
/* Binds this frame's lists to the bound program (units 14 and 15); with none, sets u_world_grid.w to 0, and the
   shader lights with ambient and sun only. The sun's and the spots' shadows are pcshadow.c's uniforms. */
void nw_pcworld_bind(const NwPcWorldLocations *loc);
void nw_pcworld_shutdown(void);

#endif
