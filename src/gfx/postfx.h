/* Optional HDR effects. The scene and its history remain unmodified; no CPU pixel readbacks. */
#ifndef NW_GFX_POSTFX_H
#define NW_GFX_POSTFX_H

#include <stdbool.h>
#include <stdint.h>

typedef struct NwHdrEffects {
    float bloom_strength, bloom_threshold, bloom_knee;
    bool auto_exposure;
    float exposure_key, exposure_min, exposure_max, exposure_speed;
} NwHdrEffects;

typedef struct NwHdrPostOutput {
    unsigned bloom, exposure;
    int mask; /* bit 0 bloom, bit 1 exposure (a 1x1 texture of EV stops) */
} NwHdrPostOutput;

/* Render thread. rect is the visible scene's GL x/y/width/height, excluding allocation padding.
   clock is scene time in seconds, including interpolated redraws. Reset on level/camera cuts.
   Requires depth/stencil/scissor/blending disabled and colour writes enabled; leaves its FBO bound. */
NwHdrPostOutput nw_postfx_apply(unsigned scene, const int rect[4], const NwHdrEffects *effects,
                                float exposure_bias, double clock, uint32_t generation, bool cut);
void nw_postfx_reset(void);
void nw_postfx_shutdown(void);

#endif
