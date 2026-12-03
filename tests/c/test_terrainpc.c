/* NuTerrPC (src/port/terrainpc): a small NOME_PC.TER built here, read back, its records, its refusals; and
   surfaces.txt. With a folder argument, every *_PC.TER in it is loaded too (made with the editor's ter_tool.py).
   The whole levels against the disc's .TER on the game's code are tests/c/test_terunits.c. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "port/terrainpc/nuterrpc.h"
#include "terp_fixture.h"

static int failures;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

/* --- A file built by hand: one quad (a pair) and a lone triangle, one platform, one wall ------------------------- */

typedef struct Buf {
    uint8_t data[4096];
    size_t size;
} Buf;

static void put(Buf *b, const void *p, size_t n)
{
    memcpy(b->data + b->size, p, n);
    b->size += n;
}

static void put32(Buf *b, uint32_t v)
{
    put(b, &v, 4);
}

static void put16(Buf *b, uint16_t v)
{
    put(b, &v, 2);
}

static void putf(Buf *b, float v)
{
    put(b, &v, 4);
}

static void align(Buf *b)
{
    while (b->size % 16) {
        b->data[b->size++] = 0;
    }
}

/* Strings: "" at 0, "ground" at 1, "lift" at 8, "water" at 13. */
static const char strings[] = "\0ground\0lift\0water";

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

static size_t build(Buf *f, bool crc)
{
    enum { BLOCKS = 9 };
    static const char *ids[BLOCKS] = { "STRS", "VERT", "TRIS", "MESH", "PIEC", "SURF", "LAYR", "WALL", "WPTS" };
    memset(f, 0, sizeof(*f));
    f->size = 32 + 16 * BLOCKS;
    align(f);
    uint32_t offs[BLOCKS], sizes[BLOCKS];
    for (int k = 0; k < BLOCKS; k++) {
        offs[k] = (uint32_t)f->size;
        if (k == 0) {
            put(f, strings, sizeof(strings));
        } else if (k == 1) { /* 4 vertices of the quad, then 3 of the lift */
            static const float v[7][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 0, 1 }, { 1, 0, 1 },
                                           { 0, 1, 0 }, { 2, 1, 0 }, { 0, 1, 2 } };
            put32(f, 7), put32(f, 12);
            for (int i = 0; i < 7; i++) {
                putf(f, v[i][0]), putf(f, v[i][1]), putf(f, v[i][2]);
            }
        } else if (k == 2) { /* (0,1,2) pairs with (3,2,1); the lift's lone triangle in layer 1 */
            static const uint16_t t[3][6] = { { 0, 1, 2, 0, 0, NUTERRPC_TRI_PAIR }, { 3, 2, 1, 0, 0, 0 },
                                              { 0, 1, 2, 0, 1, NUTERRPC_TRI_CRUSH } };
            put32(f, 3), put32(f, 10);
            for (int i = 0; i < 3; i++) {
                put16(f, t[i][0]), put16(f, t[i][1]), put16(f, t[i][2]), put16(f, t[i][3]);
                f->data[f->size++] = (uint8_t)t[i][4];
                f->data[f->size++] = (uint8_t)t[i][5];
            }
        } else if (k == 3) {
            put32(f, 2), put32(f, 24);
            put32(f, 0), put32(f, 0), put32(f, 4), put32(f, 0), put32(f, 2), put32(f, NUTERRPC_NONE);
            put32(f, 8), put32(f, 4), put32(f, 3), put32(f, 2), put32(f, 1), put32(f, NUTERRPC_NONE);
        } else if (k == 4) {
            put32(f, 2), put32(f, 80);
            for (int p = 0; p < 2; p++) {
                put32(f, p ? 8 : 0);
                put16(f, p ? NUTERRPC_PLATFORM : NUTERRPC_STATIC), put16(f, p ? NUTERRPC_PIECE_ROTATES : 0);
                put32(f, (uint32_t)p), put32(f, p ? 8 : NUTERRPC_NONE);
                for (int c = 0; c < 16; c++) {
                    putf(f, c % 5 == 0 ? 1.0f : c == 12 ? 5.0f * (float)p : 0.0f);
                }
            }
        } else if (k == 5) {
            put32(f, 1), put32(f, 4), put32(f, 1);
        } else if (k == 6) {
            put32(f, 1), put32(f, 4), put32(f, 13);
        } else if (k == 7) {
            put32(f, 1), put32(f, 12), put32(f, 0), put32(f, 0), put32(f, 3);
        } else {
            put32(f, 3), put32(f, 8);
            for (int i = 0; i < 3; i++) {
                putf(f, (float)i), putf(f, (float)(i * i));
            }
        }
        sizes[k] = (uint32_t)f->size - offs[k];
        align(f);
    }
    uint32_t flags = crc ? 1 : 0;
    memcpy(f->data, "TERP", 4);
    uint16_t major = NUTERRPC_MAJOR, minor = NUTERRPC_MINOR;
    memcpy(f->data + 4, &major, 2);
    memcpy(f->data + 6, &minor, 2);
    uint32_t n = BLOCKS, total = (uint32_t)f->size;
    memcpy(f->data + 8, &n, 4);
    memcpy(f->data + 12, &flags, 4);
    memcpy(f->data + 16, &total, 4);
    for (int k = 0; k < BLOCKS; k++) {
        uint8_t *row = f->data + 32 + 16 * k;
        uint32_t zero = 0;
        memcpy(row, ids[k], 4);
        memcpy(row + 4, &zero, 4);
        memcpy(row + 8, &offs[k], 4);
        memcpy(row + 12, &sizes[k], 4);
    }
    if (crc) {
        uint32_t sum = crc32_of(f->data + 32, f->size - 32);
        memcpy(f->data + 20, &sum, 4);
    }
    return f->size;
}

