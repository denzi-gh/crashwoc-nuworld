/* NuHGobjPC (src/port/hgp): a small .HGP made by the editor's writer (hgp_fixture.h) read back, its refusals, the
   model's rules (influences, pose, slots). With a folder argument, every .HGP under it is loaded too. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "port/hgp/nuhgobjpc.h"

#include "hgp_fixture.h"

static int failures;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++) {
            crc = crc & 1 ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

static uint8_t work[sizeof(hgp_fixture)];

static void fresh(void)
{
    memcpy(work, hgp_fixture, sizeof(work));
}

static void seal(void)
{
    uint32_t crc = crc32_of(work + 64, sizeof(work) - 64);
    memcpy(work + 24, &crc, 4);
}

/* Where a block's bytes start; its directory row through *row. */
static uint8_t *block(const char *id, uint8_t **row)
{
    uint32_t count;
    memcpy(&count, work + 8, 4);
    for (uint32_t k = 0; k < count; k++) {
        uint8_t *r = work + 64 + 32 * k;
        if (memcmp(r, id, 4) == 0) {
            uint64_t off;
            memcpy(&off, r + 8, 8);
            if (row) {
                *row = r;
            }
            return work + off;
        }
    }
    fprintf(stderr, "no block %s in the fixture\n", id);
    exit(2);
}

static uint8_t *row_of(const char *id, uint32_t k)
{
    uint8_t *b = block(id, NULL);
    uint32_t size;
    memcpy(&size, b + 4, 4);
    return b + 8 + (size_t)k * size;
}

/* The work copy is refused, and the reason says why. */
static void refused(const char *why, int influences)
{
    NUCOREPCERROR_s error = { { 0 } };
    seal();
    NUHGOBJPC_s *m = NuHGobjPCLoad(work, sizeof(work), "fixture", influences, &error);
    if (m || !strstr(error.text, why)) {
        fprintf(stderr, "expected a refusal with \"%s\", got %s\n", why, m ? "a model" : error.text);
        failures++;
    }
    NuHGobjPCFree(m);
    fresh();
}

static void put32(uint8_t *p, uint32_t v)
{
    memcpy(p, &v, 4);
}

