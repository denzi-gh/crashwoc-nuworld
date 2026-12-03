#ifndef NUWORLD_TEST_TERP_FIXTURE_H
#define NUWORLD_TEST_TERP_FIXTURE_H

#include "port/terrainpc/nuterrpc.h"

typedef struct TerpFixture {
    uint8_t bytes[1024];
    size_t size;
    size_t whgt, shap;
} TerpFixture;

static void terp_put32(TerpFixture *f, size_t offset, uint32_t value)
{
    memcpy(f->bytes + offset, &value, 4);
}

static void terp_seal(TerpFixture *f)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 32; i < f->size; i++) {
        crc ^= f->bytes[i];
        for (int bit = 0; bit < 8; bit++) {
            crc = crc & 1 ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
        }
    }
    terp_put32(f, 16, (uint32_t)f->size);
    terp_put32(f, 20, crc ^ 0xFFFFFFFFu);
}

static void terp_block(TerpFixture *f, int index, const char id[4], uint32_t flags, const void *data, size_t bytes)
{
    f->size = (f->size + 15) & ~(size_t)15;
    const size_t row = 32 + 16 * index;
    memcpy(f->bytes + row, id, 4);
    terp_put32(f, row + 4, flags);
    terp_put32(f, row + 8, (uint32_t)f->size);
    terp_put32(f, row + 12, (uint32_t)bytes);
    memcpy(f->bytes + f->size, data, bytes);
    f->size += bytes;
}

static TerpFixture terp_fixture(void)
{
    static const char strings[] = "\0bounce\0water\0lift";
    static const uint32_t surface[] = { 1, 4, 1 }, layer[] = { 1, 4, 8 };
    static const uint32_t wall[] = { 1, 12, 0, 0, 2 };
    static const struct { uint32_t count, row; float xy[4]; } points = { 2, 8, { -5, -2, -5, 2 } };
    static const struct { uint32_t count, row; float bottom, top; } heights = { 1, 8, 1, 2 };
    struct ShapeRow {
        uint16_t kind, binding;
        uint32_t special;
        uint16_t surface;
        uint8_t layer, reserved;
        float m[16], size[3];
    };
    _Static_assert(sizeof(struct ShapeRow) == 88, "SHAP row");
    struct { uint32_t count, row; struct ShapeRow shape[5]; } shapes = { .count = 5, .row = 88 };
    for (int i = 0; i < 5; i++) {
        struct ShapeRow *s = &shapes.shape[i];
        s->kind = i == 4 ? NUTERRPC_BOX : i;
        s->binding = i == 4;
        s->special = i == 4 ? 14 : NUTERRPC_NONE;
        s->layer = i == 3;
        s->m[0] = s->m[5] = s->m[10] = s->m[15] = 1;
        s->m[12] = i == 4 ? 3 : i * 4;
        s->size[0] = 1;
        s->size[1] = i != 0 ? 1 : 0;
        s->size[2] = s->kind == NUTERRPC_BOX ? 1 : 0;
    }
    enum { BLOCKS = 11 };
    TerpFixture f = { .size = 32 + 16 * BLOCKS };
    memcpy(f.bytes, "TERP", 4);
    terp_put32(&f, 4, NUTERRPC_MAJOR | (NUTERRPC_MINOR << 16));
    terp_put32(&f, 8, BLOCKS);
    terp_put32(&f, 12, 1);
    terp_block(&f, 0, "STRS", 0, strings, sizeof(strings));
    const uint32_t vert[] = { 0, 12 }, tris[] = { 0, 10 }, mesh[] = { 0, 24 }, piece[] = { 0, 80 };
    terp_block(&f, 1, "VERT", 0, vert, sizeof(vert));
    terp_block(&f, 2, "TRIS", 0, tris, sizeof(tris));
    terp_block(&f, 3, "MESH", 0, mesh, sizeof(mesh));
    terp_block(&f, 4, "PIEC", 0, piece, sizeof(piece));
    terp_block(&f, 5, "SURF", 0, surface, sizeof(surface));
    terp_block(&f, 6, "LAYR", 0, layer, sizeof(layer));
    terp_block(&f, 7, "WALL", 0, wall, sizeof(wall));
    terp_block(&f, 8, "WPTS", 0, &points, sizeof(points));
    terp_block(&f, 9, "WHGT", 1, &heights, sizeof(heights));
    f.whgt = f.size - sizeof(heights);
    terp_block(&f, 10, "SHAP", 1, &shapes, sizeof(shapes));
    f.shap = f.size - sizeof(shapes);
    terp_seal(&f);
    return f;
}

