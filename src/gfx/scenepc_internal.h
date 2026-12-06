/* The PC scene's renderer copy (gfx/scenepc.h), shared by its game-thread half (scenepc_host.c, in the game
   library) and its render-thread half (scenepc.c): the scene's tables, its staging bytes until uploaded, its GL
   objects' names after. */
#ifndef NW_GFX_SCENEPC_INTERNAL_H
#define NW_GFX_SCENEPC_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "gfx/scenepc.h"

typedef struct Mesh {
    uint32_t format, material;
    uint32_t first_index, indices; /* into the scene's index buffer, 32-bit, already offset to the format's vertices */
    uint8_t flags;
    int32_t sorted; /* a sorted mesh's (NUGSCNPC_MESH_SORTED) row of the scene's sorted, or -1 */
    float box[6];   /* min x y z, max x y z, object space (the shadows' culling) */
} Mesh;

/* A sorted mesh's triangles, kept to order them far to near at every draw: their indices and centres (local). */
typedef struct Sorted {
    uint32_t *indices;
    float (*centres)[3];
    uint32_t triangles;
} Sorted;

/* A sprite set (the .GSC's face-on geoms): its quads in the sprite vertex array, two triangles a sprite. */
typedef struct SpriteSet {
    uint32_t material, first_index, indices;
    uint8_t mode; /* NUGSCNPC_SPRITE_* */
} SpriteSet;

/* A sprite's corner: the centre, the corner (0 or 1 across and up), the size, the colour (1 = 0x80). */
typedef struct SpriteVertex {
    float pos[3], corner[2], size[2], colour[4];
} SpriteVertex;

typedef struct Material {
    uint32_t texture; /* NUGSCNPC_NONE: none */
    uint8_t shading, filter, mip, lod, wrap[2];
    float lod_base, lod_scale;
    float flow[2]; /* its texture's scroll (UV animation mode 2), UV per second at 60 frames: the enhanced water's */
    /* shading lit: its normal, emissive and ORM textures (NUGSCNPC_NONE none), and the emissive colour (1 = white)
       the emissive texture scales, or that shines alone without one */
    uint32_t maps[3];
    float emissive[3];
    bool physical;
    float roughness, metallic;
    uint32_t flow_map, reflection_map;
    float water[4];
} Material;

typedef struct Texture {
    uint32_t width, height, levels, format, flags;
    float alpha_scale;
    uint32_t at, size; /* in the staging bytes until uploaded */
    unsigned int gl;
} Texture;

typedef struct Format {
    NUGSCNPCELEMENT_s elements[NUGSCNPC_USES];
    uint32_t element_count, stride[2];
    uint32_t vertices;
    uint8_t *stream[2]; /* staging until uploaded */
    unsigned int vao, vbo[2];
} Format;

struct NwGpuScenePC {
    Mesh *meshes;
    uint32_t mesh_count;
    Material *materials;
    uint32_t material_count;
    Texture *textures;
    uint32_t texture_count;
    Format *formats;
    uint32_t format_count;
    SpriteSet *sets;
    uint32_t set_count;
    Sorted *sorted;
    uint32_t sorted_count;
    SpriteVertex *sprite_vertices; /* staging until uploaded */
    uint32_t sprite_vertex_count;
    unsigned int sprite_vao, sprite_vbo;
    uint32_t (*objects)[4]; /* first mesh, meshes, first sprite set, sets */
    uint32_t object_count;
    uint32_t *indices;      /* staging until uploaded */
    uint32_t index_count;
    uint8_t *texels;        /* staging until uploaded */
    unsigned int ibo;
    int *tids;              /* the game's texture numbers of textures, NULL none */
    bool uploaded;
    bool linear_colour, converted;
    uint32_t environment_texture;
    float environment_strength, environment_yaw;
    NUGSCNPCPROBE_s *probes;
    uint32_t probe_count;
};

/* Frees the staging bytes once the render thread has uploaded them. */
void nw_scenepc_free_staging(NwGpuScenePC *s);
/* Frees the host side of s (tables, staging) and s itself; the GL objects are the render thread's to delete first. */
void nw_scenepc_free_host(NwGpuScenePC *s);

#endif
