/* NuTerrPC: a level's collision for the PC, NOME_PC.TER (docs/formats/ter.md, signature TERP).

   file.c reads the file into a NUTERRPC_s and checks everything the specification asks; records.c turns a piece's
   triangles into the records the game's terrain code takes (two triangles sharing a side, with their box and
   normals); surfaces.c reads assets/terrain/surfaces.txt, the names of the game's surface and layer numbers.

   Pure C: no files, no SDL, no game state, nothing of the decomp or of the PS2. The one bridge to the game is
   src/port/terrainpc_bridge.c. The editor's ter_format.py and ter_convert.py say the same in Python. */
#ifndef NUTERRPC_H
#define NUTERRPC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "port/nucorepc/nucorepc.h"

#define NUTERRPC_MAJOR 1
#define NUTERRPC_MINOR 1
#define NUTERRPC_NONE 0xFFFFFFFFu

enum {
    NUTERRPC_STATIC = 0,
    NUTERRPC_PLATFORM = 1,
    NUTERRPC_SKINNED = 2,
};

enum {
    NUTERRPC_PIECE_ROTATES = 0x1, /* a platform turns with its instance */
};

enum {
    NUTERRPC_TRI_CRUSH = 0x1, /* a crushing platform's face */
    NUTERRPC_TRI_PAIR = 0x2,  /* makes one record with the triangle after it */
};

#define NUTERRPC_MESH_VERTICES 0x10000u /* indices are 16-bit, from the mesh's first vertex */
#define NUTERRPC_GROUP_DEFAULT 16u      /* records per group when a mesh has no GRPS */
#define NUTERRPC_SINGLE_Y 65536.0f      /* norm[1].y of a record with one triangle, as the game reads it */

typedef struct NUTERRPCTRIANGLE_s {
    uint16_t v[3];    /* a, b, c from the mesh's first vertex */
    uint16_t surface; /* row of the surface names */
    uint8_t layer;    /* 0 none, else row of the layer names + 1 */
    uint8_t flags;    /* NUTERRPC_TRI_* */
} NUTERRPCTRIANGLE_s;

typedef struct NUTERRPCMESH_s {
    const char *name;
    uint32_t first_vertex, vertices;
    uint32_t first_triangle, triangles;
    uint32_t first_group;   /* NUTERRPC_NONE: groups of NUTERRPC_GROUP_DEFAULT */
    /* Worked out by the loader: */
    uint32_t record_count;  /* a record is a pair of triangles or one triangle */
    uint32_t *records;      /* the first triangle of each record, from the mesh's first triangle */
    uint32_t group_count;
    uint32_t *group_sizes;  /* records in each group */
} NUTERRPCMESH_s;

typedef struct NUTERRPCPIECE_s {
    const char *name;
    uint16_t kind;          /* NUTERRPC_STATIC, NUTERRPC_PLATFORM */
    uint16_t flags;         /* NUTERRPC_PIECE_* */
    uint32_t mesh;
    const char *special;    /* a platform: the .gsc special it follows; a fixed piece: NULL */
    float matrix[16];       /* rows 0-2 the axes, row 3 the position */
} NUTERRPCPIECE_s;

typedef struct NUTERRPCWALL_s {
    const char *name;
    uint32_t first_point, points;
    float bottom, top;      /* NaN for an open side */
} NUTERRPCWALL_s;

#define NUTERRPC_SKIN_INFLUENCES 4
typedef struct NUTERRPCSKINVERT_s {
    const char *bone[NUTERRPC_SKIN_INFLUENCES];
    float weight[NUTERRPC_SKIN_INFLUENCES];
} NUTERRPCSKINVERT_s;

typedef enum {
    NUTERRPC_SPHERE, NUTERRPC_BOX, NUTERRPC_CAPSULE, NUTERRPC_CYLINDER
} NUTERRPCSHAPEKIND;

typedef struct NUTERRPCSHAPE_s {
    uint16_t kind, surface;
    uint8_t layer;
    const char *special;    /* NULL for a fixed shape */
    float matrix[16];       /* local to the special when bound */
    float size[3];          /* box half-extents, or radius and axial half-length */
} NUTERRPCSHAPE_s;