static TerpFixture terp_mesh_fixture(bool smooth, bool paired, int skin)
{
    static const char strings[] = "\0ground\0root\0bend\0npc:1:42";
    static const struct { uint32_t count, row; float points[4][3]; } verts = {
        4, 12, { { -3, 0, 0 }, { 0, 0, -3 }, { 0, 0, 3 }, { 3, 0, 0 } }
    };
    const uint8_t tris[] = {
        2, 0, 0, 0, 10, 0, 0, 0,
        0, 0, 1, 0, 2, 0, 0, 0, 0, paired ? NUTERRPC_TRI_PAIR : 0,
        3, 0, 2, 0, 1, 0, 0, 0, 0, 0
    };
    static const uint32_t mesh[] = { 1, 24, 0, 0, 4, 0, 2, NUTERRPC_NONE };
    const struct { uint32_t header[6]; float matrix[16]; } piece = {
        { 1, 80, 0, skin ? NUTERRPC_SKINNED : 0, 0, skin == 2 ? 18u : skin ? 8u : NUTERRPC_NONE },
        { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }
    };
    static const uint32_t surface[] = { 1, 4, 1 };
    static const uint8_t edges[] = { 2, 0, 0, 0, 1, 0, 0, 0, 2, 2 };
    const int blocks = 6 + smooth + (skin != 0);
    TerpFixture f = { .size = 32 + 16 * blocks };
    memcpy(f.bytes, "TERP", 4);
    terp_put32(&f, 4, NUTERRPC_MAJOR | (NUTERRPC_MINOR << 16));
    terp_put32(&f, 8, blocks);
    terp_put32(&f, 12, 1);
    terp_block(&f, 0, "STRS", 0, strings, sizeof(strings));
    terp_block(&f, 1, "VERT", 0, &verts, sizeof(verts));
    terp_block(&f, 2, "TRIS", 0, tris, sizeof(tris));
    terp_block(&f, 3, "MESH", 0, mesh, sizeof(mesh));
    terp_block(&f, 4, "PIEC", 0, &piece, sizeof(piece));
    terp_block(&f, 5, "SURF", 0, surface, sizeof(surface));
    if (smooth) {
        terp_block(&f, 6, "EDGE", 0, edges, sizeof(edges));
    }
    if (skin) {
        static const struct {
            uint32_t count, row;
            struct { uint32_t bone[4]; float weight[4]; } vertices[4];
        } rows = { 4, 32, {
            { { 8, NUTERRPC_NONE, NUTERRPC_NONE, NUTERRPC_NONE }, { 1, 0, 0, 0 } },
            { { 8, 13, NUTERRPC_NONE, NUTERRPC_NONE }, { 0.5f, 0.5f, 0, 0 } },
            { { 8, 13, NUTERRPC_NONE, NUTERRPC_NONE }, { 0.5f, 0.5f, 0, 0 } },
            { { 13, NUTERRPC_NONE, NUTERRPC_NONE, NUTERRPC_NONE }, { 1, 0, 0, 0 } },
        } };
        terp_block(&f, blocks - 1, "SKIN", 1, &rows, sizeof(rows));
    }
    terp_seal(&f);
    return f;
}

static TerpFixture terp_seam_fixture(bool smooth, bool paired)
{
    return terp_mesh_fixture(smooth, paired, 0);
}

#endif
