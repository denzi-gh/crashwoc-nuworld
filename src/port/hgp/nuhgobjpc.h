/* NuHGobjPC: a model with a skeleton for the PC, NAME.HGP (docs/formats/hgp.md, signature HGP0).

   file.c reads the file into a NUHGOBJPC_s and checks everything section 4 of the specification asks: the
   container, the tables, the references, the blobs, the vertex formats, the influences. model.c holds what a model
   does with it: a vertex's influences as numbers, the matrices of a pose.

   The container, the strings, the textures and the materials are a PC scene's (src/port/gsp), and so are their
   types here. Pure C: no files, no SDL, no GL, no game state, nothing of the decomp or of the PS2. */
#ifndef NUHGOBJPC_H
#define NUHGOBJPC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "port/gsp/nugscnpc.h"
#include "port/nucorepc/nucorepc.h"

#define NUHGOBJPC_MAJOR 1
#define NUHGOBJPC_MINOR 0
#define NUHGOBJPC_NONE 0xFFFFFFFFu
#define NUHGOBJPC_MAX_JOINTS 0xFFFFu

/* Vertex uses past a scene's (NUGSCNPC_USE_...; a model has no wave) and the types they add. */
enum {
    NUHGOBJPC_USE_JOINTS = 7,
    NUHGOBJPC_USE_WEIGHTS = 8,
    NUHGOBJPC_USE_NORMAL_JOINT = 9,
    NUHGOBJPC_USE_JOINTS2 = 10,
    NUHGOBJPC_USE_WEIGHTS2 = 11,
    NUHGOBJPC_USES,
};
enum { NUHGOBJPC_U16X4 = 10, NUHGOBJPC_UNORM16X4 = 11, NUHGOBJPC_TYPES };

enum {
    NUHGOBJPC_PART_SORTED = 0x1,
    NUHGOBJPC_PART_NO_SHADOW = 0x4,
    NUHGOBJPC_PART_UV_ANIM = 0x8, /* follows its material's UV animation */
    NUHGOBJPC_PART_SHAPES = 0x10,
    NUHGOBJPC_PART_FLAGS = 0x1D,
};
enum { NUHGOBJPC_JOINT_FLAGS = 0x9 };
enum { NUHGOBJPC_ROLE_JOINT = 0, NUHGOBJPC_ROLE_LOCATOR = 1 };
enum { NUHGOBJPC_ELLIPSOID, NUHGOBJPC_CYLINDER, NUHGOBJPC_SPHERE, NUHGOBJPC_MESH };
enum { NUHGOBJPC_PROXY_VOLUME = 0x1, NUHGOBJPC_PROXY_SOFT = 0x2, NUHGOBJPC_PROXY_COLLISION = 0x4 };
enum { NUHGOBJPC_PROXY_ROUND_CAPS = 0x1 };

typedef struct NUHGOBJPCTEXTURE_s {
    NUGSCNPCTEXTURE_s t;
    uint32_t content_hash; /* a hint for sharing, 0 not given; never trusted alone */
} NUHGOBJPCTEXTURE_s;

typedef struct NUHGOBJPCJOINT_s {
    const char *name;
    uint32_t parent; /* a lower row, NONE for a root */
    uint32_t flags;
    float pivot[3];
    float orient[12], bind[12], inverse_bind[12]; /* 3 x 4, row vectors, translation last */
} NUHGOBJPCJOINT_s;

typedef struct NUHGOBJPCLOCATOR_s {
    const char *name;
    uint32_t joint; /* NONE: model space */
    float matrix[12];
} NUHGOBJPCLOCATOR_s;

typedef struct NUHGOBJPCROLE_s {
    uint8_t kind;
    uint32_t slot, target; /* target NONE: the slot is empty */
} NUHGOBJPCROLE_s;

typedef struct NUHGOBJPCFORMAT_s {
    const NUGSCNPCELEMENT_s *elements;
    uint32_t element_count;
    uint32_t stride[3];
} NUHGOBJPCFORMAT_s;

typedef struct NUHGOBJPCPART_s {
    uint32_t layer, material, format;
    uint32_t vertices, indices;
    const uint8_t *stream[3]; /* 1 and 2 NULL when the format has none */
    const uint8_t *index;     /* index_size bytes each, relative to the part */
    uint32_t joint;           /* a rigid part's; NONE for a skinned part */
    uint8_t index_size, flags;
    float box[6];
} NUHGOBJPCPART_s;

typedef struct NUHGOBJPCDELTA_s {
    uint32_t vertex;
    float position[3], normal[3];
} NUHGOBJPCDELTA_s;

typedef struct NUHGOBJPCRANGE_s {
    uint32_t part; /* a row of the model's parts */
    const NUHGOBJPCDELTA_s *deltas;
    uint32_t delta_count;
} NUHGOBJPCRANGE_s;

typedef struct NUHGOBJPCSHAPE_s {
    const char *name;
    uint32_t layer;
    const NUHGOBJPCRANGE_s *ranges;
    uint32_t range_count;
} NUHGOBJPCSHAPE_s;

