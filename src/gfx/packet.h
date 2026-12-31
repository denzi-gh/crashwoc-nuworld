/* The frame of draws the game thread hands the renderer each tick; GL-free. */
#ifndef NUWORLD_GFX_PACKET_H
#define NUWORLD_GFX_PACKET_H

#include <stdbool.h>
#include <stdint.h>

#include "gfx/gem.h"
#include "gfx/meteor.h"
#include "gfx/mtl.h"
#include "gfx/pcfx.h"
#include "gfx/pclit.h"
#include "gfx/pcptl.h"
#include "gfx/pcsky.h"
#include "gfx/tex.h"
#include "gfx/vif.h"
#include "gfx/vu.h"
#include "port/gsp/nugscnpc.h"

struct numtl_s;

/* What the clouds option does with a geom (src/gfx/cloudvol.c), set as its scene loads (src/port/cloudscn.c). */
typedef enum NwCloudKind {
    NW_CLOUD_NONE,
    NW_CLOUD_PUFF, /* a flat cloud card: drawn as a volumetric cloud instead */
    NW_CLOUD_SKY,  /* a sky dome: drawn, then a sky of its own over it, clouds and all */
    NW_CLOUD_SUN,  /* the sun's card: left out, the sky draws the sun where it stands */
} NwCloudKind;

struct NwGpuModelPC;

typedef struct NwGpuCloud {
    uint8_t kind;         /* an NwCloudKind */
    float min[3], max[3]; /* PUFF: the volume, in the geom's object space; SUN: the card's bounds */
    float shape[3];       /* PUFF: object space to the cloud's own, where its noise is round: the instance's scale */
    float sun[3];         /* the scene's sun, world */
    bool sun_ok;
    float front[3]; /* SKY: where the storm gathers first, world */
    float weather;  /* SKY: how stormy its sky is when no storm runs, 0 fair to 1 overcast */
    float seed;     /* PUFF: where in the noise it starts, 0-1 */
} NwGpuCloud;

/* Made on the game thread, uploaded and freed on the render thread. */
typedef struct NwGpuMesh {
    NwVifMesh mesh;
    unsigned int vao, vbo, ibo;
    float bounds[2][3];
    NwGpuCloud cloud;
    bool heroes_picture; /* control.gsc's picture of the heroes in the door, left out where their models stand in
                            it (src/port/silhouette.c) */
    const struct NwGpuModelPC *pc; /* a PC model's piece: the model, whose part pc_part the PC models' renderer
                                      draws in this mesh's place where it can (gfx/modelpc.h); NULL none */
    uint32_t pc_part;
} NwGpuMesh;

typedef struct NwGpuTex {
    NwTex tex;
    NwVuTexture gl;
    unsigned int pc; /* the PC path's RGBA8 copy with its mips (gfx/pclit.c), made on first use; 0 none */
    /* A PC model's texture as its file holds it (BC1, BC3, BC7, RGBA16F; gfx/nutex.c nw_texture_pc), its data owned:
       the PC path uploads it so, tex holding level 0 as RGBA8 for the old path. width 0: none. */
    NUGSCNPCTEXTURE_s native;
} NwGpuTex;

/* The levels the PC path samples: the file's own where it uploads them, else the host copy's. */
static inline uint32_t nw_gpu_tex_levels(const NwGpuTex *t)
{
    return t->native.width ? t->native.levels : t->tex.nlevels;
}

typedef struct NwGpuSprites {
    NwVifSprites sprites;
    unsigned int vao, vbo, ibo;
} NwGpuSprites;

/* Uka Uka's halo, set as his model loads (src/port/ukauka.c): the skin is the flat card behind his mask, and the
   renderer draws his aura round the mask in its place (gfx/ukaaura.h). */
typedef struct NwGpuAura {
    bool on;
    uint8_t joint; /* the mask's joint in the skin's palette: the aura lives in its bind space */
} NwGpuAura;

typedef struct NwGpuSkin {
    NwVifSkin skin;
    unsigned int vao, vbo, ibo;
    unsigned int deltas, delta_tex;
    const struct NwGpuModelPC *pc; /* as NwGpuMesh's */
    uint32_t pc_part;
    NwGpuAura aura;
} NwGpuSkin;

