/* The irradiance bake (src/port/irrvbake): a floor under a white sky, in a scene built in memory. Above the floor a
   probe sees the sky with its top and the floor's colour with its bottom; below it the probe is inside, and says
   nothing. Then the .irrv file's bytes. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port/irrvbake/nuirrvbake.h"

static int failures;

#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

static float probe_e(const float row[16], const float n[3], int c)
{
    return (row[c] + n[0] * row[4 + c] + n[1] * row[8 + c] + n[2] * row[12 + c]) / row[3];
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int main(void)
{
    /* A red and a transparent blue texel: the mean counts the red only. */
    static const uint8_t texels[8] = { 255, 0, 0, 255, 0, 0, 255, 0 };
    NUGSCNPCTEXTURE_s texture = { .name = "red", .width = 2, .height = 1, .format = NUGSCNPC_FMT_RGBA8, .levels = 1,
                                  .alpha_scale = 1.0f, .data = texels, .size = sizeof(texels) };
    NUGSCNPCMATERIAL_s material = { .name = "floor", .tex = { 0, NUGSCNPC_NONE, NUGSCNPC_NONE, NUGSCNPC_NONE },
                                    .diffuse = { 1, 1, 1, 1 }, .alpha = NUGSCNPC_OPAQUE };
    NUGSCNPCELEMENT_s element = { .use = NUGSCNPC_USE_POSITION, .type = NUGSCNPC_F32X3 };
    NUGSCNPCFORMAT_s format = { .elements = &element, .element_count = 1, .stride = { 12, 0 } };
    static const float verts[4][3] = { { -1000, 0, -1000 }, { 1000, 0, -1000 }, { 1000, 0, 1000 }, { -1000, 0, 1000 } };
    static const uint16_t index[6] = { 0, 2, 1, 0, 3, 2 }; /* counter-clockwise from above: the front is up */
    NUGSCNPCMESH_s mesh = { .material = 0, .format = 0, .vertices = 4, .indices = 6,
                            .stream = { (const uint8_t *)verts, NULL }, .index_data = index, .index_size = 2 };
    NUGSCNPCOBJECT_s object = { .name = "floor", .first_mesh = 0, .meshes = 1 };
    NUGSCNPCNODE_s node = { .name = "floor", .object = 0, .parent = NUGSCNPC_NONE,
                            .matrix = { 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 }, .flags = NUGSCNPC_NODE_VISIBLE,
                            .anim = NUGSCNPC_NONE };
    NUGSCNPC_s scene = { .origin = NUGSCNPC_ORIGIN_AUTHORED, .colour = NUGSCNPC_COLOUR_DISPLAY,
                         .textures = &texture, .texture_count = 1, .materials = &material, .material_count = 1,
                         .formats = &format, .format_count = 1, .meshes = &mesh, .mesh_count = 1,
                         .objects = &object, .object_count = 1, .nodes = &node, .node_count = 1 };

    NUIRRVBAKEOPTIONS_s o = { .cell = 100.0f, .rays = 512, .sky = { 1.0f, 1.0f, 1.0f }, .converted = -1 };
    char error[128];
    NUIRRVBAKE_s *bake = NuIrrvBakeBegin(&scene, &o, error, sizeof(error));
    CHECK(bake);
    if (!bake) {
        fprintf(stderr, "%s\n", error);
        return 1;
    }
    const NUIRRVBAKEINFO_s *in = NuIrrvBakeInfo(bake);
    CHECK(in->triangles == 2 && in->flags == 0 && in->cell == 100.0f);
    CHECK(in->n[0] == 22 && in->n[1] == 2 && in->n[2] == 22 && in->probes == 22 * 2 * 22);
    CHECK(in->origin[0] == -1050.0f && in->origin[1] == -50.0f && in->origin[2] == -1050.0f);

    float l[3];
    bool back;
    NuIrrvBakeTrace(bake, (const float[3]){ 0, 5, 0 }, (const float[3]){ 0, -1, 0 }, l, &back);
    CHECK(!back && fabsf(l[0] - 1.0f) < 1e-6f && l[1] == 0.0f && l[2] == 0.0f);
    NuIrrvBakeTrace(bake, (const float[3]){ 0, -5, 0 }, (const float[3]){ 0, 1, 0 }, l, &back);
    CHECK(back);
    NuIrrvBakeTrace(bake, (const float[3]){ 0, 5, 0 }, (const float[3]){ 0, 1, 0 }, l, &back);
    CHECK(!back && l[0] == 1.0f && l[1] == 1.0f);

    float (*probes)[16] = calloc(in->probes, sizeof(*probes));
    NuIrrvBakeProbes(bake, 0, in->probes, probes);
    const float up[3] = { 0, 1, 0 }, down[3] = { 0, -1, 0 };
    uint32_t above = 10 + 22 * (1 + 2 * 10), below = 10 + 22 * (0 + 2 * 10);
    CHECK(probes[above][3] == 1.0f && probes[below][3] == 0.0f);
    for (int c = 0; c < 16; c++) {
        CHECK(probes[below][c] == 0.0f);
    }
    /* From above: the white sky up, the red floor down, half of each sideways. */
    CHECK(fabsf(probe_e(probes[above], up, 0) - 1.0f) < 0.03f && fabsf(probe_e(probes[above], up, 1) - 1.0f) < 0.03f);
    CHECK(fabsf(probe_e(probes[above], down, 0) - 1.0f) < 0.03f && fabsf(probe_e(probes[above], down, 1)) < 0.03f);
    CHECK(fabsf(probe_e(probes[above], (const float[3]){ 1, 0, 0 }, 1) - 0.5f) < 0.03f);
    /* The same probe baked alone gives the same numbers: threads cannot change the file. */
    float again[16];
    NuIrrvBakeProbes(bake, above, 1, (float (*)[16])again);
    CHECK(!memcmp(again, probes[above], sizeof(again)));

    size_t need = NuIrrvBakeWrite(in, (const float (*)[16])probes, NULL, 0);
    CHECK(need == 16 + 40 + 16 + 8 + (size_t)in->probes * 64);
    uint8_t *file = malloc(need);
    CHECK(NuIrrvBakeWrite(in, (const float (*)[16])probes, file, need) == need);
    CHECK(!memcmp(file, "IRRV", 4) && file[4] == 1 && get32(file + 8) == 40 && get32(file + 16) == 1 &&
          get32(file + 20) == 32 && get32(file + 40) == 22 && get32(file + 52) == 0);
    const uint8_t *p = file + 56;
    CHECK(!memcmp(p, "IRRP", 4) && get32(p + 8) == 8 + in->probes * 64 && get32(p + 16) == in->probes &&
          get32(p + 20) == 64);
    float w;
    memcpy(&w, p + 24 + (size_t)above * 64 + 12, 4);
    CHECK(w == 1.0f);
    free(file);
    free(probes);
    NuIrrvBakeEnd(bake);

    /* Nothing opaque: nothing to bake. */
    material.alpha = NUGSCNPC_BLEND;
    CHECK(!NuIrrvBakeBegin(&scene, &o, error, sizeof(error)));

    printf("irrvbake: %s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