static void test_fixture(void)
{
    NUCOREPCERROR_s error = { { 0 } };
    NUHGOBJPC_s *m = NuHGobjPCLoad(hgp_fixture, sizeof(hgp_fixture), "fixture", 4, &error);
    if (!m) {
        fprintf(stderr, "fixture: %s\n", error.text);
        failures++;
        return;
    }
    CHECK(NuHGobjPCIsFile(hgp_fixture, sizeof(hgp_fixture)) && !NuHGobjPCIsFile("GSP0", 4));
    CHECK(!strcmp(m->name, "test") && !strcmp(m->source, "TEST.GHG") && m->sha256[31] == 31);
    CHECK(m->sphere[0] == 1.5f && m->box[4] == 2.0f && m->cylinder[2] == 0.5f && m->scale == 1.0f);
    CHECK(m->texture_count == 2 && m->textures[0].t.width == 2 && m->textures[0].content_hash != 0);
    CHECK(m->material_count == 2 && m->materials[0].tex[0] == 0 && m->materials[1].tex[0] == NUHGOBJPC_NONE);
    CHECK(m->materials[1].test == NUGSCNPC_TEST_DEPTH_CUTOFF && m->materials[1].cutoff == 126.0f / 128.0f);
    CHECK(m->materials[0].shading == NUGSCNPC_LAMBERT && m->materials[0].fx_params[0] == 0.25f);
    CHECK(m->joint_count == 2 && m->joints[0].parent == NUHGOBJPC_NONE && m->joints[1].parent == 0);
    CHECK(!strcmp(m->joints[1].name, "hand") && m->joints[1].flags == 9 && m->joints[1].pivot[1] == 0.5f);
    CHECK(m->joints[1].bind[10] == 1.0f && m->joints[1].inverse_bind[10] == -1.0f);
    CHECK(m->locator_count == 2 && m->locators[0].joint == 1 && m->locators[1].joint == NUHGOBJPC_NONE);
    CHECK(NuHGobjPCRole(m, NUHGOBJPC_ROLE_JOINT, 0) == 1 && NuHGobjPCRole(m, NUHGOBJPC_ROLE_LOCATOR, 0) == 0);
    CHECK(NuHGobjPCRole(m, NUHGOBJPC_ROLE_LOCATOR, 1) == NUHGOBJPC_NONE);
    CHECK(NuHGobjPCRole(m, NUHGOBJPC_ROLE_JOINT, 7) == NUHGOBJPC_NONE);
    CHECK(NuHGobjPCJoint(m, "hand") == 1 && NuHGobjPCJoint(m, "Hand") == NUHGOBJPC_NONE);
    CHECK(m->layer_count == 2 && m->part_count == 3 && m->layers[0].parts == 2 && m->layers[1].first_part == 2);
    CHECK(m->layers[0].shapes == 2 && m->layers[1].first_shape == NUHGOBJPC_NONE && !m->eight_influences);

    const NUHGOBJPCPART_s *rigid = &m->parts[0], *skin = &m->parts[1];
    CHECK(rigid->joint == 1 && !rigid->stream[2] && rigid->vertices == 3 && rigid->indices == 3);
    CHECK(skin->joint == NUHGOBJPC_NONE && skin->stream[2] && skin->vertices == 4 && skin->indices == 6);
    CHECK(skin->flags == (NUHGOBJPC_PART_UV_ANIM | NUHGOBJPC_PART_SHAPES) && skin->box[3] == 1.0f);
    CHECK(m->formats[rigid->format].stride[1] == 28 && m->formats[rigid->format].stride[2] == 0);
    CHECK(m->formats[skin->format].stride[1] == 20 && m->formats[skin->format].stride[2] == 24);
    uint32_t joints[8];
    float weights[8];
    CHECK(NuHGobjPCInfluences(m, rigid, 0, joints, weights) == 0);
    CHECK(NuHGobjPCInfluences(m, skin, 3, joints, weights) == 4);
    CHECK(joints[0] == 0 && joints[1] == 1 && weights[0] == 0.75f && weights[1] == 0.25f && weights[2] == 0.0f);
    CHECK(NuHGobjPCNormalJoint(m, skin, 0) == 1 && NuHGobjPCNormalJoint(m, rigid, 0) == NUHGOBJPC_NONE);

    const NUHGOBJPCSHAPE_s *shape = &m->shapes[0];
    CHECK(!strcmp(shape->name, "shape00") && shape->range_count == 1 && shape->ranges[0].part == 1);
    CHECK(shape->ranges[0].delta_count == 2 && shape->ranges[0].deltas[1].vertex == 3);
    CHECK(shape->ranges[0].deltas[1].position[1] == -0.25f && m->shapes[1].range_count == 0);

    CHECK(m->proxy_count == 3 && m->proxies[1].kind == NUHGOBJPC_CYLINDER);
    CHECK(m->proxies[1].flags == NUHGOBJPC_PROXY_ROUND_CAPS && m->proxies[1].joint == 1 && m->proxies[1].y[1] == 0.5f);
    CHECK(m->proxies[2].kind == NUHGOBJPC_MESH && m->proxies[2].vertex_count == 3 && m->proxies[2].face_count == 1);
    CHECK(m->proxies[2].faces[0].count == 3 && m->proxies[2].vertices[2].v[2] == 1.0f);
    CHECK(m->texanim_count == 1 && !strcmp(m->texanims[0].script, "blink") && m->texanims[0].frame_count == 3);
    CHECK(m->texanims[0].frames[1] == 1 && m->texanims[0].material == 0);

    /* the pose: joint 1 rests one unit up, and its skin matrix is the identity there */
    float world[24], skin_m[24], local[24];
    NuHGobjPCPose(m, NULL, world, skin_m);
    CHECK(world[12 + 10] == 1.0f && skin_m[12 + 10] == 0.0f && skin_m[12] == 1.0f);
    memcpy(local, m->joints[0].bind, sizeof(float) * 12);
    memcpy(local + 12, m->joints[1].bind, sizeof(float) * 12);
    local[9] = 2.0f;       /* the root two units along x */
    local[12 + 10] = 3.0f; /* the hand three up from it */
    NuHGobjPCPose(m, local, world, skin_m);
    CHECK(world[12 + 9] == 2.0f && world[12 + 10] == 3.0f && skin_m[12 + 9] == 2.0f && skin_m[12 + 10] == 2.0f);
    NuHGobjPCFree(m);
}