/* The back or front buffer or a target's GS address (0: none), tw x th a power of two. */
#define NW_SURF_BACK (-1)
#define NW_SURF_FRONT (-3)
/* The pause menu's background (game/main.c pause_rt): the frame as the game was paused, kept until it goes on. A
   role, not a GS address: gfx/ps2txtr.c gives it to that one texture. (-2 and -4 are the GS Z buffer's ids.) */
#define NW_SURF_PAUSE (-5)
/* The stencil shadows' mask (NuRndrShadow's target, NuLgtHSurf[2]): where the volumes left the scene in shadow,
   squeezed as the game draws it. A role likewise. */
#define NW_SURF_SHADOW (-6)
/* The frame as the game draws it into a texture of its own for a material to read (the glass characters' grab, the
   legacy scenes' water grab): NW_SURF_GRAB less the texture's id. A role likewise: the texture, wherever the game
   puts it in the GS's memory, where the two would share one address. */
#define NW_SURF_GRAB (-0x100)

typedef struct NwSurf {
    int32_t addr;
    uint16_t tw, th;
    bool tcc;
} NwSurf;

typedef enum NwCmdOp {
    NW_CMD_DRAW,
    NW_CMD_DRAW_OT, /* some of its mesh's triangles, in their order in NwPacket.idx */
    NW_CMD_CLEAR, /* NuRndrClear: the scissor rectangle's colour and Z */
    NW_CMD_RECT,
    NW_CMD_SPRITES,
    NW_CMD_TARGET,
    NW_CMD_SKIN,
    NW_CMD_VERTS,   /* vertices made this frame, in NwPacket.verts */
    NW_CMD_PARTICLES,
    NW_CMD_VOLUMES, /* the back buffer's Z, squeezed, and the stencil 0x7F */
    NW_CMD_WAVES,   /* a water material's wave table, which the draws after it read */
    NW_CMD_CLOUDS,  /* NwPacket.clouds drawn round their sphere, depth-tested with this command's view */
    NW_CMD_SCENEPC, /* a PC scene's mesh (gfx/scenepc.h): first the mesh, count its material row or none */
    NW_CMD_DISPLAY, /* end of scene radiance, including a frame whose interface emits no draws */
    NW_CMD_PCSKY,   /* NwPacket.pcsky drawn behind what this command's view has drawn (gfx/pcsky.h) */
    NW_CMD_PCFOG,   /* NwPacket.pcfog over the target, by the depth this command's view left */
    NW_CMD_PCBLUR,  /* NwPacket.pcblur, pchaze, pccandles (with the command's material) and pcspots[count] over the
                       target (gfx/pcfx.h) */
    NW_CMD_PCHAZE,
    NW_CMD_PCCANDLES,
    NW_CMD_PCSPOT,
} NwCmdOp;

struct NwGpuScenePC;

/* nuwater's animateWater table at VU 0x1B2: per wave the camera-space texcoord offset (x, y), 1, the local y lift. */
typedef struct NwWaves {
    float wave[32][4];
} NwWaves;

/* An effect list as unpacked to VU 0x3C-0xBF; tri is 64 entries by age of corner offsets and colour. */
typedef struct NwPtlList {
    float head[4]; /* [1] the gravity, [3] the time */
    int32_t uv[4][2];
    uint32_t pad[4];
    uint32_t tri[64][8];
} NwPtlList;

/* As its set holds it; rate is how fast it ages. */
typedef struct NwPtl {
    float pos[3], birth;
    float mom[3], rate;
} NwPtl;


#define NW_ZCLUT_ZERO 0x100u
#define NW_ZCLUT_WRAP 0x200u

typedef struct NwZClut {
    uint32_t clut[256];
    uint32_t shift, base;
    uint32_t far, near;
    bool clear, spot;
    uint32_t clear_z[2];
    bool alpha;
    uint8_t ad;
} NwZClut;