/* The CRC written again after a test changed the file's bytes, so the change itself is what the reader meets. */
static void seal(Buf *f)
{
    uint32_t sum = crc32_of(f->data + 32, f->size - 32);
    memcpy(f->data + 20, &sum, 4);
}

static NUTERRPC_s *load(const Buf *f, NUCOREPCERROR_s *error)
{
    return NuTerrPCLoad(f->data, f->size, "test_PC.TER", error);
}

/* The names outlive the bytes the file was read from (the bridge frees them at once). */
static void test_bytes_freed(void)
{
    Buf f;
    NUCOREPCERROR_s error;
    build(&f, true);
    uint8_t *copy = malloc(f.size);
    memcpy(copy, f.data, f.size);
    NUTERRPC_s *terr = NuTerrPCLoad(copy, f.size, "test_PC.TER", &error);
    memset(copy, 0x5A, f.size);
    free(copy);
    CHECK(terr && !strcmp(terr->surfaces[0], "ground") && !strcmp(terr->pieces[1].special, "lift"));
    NuTerrPCFree(terr);
}

static void test_read(void)
{
    Buf f;
    NUCOREPCERROR_s error;
    build(&f, true);
    NUTERRPC_s *terr = load(&f, &error);
    CHECK(terr);
    if (!terr) {
        fprintf(stderr, "%s\n", error.text);
        return;
    }
    CHECK(terr->piece_count == 2 && terr->mesh_count == 2 && terr->triangle_count == 3);
    CHECK(terr->meshes[0].record_count == 1 && terr->meshes[1].record_count == 1);
    CHECK(terr->meshes[0].group_count == 1 && terr->meshes[0].group_sizes[0] == 1);
    CHECK(!strcmp(terr->surfaces[0], "ground") && !strcmp(terr->layers[0], "water"));
    CHECK(!strcmp(terr->pieces[1].special, "lift") && terr->pieces[0].special == NULL);
    CHECK(terr->wall_count == 1 && terr->walls[0].points == 3 && terr->wall_points[2][1] == 4.0f);
    CHECK(isnan(terr->walls[0].bottom) && isnan(terr->walls[0].top) && terr->shape_count == 0);

    NUTERRPCRECORD_s rec;
    NuTerrPCPieceRecord(terr, &terr->pieces[0], 0, &rec);
    CHECK(rec.pnts[3][0] == 1.0f && rec.pnts[3][2] == 1.0f);
    CHECK(rec.box[0] == 0.0f && rec.box[1] == 1.0f && rec.box[5] == 1.0f);
    CHECK(rec.norm[0][1] == 1.0f && rec.norm[1][1] == 1.0f); /* (c - a) x (b - a): this floor faces up */
    NuTerrPCPieceRecord(terr, &terr->pieces[1], 0, &rec);
    CHECK(rec.norm[1][1] == NUTERRPC_SINGLE_Y && rec.pnts[3][0] == 0.0f && rec.crush && rec.layer == 1);
    NuTerrPCFree(terr);
}

