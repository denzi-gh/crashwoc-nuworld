/* NuGScnPC: a scene for the PC, NOME.GSP (docs/gsp-spec.md, signature GSP0).

   file.c reads the file into a NUGSCNPC_s and checks everything the specification asks: the container, the tables,
   the references, the blobs, nothing left over. scene.c holds what a scene does with it, the rules of paragraph 4:
   a node's matrix in the world, a clip's matrix at a frame (through NuAnimPC's curves and rigid transforms), a
   player's step, a material's UV offset, the visibility at a point of a camera spline.

   Pure C: no files, no SDL, no GL, no game state, nothing of the decomp or of the PS2. */
#ifndef NUGSCNPC_H
#define NUGSCNPC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "port/nuanimpc/nuanimpc.h"
#include "port/nucorepc/nucorepc.h"

#define NUGSCNPC_MAJOR 1
#define NUGSCNPC_MINOR 0
#define NUGSCNPC_NONE 0xFFFFFFFFu

enum { NUGSCNPC_ORIGIN_CONVERTED = 0, NUGSCNPC_ORIGIN_AUTHORED = 1 };
enum { NUGSCNPC_COLOUR_DISPLAY = 0, NUGSCNPC_COLOUR_LINEAR = 1 };

/* Textures. */
enum {
    NUGSCNPC_FMT_RGBA8 = 1,
    NUGSCNPC_FMT_RGBA16F = 2,
    NUGSCNPC_FMT_BC1 = 10,
    NUGSCNPC_FMT_BC3 = 11,
    NUGSCNPC_FMT_BC7 = 12,
};
enum { NUGSCNPC_TEX_CUBE = 0x1, NUGSCNPC_TEX_DATA = 0x2 };

/* Materials. */
typedef enum NuGScnPCShading {
    NUGSCNPC_BAKED,         /* the vertex colour */
    NUGSCNPC_LAMBERT,       /* min((ambient + lights) x colour, 255/128) */
    NUGSCNPC_LAMBERT_ADD,   /* min(colour + diffuse x (ambient + lights), 255/128) */
    NUGSCNPC_LAMBERT_ALPHA, /* colour; alpha x min(lights, 1) */
    NUGSCNPC_ENV,           /* diffuse; UV from the normal */
    NUGSCNPC_LIT,           /* per pixel, the PC lights */
    NUGSCNPC_UNLIT,         /* diffuse */
    NUGSCNPC_SHADINGS,
} NuGScnPCShading;

typedef enum NuGScnPCAlpha { NUGSCNPC_OPAQUE, NUGSCNPC_BLEND, NUGSCNPC_ADD, NUGSCNPC_SUBTRACT, NUGSCNPC_ALPHAS } NuGScnPCAlpha;
enum { NUGSCNPC_TEST_NONE = 0, NUGSCNPC_TEST_DEPTH_CUTOFF = 1, NUGSCNPC_TEST_MASK = 2, NUGSCNPC_TEST_NEVER = 3 };
enum { NUGSCNPC_WRAP_REPEAT = 0, NUGSCNPC_WRAP_CLAMP = 1, NUGSCNPC_WRAP_MIRROR = 2 };
enum { NUGSCNPC_UV_NONE, NUGSCNPC_UV_FIXED, NUGSCNPC_UV_SCROLL, NUGSCNPC_UV_SINE, NUGSCNPC_UV_COSINE, NUGSCNPC_UV_MODES };
enum { NUGSCNPC_TEX_BASE, NUGSCNPC_TEX_NORMAL, NUGSCNPC_TEX_EMISSIVE, NUGSCNPC_TEX_ORM, NUGSCNPC_TEX_SLOTS };