typedef enum NwVertsMode {
    NW_VERTS_GS,   /* GS coordinates (x, y 12.4, z), s and t x4096, unlit: a DIRECT GIF packet's */
    NW_VERTS_TRIS, /* points under the local matrix, s and t x4096, through the command's program */
    NW_VERTS_SPRITE, /* points under the local matrix, each corner moved by tex.zw GS units before the divide */
} NwVertsMode;

/* NuRndrSetViewMtx's world-to-GS matrix, XYOFFSET and SCISSOR. */
typedef struct NwView {
    float vs[16];        /* row-major, row vectors (vpsmtx) */
    int32_t xyoffset[2]; /* GS 12.4 */
    int32_t scissor[4];  /* x0, y0, x1, y1 */
    float faceon[4];     /* VU 0x16 (FaceYDirStream): cos yaw, viewport width / 10240, -sin yaw, height / 3584 */
    float cam[16];       /* the camera vs was made from (global_camera's matrix and scale), for interpolation */
    float camscale[3];
    uint32_t key; /* its camera's (src/gfx/interp.h); 0 none */
} NwView;

/* An object's matrix and joints, for interpolation. */
typedef struct NwBody {
    float wm[16];
    uint32_t first, count; /* into NwPacket.bones and .parents */
} NwBody;

#define NW_JOINT_NONE UINT16_MAX

typedef struct NwMtlSnap {
    NwMtlState gs;
    NwPcMtl pc; /* gfx/modelpcmtl.h; set: the renderer of PC models reads it in place of gs */
    const NwGpuTex *maps[3]; /* pc's normal, emissive and ORM maps, taken from the game's table with the material */
    float diffuse[4];
    float fx[16];   /* nw_rndr_mtl_fx's (NW_MTL_FX_LEN) */
    float vu[8];    /* VU 0x14-0x15 (numtl_s.vuattr): [0] [1] NuMtlAnimate's UV offset */
    int32_t row[2]; /* the STROW row: the offset x4096, for geoms that unpack their texcoords under STMOD 1 */
    const NwGpuTex *tex;
    int layer;
    NwUV uv;
    NwSurf surf; /* a texture in GS memory instead of tex */
    const void *key; /* the material, for interpolation */
    uint8_t wrap;    /* 1 u, 2 v: the offset scrolls, kept in 0-1 (NuMtlAnimate's mode 2) */
    NwGemInfo gem;
} NwMtlSnap;

#define NW_MTL_NONE UINT32_MAX   /* NwCmd.mtl of a command with no material */
#define NW_LIGHT_NONE UINT32_MAX /* NwCmd.light of an unlit draw */