typedef struct NUTERRPC_s {
    NUCOREPCARENA_s *arena;
    uint16_t minor;
    float (*vertices)[3];
    uint32_t vertex_count;
    NUTERRPCTRIANGLE_s *triangles;
    uint32_t triangle_count;
    NUTERRPCMESH_s *meshes;
    uint32_t mesh_count;
    NUTERRPCPIECE_s *pieces;
    uint32_t piece_count;
    const char **surfaces;
    uint32_t surface_count;
    const char **layers;
    uint32_t layer_count;
    NUTERRPCWALL_s *walls;
    uint32_t wall_count;
    float (*wall_points)[2]; /* x, z */
    uint32_t wall_point_count;
    NUTERRPCSHAPE_s *shapes;
    uint32_t shape_count;
    float (*normals)[3];     /* one per triangle, the converted file's originals; NULL when the file has none */
    uint16_t *groups;        /* GRPS; NULL when the file has none */
    uint32_t group_count;
    uint8_t *edge_masks;    /* EDGE, one suppress mask per triangle */
    NUTERRPCSKINVERT_s *skin; /* SKIN, one row per VERT */
} NUTERRPC_s;

/* a < b as IEEE orders them, whatever the calling thread does with tiny numbers: the game's thread treats them as
   zero, as the PS2 does, and a box taken with its own < would differ from the file's (CASTLE has a -9e-40). -0 and
   +0 are equal, as in IEEE; no NaN reaches a box. */
static inline bool NuTerrPCLess(float a, float b)
{
    uint32_t ua, ub;
    memcpy(&ua, &a, sizeof(ua));
    memcpy(&ub, &b, sizeof(ub));
    int64_t ka = ua >> 31 ? -(int64_t)(ua & 0x7FFFFFFFu) : (int64_t)ua;
    int64_t kb = ub >> 31 ? -(int64_t)(ub & 0x7FFFFFFFu) : (int64_t)ub;
    return ka < kb;
}

/* file.c: everything loaded is copied into the NUTERRPC_s, so the bytes can be freed after NuTerrPCLoad. */
bool NuTerrPCIsFile(const void *bytes, size_t size); /* starts with TERP */
NUTERRPC_s *NuTerrPCLoad(const void *bytes, size_t size, const char *where, NUCOREPCERROR_s *error);
void NuTerrPCFree(NUTERRPC_s *terr);

/* records.c: one record of a piece, as the game's terrain code takes it. */
typedef struct NUTERRPCRECORD_s {
    float box[6];        /* minx, maxx, miny, maxy, minz, maxz of the points used */
    float pnts[4][3];    /* a b c of the first triangle, d of the second (0 when alone) */
    float norm[2][3];    /* the second is (0, 65536, 0) when alone */
    uint16_t surface;    /* row of the surface names */
    uint8_t layer;       /* 0 none, else row of the layer names + 1 */
    bool crush;
    bool has_edges;
    uint8_t internal_edges; /* AB, BC, CA, BD, DC in the runtime record */
} NUTERRPCRECORD_s;

bool NuTerrPCTranslationOnly(const float matrix[16]);
/* The record'th record of the piece's mesh. A fixed piece whose matrix turns or scales has its points moved and its
   normals worked out again; otherwise points are the mesh's and normals the file's (or worked out without NORM). */
void NuTerrPCPieceRecord(const NUTERRPC_s *terr, const NUTERRPCPIECE_s *piece, uint32_t record,
                         NUTERRPCRECORD_s *out);
/* normalize((c - a) x (b - a)) in double, rounded to float; (0, 1, 0) for a triangle with no area. */
void NuTerrPCNormal(const float a[3], const float b[3], const float c[3], float out[3]);

/* surfaces.c: names to the game's numbers. */
#define NUTERRPC_SURFACE_MAX 15 /* TerSurface[16] */
#define NUTERRPC_LAYER_MAX 10   /* TerLayer[11]; layer 0 is "none" */
#define NUTERRPC_LAYER_BIT_BASE 32
#define NUTERRPC_LAYER_BITS 32

typedef enum {
    NUTERRPC_QUERY_MOVEMENT, NUTERRPC_QUERY_RAY, NUTERRPC_QUERY_HANDLE,
    NUTERRPC_QUERY_SHADOW, NUTERRPC_QUERY_CAMERA, NUTERRPC_QUERY_VEHICLE,
    NUTERRPC_QUERY_COUNT
} NUTERRPCQUERY;

