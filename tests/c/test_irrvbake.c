/* The irradiance bake (src/port/irrvbake): a floor under a white sky, in a scene built in memory. Above the floor a
   probe sees the sky with its top and the floor's colour with its bottom; below it the probe is inside, and says
   nothing. Then the .irrv file's bytes; and the responses: a bake under one sky, weighed again with another sky's
   colours, is the bake under that other sky. */
#include <float.h>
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

static void check_grid(const NUGSCNPC_s *scene, const NUIRRVBAKEOPTIONS_s *options,
                       uint32_t minimum, const char *error_word)
{
    char error[128] = { 0 };
    NUIRRVBAKE_s *bake = NuIrrvBakeBegin(scene, options, error, sizeof(error));
    if (error_word) {
        CHECK(!bake);
        CHECK(strstr(error, error_word));
    } else {
        CHECK(bake);
        if (bake) {
            const NUIRRVBAKEINFO_s *in = NuIrrvBakeInfo(bake);
            CHECK(in->probes >= minimum && (!options->max_probes || in->probes <= options->max_probes));
            CHECK(isfinite(in->cell) && in->cell > 0.0f);
            for (int k = 0; k < 3; k++) {
                CHECK(isfinite(in->origin[k]));
                CHECK(isfinite(in->origin[k] + (in->n[k] - 1) * in->cell));
            }
        }
    }
    NuIrrvBakeEnd(bake);
}

/* A sky that is not one colour, and a sun, as a sky profile gives the bake: greener towards +x, bluer towards the
   zenith, no red (the floor is red, and a ray that hits it sees its colour); the sun adds white. */
static void two_skies(void *user, const float d[3], float out[3])
{
    (void)user;
    out[0] = 0.0f;
    out[1] = fmaxf(d[0], 0.0f);
    out[2] = fmaxf(d[1], 0.0f);
}

static void black_sky(void *user, const float d[3], float out[3])
{
    (void)user, (void)d;
    out[0] = out[1] = out[2] = 0.0f;
}

static void white_sun(void *user, const float d[3], float out[3])
{
    (void)d;
    out[0] = out[1] = out[2] = *(const float *)user;
}

/* A sky that is a sum of four colours, as a profile's gradient and its sun are: more of the first upwards, of the
   third downwards, of the second between; the fourth is the sun's, which also hides a share of the first behind
   its disc. */
typedef struct Sum {
    float colour[NUIRRVBAKE_TERMS][3];
} Sum;

static void sum_weights(void *user, const float d[3], float w[NUIRRVBAKE_TERMS])
{
    (void)user;
    w[NUIRRVBAKE_ZENITH] = fmaxf(d[1], 0.0f);
    w[NUIRRVBAKE_HORIZON] = 1.0f - fabsf(d[1]);
    w[NUIRRVBAKE_GROUND] = fmaxf(-d[1], 0.0f);
    w[NUIRRVBAKE_SUN] = 0.0f;
}

static void sum_sun_weights(void *user, const float d[3], float w[NUIRRVBAKE_TERMS])
{
    (void)user, (void)d;
    w[NUIRRVBAKE_ZENITH] = -0.25f;
    w[NUIRRVBAKE_HORIZON] = w[NUIRRVBAKE_GROUND] = 0.0f;
    w[NUIRRVBAKE_SUN] = 1.0f;
}

static void sum_of(const Sum *s, const float w[NUIRRVBAKE_TERMS], float out[3])
{
    for (int k = 0; k < 3; k++) {
        out[k] = 0.0f;
        for (int t = 0; t < NUIRRVBAKE_TERMS; t++) {
            out[k] += w[t] * s->colour[t][k];
        }
    }
}

static void sum_sky(void *user, const float d[3], float out[3])
{
    float w[NUIRRVBAKE_TERMS];
    sum_weights(user, d, w);
    sum_of(user, w, out);
}

static void sum_sun(void *user, const float d[3], float out[3])
{
    float w[NUIRRVBAKE_TERMS];
    sum_sun_weights(user, d, w);
    sum_of(user, w, out);
}

/* A probe weighed again: its coefficient j (a, bx, by, bz) of colour c, with the sky's colours changed from one
   sum's to another's. */