static void test_refusals(void)
{
    uint8_t *row;
    fresh();
    work[sizeof(work) - 1] ^= 1;
    {
        NUCOREPCERROR_s error = { { 0 } };
        CHECK(!NuHGobjPCLoad(work, sizeof(work), "fixture", 4, &error) && strstr(error.text, "CRC32"));
    }
    fresh();
    work[3] = '1';
    refused("signature", 4);
    work[6] = 1;
    refused("version 1.1", 4);
    work[0x20] = 1;
    refused("reserved header", 4);
    block("JNTS", &row);
    memcpy(row, "XXXX", 4);
    refused("JNTS is missing", 4);
    block("SHPD", &row);
    memcpy(row, "XXXX", 4);
    refused("come together", 4);
    block("TXAF", &row);
    memcpy(row, "ZZZZ", 4);
    row[6] = 1;
    refused("ZZZZ must be understood", 4);
    block("VELM", &row);
    row[6] = 1;
    refused("eight influences", 4);

    put32(row_of("JNTS", 1) + 4, 1);
    refused("is not before it", 4);
    put32(row_of("JNTS", 0) + 8, 2);
    refused("flags", 4);
    put32(row_of("JNTS", 1), 0); /* the empty string */
    refused("has no name", 4);
    put32(row_of("JNTS", 0) + 0x48, 0x7FC00000u);
    refused("not finite", 4);
    put32(row_of("LOCS", 0) + 4, 2);
    refused("outside its table", 4);
    put32(row_of("ROLE", 2) + 4, 0);
    refused("twice", 4);

    put32(row_of("PART", 0) + 0x24, NUHGOBJPC_NONE);
    refused("rigid on a joint or skinned", 4);
    put32(row_of("PART", 1) + 0x24, 0);
    refused("rigid on a joint or skinned", 4);
    put32(row_of("PART", 0) + 8, 1);
    refused("disagree", 4);
    put32(row_of("PART", 0) + 0x10, 2);
    refused("whole triangles", 4);
    put32(row_of("PART", 0) + 4, 2);
    refused("outside its table", 4);
    row_of("PART", 0)[0x29] = 2;
    refused("flags", 4);
    put32(row_of("PART", 2), 0);
    refused("says layer", 4);
    row_of("PART", 1)[0x29] = NUHGOBJPC_PART_UV_ANIM;
    refused("'has shapes' flag", 4);
    put32(row_of("PART", 0) + 0x14, 4); /* its positions over the next part's */
    refused("share the bytes", 4);
    {
        uint32_t at;
        memcpy(&at, row_of("PART", 0) + 0x20, 4);
        uint8_t *ibuf = block("IBUF", NULL);
        ibuf[at] = 3;
        refused("index past", 4);
        memcpy(&at, row_of("PART", 1) + 0x1C, 4);
        uint8_t *vbuf = block("VBUF", NULL);
        vbuf[at + 1] = 2; /* a second joint the model has not */
        refused("joint 2", 4);
        vbuf[at + 20] = 7;
        refused("normal joint", 4);
        float w = -0.5f;
        memcpy(vbuf + at + 8, &w, 4);
        refused("with weight", 4);
    }

    row_of("VELM", 0)[0] = NUGSCNPC_USE_WAVE;
    refused("not one a model has", 4);
    row_of("VELM", 1)[1] = NUGSCNPC_F32X4;
    refused("wrong stream, type", 4);
    put32(row_of("VFMT", 1) + 0x0C, 16);
    refused("past the vertex", 4);
    put32(row_of("VFMT", 0) + 8, 16);
    refused("stream 0", 4);

    put32(row_of("SHPD", 0), 3);
    refused("out of order", 4);
    put32(row_of("SHPD", 1), 4);
    refused("past the part", 4);
    put32(row_of("SHPD", 0) + 4, 0);
    refused("all zeros", 4);
    put32(row_of("SHPR", 0), 2);
    put32(row_of("SHPD", 1), 2); /* part 2 has three vertices */
    refused("not of its layer", 4);
    put32(row_of("SHAP", 1), *(uint32_t *)(void *)row_of("SHAP", 0));
    refused("twice", 4);

    row_of("PRXY", 0)[2] = NUHGOBJPC_PROXY_ROUND_CAPS;
    refused("flags", 4);
    put32(row_of("PRXY", 1) + 4, 9);
    refused("outside its table", 4);
    put32(row_of("PRXY", 2) + 0x38, NUHGOBJPC_NONE);
    refused("a mesh for kind 3", 4);
    put32(row_of("TXAF", 1), 2);
    refused("outside its table", 4);
    put32(row_of("TXAN", 0) + 16, 2);
    refused("belong to nobody", 4);
    put32(row_of("TEXR", 1), *(uint32_t *)(void *)row_of("TEXR", 0));
    refused("twice", 4);
    row_of("MATL", 0)[0x3C] = NUGSCNPC_SHADINGS;
    refused("outside its list", 4);
    put32(row_of("MATL", 0) + 4, 2);
    refused("outside its table", 4);
}