typedef struct NwCmd {
    uint8_t op;
    bool display;                  /* UI/fade: composed after the scene tone mapping */
    uint16_t epoch;                 /* game thread only */
    uint32_t scope;                 /* game thread only */
    uint64_t key;                   /* the same draw in the frame before has it (src/gfx/interp.h); 0 none */
    uint32_t view;
    uint32_t mtl;                   /* into NwPacket.mtls, from material when the packet is published */
    uint32_t light;
    uint32_t pclight;               /* into NwPacket.pclights; NW_PCLIGHT_NONE: legacy lighting only */
    const void *mpg;                /* the microcode package (an NwVuProg) */
    const struct numtl_s *material; /* game thread only */
    const NwGpuTex *texture;        /* Explicit per-draw override, captured before the flush. */
    NwSurf texture_surf;
    int texture_layer;
    NwUV uv;
    bool texture_override;
    bool portal_hidden; /* SCENEPC colour only; retained in the packet for shadow casting */
    union {
        struct {
            union {
                const NwGpuMesh *mesh;
                const NwGpuSprites *sprites;
                const NwGpuSkin *skin;
                const struct NwGpuScenePC *scenepc;
            };
            float local[16];
            uint32_t first, count; /* into NwPacket.idx, joints, verts or ptls by op; WAVES: first into waves */
            uint32_t weights, nweights; /* SKIN: the blend-shape weights in NwPacket.weights */
            uint32_t scenetex;          /* SCENEPC: 1 + the scene's texture a texture animation shows, 0 its own */
            uint8_t mode;               /* VERTS: an NwVertsMode */
            uint16_t alpha;             /* VERTS: 0x100 | an ALPHA_1 written over the material's; 0 none */
            const NwGpuTex *clut;       /* VERTS: a CLUT over the material texture's, NULL none */
            uint32_t zclut;             /* VERTS: 1 + its depth CLUT in NwPacket.zcluts, 0 none */
            bool exact;                 /* VERTS: GS blend in the program for As past 0x80; no overlapping triangles */
            int8_t stencil;             /* VERTS: +1/-1 counted where Z passes; NW_STENCIL_SHADOWED: drawn at 0x80+ */
            uint32_t silhouette;
            float silhouette_scale;
            bool heroes_black;          /* DRAW/SKIN: one of control.cut's heroes in the door, black against the
                                           light; left out without the silhouettes option (src/port/silhouette.c) */
            bool grass;                 /* scene draw eligible for ordered instancing of PC vegetation */
            uint32_t ptllist;           /* PARTICLES: the effect list in NwPacket.ptllists */
            uint32_t pcptl;             /* PARTICLES: the effect's look in NwPacket.pcptls (gfx/pcptl.h);
                                           NW_PCPTL_NONE: the legacy path draws it */
            bool ptl_own;               /* PARTICLES: a group port/opening draws in a frame of its own
                                           (nw_rndr_particle_own_xform): its sprites as large as its matrix scales */
            uint32_t body;              /* 1 + index into NwPacket.bodies, 0 none */
            uint16_t joint;             /* the body's joint local hangs on; NW_JOINT_NONE: its matrix */
        };
        struct {
            int32_t xy[4]; /* the corners in GS 12.4 */
            float st[4];   /* s, t at each corner (Q 1) */
            uint8_t rgba[4];
        } rect;
        struct {
            uint8_t rgba[4];
            uint32_t z;   /* GS Z */
            uint8_t mask; /* 1 colour, 2 Z */
        } clear;
        struct {
            int32_t width; /* the pixels the target's Z takes the back buffer's width in */
        } volumes;
        struct {
            NwSurf surf;          /* addr 0: the port does not draw it; tcc false: PSMCT24, whose alpha draws leave */
            int32_t width, height; /* the target's pixels (nurndr_pixel_width, height) */
            bool zback;            /* the Z buffer is the back buffer's (-2), shared when the sizes match */
        } target;
    };
} NwCmd;

#define NW_STENCIL_SHADOWED 2

/* A sky drawn behind the frame (port/opening.c): right after the back buffer's clear, from the camera's axes in
   the world; on false: none. */
typedef struct NwSky {
    bool on;
    float right[3], up[3], fwd[3]; /* the camera's axes */
    float time;                    /* seconds */
    float band[3];                 /* where the nebula gathers (a unit direction) */
} NwSky;

/* Clouds drawn by the renderer round a planet (port/opening.c): a shell between r_in and r_out round centre, above
   the planet's surface r_earth, lit from sun; on false: none. */
typedef struct NwClouds {
    bool on;
    float centre[3], r_earth, r_in, r_out;
    float sun[3];
    float time;    /* seconds */
    float opacity; /* 0 to 1 */
    /* passers-by: kind (0 none, 1 comet, 2 shooting star, 3 saucer), size, position xyz, heading xyz (unit) */
    float fx[4][8];
    NwMeteor meteor; /* and the burning rock that crosses now and then (gfx/meteor.h) */
    /* the opening's Universal globe (port/opening) over the station earth's tiles, its halo */
    float film_a;        /* its opacity, 0 none */
    float film_r;        /* its sphere's radius round centre (just outside the tiles) */
    float rot[3][4];     /* world to the map's frame: its rows */
    float halo;          /* the halo's strength round centre, 0 none */
    float halo_style;    /* 0 the film's (blue-white, billowing), 1 the station earth's (white, smooth) */
    const uint8_t *map;  /* its map, RGBA (land in alpha), map_w x map_h (port/opening's, kept while the game runs) */
    int map_w, map_h;
    /* the film UNIVERSAL's shadow on it: its letters on an arc round an upright axis of their own space */
    float text[4][4];    /* world to the text's space, rows (the fourth its place) */
    float text_arc[4];   /* the axis' z, the arc's radius, the mask's angles: from, span */
    float text_y[4];     /* the mask's heights: from, span; the shadow's strength (0 none) */
    float text_key[3];   /* the shadow's light, world, toward it (the film's, nearer the camera's way) */
    const uint8_t *mask; /* the letters' coverage over angle (x) and height (y), RGBA, mask_w x mask_h */
    int mask_w, mask_h;
    /* its light, the Corporate logo's */
    float look[4];       /* the continents' bevel, the coasts' sheen, the map's u at the tiles' u 0 */
    float cam[3][4];     /* the camera's right, up and back (toward the viewer), world */
    const uint8_t *cap;  /* its 6 matcaps side by side (sea, land of grey 64/128/192/255, coast), RGBA */
    int cap_w, cap_h;
} NwClouds;