static float weighed(const float row[16], const float response[16], const Sum *from, const Sum *to, int j, int c)
{
    float v = row[4 * j + c];
    for (int t = 0; t < NUIRRVBAKE_TERMS; t++) {
        v += (to->colour[t][c] - from->colour[t][c]) * response[4 * t + j];
    }
    return v;
}

static float getf(const uint8_t *p)
{
    float f;
    memcpy(&f, p, 4);
    return f;
}

static void check_responses(const NUGSCNPC_s *scene, const NUIRRVBAKEOPTIONS_s *base, uint32_t above, uint32_t below)
{
    Sum day = { { { 0.1f, 0.3f, 0.9f }, { 0.8f, 0.7f, 0.6f }, { 0.2f, 0.25f, 0.1f }, { 40.0f, 30.0f, 20.0f } } };
    Sum dusk = { { { 0.02f, 0.03f, 0.2f }, { 0.9f, 0.3f, 0.1f }, { 0.05f, 0.04f, 0.03f }, { 9.0f, 2.0f, 0.5f } } };
    char error[128];
    for (int sun = 0; sun < 2; sun++) {
        NUIRRVBAKEOPTIONS_s o = *base;
        o.sky_at = sum_sky;
        o.sky_weights = sum_weights;
        o.sky_user = &day;
        if (sun) {
            o.sun_at = sum_sun;
            o.sun_weights = sum_sun_weights;
            o.sun_dir[0] = 0.6f, o.sun_dir[1] = 0.8f, o.sun_dir[2] = 0.0f;
            o.sun_disc = 0.05f;
            o.sun_halo = 0.2f;
        }
        NUIRRVBAKE_s *bake = NuIrrvBakeBegin(scene, &o, error, sizeof(error));
        CHECK(bake);
        if (!bake) {
            continue;
        }
        const NUIRRVBAKEINFO_s *in = NuIrrvBakeInfo(bake);
        CHECK(in->responses);
        float (*row)[16] = calloc(in->probes, sizeof(*row)), (*plain)[16] = calloc(in->probes, sizeof(*plain));
        float (*resp)[16] = calloc(in->probes, sizeof(*resp)), (*other)[16] = calloc(in->probes, sizeof(*other));
        NuIrrvBakeResponses(bake, 0, in->probes, row, resp);
        /* The probes do not know that their responses were kept. */
        NuIrrvBakeProbes(bake, 0, in->probes, plain);
        CHECK(!memcmp(row, plain, (size_t)in->probes * sizeof(*row)));
        /* Inside geometry nothing answers. */
        for (int k = 0; k < 16; k++) {
            CHECK(resp[below][k] == 0.0f);
        }
        /* Above the floor, which hides the lower half but for a sliver past its far edges: the zenith's weight
           max(y, 0) has mean 1/4 and 1/6 along y, the horizon's 1 - |y| has 1/4 and 1/12 (and the sliver, where it
           weighs most), the ground's is next to nothing. With a sun, its disc and halo add their share of the sphere
           to the sun's, and take a quarter of it from the zenith's. */
        const double share = sun ? 0.5 * (1.0 - cos(0.2)) : 0.0;
        const float *r = resp[above];
        CHECK(fabsf(r[4 * NUIRRVBAKE_ZENITH] - (0.25f - 0.25f * (float)share)) < 0.01f);
        CHECK(fabsf(r[4 * NUIRRVBAKE_ZENITH + 2] - (1.0f / 3.0f - 0.5f * (float)share * 0.8f)) < 0.01f);
        CHECK(fabsf(r[4 * NUIRRVBAKE_HORIZON] - 0.27f) < 0.02f && fabsf(r[4 * NUIRRVBAKE_HORIZON + 2] - 1.0f / 6.0f) < 0.01f);
        CHECK(fabsf(r[4 * NUIRRVBAKE_ZENITH + 1]) < 0.01f && fabsf(r[4 * NUIRRVBAKE_HORIZON + 3]) < 0.01f);
        for (int j = 0; j < 4; j++) {
            CHECK(fabsf(r[4 * NUIRRVBAKE_GROUND + j]) < 5e-3f);
        }
        CHECK(fabs(r[4 * NUIRRVBAKE_SUN] - share) <= 1e-5 * share);
        CHECK(fabs(r[4 * NUIRRVBAKE_SUN + 1] - 2.0 * share * 0.6) <= 0.02 * share &&
              fabs(r[4 * NUIRRVBAKE_SUN + 2] - 2.0 * share * 0.8) <= 0.02 * share);
        /* The whole volume baked again under another sky is this one weighed again, colour by colour. */
        o.sky_user = &dusk;
        o.sky_weights = o.sun_weights = NULL;
        NUIRRVBAKE_s *again = NuIrrvBakeBegin(scene, &o, error, sizeof(error));
        CHECK(again && !NuIrrvBakeInfo(again)->responses);
        if (again) {
            NuIrrvBakeProbes(again, 0, in->probes, other);
            double worst = 0.0;
            uint32_t differ = 0;
            for (uint32_t i = 0; i < in->probes; i++) {
                CHECK(other[i][3] == row[i][3]);
                for (int j = 0; j < 4; j++) {
                    for (int c = 0; c < 3; c++) {
                        worst = fmax(worst, fabs((double)weighed(row[i], resp[i], &day, &dusk, j, c) - other[i][4 * j + c]));
                        differ += fabsf(other[i][4 * j + c] - row[i][4 * j + c]) > 1e-3f;
                    }
                }
            }
            CHECK(worst < 2e-5);
            CHECK(differ > in->probes); /* and the two skies do light differently */
            NuIrrvBakeEnd(again);
        }
        /* The file: the volume's bytes as they are, then the moment's row and a row of responses a probe. */
        NUIRRVBAKEMOMENT_s moment = { .power = 1.0f };
        memcpy(moment.colour, day.colour, sizeof(moment.colour));
        memcpy(moment.sun_dir, o.sun_dir, sizeof(moment.sun_dir));
        size_t volume = NuIrrvBakeWrite(in, (const float (*)[16])row, NULL, 0);
        size_t need = NuIrrvBakeWriteResponses(in, (const float (*)[16])row, &moment, (const float (*)[16])resp, NULL, 0);
        CHECK(need == volume + 16 + 8 + 64 + 16 + 8 + (size_t)in->probes * 64);
        uint8_t *file = malloc(need), *alone = malloc(volume);
        CHECK(NuIrrvBakeWriteResponses(in, (const float (*)[16])row, &moment, (const float (*)[16])resp, file, need) == need);
        CHECK(NuIrrvBakeWriteResponses(in, (const float (*)[16])row, &moment, (const float (*)[16])resp, file, need - 1) == need);
        NuIrrvBakeWrite(in, (const float (*)[16])row, alone, volume);
        CHECK(!memcmp(file, alone, volume));
        const uint8_t *p = file + volume;
        CHECK(!memcmp(p, "IRRM", 4) && p[4] == 1 && p[6] == 0 && get32(p + 8) == 72 && get32(p + 16) == 1 &&
              get32(p + 20) == 64);
        CHECK(getf(p + 24) == 0.1f && getf(p + 24 + 4 * 5) == 0.6f && getf(p + 24 + 4 * 9) == 40.0f &&
              getf(p + 24 + 4 * 12) == 1.0f && getf(p + 24 + 4 * 13) == o.sun_dir[0] && getf(p + 24 + 4 * 14) == o.sun_dir[1]);
        p += 16 + 72;
        CHECK(!memcmp(p, "IRRR", 4) && p[4] == 1 && get32(p + 8) == 8 + in->probes * 64 && get32(p + 16) == in->probes &&
              get32(p + 20) == 64);
        CHECK(getf(p + 24 + (size_t)above * 64 + 4 * (4 * NUIRRVBAKE_HORIZON)) == resp[above][4 * NUIRRVBAKE_HORIZON]);
        CHECK(p + 24 + (size_t)in->probes * 64 == file + need);
        free(file);
        free(alone);
        free(row);
        free(plain);
        free(resp);
        free(other);
        NuIrrvBakeEnd(bake);
    }
    /* The sky as a sum needs the sky; with a sun, the sun as a sum too, and never without one. */
    NUIRRVBAKEOPTIONS_s o = *base;
    o.sky_weights = sum_weights;
    CHECK(!NuIrrvBakeBegin(scene, &o, error, sizeof(error)) && strstr(error, "sum"));
    o.sky_at = sum_sky;
    o.sky_user = &day;
    o.sun_weights = sum_sun_weights;
    CHECK(!NuIrrvBakeBegin(scene, &o, error, sizeof(error)) && strstr(error, "sum"));
    o.sun_weights = NULL;
    o.sun_at = sum_sun;
    o.sun_dir[1] = 1.0f;
    o.sun_disc = o.sun_halo = 0.05f;
    CHECK(!NuIrrvBakeBegin(scene, &o, error, sizeof(error)) && strstr(error, "sum"));
    o.sky_weights = NULL;
    o.sun_weights = sum_sun_weights;
    CHECK(!NuIrrvBakeBegin(scene, &o, error, sizeof(error)) && strstr(error, "sum"));
    /* Asked of a bake that has no sum: zeros. */
    o = *base;
    NUIRRVBAKE_s *bake = NuIrrvBakeBegin(scene, &o, error, sizeof(error));
    CHECK(bake && !NuIrrvBakeInfo(bake)->responses);
    if (bake) {
        float row[1][16], resp[1][16];
        memset(resp, 0xFF, sizeof(resp));
        NuIrrvBakeResponses(bake, above, 1, row, resp);
        for (int k = 0; k < 16; k++) {
            CHECK(resp[0][k] == 0.0f);
        }
        NuIrrvBakeEnd(bake);
    }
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

    /* A sky profile's sky: each ray that hits nothing sees the sky along itself, as given (linear), the right way
       up; the floor still hides what is under it. */
    NUIRRVBAKEOPTIONS_s so = o;
    so.sky_at = two_skies;
    bake = NuIrrvBakeBegin(&scene, &so, error, sizeof(error));
    CHECK(bake);
    if (bake) {
        float row[2][16], l2[3];
        bool b2;
        NuIrrvBakeTrace(bake, (const float[3]){ 0, 10, 0 }, (const float[3]){ 0.6f, 0.8f, 0 }, l2, &b2);
        CHECK(!b2 && l2[0] == 0.0f && l2[1] == 0.6f && l2[2] == 0.8f);
        NuIrrvBakeTrace(bake, (const float[3]){ 0, 10, 0 }, (const float[3]){ -0.6f, 0.8f, 0 }, l2, &b2);
        CHECK(l2[1] == 0.0f && l2[2] == 0.8f);
        NuIrrvBakeProbes(bake, above, 1, row);
        /* Over the upper half (the floor hides the lower): max(y, 0) has mean 1/4 and 1/6 along y, so E(up) = 1/4 +
           2/6; max(x, 0) has mean 1/8 and 1/12 along x. */
        CHECK(fabsf(probe_e(row[0], up, 2) - 7.0f / 12.0f) < 0.03f && probe_e(row[0], down, 2) < 0.0f);
        CHECK(fabsf(probe_e(row[0], (const float[3]){ 1, 0, 0 }, 1) - 7.0f / 24.0f) < 0.03f);
        CHECK(probe_e(row[0], (const float[3]){ -1, 0, 0 }, 1) < 0.0f);
        NuIrrvBakeEnd(bake);
    }
    /* The sun, sampled by rays of its own: a disc of half-angle r straight up, of radiance L in a black sky, is
       L (1 - cos r) / 2 of the sphere's mean whatever the probe's few rays would have found, and comes from above.
       A halo around it adds the ring's share. Under the floor's horizon it adds nothing. */
    float radiance = 1000.0f;
    const double disc = 0.5 * (1.0 - cos(0.01)), halo = 0.5 * (cos(0.01) - cos(0.04));
    so.sky_at = black_sky;
    so.sky_user = &radiance;
    so.sun_at = white_sun;
    so.sun_dir[1] = 1.0f;
    so.sun_disc = so.sun_halo = 0.01f;
    for (int pass = 0; pass < 3; pass++) {
        so.sun_halo = pass == 1 ? 0.04f : 0.01f;
        so.sun_dir[1] = pass == 2 ? -1.0f : 1.0f;
        bake = NuIrrvBakeBegin(&scene, &so, error, sizeof(error));
        CHECK(bake);
        if (!bake) {
            continue;
        }
        float row[2][16], again2[16];
        NuIrrvBakeProbes(bake, above, 1, row);
        const double mean = pass == 2 ? 0.0 : radiance * (disc + (pass == 1 ? halo : 0.0));
        /* (green and blue: the red floor has none, so all the probe has of them is the sun) */
        CHECK(fabs(row[0][1] - mean) <= 1e-5 * mean && row[0][2] == row[0][1] && row[0][3] == 1.0f);
        CHECK(fabs(row[0][8 + 1] - 2.0 * mean) <= 2e-3 * mean && fabsf(row[0][4 + 1]) <= 2e-3f * (float)mean);
        /* The same bytes whichever thread bakes the probe, and in whatever company. */
        float (*all)[16] = malloc((size_t)(above + 1) * sizeof(*all));
        NuIrrvBakeProbes(bake, 0, above + 1, all);
        memcpy(again2, all[above], sizeof(again2));
        free(all);
        CHECK(!memcmp(again2, row[0], sizeof(again2)));
        NuIrrvBakeEnd(bake);
    }
    check_responses(&scene, &o, above, below);

    /* A sun needs a sky to stand in, a direction and a disc. */
    so.sun_dir[1] = 1.0f;
    so.sky_at = NULL;
    CHECK(!NuIrrvBakeBegin(&scene, &so, error, sizeof(error)) && strstr(error, "sun"));
    so.sky_at = black_sky;
    so.sun_disc = 0.0f;
    CHECK(!NuIrrvBakeBegin(&scene, &so, error, sizeof(error)) && strstr(error, "sun"));
    so.sun_disc = 0.01f;
    so.sun_dir[1] = 3.0f;
    CHECK(!NuIrrvBakeBegin(&scene, &so, error, sizeof(error)) && strstr(error, "sun"));

    /* A planar scene needs at least 3 x 2 x 3 probes. Smaller budgets used
       to loop forever (1-7) or grow to infinity and emit an invalid grid. */
    NUIRRVBAKEOPTIONS_s grid_options = o;
    for (uint32_t budget = 1; budget < 18; budget++) {
        grid_options.max_probes = budget;
        check_grid(&scene, &grid_options, 18, "max_probes");
    }
    const uint32_t budgets[] = { 18, 19, 64, 0, NUIRRVBAKE_MAX_PROBES + 1 };
    for (size_t i = 0; i < sizeof(budgets) / sizeof(*budgets); i++) {
        grid_options.max_probes = budgets[i];
        check_grid(&scene, &grid_options, 18, NULL);
    }
    /* Tilt the floor: all three axes now have extent, requiring 27 probes. */
    node.matrix[1] = 0.5f;
    grid_options.max_probes = 26;
    check_grid(&scene, &grid_options, 27, "max_probes");
    grid_options.max_probes = 27;
    check_grid(&scene, &grid_options, 27, NULL);
    node.matrix[1] = 0.0f;

    grid_options = o;
    const float bad_cells[] = { -1.0f, NAN, INFINITY };
    for (size_t i = 0; i < sizeof(bad_cells) / sizeof(*bad_cells); i++) {
        grid_options.cell = bad_cells[i];
        check_grid(&scene, &grid_options, 18, "cell");
    }
    grid_options.cell = FLT_MAX;
    check_grid(&scene, &grid_options, 18, "grid bounds");
    grid_options.cell = FLT_MAX * 0.6f;
    check_grid(&scene, &grid_options, 18, "grid bounds");
    /* Extreme division must not overflow a dimension cast or stall growth. */
    grid_options.cell = FLT_TRUE_MIN;
    grid_options.max_probes = 18;
    check_grid(&scene, &grid_options, 18, NULL);
    grid_options.cell = 0;
    check_grid(&scene, &grid_options, 18, NULL);

    /* Nothing opaque: nothing to bake. */
    material.alpha = NUGSCNPC_BLEND;
    CHECK(!NuIrrvBakeBegin(&scene, &o, error, sizeof(error)));

    printf("irrvbake: %s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