/* Vertex formats. */
enum {
    NUGSCNPC_USE_POSITION,
    NUGSCNPC_USE_NORMAL,
    NUGSCNPC_USE_TANGENT,
    NUGSCNPC_USE_UV0,
    NUGSCNPC_USE_UV1,
    NUGSCNPC_USE_COLOUR,
    NUGSCNPC_USE_WAVE, /* the wave a water vertex takes from its material's table (u8x4, x) */
    NUGSCNPC_USES,
};
enum {
    NUGSCNPC_F32X2 = 1,
    NUGSCNPC_F32X3 = 2,
    NUGSCNPC_F32X4 = 3,
    NUGSCNPC_F16X2 = 4,
    NUGSCNPC_F16X4 = 5,
    NUGSCNPC_SNORM16X2_OCT = 6,
    NUGSCNPC_SNORM16X4 = 7,
    NUGSCNPC_UNORM8X4 = 8,
    NUGSCNPC_U8X4 = 9, /* integers */
};

/* Meshes and nodes. */
enum {
    NUGSCNPC_MESH_SORTED = 0x1,           /* triangles drawn far to near */
    NUGSCNPC_MESH_COMPUTED_NORMALS = 0x2,
    NUGSCNPC_MESH_NO_SHADOW = 0x4,
    NUGSCNPC_MESH_UV_ANIM = 0x8,          /* follows its material's UV animation */
};
enum { NUGSCNPC_NODE_VISIBLE = 0x1, NUGSCNPC_NODE_SKY = 0x2, NUGSCNPC_NODE_NO_SHADOW = 0x4 };
enum { NUGSCNPC_SPRITE_FACE = 0, NUGSCNPC_SPRITE_FACE_Y = 1 };

/* Players: the state of a clip on a node, as NuGScnUpdate moves it. */
enum {
    NUGSCNPC_PLAY = 0x1,
    NUGSCNPC_BACKWARDS = 0x2,
    NUGSCNPC_WAITING = 0x4,
    NUGSCNPC_REPEATING = 0x8,
    NUGSCNPC_OSCILLATE = 0x10,
    NUGSCNPC_PLAYER_FLAGS = 0x1F,
};

typedef struct NUGSCNPCTEXTURE_s {
    const char *name;
    uint32_t width, height;
    uint8_t format, levels, flags;
    float alpha_scale;   /* alpha = byte x scale / 255 */
    const uint8_t *data; /* the levels, largest first */
    uint32_t size;
} NUGSCNPCTEXTURE_s;

typedef struct NUGSCNPCMATERIAL_s {
    const char *name;
    uint32_t tex[NUGSCNPC_TEX_SLOTS]; /* rows of the textures, NUGSCNPC_NONE none */
    float diffuse[4];                 /* r, g, b, opacity */
    float ambient[3], emissive[3];
    uint8_t shading, alpha, test, filter, mip, lod, wrap[2];
    float cutoff;                     /* the test's alpha, as a value */
    float lod_scale, lod_base;        /* lod 1: level = base + scale x log2(w) */
    int32_t order;                    /* drawing priority */
    uint8_t uv_mode[2];               /* u, v */
    uint8_t game_fx, game_id;         /* what the game's code reads (fxid, special_id) */
    float uv_d[2], uv_s[2];
    float fx_params[4];               /* the game effect's numbers (fx1-fx4; water: speed, refraction, layer,
                                         height of the waves) */
    bool physical;                   /* PBRM or ORM: metallic/roughness lighting */
    float roughness, metallic;       /* factors, multiplied by ORM G/B when present */
    uint32_t flow_map, reflection_map; /* WATR: flat RG data flow, colour cubemap; NONE absent */
    float water[4];                  /* flow strength, flow tiling, reflection strength, roughness */
} NUGSCNPCMATERIAL_s;

typedef struct NUGSCNPCELEMENT_s {
    uint8_t use, type, stream;
    uint32_t offset;
} NUGSCNPCELEMENT_s;

typedef struct NUGSCNPCFORMAT_s {
    const NUGSCNPCELEMENT_s *elements;
    uint32_t element_count;
    uint32_t stride[2];
} NUGSCNPCFORMAT_s;

