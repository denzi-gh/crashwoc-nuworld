/* NuIrrvBake: the bake of a scene's irradiance volume, the GSP's IRRV and IRRP blocks (docs/gsp-spec.md, section 4;
   docs/lgt-spec.md, paragraph 7, phase 5).

   It reads a loaded GSP (port/gsp), gathers the triangles of its visible, opaque, non-sky meshes in the world, and
   from each probe of a grid over them casts the same rays in every direction. A ray that hits a triangle sees the
   surface's colour: the vertex colour times the material's mean texel (0x80 = 1, as the game draws it), in linear
   light. A ray that hits nothing sees the sky. The rays are projected on first-order spherical harmonics, cosine
   convolved, so that a uniform sky of colour c gives E(n) = c for every normal: the volume can stand in for the
   level's global ambient. A probe whose rays mostly hit the back of surfaces is inside geometry; its validity w
   falls to 0.

   Pure C: no files, no SDL, no GL. A probe depends only on the scene and the options, so the bake can be split over
   threads by probes and gives the same bytes in any order. */
#ifndef NUIRRVBAKE_H
#define NUIRRVBAKE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "port/gsp/nugscnpc.h"

#define NUIRRVBAKE_MAX_PROBES (1u << 24) /* the GSP's limit */

typedef struct NUIRRVBAKEOPTIONS_s {
    float cell;          /* the distance between probes; the bake widens it to stay under max_probes. 0: 2 */
    uint32_t rays;       /* per probe; 0: 256 */
    uint32_t max_probes; /* 0: 2^18 */
    float sky[3];        /* what a ray that hits nothing sees, in the game's units (the LGT's global ambient) */
    int converted;       /* IRRV flags bit 0: -1 from the scene's INFO origin, 0 no, 1 yes */
} NUIRRVBAKEOPTIONS_s;

typedef struct NUIRRVBAKE_s NUIRRVBAKE_s;

typedef struct NUIRRVBAKEINFO_s {
    float origin[3], cell;
    uint32_t n[3], flags; /* the IRRV row */
    uint32_t probes;      /* n[0] n[1] n[2] */
    uint32_t triangles;   /* gathered */
    uint32_t skipped_textures; /* formats the bake does not read (BC7, cube maps): their mean taken as mid grey */
} NUIRRVBAKEINFO_s;

/* Gathers the scene's triangles and lays out the grid; NULL with a message when the scene has nothing to bake. The
   scene must outlive nothing: what the bake needs is copied. */
NUIRRVBAKE_s *NuIrrvBakeBegin(const NUGSCNPC_s *scene, const NUIRRVBAKEOPTIONS_s *options, char *error, size_t size);
const NUIRRVBAKEINFO_s *NuIrrvBakeInfo(const NUIRRVBAKE_s *bake);
/* Probes first to first + count - 1 (rows of IRRP), into out: thread-safe, and independent of the order. */
void NuIrrvBakeProbes(const NUIRRVBAKE_s *bake, uint32_t first, uint32_t count, float (*out)[16]);
/* The radiance a ray sees, linear (the tests' window into the bake). */
void NuIrrvBakeTrace(const NUIRRVBAKE_s *bake, const float from[3], const float dir[3], float out[3], bool *back);
void NuIrrvBakeEnd(NUIRRVBAKE_s *bake);

/* The bake's file, .irrv: the two blocks one after the other, each a 16-byte header (id, u16 version 1, u16 flags
   0, u64 size) and then the block's bytes, table header included (rows, row size, rows). gsp_tool copies the
   blocks into a GSP as they are. Returns the bytes needed; writes only when out is big enough. */
size_t NuIrrvBakeWrite(const NUIRRVBAKEINFO_s *info, const float (*probes)[16], uint8_t *out, size_t size);

#endif /* NUIRRVBAKE_H */
