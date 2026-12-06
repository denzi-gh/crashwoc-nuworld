/* The frame's screen effects on the PC (docs/render-surfaces.md): the blur under the fog, the heat and underwater
   haze, the candles' haze and the depth-gated glows, each a native pass over the scene's colour and depth as typed
   targets hold them (gfx/pctarget.h). Nothing of the GS's depth palettes, its blend register or its addresses: the
   game thread records what each effect means, in the frame's own pixels and the view's depths, and where it draws
   (NW_CMD_PCBLUR, NW_CMD_PCHAZE, NW_CMD_PCCANDLES, NW_CMD_PCSPOT).

   The frame's pixels: x right, y down, from the view's top-left, a pixel's centre at its number and a half, whatever
   the size the frame is drawn at. Depths are the view's, game units from the camera. */
#ifndef NUWORLD_GFX_PCFX_H
#define NUWORLD_GFX_PCFX_H

#include <stdbool.h>
#include <stdint.h>

/* The game's fog by depth: none up to near, whole from far, a cosine between. A level that clears its fog
   (NuLightFogClear) holds it at half or more from floor_from on, and cuts what passes half up to cut_to. */
typedef struct NwPcRamp {
    float near, far;
    float zscale, zoffset; /* the frame's depth: a view depth z is stored as zscale / z + zoffset of 2^23 - 1 steps */
    bool clear;
    float floor_from, cut_to;
} NwPcRamp;

/* The blur under the fog: each pixel drawn towards the one `shift` pixels to its right, tinted, by the fog's ramp
   times weight (past 1 it overshoots, as the game's does). */
typedef struct NwPcBlur {
    bool on;
    NwPcRamp ramp;
    float weight;
    float tint[3]; /* display values, 1 leaves the colour */
    float shift;
} NwPcBlur;

enum { NW_PCFX_WARP_COLS = 24, NW_PCFX_WARP_ROWS = 32 };

/* The haze's displacement field: at each node of a grid over the frame (cell pixels apart, cols + 1 by rows + 1 of
   them) how far, in pixels, the picture is moved. */
typedef struct NwPcWarp {
    int32_t cols, rows;
    float cell[2];
    float move[NW_PCFX_WARP_ROWS + 1][NW_PCFX_WARP_COLS + 1][2];
} NwPcWarp;

/* The heat or underwater haze: beyond `from` the frame moved by the field, tinted, laid over itself by the fog's ramp
   times opacity (by_fog) or by opacity alone. */
typedef struct NwPcHaze {
    bool on;
    NwPcWarp warp;
    NwPcRamp ramp;
    bool by_fog;
    float from;
    float tint[3]; /* display values, 1 leaves the colour */
    float opacity;
} NwPcHaze;

/* The candles' haze: the frame moved by the field, showing through a mask the candles' own quads drew (their
   material's alpha, hidden where the scene stands before them). NW_CMD_PCCANDLES with count 0 opens the mask, the
   quads follow as ordinary draws, count 1 lays the moved frame over rect of the target. */
typedef struct NwPcCandles {
    bool on;
    NwPcWarp warp;
    float rect[4]; /* x0, y0, x1, y1: the frame's pixels the quads reach */
} NwPcCandles;

enum { NW_PCSPOT_TINT, NW_PCSPOT_DARK, NW_PCSPOT_ADD };
enum { NW_PCFX_SPOTS = 8 };

/* A glow in the depth of the scene: a sphere of light the scene's surfaces show where they stand inside it, strongest
   a little before its middle. Over an ellipse of the frame, whole at its centre, `rim` at its edge.
   TINT: the scene pushed away from colour (C + (C - colour) A); ADD: colour A added; DARK: the whole frame becomes
   colour + C A, the dark of a cave with the light's reach left in it. */
typedef struct NwPcSpot {
    int32_t mode;
    float centre[2], radius[2]; /* the frame's pixels */
    float far, depth;           /* the sphere's far side and how deep it is, view depths */
    float front;                /* scene nearer than this hides it; 0: nothing does */
    float zscale, zoffset;
    float colour[3];            /* display values */
    float strength;             /* A at the best depth: 1 is the colour whole; to 2 */
    float base;                 /* A's part that does not depend on depth */
    float inner, rim;           /* what multiplies A at the ellipse's centre and at its edge (and past it for DARK) */
} NwPcSpot;

struct rndrstream_s;
struct numtl_s;

/* Game thread (pcfx_rec.c). The player's option ([video] pc_effects, NUWORLD_PCFX): off, the game's own passes draw
   through the legacy surfaces, the reference. */
void nw_pcfx_set_option(bool on);
bool nw_pcfx_enabled(void);
/* Each at this point of stream. */
void nw_rndr_pc_blur(const NwPcBlur *blur, struct rndrstream_s *stream);
void nw_rndr_pc_haze(const NwPcHaze *haze, struct rndrstream_s *stream);
void nw_rndr_pc_candles(const NwPcCandles *candles, struct rndrstream_s *stream, bool lay);
void nw_rndr_pc_spot(const NwPcSpot *spot, struct rndrstream_s *stream);

/* Render thread (pcfx.c). What every pass draws over: the target bound, its size in pixels and the view's rectangle
   in it (GL's, from the bottom-left), the frame's size, and the scene as it stood before the pass, colour and depth,
   texel for pixel (0: the pass that needs it is left out). */
typedef struct NwPcFxFrame {
    int view[4];
    float width, height; /* the frame's pixels across the view */
    unsigned colour, depth;
    bool linear;         /* the target holds radiance: display colours are decoded, the result left unclamped */
} NwPcFxFrame;

void nw_pcfx_blur(const NwPcFxFrame *f, const NwPcBlur *blur);
void nw_pcfx_haze(const NwPcFxFrame *f, const NwPcHaze *haze);
/* mask: the candles' mask, texel for pixel, its alpha how much of the moved frame shows. */
void nw_pcfx_candles(const NwPcFxFrame *f, const NwPcCandles *candles, unsigned mask);
void nw_pcfx_spot(const NwPcFxFrame *f, const NwPcSpot *spot);
void nw_pcfx_shutdown(void);

#endif