typedef struct NUGSCNPCMESH_s {
    uint32_t material, format;
    uint32_t vertices, indices;
    const uint8_t *stream[2]; /* stream 1 NULL when the format has none */
    const void *index_data;
    uint8_t index_size;       /* 2 or 4 */
    uint8_t flags;            /* NUGSCNPC_MESH_* */
    float box[6];             /* min x y z, max x y z, object space */
} NUGSCNPCMESH_s;

typedef struct NUGSCNPCSPRITE_s {
    float pos[3], size[2], colour[4];
} NUGSCNPCSPRITE_s;

typedef struct NUGSCNPCSPRITESET_s {
    uint32_t material;
    uint8_t mode; /* NUGSCNPC_SPRITE_* */
    uint32_t first, count;
} NUGSCNPCSPRITESET_s;

typedef struct NUGSCNPCOBJECT_s {
    const char *name;
    uint32_t first_mesh, meshes;
    uint32_t first_set, sets;
    float box[6];
    float centre[3];
} NUGSCNPCOBJECT_s;

typedef struct NUGSCNPCNODE_s {
    const char *name;
    uint32_t object, parent; /* NUGSCNPC_NONE: none */
    float matrix[12];        /* 3 x 4: rows 0-2 the axes, row 3 the position; relative to the parent */
    uint32_t flags;          /* NUGSCNPC_NODE_* */
    uint32_t anim;           /* row of the players, NUGSCNPC_NONE none */
} NUGSCNPCNODE_s;

typedef struct NUGSCNPCSPECIAL_s {
    const char *name;
    uint32_t node;
    int32_t flags;
} NUGSCNPCSPECIAL_s;

typedef struct NUGSCNPCSPLINE_s {
    const char *name;
    uint32_t first, count; /* into points */
} NUGSCNPCSPLINE_s;

typedef struct NUGSCNPCCLIP_s {
    const char *name;
    float length;                   /* its last frame */
    NUANIMPCTRANSFORM_s transform;  /* rigid, the nine channels tx..sz, through NuAnimPC */
} NUGSCNPCCLIP_s;

typedef struct NUGSCNPCPLAYER_s {
    uint32_t clip;
    float speed, wait, pause, start;
    uint32_t flags; /* NUGSCNPC_PLAY... */
} NUGSCNPCPLAYER_s;

typedef struct NUGSCNPCTEXANIM_s {
    const char *script, *name;
    uint32_t material;
    uint32_t first, frames; /* into frame_textures */
} NUGSCNPCTEXANIM_s;

typedef struct NUGSCNPCZONE_s {
    uint32_t first_point, points;
    uint32_t first_node, nodes; /* into zone_nodes */
} NUGSCNPCZONE_s;

typedef struct NUGSCNPCASSOC_s {
    uint32_t spline; /* row of the splines */
    uint32_t zone;
    uint32_t start, end;
} NUGSCNPCASSOC_s;

/* Optional world-space visibility cells. Nodes outside memberships remain visible. */
#define NUGSCNPC_PROBES_MAX 64u
typedef struct NUGSCNPCPROBE_s {
    const char *name;
    uint32_t texture;
    float position[3], strength;
    float box[6]; /* world-space projection and influence AABB */
    float blend, yaw; /* inward edge fade distance, cube rotation about world Y */
    int32_t priority;
} NUGSCNPCPROBE_s;

typedef struct NUGSCNPCROOM_s {
    float box[6];
    uint32_t first_node, nodes;
} NUGSCNPCROOM_s;
typedef struct NUGSCNPCPORTAL_s {
    const char *name;
    uint32_t room[2], first_point, points, flags;
    float plane[4]; /* derived from the convex polygon, not stored */
} NUGSCNPCPORTAL_s;
typedef struct NUGSCNPCPVS_s { uint32_t first, count; } NUGSCNPCPVS_s;
#define NUGSCNPC_PORTAL_OPEN 1u
#define NUGSCNPC_ROOMS_MAX 4096u
#define NUGSCNPC_PORTALS_MAX 16384u
#define NUGSCNPC_PORTAL_POINTS_MAX 16u

