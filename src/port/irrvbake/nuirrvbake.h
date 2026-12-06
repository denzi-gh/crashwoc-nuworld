/* NuIrrvBake: the bake of a scene's irradiance volume, the GSP's IRRV and IRRP blocks (docs/gsp-spec.md, section 4;
   docs/lgt-spec.md, paragraph 7, phase 5).

   It reads a loaded GSP (port/gsp), gathers the triangles of its visible, opaque, non-sky meshes in the world, and
   from each probe of a grid over them casts the same rays in every direction. A ray that hits a triangle sees the
   surface's colour: the vertex colour times the material's mean texel (0x80 = 1, as the game draws it), in linear
   light. A ray that hits nothing sees the sky: one colour, or a level's sky profile along the ray. The rays are projected on first-order spherical harmonics, cosine
   convolved, so that a uniform sky of colour c gives E(n) = c for every normal: the volume can stand in for the
   level's global ambient. A probe whose rays mostly hit the back of surfaces is inside geometry; its validity w
   falls to 0.

   A bake is one moment of the sky. When the sky is a sum of colours (a profile's gradient, and its sun), the bake
   can also keep what each colour gave every probe: the probe's responses. The game then weighs them again when the
   colours change, and the indirect light follows the sky without another bake (IRRM and IRRR, docs/gsp-spec.md).

   Pure C: no files, no SDL, no GL. A probe depends only on the scene and the options, so the bake can be split over
   threads by probes and gives the same bytes in any order. */
#ifndef NUIRRVBAKE_H
#define NUIRRVBAKE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "port/gsp/nugscnpc.h"

#define NUIRRVBAKE_MAX_PROBES (1u << 24) /* the GSP's limit */

/* A sky that is not one colour: the linear radiance along a unit direction of the world. Called from every thread
   that bakes, so it reads its user data and writes nothing but out. */
typedef void (*NuIrrvBakeSky)(void *user, const float direction[3], float out[3]);

/* The colours a sky is a sum of, in this order: the gradient's zenith, horizon and ground, and the sun. */
enum { NUIRRVBAKE_ZENITH, NUIRRVBAKE_HORIZON, NUIRRVBAKE_GROUND, NUIRRVBAKE_SUN, NUIRRVBAKE_TERMS };

/* What each of those colours weighs along a unit direction: the radiance there is the sum of weight x colour. Called
   from every thread that bakes, as NuIrrvBakeSky. */
typedef void (*NuIrrvBakeWeights)(void *user, const float direction[3], float weights[NUIRRVBAKE_TERMS]);

typedef struct NUIRRVBAKEOPTIONS_s {
    float cell;          /* finite, positive spacing, widened to stay under max_probes. 0: 2 */
    uint32_t rays;       /* per probe; 0: 256 */
    uint32_t max_probes; /* 0: 2^18; a smaller budget than the scene's minimum grid is an error */
    float sky[3];        /* what a ray that hits nothing sees, in the game's units (the LGT's global ambient) */
    int converted;       /* IRRV flags bit 0: -1 from the scene's INFO origin, 0 no, 1 yes */
    /* A level's sky profile (docs/formats/sky.md) in sky[]'s place: what a ray that hits nothing sees along its
       direction, already linear whatever the scene's colour space. NULL: sky[]. */
    NuIrrvBakeSky sky_at;
    void *sky_user;
    /* A sun in that sky, which the probes' few rays would mostly miss: sun_at is what its disc and halo add to
       sky_at, and it is sampled apart, by rays of its own spread evenly over the disc (the cone of half-angle
       sun_disc about sun_dir, radians) and over the halo around it (out to sun_halo), each weighed by the solid
       angle it stands for. NULL: no sun. sun_rays: 0 for 128; half go to each. */
    NuIrrvBakeSky sun_at;
    float sun_dir[3], sun_disc, sun_halo;
    uint32_t sun_rays;
    /* The same sky as a sum, for the responses: sky_weights is sky_at's and sun_weights sun_at's (which a bake with
       a sun must then give too). NULL: the bake keeps no responses. The probes are the same either way. */
    NuIrrvBakeWeights sky_weights, sun_weights;
} NUIRRVBAKEOPTIONS_s;

typedef struct NUIRRVBAKE_s NUIRRVBAKE_s;

typedef struct NUIRRVBAKEINFO_s {
    float origin[3], cell;
    uint32_t n[3], flags; /* the IRRV row */
    uint32_t probes;      /* n[0] n[1] n[2] */
    uint32_t triangles;   /* gathered */
    uint32_t skipped_textures; /* formats the bake does not read (BC7, cube maps): their mean taken as mid grey */
    bool responses;       /* the options gave the sky as a sum: NuIrrvBakeResponses has something to say */
} NUIRRVBAKEINFO_s;

/* Gathers the scene's triangles and lays out the grid; NULL with a message when the scene has nothing to bake. The
   scene must outlive nothing: what the bake needs is copied. */
NUIRRVBAKE_s *NuIrrvBakeBegin(const NUGSCNPC_s *scene, const NUIRRVBAKEOPTIONS_s *options, char *error, size_t size);
const NUIRRVBAKEINFO_s *NuIrrvBakeInfo(const NUIRRVBAKE_s *bake);
/* Probes first to first + count - 1 (rows of IRRP), into out: thread-safe, and independent of the order. */
void NuIrrvBakeProbes(const NUIRRVBAKE_s *bake, uint32_t first, uint32_t count, float (*out)[16]);
/* The same probes, the same bytes, and beside each its responses (rows of IRRR): for each colour of the sky in
   turn, four floats as a probe's a, bx, by and bz, of which that colour is the factor. With every colour as the
   bake saw it, a probe is what its surfaces gave it plus the sum of colour x response; both are premultiplied by
   the probe's validity. A bake without the sky as a sum writes zeros. */
void NuIrrvBakeResponses(const NUIRRVBAKE_s *bake, uint32_t first, uint32_t count, float (*out)[16],
                         float (*responses)[16]);
/* The radiance a ray sees, linear (the tests' window into the bake). */
void NuIrrvBakeTrace(const NUIRRVBAKE_s *bake, const float from[3], const float dir[3], float out[3], bool *back);
void NuIrrvBakeEnd(NUIRRVBAKE_s *bake);

/* The bake's file, .irrv: the two blocks one after the other, each a 16-byte header (id, u16 version 1, u16 flags
   0, u64 size) and then the block's bytes, table header included (rows, row size, rows). A scene writer embeds
   these table payloads as GSP blocks. Returns the bytes needed; writes only when out is big enough. */
size_t NuIrrvBakeWrite(const NUIRRVBAKEINFO_s *info, const float (*probes)[16], uint8_t *out, size_t size);

/* The moment a bake with responses was made at (the row of IRRM): the sky's colours as its rays saw them, linear,
   in the responses' order (the sun's 0 0 0 when the bake has none), and what the responses hold fixed: the
   gradient's power and the direction towards the sun (0 0 0 without one). */
typedef struct NUIRRVBAKEMOMENT_s {
    float colour[NUIRRVBAKE_TERMS][3];
    float power;
    float sun_dir[3];
} NUIRRVBAKEMOMENT_s;

/* The same file with the responses after the volume: the blocks IRRM (one row of 64 bytes) and IRRR (a row of 64
   bytes a probe). Its first bytes are NuIrrvBakeWrite's. */
size_t NuIrrvBakeWriteResponses(const NUIRRVBAKEINFO_s *info, const float (*probes)[16],
                                const NUIRRVBAKEMOMENT_s *moment, const float (*responses)[16], uint8_t *out,
                                size_t size);

#endif /* NUIRRVBAKE_H */