typedef struct NUTERRPCLAYERBIT_s {
    const char *name;
    int16_t profile; /* legacy layer used for effects, or -1 */
} NUTERRPCLAYERBIT_s;

typedef struct NUTERRPCNAME_s {
    const char *name;
    int32_t number;
} NUTERRPCNAME_s;

typedef struct NUTERRPCMATERIAL_s {
    float friction, dust_height;
    uint16_t flags;
    int16_t step[2], enter, exit, bounce, dust, period, moving, excluded_level;
} NUTERRPCMATERIAL_s;

typedef struct NUTERRPCSURFACES_s {
    NUCOREPCARENA_s *arena;
    NUTERRPCNAME_s *surfaces;
    uint32_t surface_count;
    NUTERRPCNAME_s *layers;
    uint32_t layer_count;
    NUTERRPCMATERIAL_s material[2][NUTERRPC_SURFACE_MAX + 1]; /* surface, layer */
    NUTERRPCLAYERBIT_s layer_bits[NUTERRPC_LAYER_BITS];
    uint64_t queries[NUTERRPC_QUERY_COUNT];
    unsigned query_present;
} NUTERRPCSURFACES_s;

NUTERRPCSURFACES_s *NuTerrPCSurfacesLoad(const char *text, size_t size, const char *where, NUCOREPCERROR_s *error);
/* Keep defaults alive while using the result. A file without name rows for a kind inherits those names. */
NUTERRPCSURFACES_s *NuTerrPCSurfacesOverlay(const char *text, size_t size, const char *where,
                                          const NUTERRPCSURFACES_s *defaults, NUCOREPCERROR_s *error);
void NuTerrPCSurfacesFree(NUTERRPCSURFACES_s *table);
/* The game's number of a name; -1 when the table has none. Layer "none" (0) is never a name a file uses. */
int32_t NuTerrPCSurfaceNumber(const NUTERRPCSURFACES_s *table, const char *name);
int32_t NuTerrPCLayerNumber(const NUTERRPCSURFACES_s *table, const char *name);
/* Named legacy slots are exact, even if their numeric codes share a bit. */
uint64_t NuTerrPCLayerMask(const NUTERRPCSURFACES_s *table, const char *name);

typedef struct NUTERRPCCONTACT_s {
    float time, normal[3];
    bool overlap;
} NUTERRPCCONTACT_s;

/* A one-sided rectangle with optional open ends in Y. Coordinates are in collision space. */
bool NuTerrPCWallSweep(const float a[3], const float b[3], const float start[3], const float move[3],
                      float radius, float before, NUTERRPCCONTACT_s *contact);

typedef struct NUTERRPCPOSE_s {
    float axis[3][3], origin[3];
} NUTERRPCPOSE_s;

/* The pose maps shape coordinates into the query's collision space. */
bool NuTerrPCShapeSweep(const NUTERRPCSHAPE_s *shape, const NUTERRPCPOSE_s *pose, const float start[3],
                        const float move[3], float radius, float before, NUTERRPCCONTACT_s *contact);
void NuTerrPCShapeExtent(const NUTERRPCSHAPE_s *shape, const NUTERRPCPOSE_s *pose, float extent[3]);

typedef struct NUTERRPCBOX_s {
    float min[3], max[3];
} NUTERRPCBOX_s;

typedef struct NUTERRPCBVH_s NUTERRPCBVH_s;

typedef struct NUTERRPCHITS_s {
    uint32_t *items;
    uint32_t count, capacity;
} NUTERRPCHITS_s;

/* The tree owns a copy of the boxes. Results are returned in input order. */
NUTERRPCBVH_s *NuTerrPCBvhBuild(const NUTERRPCBOX_s *boxes, uint32_t count);
void NuTerrPCBvhFree(NUTERRPCBVH_s *bvh);
bool NuTerrPCBvhQuery(const NUTERRPCBVH_s *bvh, const NUTERRPCBOX_s *query, NUTERRPCHITS_s *hits);
void NuTerrPCHitsFree(NUTERRPCHITS_s *hits);

#endif /* NUTERRPC_H */
