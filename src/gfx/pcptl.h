/* NuWorld's own path for particle effects (docs/ptl-analisi.md, strada B): the particle groups of effects read from a
   PTL 22 file, drawn with native GL shaders, float colours, the hardware's texture filtering, GL blending and the alpha
   test as discard. Nothing of the VU program's table or of the GS's arithmetic: the effect's look comes from the file's
   curves (src/port/ptlpc/look.c). The particles themselves are the game's, unchanged. It sits beside the legacy path
   (vu.c's PTL program), which keeps drawing the groups of effects read from disc files. */
#ifndef NUWORLD_GFX_PCPTL_H
#define NUWORLD_GFX_PCPTL_H

#include <stdbool.h>
#include <stdint.h>

#define NW_PCPTL_AGES 64
#define NW_PCPTL_NONE UINT32_MAX /* NwCmd.pcptl of a group the legacy path draws */

/* An effect's look at the game's 64 ages (the layout of src/port/ptlpc's NwPtlPCLook): the sprite's corners v0, v1,
   v2 in GS units before the divide, its colour, 1 being the game's 0x80, and its rules: x 1 for an effect in mode
   retail (docs/formats/ptl.md), whose colour and alpha are rounded down to the game's steps, as the game's
   renderer leaves them, before they reach the screen; 0 for the PC's own effects, which keep every value. flip and own:
   the flipbook and the image of an effect in mode pc: cols, rows, frames (0 no flipbook), frames a second (0
   once over the particle's life); the image's id (nw_pcptl_texture_add, 0 the material's texture), 1 its nearest
   filter, 1 a random first frame. vary, wobble and colour2: each particle's own values: its size factor and
   first angle and spin picked between two values, 1 spinning either way, the colour (0 a step an age, 1 blended
   between ages, 2 blended and each particle towards colour2), and the wobble the corners hold (x amplitude, widened,
   x cycles, y amplitude, y cycles), which a particle's own turn and size leave as it is. soft: fade into the
   geometry behind. lit: lights, set for each lit emitter. */
typedef struct NwPcPtl {
    float corner[NW_PCPTL_AGES][6];
    float colour[NW_PCPTL_AGES][4];
    float rules[4];
    float flip[4];
    float own[4];
    float vary[8];
    float wobble[4];
    float colour2[NW_PCPTL_AGES][4];
    float soft[4]; /* x the depth (game units) a sprite fades over into the geometry behind it, 0 none */
    /* the level's lights, as NwPtlPCLook's lit fields say (src/port/ptlpc/ptlpc.h) */
    float lit[4];
    float lit_frame[4][4];
    float lit_ambient[4];
    float lit_dir[3][4];
    float lit_col[3][4];
    float lit_point[8][2][4];
    float lit_cone[8][4];
    float trail[4];  /* x copies of each particle following it, y seconds between two */
    float repeat[4]; /* xyz the box round the camera the particles repeat in, w 1 on */
} NwPcPtl;

/* Render thread: a new run of the frame's packet begins (the depth copy of soft sprites is made again). */
void nw_pcptl_run_begin(void);

/* Any thread. An effect's own image (rgba: w x h RGBA8, rows from the top), kept for the process's life: the id its
   look names, 0 if it cannot be kept (src/gfx/pcptl_images.c). The render thread makes its GL texture the first time
   a group draws with it. */
uint32_t nw_pcptl_texture_add(const void *rgba, int w, int h);
/* Any thread: image id's pixels and size (src/gfx/pcptl_images.c); false: no such image. */
bool nw_pcptl_image(uint32_t id, const uint8_t **rgba, int *w, int *h);

/* Render thread. Draws the PARTICLES command c (the particle VAO bound, its attributes set) through the PC path: lv the
   local x view matrix and sprite the screen scales, as the legacy path makes them. false: a group it does not take
   (no look, or a blend GL cannot say), and nothing is drawn. */
struct NwPacket;
struct NwCmd;
struct NwGpuTex;
struct NwVuMaterial;
bool nw_pcptl_draw(const struct NwPacket *p, const struct NwCmd *c, const float lv[16], const float sprite[4],
                   const struct NwVuMaterial *m, struct NwGpuTex *tex);
void nw_pcptl_shutdown(void);

#endif /* NUWORLD_GFX_PCPTL_H */
