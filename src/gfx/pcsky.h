/* A level's sky and fog on the PC (docs/formats/sky.md): the gradient with the sun's disc behind the scene, and the
   fog over what the frame has drawn, from the depth each pixel holds. Native shaders (assets/shaders/pcsky.*.glsl);
   nothing of the GS's depth palettes.

   The game thread fills the packet's NwPcSky and NwPcFog once a frame (port/skypc.c, gfx/nulight.c) and records where
   each draws with a command (NW_CMD_PCSKY, NW_CMD_PCFOG), which gives it its view too. */
#ifndef NUWORLD_GFX_PCSKY_H
#define NUWORLD_GFX_PCSKY_H

#include <stdbool.h>
#include <stdint.h>

/* The background. Colours linear, as the profile's decoded once. */
typedef struct NwPcSky {
    bool on;
    float zenith[3], horizon[3], ground[3], power;
    bool sun;           /* the disc shows: the profile has a sun and it is above the horizon */
    float sun_dir[3];   /* towards it, the world's */
    float sun_col[3];   /* the level's sun as the lights have it (NwPcWorld.sun_col's units) */
    float sun_radius;   /* radians */
    float sun_glow;
} NwPcSky;

/* GAME is the game's own cosine as its blend reaches it: on an 8-bit frame the amount is held in the game's steps
   and what is laid loses its fraction, so a fog of almost no opacity lays nothing. In radiance it is COSINE.
   COSINE and EXPONENTIAL are a profile's, as written. */
enum { NW_PCFOG_COSINE = 1, NW_PCFOG_EXPONENTIAL = 2, NW_PCFOG_GAME = 3 };

/* The fog. A = opacity x the model's curve; the pixel becomes C (1 - A) + colour A. */
typedef struct NwPcFog {
    bool on;
    int32_t model;
    float colour[3];       /* linear */
    float near, far;       /* cosine: view depth, game units */
    float opacity;         /* the player's fog strength already in it */
    float density;         /* exponential: per game unit of distance from the camera */
    float zscale, zoffset; /* the frame's depth: the GS Z of a view depth z is zscale / z + zoffset */
    bool sky;              /* pixels nothing wrote depth to are fogged as the far plane is */
    bool clear;            /* the level clears its fog (NuLightFogClear), cosine only: at half or more from the view
                              depth floor_from on, and none up to cut_to where it would pass half */
    float floor_from, cut_to;
    bool staged;           /* drawn where the scene's blended draws begin (NW_CMD_PCFOG with count 1), not at its own
                              command: what the scene draws from there to that command takes it by its own depth */
} NwPcFog;

struct numtl_s;
struct rndrstream_s;

/* Game thread (pcsky_rec.c). The frame's background, drawn in the place of a draw of mtl (the scene's sky artwork it
   stands for); of several in one view the renderer draws the first. */
void nw_rndr_pc_sky(const NwPcSky *sky, struct numtl_s *mtl);
/* The frame's fog, drawn at this point of stream. */
void nw_rndr_pc_fog(const NwPcFog *fog, struct rndrstream_s *stream);
/* The player's option ([video] pc_fog_layers, NUWORLD_PCFOGLAYERS): the fog goes over the scene's opaque draws and
   each blended one after takes it by its own depth; off, the whole fog lies over everything the scene drew, by the
   depth behind it, as the game's does. */
void nw_pcfog_set_layers(bool on);
bool nw_pcfog_layers(void);
/* Where a scene's blended draws begin in stream: the fog's place when it is staged. */
void nw_rndr_pc_fog_stage(struct rndrstream_s *stream);

/* Render thread. lv: the world to clip space of the command's view (as the backend's nw_be_screen gives it). Draws
   where the depth buffer is still clear. */
void nw_pcsky_draw(const NwPcSky *sky, const float lv[16]);
/* depth: the target's depth as a texture (a copy), its texels the target's pixels. */
void nw_pcsky_fog(const NwPcFog *fog, const float lv[16], unsigned depth);
struct NwGlFog;
/* The same fog as the draws that follow take it, fragment by fragment (gfx/gl.h): view is the view's rectangle in the
   target. False: no fog to take. */
bool nw_pcsky_fog_state(const NwPcFog *fog, const float lv[16], const int view[4], struct NwGlFog *out);
void nw_pcsky_shutdown(void);

#endif