/* IRRV + IRRP (docs/gsp-spec.md, section 4, "Indirect light"): probes on the corners of cubic cells, each 16 floats
   (a.rgb w, bx.rgb 0, by.rgb 0, bz.rgb 0), premultiplied by w, linear light. */
#define NUGSCNPC_VOLUME_CONVERTED 0x1u /* baked from a converted scene's own baked colours */
#define NUGSCNPC_VOLUME_MAX (1u << 24) /* probes */
/* IRRM + IRRR (the same section, "Indirect light that follows the sky"): the sky's colours at the bake, zenith,
   horizon, ground and sun, and for each probe what each of them gave it, four floats a colour as a probe's a, bx,
   by, bz. responses NULL: the volume is one moment and stays it. */
typedef struct NUGSCNPCVOLUME_s {
    float origin[3], cell;
    uint32_t n[3], flags;
    float (*probes)[16]; /* n[0] * n[1] * n[2], x fastest, then y, then z */
    float (*responses)[16]; /* a row a probe: colour t's four floats at 4 t */
    float moment[4][3];     /* the colours the probes were baked with, linear */
    float moment_power, moment_sun[3]; /* what the responses hold fixed: the gradient's power, the way to the sun */
} NUGSCNPCVOLUME_s;

typedef struct NUGSCNPC_s {
    NUCOREPCARENA_s *arena;
    uint16_t minor;
    const char *converter, *source;
    uint8_t sha256[32];
    uint8_t origin, colour;
    NUGSCNPCTEXTURE_s *textures;
    uint32_t texture_count;
    NUGSCNPCMATERIAL_s *materials;
    uint32_t material_count;
    NUGSCNPCFORMAT_s *formats;
    uint32_t format_count;
    NUGSCNPCMESH_s *meshes;
    uint32_t mesh_count;
    NUGSCNPCSPRITESET_s *sprite_sets;
    uint32_t sprite_set_count;
    NUGSCNPCSPRITE_s *sprites;
    uint32_t sprite_count;
    NUGSCNPCOBJECT_s *objects;
    uint32_t object_count;
    NUGSCNPCNODE_s *nodes;
    uint32_t node_count;
    NUGSCNPCSPECIAL_s *specials;
    uint32_t special_count;
    NUGSCNPCSPLINE_s *splines;
    uint32_t spline_count;
    float (*points)[3];
    uint32_t point_count;
    NUGSCNPCCLIP_s *clips;
    uint32_t clip_count;
    NUGSCNPCPLAYER_s *players;
    uint32_t player_count;
    NUGSCNPCTEXANIM_s *texanims;
    uint32_t texanim_count;
    uint32_t *frame_textures;
    uint32_t frame_texture_count;
    bool has_vis;
    NUGSCNPCZONE_s *zones;
    uint32_t zone_count;
    float (*zone_points)[3];
    uint32_t zone_point_count;
    uint32_t *zone_nodes;
    uint32_t zone_node_count;
    NUGSCNPCASSOC_s *assocs;
    uint32_t assoc_count;
    bool has_volume;
    NUGSCNPCVOLUME_s volume;
    bool has_environment;
    uint32_t environment_texture; /* ENVM: GGX-prefiltered linear-radiance cubemap */
    float environment_strength, environment_yaw; /* radians about world Y */
    NUGSCNPCPROBE_s *probes;
    uint32_t probe_count;
    NUGSCNPCROOM_s *rooms;
    uint32_t room_count, room_node_count;
    uint32_t *room_nodes;
    bool has_portals, has_pvs;
    NUGSCNPCPORTAL_s *portals;
    uint32_t portal_count, portal_point_count;
    float (*portal_points)[3];
    NUGSCNPCPVS_s *pvs;
    uint32_t *pvs_rooms;
    uint32_t pvs_room_count;
} NUGSCNPC_s;