/* A scene's VFMT row (16 bytes) means "no stream 2": the table re-laid with the rows a GSP writes. */
static void test_scene_format_row(void)
{
    fresh();
    uint8_t *b = block("VFMT", NULL);
    uint8_t rows[2][20];
    memcpy(rows, b + 8, sizeof(rows));
    put32(b + 4, 16);
    memcpy(b + 8, rows[0], 16);
    memcpy(b + 24, rows[1], 16);
    refused("past the vertex", 4); /* the skinned format's joints have no stream 2 to be in */
}

static int load_folder(const char *folder)
{
    int count = 0;
    char **files = SDL_GlobDirectory(folder, NULL, 0, NULL);
    for (char **f = files; f && *f; f++) {
        char path[1024];
        SDL_PathInfo info;
        snprintf(path, sizeof(path), "%s/%s", folder, *f);
        if (!SDL_GetPathInfo(path, &info)) {
            continue;
        }
        if (info.type == SDL_PATHTYPE_DIRECTORY) { /* the listing already holds what is under it */
            continue;
        }
        size_t n = strlen(path), size;
        if (n < 4 || SDL_strcasecmp(path + n - 4, ".hgp")) {
            continue;
        }
        void *bytes = SDL_LoadFile(path, &size);
        NUCOREPCERROR_s error = { { 0 } };
        NUHGOBJPC_s *m = bytes ? NuHGobjPCLoad(bytes, size, path, 4, &error) : NULL;
        if (!m) {
            fprintf(stderr, "%s\n", bytes ? error.text : SDL_GetError());
            failures++;
        } else {
            /* at its bind pose a skinned vertex's matrices exist and are finite */
            float *world = malloc(sizeof(float) * 24 * m->joint_count);
            NuHGobjPCPose(m, NULL, world, world + 12 * (size_t)m->joint_count);
            for (uint32_t k = 0; k < 24 * m->joint_count; k++) {
                CHECK(isfinite(world[k]));
            }
            free(world);
            count++;
        }
        NuHGobjPCFree(m);
        SDL_free(bytes);
    }
    SDL_free(files);
    return count;
}

int main(int argc, char **argv)
{
    test_fixture();
    test_refusals();
    test_scene_format_row();
    if (argc > 1) {
        int n = load_folder(argv[1]);
        printf("%d .HGP files loaded from %s\n", n, argv[1]);
        if (!n) {
            failures++;
        }
    }
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    printf("hgp: ok\n");
    return 0;
}