typedef struct NwPacket {
    uint64_t seq;  /* 1 for the first published packet */
    int32_t vbcnt; /* nuvideo_global_vbcnt when it was published */
    uint64_t edge; /* the clock's edges then */
    bool storm_on; /* the intro's storm runs (src/port/cloudscn.c) */
    float storm;   /* how far: 0 a clear sky to 1 overcast */
    uint32_t xfade_id; /* a cross-dissolve (port/opening.c): the first packet of a new id keeps the frame shown */
    float xfade;       /* before it, drawn over this one at this opacity; 0 none */
    NwSky sky;
    NwClouds clouds;
    bool snap;     /* a cut: drawn without blending from the packet before */
    NwCmd *cmds;
    uint32_t ncmds, cmdcap;
    NwView *views;
    uint32_t nviews, viewcap;
    NwMtlSnap *mtls;
    uint32_t nmtls, mtlcap;
    NwLights *lights;
    uint32_t nlights, lightcap;
    NwPcLights *pclights; /* the PC path's (gfx/pclit.h) */
    NwPcShadow pcshadow;  /* the sun's shadows this frame (gfx/pcshadow.c); off unless the game sets them */
    NwPcWorld pcworld;    /* the level's lights in the world (gfx/pcworld.c); off unless the game sets them */
    NwPcSky pcsky;        /* the level's sky profile (gfx/pcsky.h); off unless the game sets them */
    NwPcFog pcfog;
    NwPcBlur pcblur;      /* the screen effects (gfx/pcfx.h), each drawn where its command stands */
    NwPcHaze pchaze;
    NwPcCandles pccandles;
    NwPcSpot pcspots[NW_PCFX_SPOTS];
    uint32_t npcspots;
    struct {
        uint32_t serial, flags;
        bool sky;           /* the sky's colours are given this frame: a volume with responses follows them */
        uint32_t step;      /* which hand-over of the sky this is: the same when a packet is drawn again */
        float colour[4][3]; /* NW_PCVOLUME_COLOURS */
    } pcvolume; /* the scene's irradiance volume (gfx/pcvolume.h), serial 0 none */
    const struct NwGpuScenePC *pcenvironment; /* first drawn scene's ENVM, shared by physical objects without one */
    uint32_t npclights, pclightcap;
    NwPcPtl *pcptls; /* the particle effects' looks of the PC path (gfx/pcptl.h) */
    uint32_t npcptls, pcptlcap;
    uint32_t *idx;
    uint32_t nidx, idxcap;
    float (*joints)[16]; /* the SKIN palettes, INV_WT times the joint matrices (row-major, row vectors) */
    uint32_t njoints, jointcap;
    float *weights;
    uint32_t nweights, weightcap;
    NwVuSpriteVertex *verts;
    uint32_t nverts, vertcap;
    NwPtlList *ptllists;
    uint32_t nptllists, ptllistcap;
    NwPtl *ptls;
    uint32_t nptls, ptlcap;
    NwZClut *zcluts;
    uint32_t nzcluts, zclutcap;
    NwWaves *waves;
    uint32_t nwaves, wavecap;
    NwBody *bodies;
    uint32_t nbodies, bodycap;
    float (*bones)[16]; /* model space */
    int16_t *parents;   /* within the body; -1 a root */
    uint32_t nbones, bonecap;
} NwPacket;

