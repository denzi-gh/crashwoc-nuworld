#ifndef NUWORLD_GFX_MODELPCMTL_H
#define NUWORLD_GFX_MODELPCMTL_H

/* The material of a PC model's part as its file says it (docs/formats/hgp.md 4.5, the MATL row): how it blends, what
   its alpha cuts, how its texture is read. The bridge hands these to the renderer beside the game's material
   (nw_rndr_mtl_pc), and the model renderer draws from them. The old models' materials, and a PC model's material the
   game has changed since it loaded (a fade that turns blending on), are read from the game's own state instead:
   nw_modelpcmtl_legacy says the same things from it. One drawing code takes either. */
#include <stdbool.h>
#include <stdint.h>

#include "gfx/mtl.h"

typedef enum NwPcMtlAlpha { NW_PCMTL_OPAQUE, NW_PCMTL_BLEND, NW_PCMTL_ADD, NW_PCMTL_SUBTRACT } NwPcMtlAlpha;
typedef enum NwPcMtlTest {
    NW_PCMTL_TEST_NONE,
    NW_PCMTL_TEST_DEPTH_CUTOFF,
    NW_PCMTL_TEST_MASK,
    NW_PCMTL_TEST_NEVER, /* no pixel passes: nothing is drawn until the game changes the material */
} NwPcMtlTest;
typedef enum NwPcMtlWrap { NW_PCMTL_REPEAT, NW_PCMTL_CLAMP, NW_PCMTL_MIRROR } NwPcMtlWrap;
/* How a part is lit (hgp.md 4.5 `shading`). LAMBERT, the zero, is the disc's: the game's program says the formula,
   skinned or rigid; LIT is drawn the same way, per pixel where the level has PC lights. */
typedef enum NwPcMtlShading {
    NW_PCMTL_SHADE_LAMBERT,
    NW_PCMTL_SHADE_BAKED,         /* the vertex colour */
    NW_PCMTL_SHADE_LAMBERT_ADD,   /* min(colour + diffuse x light, 255/128), alpha the colour's */
    NW_PCMTL_SHADE_LAMBERT_ALPHA, /* the colour; alpha x the lights' own, which the game's lights do not have */
    NW_PCMTL_SHADE_ENV,           /* diffuse; UV from the normal */
    NW_PCMTL_SHADE_LIT,
    NW_PCMTL_SHADE_UNLIT,         /* diffuse x colour */
} NwPcMtlShading;

/* The row's fields the renderer reads. set: they are the material's (false: read the game's state). */
typedef struct NwPcMtl {
    bool set;
    uint8_t alpha;   /* NwPcMtlAlpha */
    uint8_t test;    /* NwPcMtlTest */
    uint8_t filter;  /* 0 nearest, 1 linear */
    uint8_t mip;     /* 0 none, 1 trilinear */
    uint8_t wrap[2]; /* NwPcMtlWrap, u and v */
    uint8_t shading; /* NwPcMtlShading */
    float cutoff;    /* the test's alpha threshold, 0 to 1 */
    /* `lit` with a PBRM row (hgp.md 4.5, GSP's rules): metallic and roughness, lit per pixel with the environment */
    bool physical;
    float roughness, metallic; /* factors, times the ORM map's green and blue */
    float emissive[3];         /* linear, times the emissive map */
    int maps[3];               /* the game's textures of the normal, emissive and ORM maps; 0 none */
} NwPcMtl;

/* A material ready to draw. */
typedef struct NwPcMtlDraw {
    bool blended;
    NwMtlBlend blend;  /* blended: the frame's and the draw's shares */
    int fog;           /* gfx/gl.h NwGlFogKind */
    uint8_t depth;     /* 0 never, 1 always, 2 nearer or equal, 3 nearer */
    bool tested;       /* pixels under the threshold are another pass's, or nobody's */
    int threshold;     /* x128 */
    uint8_t compare;   /* how alpha passes: 5 at or over the threshold, 6 over it (the others are the old state's) */
    bool linear, mips; /* the texture's filter; mips: its smaller levels are read */
    uint8_t wrap[2];
    uint32_t passes;
    NwMtlPass pass[NW_MTL_PASSES];
} NwPcMtlDraw;

/* From the file's fields. */
void nw_modelpcmtl_draw(const NwPcMtl *m, NwPcMtlDraw *d);
/* From the game's state. false: a blend GL cannot say. */
bool nw_modelpcmtl_legacy(const NwMtlState *s, NwPcMtlDraw *d);

#endif
