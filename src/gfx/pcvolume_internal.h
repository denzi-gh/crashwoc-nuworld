/* Between pcvolume_rec.c (game thread) and pcvolume.c (render thread). */
#ifndef NUWORLD_GFX_PCVOLUME_INTERNAL_H
#define NUWORLD_GFX_PCVOLUME_INTERNAL_H

#include "gfx/pcvolume.h"

/* A volume copied for the render thread: the header (probe NULL), then the four planes of RGBA floats. */
typedef struct NwPcVolumeData {
    NwPcVolume volume;
    float planes[];
} NwPcVolumeData;

/* Render thread: the newest volume handed over, now the caller's to free (SDL_free); NULL when none came. */
NwPcVolumeData *nw_pcvolume_take(void);

#endif