static void test_extensions(void)
{
    TerpFixture f = terp_fixture();
    NUCOREPCERROR_s error;
    NUTERRPC_s *terrain = NuTerrPCLoad(f.bytes, f.size, "1.1", &error);
    CHECK(terrain != NULL);
    if (!terrain) {
        fprintf(stderr, "%s\n", error.text);
        return;
    }
    CHECK(terrain->minor == 1 && terrain->wall_count == 1 && terrain->shape_count == 5);
    CHECK(terrain->walls[0].bottom == 1 && terrain->walls[0].top == 2);
    CHECK(terrain->shapes[3].kind == NUTERRPC_CYLINDER && terrain->shapes[3].layer == 1);
    CHECK(terrain->shapes[4].special && strcmp(terrain->shapes[4].special, "lift") == 0);
    NuTerrPCFree(terrain);

    const struct { size_t offset; uint32_t value; const char *error; } bad[] = {
        { 32 + 9 * 16 + 4, 0, "must-understand" },
        { 32 + 10 * 16 + 4, 0, "must-understand" },
        { f.whgt, 0, "one row per wall" },
        { f.whgt + 8, 0x7F800000, "invalid bottom or top" },
        { f.shap + 8, 4, "invalid kind" },
        { f.shap + 8 + 12, 0, "not a rigid transform" },
        { f.shap + 8 + 76, 0, "invalid size" },
    };
    for (size_t i = 0; i < SDL_arraysize(bad); i++) {
        TerpFixture invalid = f;
        terp_put32(&invalid, bad[i].offset, bad[i].value);
        terp_seal(&invalid);
        terrain = NuTerrPCLoad(invalid.bytes, invalid.size, "1.1", &error);
        CHECK(!terrain && strstr(error.text, bad[i].error));
        NuTerrPCFree(terrain);
    }
}

static void test_sweeps(void)
{
    const float a[] = { 0, 1, -2 }, b[] = { 0, 2, 2 }, move[] = { -4, 0, 0 };
    const float middle[] = { 2, 1.5f, 0 }, above[] = { 2, 3, 0 }, below[] = { 2, 0, 0 };
    const float rim[] = { 2, 2.25f, 0 }, open[] = { 0, NAN, -2 }, descending[] = { -3, -2, 0 };
    NUTERRPCCONTACT_s hit = { 0 };
    CHECK(NuTerrPCWallSweep(a, b, middle, move, 0.5f, 2, &hit) && fabsf(hit.time - 0.375f) < 1e-5f);
    CHECK(!NuTerrPCWallSweep(a, b, above, move, 0.5f, 2, &hit));
    CHECK(!NuTerrPCWallSweep(a, b, below, move, 0.5f, 2, &hit));
    CHECK(NuTerrPCWallSweep(a, b, rim, move, 0.5f, 2, &hit) && fabsf(hit.normal[1] - 0.5f) < 1e-5f);
    CHECK(NuTerrPCWallSweep(a, b, above, descending, 0.5f, 2, &hit) && hit.normal[1] > 0);
    CHECK(NuTerrPCWallSweep(open, b, below, move, 0.5f, 2, &hit));
    const float on_wall[] = { 0, 1.5f, 0 };
    CHECK(NuTerrPCWallSweep(a, b, on_wall, move, 0.5f, 2, &hit) && hit.overlap && hit.normal[0] == 1);

    NUTERRPCPOSE_s pose = { .axis = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } } };
    const float start[] = { 0, 4, 0 }, down[] = { 0, -6, 0 }, miss[] = { 1.51f, 4, 0 };
    for (uint16_t kind = NUTERRPC_SPHERE; kind <= NUTERRPC_CYLINDER; kind++) {
        NUTERRPCSHAPE_s shape = { .kind = kind, .size = { 1, kind != NUTERRPC_SPHERE, 1 } };
        float expected = kind == NUTERRPC_CAPSULE ? 0.25f : 5.0f / 12;
        CHECK(NuTerrPCShapeSweep(&shape, &pose, start, down, 0.5f, 2, &hit));
        CHECK(fabsf(hit.time - expected) < 1e-5f && hit.normal[1] > 0.999f);
        CHECK(!NuTerrPCShapeSweep(&shape, &pose, miss, down, 0.5f, 2, &hit));
    }
    /* Affine sweep with a mover whose Y radius differs from X and Z. */
    const NUTERRPCSHAPE_s ball = { .kind = NUTERRPC_SPHERE, .size = { 1, 0, 0 } };
    pose.axis[1][1] = 0.5f;
    CHECK(NuTerrPCShapeSweep(&ball, &pose, start, down, 0.5f, 2, &hit) && fabsf(hit.time - 0.5f) < 1e-5f);
    const float off_axis[] = { 0.75f, 4, 0 };
    CHECK(NuTerrPCShapeSweep(&ball, &pose, off_axis, down, 0.5f, 2, &hit));
    CHECK(hit.time > 0.5f && hit.normal[0] > 0.1f && hit.normal[1] > 0.1f);
}

