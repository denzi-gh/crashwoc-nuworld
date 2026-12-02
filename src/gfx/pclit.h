/* NuWorld's own lighting path for lit objects (docs/lgt-spec.md, paragraph 7): native GL shaders, float colours,
   hardware texture filtering, no VU programs and no GS arithmetic. It sits beside the legacy path (vu.c), which keeps
   drawing everything this path does not take. */
#ifndef NUWORLD_GFX_PCLIT_H
#define NUWORLD_GFX_PCLIT_H

#include <stdbool.h>
#include <stdint.h>

#define NW_PCLIT_POINTS 8
#define NW_PCSHADOW_SPOTS 16 /* shadowed spots a level may list; the nearest NW_PCSHADOW_SPOT_MAPS get maps */
#define NW_PCSHADOW_SPOT_MAPS 4
#define NW_PCLIGHT_NONE UINT32_MAX /* NwCmd.pclight of a draw the PC path does not light */

/* An object's lights, in world space. Colours are the game's light units (1 = the vertex colour as it is). */
typedef struct NwPcLights {
    float ambient[4];
    float dir[3][4];   /* towards the light: the sun, then two zones */
    float col[3][4];
    float shading[4];  /* x: 1 per pixel, 0 per vertex (the parity profile); y wrap, z rim, w specular */
    uint32_t points;
    float point[NW_PCLIT_POINTS][2][4]; /* position and 1/radius; colour and falloff (0 smooth, 1 linear) */
    /* A spot's cone: its aim scaled by 1 / (cos inner - cos outer), and cos outer times the same; 0 0 0 -1 a point
       light. clamp(dot(-to_light, xyz) - w, 0, 1) is the cone's light. */
    float cone[NW_PCLIT_POINTS][4];
    int32_t shadow[NW_PCLIT_POINTS]; /* the spot's index in NwPcShadow.spot, -1 none */
    /* Phase 5: the part of ambient that is the level's global ambient (rgb), and that part's share (w). Where the
       scene's irradiance volume lights (gfx/pcvolume.h), the volume takes its place: ambient - rgb + w x volume. */
    float indirect[4];
} NwPcLights;

/* The sun's shadows of a frame (phase 3, gfx/pcshadow.c): direction towards the light, the colour the level
   darkens to under a moving object's shadow, how far from the camera they reach, each map's side. */
typedef struct NwPcShadow {
    bool on;
    float dir[3];
    float colour[3];
    float range;
    int size;
    /* Phase 4: the level's shadowed spots, in the order NwPcLights.shadow counts them; live 0 is a spot turned off.
       They shade what the PC path lights, from the level and the moving objects alike. */
    uint32_t spots;
    struct { float pos[3], aim[3], outer, radius, live; } spot[NW_PCSHADOW_SPOTS];
} NwPcShadow;

/* Phase 5 (gfx/pcworld.c): every light of the level, in the world, for geometry lit per pixel as a whole (the scenes'
   `lit` shading), which no single object's block can light. Kinds: 0 point or spot, 1 zone (a local directional:
   cone.xyz its direction, towards the light), 2 local ambient, 3 shade. */
#define NW_PCWORLD_LIGHTS 128
typedef struct NwPcWorldLight {
    float pos[4];  /* position and 1/radius */
    float col[4];  /* colour times intensity times live; falloff (0 smooth, 1 linear) */
    float cone[4]; /* a spot's, as NwPcLights.cone; a zone's direction; 0 0 0 -1 otherwise */
    float kind[4]; /* x the kind, y the spot's index in NwPcShadow.spot (-1 none) */
} NwPcWorldLight;
typedef struct NwPcWorld {
    bool on;
    float ambient[4], sun_dir[4], sun_col[4];
    float shading[4]; /* as NwPcLights.shading */
    /* Phase 5 (gfx/pctone.h): x 1 linear light with the tone curve, y the exposure as a factor, z where the curve
       starts to bend (linear light). */
    float tone[4];
    int32_t indirect; /* nw_lightpc_indirect: which irradiance volumes light, 0 none, 1 new scenes', 2 all */
    uint32_t count;
    NwPcWorldLight light[NW_PCWORLD_LIGHTS];
} NwPcWorld;
void nw_rndr_pc_world_lights(const NwPcWorld *w);

/* Game thread (pclit_rec.c). The block every lit draw takes until the next change; NuRndrSetDirectionalLights ends
   it, and the legacy lights apply again. */
void nw_rndr_pc_lights(const NwPcLights *l);
/* Instead of one block: each lit draw asks fn for the lights at its local matrix's position (the scene's objects). */
typedef void (*NwPcWorldFn)(const float pos[3], NwPcLights *out);
void nw_rndr_pc_world(NwPcWorldFn fn);
void nw_pclit_clear(void);
/* This frame's shadows, into the packet being built (none unless set again next frame): the sun's (on) and the
   spots'. */
void nw_rndr_pc_shadow(const NwPcShadow *s);

/* A record's block, copied into the packet once per frame (nustream.c, as the legacy light blocks). */
typedef struct NwPcSnap {
    NwPcLights lights;
    float pos[3]; /* world: the draw's position the lights were taken at */
    bool world;
    uint64_t frame;
    uint32_t index;
} NwPcSnap;
/* The block of a draw of attr & 0x43 misc at local, NULL when the PC path does not light it. */
NwPcSnap *nw_pclit_snap(int misc, const float local[16]);
/* A new frame's arena: the snapshots of the last one are gone. */
void nw_pclit_frame(void);

/* Render thread (pclit.c). */
struct NwPacket;
struct NwCmd;
struct NwGpuTex;
struct NwVuMaterial;
/* Draws c (a DRAW, DRAW_OT or SKIN of the legacy program `program`, its VAO and index buffer bound) through the PC
   path: count indices from first. false: not a draw it takes, and nothing is drawn. lv: local x the view's matrix as
   the legacy path makes it, so both paths put every vertex in the same place. */
bool nw_pclit_draw(const struct NwPacket *p, const struct NwCmd *c, int program, const float lv[16],
                   const struct NwVuMaterial *m, int count, const void *first);
/* The legacy lights of a draw the PC path lights but does not draw, in NwLights' layout (dir, col, ambient). */
void nw_pclit_legacy(const NwPcLights *l, float dir[3][3], float col[3][3], float ambient[3]);
/* The backend's options, as the legacy path takes them: an NwTexFilter, and whether a pass may write alpha. */
void nw_pclit_filter(int filter);
void nw_pclit_alpha_writes(bool on);
void nw_pclit_texture_free(struct NwGpuTex *t);
/* The PC path's RGBA8 copy of t, made now if needed (0 when t has none: arrays, no texels). */
unsigned int nw_pclit_texture_of(struct NwGpuTex *t);
/* Shared with the other PC paths (gfx/pcptl.c): the texture's RGBA8 copy (0: none), the material's sampling on the
   bound texture, and whether a pass may write alpha. */
unsigned nw_pclit_rgba(struct NwGpuTex *t);
struct NwMtlState;
void nw_pclit_sample(const struct NwMtlState *s, uint32_t levels);
bool nw_pclit_alpha_on(void);
void nw_pclit_shutdown(void);

#endif
