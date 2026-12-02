/* NuTerrPC (src/port/terrainpc): a small NOME_PC.TER built here, read back, its records, its refusals; and
   surfaces.txt. With a folder argument, every *_PC.TER in it is loaded too (made with the editor's ter_tool.py).
   The whole levels against the disc's .TER on the game's code are tests/c/test_terunits.c. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "port/terrainpc/nuterrpc.h"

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
    uint16_t major = 1, minor = 0;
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

    NUTERRPCRECORD_s rec;
    NuTerrPCPieceRecord(terr, &terr->pieces[0], 0, &rec);
    CHECK(rec.pnts[3][0] == 1.0f && rec.pnts[3][2] == 1.0f);
    CHECK(rec.box[0] == 0.0f && rec.box[1] == 1.0f && rec.box[5] == 1.0f);
    CHECK(rec.norm[0][1] == 1.0f && rec.norm[1][1] == 1.0f); /* (c - a) x (b - a): this floor faces up */
    NuTerrPCPieceRecord(terr, &terr->pieces[1], 0, &rec);
    CHECK(rec.norm[1][1] == NUTERRPC_SINGLE_Y && rec.pnts[3][0] == 0.0f && rec.crush && rec.layer == 1);
    NuTerrPCFree(terr);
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
    static const char good[] = "; names\nsurface ground 0\nsurface ice 10\nlayer none 0\nlayer water 1\n";
    NUCOREPCERROR_s error;
    NUTERRPCSURFACES_s *t = NuTerrPCSurfacesLoad(good, sizeof(good) - 1, "surfaces.txt", &error);
    CHECK(t);
    if (!t) {
        fprintf(stderr, "%s\n", error.text);
    }
    if (t) {
        CHECK(NuTerrPCSurfaceNumber(t, "ice") == 10 && NuTerrPCSurfaceNumber(t, "mud") == -1);
        CHECK(NuTerrPCLayerNumber(t, "water") == 1 && NuTerrPCLayerNumber(t, "none") == -1);
        NuTerrPCSurfacesFree(t);
    }
    static const char *const bad[] = { "surface a 0\nsurface b 0\n", "surface a 16\n", "material a 1\n",
                                       "surface a x\n", "layer a 11\n" };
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