static void test_edges(void)
{
    for (int paired = 0; paired < 2; paired++) {
        TerpFixture f = terp_seam_fixture(true, paired);
        NUCOREPCERROR_s error;
        NUTERRPC_s *terrain = NuTerrPCLoad(f.bytes, f.size, "EDGE", &error);
        CHECK(terrain && terrain->edge_masks && terrain->edge_masks[0] == 2 && terrain->edge_masks[1] == 2);
        if (terrain) {
            NUTERRPCRECORD_s record;
            NuTerrPCPieceRecord(terrain, &terrain->pieces[0], 0, &record);
            CHECK(record.has_edges && record.internal_edges == 2);
            terrain->pieces[0].matrix[0] = -1;
            NuTerrPCPieceRecord(terrain, &terrain->pieces[0], 0, &record);
            CHECK(!record.has_edges);
        }
        NuTerrPCFree(terrain);
        f.bytes[f.size - 1] = 8;
        terp_seal(&f);
        terrain = NuTerrPCLoad(f.bytes, f.size, "EDGE", &error);
        CHECK(!terrain && strstr(error.text, "EDGE row 1"));
        NuTerrPCFree(terrain);
    }
}

static void test_skin(void)
{
    TerpFixture f = terp_mesh_fixture(false, true, 1);
    NUCOREPCERROR_s error;
    NUTERRPC_s *terrain = NuTerrPCLoad(f.bytes, f.size, "skin", &error);
    CHECK(terrain && terrain->skin && terrain->pieces[0].kind == NUTERRPC_SKINNED);
    if (terrain) {
        CHECK(strcmp(terrain->skin[1].bone[1], "bend") == 0 && terrain->skin[1].weight[1] == 0.5f);
    }
    NuTerrPCFree(terrain);
    TerpFixture bad = f;
    terp_put32(&bad, 32 + 6 * 16 + 4, 0);
    terp_seal(&bad);
    terrain = NuTerrPCLoad(bad.bytes, bad.size, "skin", &error);
    CHECK(!terrain && strstr(error.text, "must-understand"));
    NuTerrPCFree(terrain);
    terp_put32(&f, f.size - 16, 0x3f000000);
    terp_seal(&f);
    terrain = NuTerrPCLoad(f.bytes, f.size, "skin", &error);
    CHECK(!terrain && strstr(error.text, "weights must sum"));
    NuTerrPCFree(terrain);
}

/* A rotated fixed piece: points moved, normals worked out again. */
static void test_moved(void)
{
    Buf f;
    NUCOREPCERROR_s error;
    build(&f, true);
    NUTERRPC_s *terr = load(&f, &error);
    CHECK(terr);
    if (!terr) {
        return;
    }
    float *m = terr->pieces[0].matrix;
    m[0] = 0, m[2] = -1, m[8] = 1, m[10] = 0, m[12] = 10; /* a quarter turn about y, moved 10 along x */
    NUTERRPCRECORD_s rec;
    NuTerrPCPieceRecord(terr, &terr->pieces[0], 0, &rec);
    CHECK(rec.pnts[1][0] == 10.0f && rec.pnts[1][2] == -1.0f);
    CHECK(rec.pnts[2][0] == 11.0f && rec.pnts[2][2] == 0.0f);
    CHECK(fabsf(rec.norm[0][1] - 1.0f) < 1e-6f); /* a turn about y keeps it up */
    NuTerrPCFree(terr);
}

static void expect_refused(Buf *f, const char *why_part)
{
    NUCOREPCERROR_s error;
    NUTERRPC_s *terr = load(f, &error);
    CHECK(!terr);
    if (terr) {
        NuTerrPCFree(terr);
        return;
    }
    if (!strstr(error.text, why_part)) {
        fprintf(stderr, "expected '%s' in: %s\n", why_part, error.text);
        failures++;
    }
}