/* NULL on out of memory. */
NwCmd *nw_packet_cmd(NwPacket *p);
NwView *nw_packet_view(NwPacket *p, uint32_t *index);
NwMtlSnap *nw_packet_mtl(NwPacket *p, uint32_t *index);
NwLights *nw_packet_light(NwPacket *p, uint32_t *index);
NwPcLights *nw_packet_pclight(NwPacket *p, uint32_t *index);
NwPcPtl *nw_packet_pcptl(NwPacket *p, uint32_t *index);
uint32_t *nw_packet_idx(NwPacket *p, uint32_t n, uint32_t *first);
float (*nw_packet_joints(NwPacket *p, uint32_t n, uint32_t *first))[16];
float *nw_packet_weights(NwPacket *p, uint32_t n, uint32_t *first);
NwVuSpriteVertex *nw_packet_verts(NwPacket *p, uint32_t n, uint32_t *first);
NwPtlList *nw_packet_ptllist(NwPacket *p, uint32_t *index);
NwPtl *nw_packet_ptls(NwPacket *p, uint32_t n, uint32_t *first);
NwZClut *nw_packet_zclut(NwPacket *p, uint32_t *index);
NwWaves *nw_packet_waves(NwPacket *p, uint32_t *index);
/* The caller fills its n bones at .first and their parents at *parents. */
NwBody *nw_packet_body(NwPacket *p, uint32_t n, uint32_t *index, int16_t **parents);
/* Empties p, keeping its memory. */
void nw_packet_reset(NwPacket *p);

/* Game thread; publishing stamps it and makes it the newest for the renderer (returns its seq). */
NwPacket *nw_packet_building(void);
uint64_t nw_packet_publish(int32_t vbcnt);
/* How many frames the game has handed over so far: what tells one step of the game from the next. The game's
   thread only. */
uint64_t nw_packet_published(void);
/* The cross-dissolve every packet published from now on carries (NwPacket.xfade_id, xfade); game thread. */
void nw_packet_xfade(uint32_t id, float alpha);
/* The sky of the packet being built (none unless set while it is built); game thread. */
void nw_packet_sky(const NwSky *sky);
/* Render thread: the newest published packet, else the last one taken; NULL before the first. */
const NwPacket *nw_packet_take(void);
/* The same, and the packet it took before that one at *prev (NULL: none). */
const NwPacket *nw_packet_take_pair(const NwPacket **prev);

/* The frees come last: nw_gpu_take fences every op from NW_GPU_FREE_MESH on. */
typedef enum NwGpuOp {
    NW_GPU_UPLOAD_MESH,
    NW_GPU_UPLOAD_TEX,
    NW_GPU_UPLOAD_SPRITES,
    NW_GPU_UPLOAD_SKIN,
    NW_GPU_UPLOAD_SCENEPC, /* a PC scene's buffers and textures (gfx/scenepc.h) */
    NW_GPU_UPLOAD_MODELPC, /* a PC model's parts (gfx/modelpc.h) */
    NW_GPU_FREE_MESH,
    NW_GPU_FREE_TEX,
    NW_GPU_FREE_SPRITES,
    NW_GPU_FREE_SKIN,
    NW_GPU_FREE_SCENEPC,
    NW_GPU_FREE_MODELPC,
    NW_GPU_FREE_HOST, /* SDL_malloc'd memory the game thread's draws read until the fence */
} NwGpuOp;

typedef struct NwGpuJob {
    NwGpuOp op;
    void *obj;
    uint64_t fence; /* a free waits until a packet after this one is drawn */
} NwGpuJob;

/* Game thread: queues a job for the render thread, which owns the object after a free. */
void nw_gpu_queue(NwGpuOp op, void *obj);
/* Render thread, before drawing packet seq: moves the jobs due to *out (grown as needed) in queue order. */
uint32_t nw_gpu_take(uint64_t seq, NwGpuJob **out, uint32_t *cap);

#endif