/* file.c */
bool NuGScnPCIsFile(const void *bytes, size_t size); /* starts with GSP0 */
/* The file is copied into the scene's arena: bytes may go when it returns. */
NUGSCNPC_s *NuGScnPCLoad(const void *bytes, size_t size, const char *where, NUCOREPCERROR_s *error);
void NuGScnPCFree(NUGSCNPC_s *scene);
uint32_t NuGScnPCTextureSize(const NUGSCNPCTEXTURE_s *texture); /* bytes its levels and faces take */
/* The element of a use in a format; NULL when the format has none. */
const NUGSCNPCELEMENT_s *NuGScnPCElement(const NUGSCNPCFORMAT_s *format, uint8_t use);
float NuGScnPCHalf(uint16_t bits);

/* scene.c */
/* A node's matrix in the world: its own (or local, when given: a clip's) under its parents'. */
void NuGScnPCNodeWorld(const NUGSCNPC_s *scene, uint32_t node, const float *local, float out[12]);
/* A clip's matrix at a frame (1 to its length), 3 x 4. */
void NuGScnPCClipMatrix(const NUGSCNPCCLIP_s *clip, float frame, float out[12]);

/* A player's moving state. */
typedef struct NUGSCNPCPLAYSTATE_s {
    float time;     /* the clip's frame it stands on (ltime) */
    uint32_t flags; /* NUGSCNPC_PLAY... */
} NUGSCNPCPLAYSTATE_s;

void NuGScnPCPlayerStart(const NUGSCNPCPLAYER_s *player, NUGSCNPCPLAYSTATE_s *state);
/* dt frames of the game later: the frame to show (NuGScnUpdate's rules, the same float steps). */
float NuGScnPCPlayerStep(const NUGSCNPCPLAYER_s *player, const NUGSCNPCCLIP_s *clip, NUGSCNPCPLAYSTATE_s *state,
                         float dt);
/* A material's UV offset at the materials' time t (frames), u and v. */
void NuGScnPCUvOffset(const NUGSCNPCMATERIAL_s *material, float t, float out[2]);
/* The visibility at point knot of spline: visible[n] for each node (true or false), written only where the scene's
   associations say something there; false: nothing changes (no association of the spline starts at or before knot). */
bool NuGScnPCVisibility(const NUGSCNPC_s *scene, uint32_t spline, uint32_t knot, bool *visible);
/* The row of a name; NUGSCNPC_NONE when none. */
uint32_t NuGScnPCSpline(const NUGSCNPC_s *scene, const char *name);
uint32_t NuGScnPCSpecial(const NUGSCNPC_s *scene, const char *name);

typedef struct NUGSCNPCVIS_s NUGSCNPCVIS_s;
/* Up to two nonzero probes intersecting a draw's world AABB: priority descending, then capture distance
   from its centre, then file order. No camera dependence. The shader blends their influence per pixel. */
uint32_t NuGScnPCSelectProbes(const NUGSCNPCPROBE_s *probes,uint32_t count,const float box[6],uint32_t selected[2]);
NUGSCNPCVIS_s *NuGScnPCVisCreate(const NUGSCNPC_s *scene);
void NuGScnPCVisFree(NUGSCNPCVIS_s *state);
bool NuGScnPCPortalOpen(const NUGSCNPC_s *scene, NUGSCNPCVIS_s *state, uint32_t portal, bool open);
/* Conservative portal-cone traversal, optionally bounded by PVS. Outside cells or on numerical/work limits,
   visibility falls back to a safe superset. Animated nodes and sky nodes are never hidden by static cells. */
bool NuGScnPCVisAt(const NUGSCNPC_s *scene, NUGSCNPCVIS_s *state, const float eye[3]);
bool NuGScnPCVisNode(const NUGSCNPCVIS_s *state, uint32_t node);
bool NuGScnPCVisConservative(const NUGSCNPCVIS_s *state); /* query hit a traversal limit */

#endif /* NUGSCNPC_H */