static void test_refusals(void)
{
    Buf f;
    build(&f, true);
    NUCOREPCERROR_s error;
    NUTERRPC_s *terr = load(&f, &error);
    CHECK(terr); /* the CRC of a good file matches */
    NuTerrPCFree(terr);
    f.data[f.size - 20] ^= 1;
    expect_refused(&f, "CRC32 does not match");

    build(&f, false); /* the CRC is required */
    expect_refused(&f, "no CRC32");

    build(&f, true);
    f.data[0] = 'X';
    expect_refused(&f, "TERP");

    build(&f, true);
    f.data[4] = 2;
    expect_refused(&f, "version");

    build(&f, true);
    f.data[6] = 0; /* The base blocks alone still require version 1.1. */
    expect_refused(&f, "TERP version 1.0 is obsolete");

    build(&f, true);
    f.data[6] = 2;
    terr = load(&f, &error);
    CHECK(terr && terr->minor == 2);
    NuTerrPCFree(terr);

    build(&f, true);
    f.size -= 16;
    expect_refused(&f, "bytes");

    build(&f, true);
    f.data[12] = 3;
    expect_refused(&f, "header flags");

    build(&f, true); /* the second triangle of the pair turned the other way */
    uint32_t tris = 0;
    memcpy(&tris, f.data + 32 + 16 * 2 + 8, 4);
    uint16_t c = 1, b = 2;
    memcpy(f.data + tris + 8 + 10 + 2, &c, 2);
    memcpy(f.data + tris + 8 + 10 + 4, &b, 2);
    seal(&f);
    expect_refused(&f, "not a pair");
}

static void test_surfaces(void)
{
    static const char good[] = "; names\nsurface ground 0\nsurface ice 10\nlayer none 0\nlayer water 1\n"
                               ";@ surface_props ground friction 1 flags legacy_08 step 141 142\n";
    NUCOREPCERROR_s error;
    NUTERRPCSURFACES_s *t = NuTerrPCSurfacesLoad(good, sizeof(good) - 1, "surfaces.txt", &error);
    CHECK(t);
    if (!t) {
        fprintf(stderr, "%s\n", error.text);
    }
    if (t) {
        CHECK(NuTerrPCSurfaceNumber(t, "ice") == 10 && NuTerrPCSurfaceNumber(t, "mud") == -1);
        CHECK(NuTerrPCLayerNumber(t, "water") == 1 && NuTerrPCLayerNumber(t, "none") == -1);
        const char edits[] = " ;@ surface_props ground friction 0.4 flags reflect+slide dust 2 3 0.125 1 -1\r\n"
                             ";@ layer_props water step 45 46 transition 71 -1\n"
                             ";@ layer_bit mist 31 water\n;@ layer_bit trigger 0\n"
                             ";@ layer_query ray mist water\n;@ layer_query ray trigger\n"
                             ";@ layer_query movement none\n";
        NUTERRPCSURFACES_s *custom = NuTerrPCSurfacesOverlay(edits, sizeof(edits) - 1, "overlay", t, &error);
        CHECK(custom);
        if (custom) {
            const NUTERRPCMATERIAL_s *m = &custom->material[0][0];
            CHECK(m->friction == 0.4f && m->flags == 0x24 && m->step[0] == 141);
            CHECK(m->dust == 2 && m->period == 3 && m->dust_height == 0.125f && m->moving == 1);
            CHECK(custom->material[1][1].step[1] == 46 && custom->material[1][1].exit == -1);
            CHECK(NuTerrPCSurfaceNumber(custom, "ice") == 10 && NuTerrPCLayerNumber(custom, "water") == 1);
            CHECK(NuTerrPCLayerNumber(custom, "mist") == 63 && custom->layer_bits[31].profile == 1);
            CHECK(NuTerrPCLayerMask(custom, "mist") == (UINT64_C(1) << 63));
            CHECK(NuTerrPCLayerMask(custom, "water") == (UINT64_C(1) << 17));
            CHECK(custom->queries[NUTERRPC_QUERY_RAY] ==
                  ((UINT64_C(1) << 63) | (UINT64_C(1) << 32) | (UINT64_C(1) << 17)));
            CHECK(custom->queries[NUTERRPC_QUERY_MOVEMENT] == 0 &&
                  (custom->query_present & (1u << NUTERRPC_QUERY_MOVEMENT)));
        }
        NuTerrPCSurfacesFree(custom);
        NuTerrPCSurfacesFree(t);
    }
    static const char *const bad[] = { "surface a 0\nsurface b 0\n", "surface a 16\n", "material a 1\n",
                                       "surface a x\n", "layer a 11\n",
                                       "surface a 0\n;@ surface_props a flags bounce+bounce\n",
                                       "surface a 0\n;@ surface_props a dust 5 0 0 0 -1\n",
                                       "surface a 0\n;@ surface_props a friction nan\n",
                                       "surface a 0\n;@ surface_props a friction 1 friction 2\n",
                                       "surface a 0\n;@ surface_props a dust 5 1 inf 0 -1\n",
                                       ";@ layer_bit a 32\n", ";@ layer_bit a 31\n;@ layer_bit b 31\n",
                                       "layer water 1\n;@ layer_bit water 5\n", ";@ layer_query ray unknown\n",
                                       ";@ layer_bit a 0 unknown\n" };
    for (size_t k = 0; k < sizeof(bad) / sizeof(*bad); k++) {
        t = NuTerrPCSurfacesLoad(bad[k], strlen(bad[k]), "surfaces.txt", &error);
        CHECK(!t && strstr(error.text, "surfaces.txt:"));
        NuTerrPCSurfacesFree(t);
    }
}