typedef struct NUHGOBJPCLAYER_s {
    const char *name;
    uint32_t first_part, parts;
    uint32_t first_shape, shapes; /* first_shape NONE when it has none */
} NUHGOBJPCLAYER_s;

typedef struct NUHGOBJPCPROXYVTX_s {
    float v[3];
    uint32_t count;
} NUHGOBJPCPROXYVTX_s;

typedef struct NUHGOBJPCPROXY_s {
    uint8_t kind, uses;
    uint16_t flags;
    uint32_t joint;
    float centre[3], x[3], y[3], z[3];
    const NUHGOBJPCPROXYVTX_s *vertices, *faces; /* a mesh's: a face is its normal and its number of vertices */
    uint32_t vertex_count, face_count;
} NUHGOBJPCPROXY_s;

typedef struct NUHGOBJPCTEXANIM_s {
    const char *script, *name;
    uint32_t material;
    const uint32_t *frames; /* rows of the textures */
    uint32_t frame_count;
} NUHGOBJPCTEXANIM_s;

typedef struct NUHGOBJPC_s {
    NUCOREPCARENA_s *arena;
    uint16_t minor;
    const char *converter, *source, *name;
    uint8_t sha256[32];
    uint8_t origin, colour;
    float sphere[2];   /* radius, y */
    float box[6];
    float cylinder[3]; /* y, height, radius */
    float scale;
    NUHGOBJPCTEXTURE_s *textures;
    uint32_t texture_count;
    NUGSCNPCMATERIAL_s *materials;
    uint32_t material_count;
    NUHGOBJPCJOINT_s *joints;
    uint32_t joint_count;
    NUHGOBJPCLOCATOR_s *locators;
    uint32_t locator_count;
    NUHGOBJPCROLE_s *roles;
    uint32_t role_count;
    NUHGOBJPCFORMAT_s *formats;
    uint32_t format_count;
    NUGSCNPCELEMENT_s *elements;
    NUHGOBJPCLAYER_s *layers;
    uint32_t layer_count;
    NUHGOBJPCPART_s *parts;
    uint32_t part_count;
    NUHGOBJPCSHAPE_s *shapes;
    uint32_t shape_count;
    NUHGOBJPCRANGE_s *ranges;
    NUHGOBJPCDELTA_s *deltas;
    uint32_t delta_count;
    NUHGOBJPCPROXY_s *proxies;
    uint32_t proxy_count;
    NUHGOBJPCPROXYVTX_s *proxy_vertices;
    NUHGOBJPCTEXANIM_s *texanims;
    uint32_t texanim_count;
    uint32_t *frame_textures;
    bool eight_influences;
    /* ENVM: the model's own environment cubemap (GSP's rules), for its physical materials where the level has none */
    bool has_environment;
    uint32_t environment_texture;
    float environment_strength, environment_yaw; /* radians about world Y */
} NUHGOBJPC_s;

/* file.c */
bool NuHGobjPCIsFile(const void *bytes, size_t size); /* starts with HGP0 */
/* The file is copied into the model's arena: bytes may go when it returns. influences: how many per vertex the
   caller takes, 4 or 8; a file with eight is refused by a reader of four. */
NUHGOBJPC_s *NuHGobjPCLoad(const void *bytes, size_t size, const char *where, int influences, NUCOREPCERROR_s *error);
void NuHGobjPCFree(NUHGOBJPC_s *model);
/* The element of a use in a format; NULL when the format has none. */
const NUGSCNPCELEMENT_s *NuHGobjPCElement(const NUHGOBJPCFORMAT_s *format, uint8_t use);

/* model.c */
/* A skinned part's vertex: its (joint, weight) pairs, weight 0 included, 4 or 8 of them; the count. */
uint32_t NuHGobjPCInfluences(const NUHGOBJPC_s *model, const NUHGOBJPCPART_s *part, uint32_t vertex,
                             uint32_t joints[8], float weights[8]);
/* The one joint that turns a vertex's normal; NONE when the format has none (the normal follows the weights). */
uint32_t NuHGobjPCNormalJoint(const NUHGOBJPC_s *model, const NUHGOBJPCPART_s *part, uint32_t vertex);
/* out = a then b, 3 x 4 row-vector matrices; out may be neither. */
void NuHGobjPCMul(const float a[12], const float b[12], float out[12]);
/* The pose's matrices: world[j] = local[j] (the joint's bind when local is NULL) under its parents', and
   skin[j] = inverse bind x world (skin may be NULL). joint_count x 12 floats each. */
void NuHGobjPCPose(const NUHGOBJPC_s *model, const float *local, float *world, float *skin);
/* The joint or locator a numbered slot names; NONE when the slot is empty or has no row. */
uint32_t NuHGobjPCRole(const NUHGOBJPC_s *model, uint8_t kind, uint32_t slot);
uint32_t NuHGobjPCJoint(const NUHGOBJPC_s *model, const char *name);

#endif /* NUHGOBJPC_H */
