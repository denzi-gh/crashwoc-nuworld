#ifndef NW_GFX_PCTARGET_H
#define NW_GFX_PCTARGET_H

/* PC render targets (docs/render-surfaces.md): what a pass draws into or reads back, named by its role and described
   by what it holds. A consumer keeps a handle; nothing here knows a GS address, an alpha byte or a CLUT. The legacy
   surfaces reach it through one adapter (gfx/backend.c, NwBeSurf). Render thread only. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum NwPcFormat {
    NW_PCF_NONE,    /* no colour: a depth-only target */
    NW_PCF_RGBA8,
    NW_PCF_RGBA16F,
    NW_PCF_R8,
    NW_PCF_R16F,
} NwPcFormat;

/* What the colour means. Storage does not say: an RGBA16F target holds display colour after the tone pass. */
typedef enum NwPcEncoding {
    NW_PCE_DISPLAY, /* display-referred, as shown */
    NW_PCE_LINEAR,  /* scene radiance, before exposure and the display curve */
    NW_PCE_DATA,    /* not a colour: a mask, a meter */
} NwPcEncoding;

typedef enum NwPcFilter {
    NW_PCFILTER_NEAREST,
    NW_PCFILTER_LINEAR,
    NW_PCFILTER_MIPMAP, /* linear between its levels; the owner makes the levels after it draws */
} NwPcFilter;

typedef enum NwPcLifetime {
    NW_PCL_FRAME,      /* worth nothing after the frame that filled it */
    NW_PCL_PERSISTENT, /* kept across frames: a history, a snapshot */
} NwPcLifetime;

/* Slot and generation: a handle kept past its target's release, or its remaking, finds nothing. Zero is none. */
typedef struct NwPcTarget {
    uint16_t slot, generation;
} NwPcTarget;

typedef struct NwPcTargetDesc {
    const char *role;     /* a string that outlives the target: scene_colour, scene_copy, pause_snapshot ... */
    int width, height;    /* allocation extent, pixels */
    int view[4];          /* the visible rectangle in it (x, y, width, height from the bottom-left); all 0: the whole */
    NwPcFormat colour;
    bool depth;           /* its own 24-bit depth and 8-bit stencil */
    NwPcEncoding encoding;
    NwPcFilter filter;
    bool clamp;           /* sampling stops at the edge (else the GL default, repeat) */
    int levels;           /* mip levels it may hold beyond the first (who draws it makes them) */
    NwPcLifetime lifetime;
} NwPcTargetDesc;

/* Since the last nw_pctarget_frame, and what is allocated now. Bytes are of the pixels moved or held. */
typedef struct NwPcTargetStats {
    uint32_t copies, resolves, allocations;
    uint64_t copy_bytes, resolve_bytes;
    uint64_t bytes, peak_bytes;
    uint32_t targets;
} NwPcTargetStats;

#define NW_PCT_COLOUR 1u
#define NW_PCT_DEPTH 2u
#define NW_PCT_STENCIL 4u

bool nw_pctarget_valid(NwPcTarget h);

/* The target as d describes it: made if *h is none or stale, remade if its storage differs (extent, format, depth,
   filter, levels), else only its view follows: the encoding is d's when it is made, then set_encoding's. A new or remade one is black, opaque, depth far, stencil 0;
   keep: remade, it takes the old picture scaled to its size. Leaves the framebuffer that was bound, bound.
   False (*h none, the reason logged once per role): no slot left, a size the GL refuses, or an incomplete framebuffer. */
bool nw_pctarget_ensure(NwPcTarget *h, const NwPcTargetDesc *d, bool keep);
void nw_pctarget_free(NwPcTarget *h);
const NwPcTargetDesc *nw_pctarget_desc(NwPcTarget h); /* NULL: none */

/* How the draws that follow go into it: samples > 1 through multisampled buffers (resolved before a read),
   under its own depth or depth_of's (same extent; none: its own). Leaves its draw framebuffer bound. */
void nw_pctarget_use(NwPcTarget h, int samples, NwPcTarget depth_of);
void nw_pctarget_trim(NwPcTarget h); /* its multisampled buffers given back */
bool nw_pctarget_multisampled(NwPcTarget h);

/* Bound for drawing; it is the current target until another is. A write: its epoch moves on. */
void nw_pctarget_bind(NwPcTarget h);
NwPcTarget nw_pctarget_current(void);
/* Draws went into it since the count was last read: a snapshot of an older epoch is stale. */
void nw_pctarget_wrote(NwPcTarget h);
uint32_t nw_pctarget_epoch(NwPcTarget h);
/* A draw sampled it: counted by role, for the run's totals (NUWORLD_TARGET_STATS). */
void nw_pctarget_sampled(NwPcTarget h);

/* Multisampled draws into its textures, if any are owed; the current target's framebuffer is bound again after. */
void nw_pctarget_resolve(NwPcTarget h);
unsigned nw_pctarget_colour(NwPcTarget h);   /* its texture, as last resolved; 0: none */
unsigned nw_pctarget_depth(NwPcTarget h);
unsigned nw_pctarget_fbo(NwPcTarget h);      /* over its textures */
unsigned nw_pctarget_draw_fbo(NwPcTarget h); /* where draws go: the multisampled one while it is in use */
bool nw_pctarget_linear(NwPcTarget h);       /* its colour is radiance now */
void nw_pctarget_set_encoding(NwPcTarget h, NwPcEncoding e);

/* Pixels of src (a resolving copy, if it is multisampled and the sizes agree; else resolved first) into dst;
   from and to are x, y, width, height, NULL the whole target. bits: NW_PCT_*. smooth: filtered when scaled (colour
   only). The scissor does not cut it. The current target's framebuffer is bound again after. False: nothing copied. */
bool nw_pctarget_copy(NwPcTarget dst, NwPcTarget src, const int from[4], const int to[4], unsigned bits, bool smooth);
/* The same from the framebuffer bound for drawing now, whoever it belongs to, which stays bound. ok, when given,
   takes whether the GL accepted the copy (a depth of another format is refused): the errors pending are dropped. */
bool nw_pctarget_grab(NwPcTarget dst, const int from[4], const int to[4], unsigned bits, bool smooth, bool *ok);

/* The two targets exchange their colour textures (same extent and format): what was drawn into a becomes b's
   picture without a copy. False: they differ. */
bool nw_pctarget_swap_colour(NwPcTarget a, NwPcTarget b);

/* Once a frame, after it is drawn: the counts since the last call go to out (NULL: dropped) and start again. */
void nw_pctarget_frame(NwPcTargetStats *out);
void nw_pctarget_shutdown(void);

#endif