static void test_bvh(void)
{
    NUTERRPCBOX_s boxes[640];
    for (uint32_t i = 0; i < SDL_arraysize(boxes); i++) {
        float x = (float)((i * 13) % 41);
        float y = (float)(i % 7);
        boxes[i] = (NUTERRPCBOX_s){ { x, y, -1 }, { x + 1, y + 1, 1 } };
    }
    NUTERRPCBVH_s *tree = NuTerrPCBvhBuild(boxes, SDL_arraysize(boxes));
    NUTERRPCHITS_s hits = { 0 };
    CHECK(tree);
    if (tree) {
        NUTERRPCBOX_s all = { { -1, -1, -1 }, { 42, 8, 1 } };
        CHECK(NuTerrPCBvhQuery(tree, &all, &hits) && hits.count == SDL_arraysize(boxes));
        for (uint32_t i = 0; i < hits.count; i++) {
            CHECK(hits.items[i] == i);
        }
        for (int x = -1; x <= 42; x++) {
            NUTERRPCBOX_s query = { { (float)x, 3, 1 }, { (float)x, 3, 1 } };
            CHECK(NuTerrPCBvhQuery(tree, &query, &hits));
            uint32_t next = 0;
            for (uint32_t i = 0; i < SDL_arraysize(boxes); i++) {
                if (boxes[i].min[0] <= x && boxes[i].max[0] >= x &&
                    boxes[i].min[1] <= 3 && boxes[i].max[1] >= 3) {
                    CHECK(next < hits.count && hits.items[next] == i);
                    next++;
                }
            }
            CHECK(next == hits.count);
        }
    }
    NuTerrPCHitsFree(&hits);
    NuTerrPCBvhFree(tree);
}

/* Every *_PC.TER of a folder loads, and every record of every piece can be made. */
static void test_folder(const char *dir)
{
    int count = 0;
    char **names = SDL_GlobDirectory(dir, "*_PC.TER", SDL_GLOB_CASEINSENSITIVE, &count);
    unsigned files = 0, records = 0;
    for (int i = 0; names && i < count; i++) {
        char path[1024];
        SDL_snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        size_t size = 0;
        void *bytes = SDL_LoadFile(path, &size);
        NUCOREPCERROR_s error;
        NUTERRPC_s *terr = bytes ? NuTerrPCLoad(bytes, size, names[i], &error) : NULL;
        SDL_free(bytes);
        CHECK(terr);
        if (!terr) {
            fprintf(stderr, "%s: %s\n", path, error.text);
            continue;
        }
        files++;
        for (uint32_t p = 0; p < terr->piece_count; p++) {
            const NUTERRPCMESH_s *m = &terr->meshes[terr->pieces[p].mesh];
            for (uint32_t r = 0; r < m->record_count; r++, records++) {
                NUTERRPCRECORD_s rec;
                NuTerrPCPieceRecord(terr, &terr->pieces[p], r, &rec);
            }
        }
        NuTerrPCFree(terr);
    }
    SDL_free(names);
    printf("folder %s: %u files, %u records\n", dir, files, records);
    CHECK(files > 0);
}

int main(int argc, char **argv)
{
    test_read();
    test_extensions();
    test_sweeps();
    test_edges();
    test_skin();
    test_bytes_freed();
    test_moved();
    test_refusals();
    test_surfaces();
    test_bvh();
    if (argc > 1) {
        test_folder(argv[1]);
    }
    if (failures) {
        fprintf(stderr, "%d checks failed\n", failures);
        return 1;
    }
    printf("terrainpc: ok\n");
    return 0;
}
