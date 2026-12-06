/* NuGScnPC (src/port/gsp): a small .GSP built here, read back, its refusals; the scene rules (nodes in the world,
   players, UV offsets, visibility, clips). With a folder argument, every .GSP in it is loaded too. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "port/gsp/nugscnpc.h"

static int failures;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

/* --- A file built by hand ----------------------------------------------------------------------------------------- */

#define MAX_BLOCKS 48
#define FILE_MAX 32768

typedef struct Bytes {
    uint8_t data[4096];
    size_t size;
} Bytes;

typedef struct Builder {
    char ids[MAX_BLOCKS][4];
    Bytes body[MAX_BLOCKS];
    int count;
} Builder;

static Bytes *block(Builder *b, const char *id)
{
    memcpy(b->ids[b->count], id, 4);
    b->body[b->count].size = 0;
    return &b->body[b->count++];
}

static void put(Bytes *b, const void *p, size_t n)
{
    memcpy(b->data + b->size, p, n);
    b->size += n;
}

static void u8(Bytes *b, uint8_t v) { put(b, &v, 1); }
static void u16(Bytes *b, uint16_t v) { put(b, &v, 2); }
static void u32(Bytes *b, uint32_t v) { put(b, &v, 4); }
static void f32(Bytes *b, float v) { put(b, &v, 4); }
static void head(Bytes *b, uint32_t rows, uint32_t size) { u32(b, rows); u32(b, size); }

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

static bool is_blob(const char *id)
{
    return !memcmp(id, "TEXD", 4) || !memcmp(id, "VBUF", 4) || !memcmp(id, "IBUF", 4);
}

static size_t assemble(const Builder *b, uint8_t *out, bool crc)
{
    size_t at = 64 + 32 * (size_t)b->count;
    memset(out, 0, FILE_MAX);
    for (int k = 0; k < b->count; k++) {
        size_t align = is_blob(b->ids[k]) ? 64 : 16;
        at = (at + align - 1) / align * align;
        uint8_t *row = out + 64 + 32 * k;
        uint16_t version = 1;
        uint64_t off = at, size = b->body[k].size;
        memcpy(row, b->ids[k], 4);
        memcpy(row + 4, &version, 2);
        memcpy(row + 8, &off, 8);
        memcpy(row + 16, &size, 8);
        memcpy(out + at, b->body[k].data, size);
        at += size;
    }
    uint16_t major = NUGSCNPC_MAJOR, minor = NUGSCNPC_MINOR;
    uint32_t count = (uint32_t)b->count, flags = crc ? 1 : 0;
    uint64_t total = at;
    memcpy(out, "GSP0", 4);
    memcpy(out + 4, &major, 2);
    memcpy(out + 6, &minor, 2);
    memcpy(out + 8, &count, 4);
    memcpy(out + 12, &flags, 4);
    memcpy(out + 16, &total, 8);
    if (crc) {
        uint32_t c = crc32_of(out + 64, at - 64);
        memcpy(out + 24, &c, 4);
    }
    return at;
}

/* Strings: "" 0, "test" 1, "tex" 6, "mtl" 10, "obj" 14, "node" 18, "origin" 23, "cam" 30, "clip" 34, "falls" 39,
   "door" 45. */
static const char strings[] = "\0test\0tex\0mtl\0obj\0node\0origin\0cam\0clip\0falls\0door";

static const float identity[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };

static void build(Builder *b)
{
    b->count = 0;
    Bytes *x = block(b, "INFO");
    head(x, 1, 48);
    u32(x, 1);
    u32(x, 0xFFFFFFFFu);
    for (int i = 0; i < 32; i++) u8(x, (uint8_t)i);
    u8(x, NUGSCNPC_ORIGIN_CONVERTED);
    u8(x, NUGSCNPC_COLOUR_DISPLAY);
    u16(x, 0);
    u32(x, 0);
    put(block(b, "STRS"), strings, sizeof(strings));

    x = block(b, "TEXR");
    head(x, 1, 32);
    u32(x, 6); u32(x, 2); u32(x, 2);
    u8(x, NUGSCNPC_FMT_RGBA8); u8(x, 2); u8(x, 0); u8(x, 0);
    f32(x, 255.0f / 128.0f); u32(x, 0); u32(x, 20); u32(x, 0);
    x = block(b, "TEXD");
    for (int i = 0; i < 20; i++) u8(x, (uint8_t)(i * 10));

    x = block(b, "MATL");
    head(x, 1, 128);
    u32(x, 10); u32(x, 0); u32(x, 0xFFFFFFFFu); u32(x, 0xFFFFFFFFu); u32(x, 0xFFFFFFFFu);
    f32(x, 0.5f); f32(x, 0.5f); f32(x, 0.5f); f32(x, 1.0f);
    for (int i = 0; i < 6; i++) f32(x, 0.0f);
    u8(x, NUGSCNPC_BAKED); u8(x, NUGSCNPC_BLEND); u8(x, NUGSCNPC_TEST_DEPTH_CUTOFF); u8(x, 1);
    u8(x, 0); u8(x, 0); u8(x, NUGSCNPC_WRAP_REPEAT); u8(x, NUGSCNPC_WRAP_CLAMP);
    f32(x, 126.0f / 128.0f); f32(x, 1.0f); f32(x, -5.625f);
    u32(x, 2);
    u8(x, NUGSCNPC_UV_SCROLL); u8(x, NUGSCNPC_UV_SINE); u8(x, 4); u8(x, 0);
    f32(x, 0.75f); f32(x, 0.5f); f32(x, 0.5f); f32(x, 0.25f);
    f32(x, 0.25f); f32(x, 8.0f); f32(x, 3.0f); f32(x, 1.0f);
    u32(x, 0); u32(x, 0);

    x = block(b, "VFMT");
    head(x, 1, 16);
    u32(x, 0); u32(x, 1); u32(x, 12); u32(x, 0);
    x = block(b, "VELM");
    head(x, 1, 8);
    u8(x, NUGSCNPC_USE_POSITION); u8(x, NUGSCNPC_F32X3); u8(x, 0); u8(x, 0); u32(x, 0);
    x = block(b, "VBUF");
    float verts[9] = { 0, 0, 0, 1, 0, 0, 0, 1, 0 };
    put(x, verts, sizeof(verts));
    x = block(b, "IBUF");
    u16(x, 0); u16(x, 1); u16(x, 2);
    x = block(b, "MESH");
    head(x, 1, 64);
    u32(x, 0); u32(x, 0); u32(x, 3); u32(x, 3); u32(x, 0); u32(x, 0xFFFFFFFFu); u32(x, 0);
    u8(x, 2); u8(x, NUGSCNPC_MESH_UV_ANIM); u16(x, 0);
    f32(x, 0); f32(x, 0); f32(x, 0); f32(x, 1); f32(x, 1); f32(x, 0);
    u32(x, 0); u32(x, 0);

    x = block(b, "OBJS");
    head(x, 1, 56);
    u32(x, 14); u32(x, 0); u32(x, 1); u32(x, 0); u32(x, 0);
    f32(x, 0); f32(x, 0); f32(x, 0); f32(x, 1); f32(x, 1); f32(x, 0);
    f32(x, 0.5f); f32(x, 0.5f); f32(x, 0);

    /* node 0: the object, animated, under node 1, which holds its position (10, 0, -3). */
    x = block(b, "NODE");
    head(x, 2, 72);
    u32(x, 18); u32(x, 0); u32(x, 1);
    put(x, identity, sizeof(identity));
    f32(x, -0.0f); f32(x, -0.0f); f32(x, -0.0f);
    u32(x, NUGSCNPC_NODE_VISIBLE); u32(x, 0); u32(x, 0);
    u32(x, 23); u32(x, 0xFFFFFFFFu); u32(x, 0xFFFFFFFFu);
    put(x, identity, sizeof(identity));
    f32(x, 10.0f); f32(x, 0.0f); f32(x, -3.0f);
    u32(x, NUGSCNPC_NODE_VISIBLE); u32(x, 0xFFFFFFFFu); u32(x, 0);

    x = block(b, "SPEC");
    head(x, 1, 12);
    u32(x, 45); u32(x, 0); u32(x, 33);

    x = block(b, "SPLN");
    head(x, 1, 12);
    u32(x, 30); u32(x, 0); u32(x, 4);
    x = block(b, "SPLP");
    head(x, 4, 12);
    for (int i = 0; i < 4; i++) { f32(x, 0); f32(x, 0); f32(x, 10.0f * i); }

    /* a clip: tx from 0 at frame 1 to 16 at frame 33, ry 1.5 throughout */
    x = block(b, "ANIC");
    head(x, 1, 16);
    u32(x, 34); f32(x, 33.0f); u32(x, 0); u32(x, 2);
    x = block(b, "ANCH");
    head(x, 2, 20);
    u8(x, 0); u8(x, NUANIMPC_HERMITE); u16(x, 0); f32(x, 0); u32(x, 0); u32(x, 2); u32(x, 0);
    u8(x, 4); u8(x, NUANIMPC_CONSTANT); u16(x, 0); f32(x, 1.5f); u32(x, 0); u32(x, 0); u32(x, 0);
    x = block(b, "ANKY");
    head(x, 2, 12);
    f32(x, 1.0f); f32(x, 0.0f); f32(x, 0.5f);
    f32(x, 33.0f); f32(x, 16.0f); f32(x, 0.5f);
    x = block(b, "ANPL");
    head(x, 1, 24);
    u32(x, 0); f32(x, 0.5f); f32(x, 4.0f); f32(x, 0.0f); f32(x, 1.0f);
    u32(x, NUGSCNPC_PLAY | NUGSCNPC_WAITING | NUGSCNPC_REPEATING | NUGSCNPC_OSCILLATE);

    x = block(b, "TXAN");
    head(x, 1, 20);
    u32(x, 39); u32(x, 0xFFFFFFFFu); u32(x, 0); u32(x, 0); u32(x, 2);
    x = block(b, "TXAF");
    head(x, 2, 4);
    u32(x, 0); u32(x, 0);

    /* one zone holding node 0, seen from points 1-2 of the camera spline */
    x = block(b, "VISB");
    head(x, 1, 8);
    u32(x, 0); u32(x, 3);
    x = block(b, "VISP");
    head(x, 3, 12);
    f32(x, -1); f32(x, 0); f32(x, -1); f32(x, 1); f32(x, 0); f32(x, -1); f32(x, 1); f32(x, 0); f32(x, 1);
    x = block(b, "VISN");
    head(x, 1, 8);
    u32(x, 0); u32(x, 0);
    x = block(b, "VISA");
    head(x, 1, 16);
    u32(x, 30); u32(x, 0); u32(x, 1); u32(x, 2);
}

/* An irradiance volume of 2 x 1 x 1 probes (rows: the number of IRRP rows written, w: the second probe's). */
static void add_volume(Builder *b, uint32_t rows, float w)
{
    Bytes *x = block(b, "IRRV");
    head(x, 1, 32);
    f32(x, -1.0f); f32(x, 0.0f); f32(x, 2.0f); f32(x, 4.0f);
    u32(x, 2); u32(x, 1); u32(x, 1); u32(x, 1);
    x = block(b, "IRRP");
    head(x, rows, 64);
    for (uint32_t k = 0; k < rows; k++) {
        float pw = k ? w : 1.0f;
        float row[16] = { 0.5f * pw, 0.25f * pw, 0.125f * pw, pw, 0.1f * pw, 0, 0, 0, 0, 0.2f * pw, 0, 0, 0, 0, 0.3f * pw, 0 };
        put(x, row, sizeof(row));
    }
}

/* That volume's responses to the sky (rows: the number of IRRR rows written; power: the moment's). */
static void add_responses(Builder *b, uint32_t rows, float power)
{
    Bytes *x = block(b, "IRRM");
    head(x, 1, 64);
    float moment[16] = { 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 4.0f, 3.0f, 2.0f, power, 0.0f, 0.6f, -0.8f };
    put(x, moment, sizeof(moment));
    x = block(b, "IRRR");
    head(x, rows, 64);
    for (uint32_t k = 0; k < rows; k++) {
        float row[16];
        for (int f = 0; f < 16; f++) {
            row[f] = (float)(f + 1) * (k ? -0.5f : 0.25f);
        }
        put(x, row, sizeof(row));
    }
}

static uint8_t file[FILE_MAX];

static NUGSCNPC_s *load(size_t size, NUCOREPCERROR_s *error)
{
    return NuGScnPCLoad(file, size, "test.gsp", error);
}

static void test_read_back(void)
{
    Builder b;
    build(&b);
    size_t size = assemble(&b, file, true);
    NUCOREPCERROR_s error = { { 0 } };
    NUGSCNPC_s *s = load(size, &error);
    if (!s) {
        fprintf(stderr, "load: %s\n", error.text);
    }
    CHECK(s);
    if (!s) {
        return;
    }
    CHECK(strcmp(s->converter, "test") == 0 && s->source == NULL && s->sha256[31] == 31);
    CHECK(s->texture_count == 1 && s->textures[0].levels == 2 && s->textures[0].data[19] == 190);
    CHECK(s->material_count == 1 && s->materials[0].alpha == NUGSCNPC_BLEND && s->materials[0].order == 2);
    CHECK(s->materials[0].tex[NUGSCNPC_TEX_BASE] == 0 && s->materials[0].tex[NUGSCNPC_TEX_ORM] == NUGSCNPC_NONE);
    CHECK(s->materials[0].fx_params[0] == 0.25f && s->materials[0].fx_params[3] == 1.0f);
    CHECK(s->mesh_count == 1 && s->meshes[0].vertices == 3 && s->meshes[0].stream[1] == NULL);
    CHECK(NuGScnPCElement(&s->formats[0], NUGSCNPC_USE_POSITION) != NULL);
    CHECK(NuGScnPCElement(&s->formats[0], NUGSCNPC_USE_COLOUR) == NULL);
    CHECK(s->node_count == 2 && s->nodes[0].parent == 1 && s->nodes[0].anim == 0);
    CHECK(NuGScnPCSpecial(s, "door") == 0 && s->specials[0].flags == 33);
    CHECK(NuGScnPCSpline(s, "cam") == 0 && s->splines[0].count == 4);
    CHECK(s->clip_count == 1 && s->player_count == 1 && s->texanim_count == 1 && s->frame_texture_count == 2);
    CHECK(s->has_vis && s->zone_count == 1 && s->zones[0].nodes == 1 && s->assocs[0].end == 2);
    CHECK(!s->has_volume && !s->volume.probes);

    /* The node in the world: -0 under (10, 0, -3) is (10, 0, -3), bit for bit. */
    float w[12];
    NuGScnPCNodeWorld(s, 0, NULL, w);
    CHECK(w[0] == 1.0f && w[4] == 1.0f && w[9] == 10.0f && w[10] == 0.0f && !signbit(w[10]) && w[11] == -3.0f);

    /* The clip: a hermite from 0 to 16 with slope 0.5 a frame is a straight line; ry a constant. */
    float m[12];
    NuGScnPCClipMatrix(&s->clips[0], 17.0f, m);
    CHECK(fabsf(m[9] - 8.0f) < 1e-5f);
    CHECK(fabsf(m[0] - cosf(1.5f)) < 1e-6f && fabsf(m[2] + sinf(1.5f)) < 1e-6f);

    /* The player: from frame 1 at half speed it waits until frame 4 (the sixth step), then runs, repeats, turns. */
    NUGSCNPCPLAYSTATE_s state;
    NuGScnPCPlayerStart(&s->players[0], &state);
    float shown = 0.0f;
    for (int i = 0; i < 5; i++) {
        shown = NuGScnPCPlayerStep(&s->players[0], &s->clips[0], &state, 1.0f);
    }
    CHECK(shown == 1.0f && (state.flags & NUGSCNPC_WAITING));
    shown = NuGScnPCPlayerStep(&s->players[0], &s->clips[0], &state, 1.0f);
    CHECK(!(state.flags & NUGSCNPC_WAITING) && shown == 1.0f);
    for (int i = 0; i < 64; i++) {
        shown = NuGScnPCPlayerStep(&s->players[0], &s->clips[0], &state, 1.0f);
    }
    CHECK(state.flags & NUGSCNPC_BACKWARDS);
    CHECK(shown >= 1.0f && shown <= 33.0f);

    /* UV: scrolls 0.75 + 0.5 t, kept in 0-1; v: 0.5 sin(2 pi 0.25 t). */
    float uv[2];
    NuGScnPCUvOffset(&s->materials[0], 1.0f, uv);
    CHECK(uv[0] == 0.25f && fabsf(uv[1] - 0.5f) < 1e-6f);

    /* Visibility: nothing changes before point 1; at 1 and 2 the zone's node; at 3 nothing is seen. */
    bool vis[2] = { true, true };
    CHECK(!NuGScnPCVisibility(s, 0, 0, vis));
    CHECK(NuGScnPCVisibility(s, 0, 1, vis) && vis[0]);
    CHECK(NuGScnPCVisibility(s, 0, 3, vis) && !vis[0] && vis[1]);
    CHECK(!NuGScnPCVisibility(s, 0, 4, vis));
    NuGScnPCFree(s);
}

static void refuse(size_t size, const char *words)
{
    NUCOREPCERROR_s error = { { 0 } };
    NUGSCNPC_s *s = load(size, &error);
    CHECK(s == NULL);
    if (s) {
        NuGScnPCFree(s);
    } else if (!strstr(error.text, words)) {
        fprintf(stderr, "expected \"%s\" in \"%s\"\n", words, error.text);
        failures++;
    }
}

static void test_refused(void)
{
    Builder b;
    build(&b);
    size_t size = assemble(&b, file, true);
    file[size - 1] ^= 1;
    refuse(size, "CRC32");

    size = assemble(&b, file, false);
    file[0] = 'X';
    refuse(size, "GSP0");

    size = assemble(&b, file, false);
    file[4] = 2;
    refuse(size, "version 2");

    size = assemble(&b, file, false);
    file[6] = 7;
    refuse(size, "this reader supports 1.0");

    /* A material record must include the complete fixed fields, including effect parameters. */
    build(&b);
    for (int k = 0; k < b.count; k++) {
        if (!memcmp(b.ids[k], "MATL", 4)) {
            uint32_t short_row = 124;
            memcpy(b.body[k].data + 4, &short_row, 4);
        }
    }
    refuse(assemble(&b, file, false), "MATL");

    build(&b);
    size = assemble(&b, file, false);
    refuse(size - 4, "the header says");

    /* a mesh whose index runs past its vertices */
    build(&b);
    for (int k = 0; k < b.count; k++) {
        if (!memcmp(b.ids[k], "IBUF", 4)) {
            uint16_t bad = 9;
            memcpy(b.body[k].data + 4, &bad, 2);
        }
    }
    refuse(assemble(&b, file, false), "an index past its vertices");

    /* a node naming itself as its parent */
    build(&b);
    for (int k = 0; k < b.count; k++) {
        if (!memcmp(b.ids[k], "NODE", 4)) {
            uint32_t self = 1;
            memcpy(b.body[k].data + 8 + 72 + 8, &self, 4);
        }
    }
    refuse(assemble(&b, file, false), "loop");

    /* an unknown block that must be understood */
    build(&b);
    memcpy(b.ids[0], "ZZZZ", 4);
    size = assemble(&b, file, false);
    file[64 + 6] = 1;
    refuse(size, "must be understood");
}

/* Material maps: data for normal/ORM, colour for emissive; no cubemaps in any of these slots. */
static void set_maps(Builder *b, uint8_t flags, int slot)
{
    build(b);
    for (int k = 0; k < b->count; k++) {
        if (!memcmp(b->ids[k], "TEXR", 4)) {
            b->body[k].data[8 + 14] = flags;
        }
        if (!memcmp(b->ids[k], "TEXD", 4) && (flags & NUGSCNPC_TEX_CUBE)) {
            /* Six faces at each of the two mip levels. */
            memset(b->body[k].data, 0, 120);
            b->body[k].size = 120;
        }
        if (!memcmp(b->ids[k], "TEXR", 4) && (flags & NUGSCNPC_TEX_CUBE)) {
            uint32_t size = 120;
            memcpy(b->body[k].data + 8 + 24, &size, 4);
        }
        if (!memcmp(b->ids[k], "MATL", 4)) {
            uint32_t texture = 0;
            memcpy(b->body[k].data + 8 + 4 + 4 * slot, &texture, 4);
        }
    }
}

static void test_maps(void)
{
    Builder b;
    for (int slot = NUGSCNPC_TEX_NORMAL; slot < NUGSCNPC_TEX_SLOTS; slot++) {
        uint8_t flags = slot == NUGSCNPC_TEX_EMISSIVE ? 0 : NUGSCNPC_TEX_DATA;
        set_maps(&b, flags, slot);
        NUCOREPCERROR_s error = { { 0 } };
        NUGSCNPC_s *s = load(assemble(&b, file, true), &error);
        CHECK(s && s->materials[0].tex[slot] == 0 && s->textures[0].flags == flags);
        if (s) {
            NuGScnPCFree(s);
        } else {
            fprintf(stderr, "maps: %s\n", error.text);
        }
        set_maps(&b, flags ^ NUGSCNPC_TEX_DATA, slot);
        refuse(assemble(&b, file, true), "texture must be a flat");
        set_maps(&b, flags | NUGSCNPC_TEX_CUBE, slot);
        refuse(assemble(&b, file, true), "texture must be a flat");
    }
}

static void test_volume(void)
{
    Builder b;
    build(&b);
    add_volume(&b, 2, 0.5f);
    NUCOREPCERROR_s error = { { 0 } };
    NUGSCNPC_s *s = load(assemble(&b, file, true), &error);
    if (!s) {
        fprintf(stderr, "load with a volume: %s\n", error.text);
    }
    CHECK(s && s->has_volume);
    if (s) {
        const NUGSCNPCVOLUME_s *v = &s->volume;
        CHECK(v->origin[0] == -1.0f && v->origin[2] == 2.0f && v->cell == 4.0f);
        CHECK(v->n[0] == 2 && v->n[1] == 1 && v->n[2] == 1 && v->flags == NUGSCNPC_VOLUME_CONVERTED);
        CHECK(v->probes[0][0] == 0.5f && v->probes[0][3] == 1.0f && v->probes[1][3] == 0.5f);
        CHECK(v->probes[1][14] == 0.15f);
        CHECK(!v->responses); /* one moment: nothing to follow the sky with */
        NuGScnPCFree(s);
    }
    /* The volume's responses to the sky: the moment's colours, power and sun, and a row a probe. */
    build(&b);
    add_volume(&b, 2, 0.5f);
    add_responses(&b, 2, 1.5f);
    s = load(assemble(&b, file, true), &error);
    if (!s) {
        fprintf(stderr, "load with responses: %s\n", error.text);
    }
    CHECK(s && s->has_volume && s->volume.responses);
    if (s && s->volume.responses) {
        const NUGSCNPCVOLUME_s *v = &s->volume;
        CHECK(v->moment[0][0] == 0.1f && v->moment[1][2] == 0.6f && v->moment[2][0] == 0.7f && v->moment[3][0] == 4.0f &&
              v->moment[3][2] == 2.0f);
        CHECK(v->moment_power == 1.5f && v->moment_sun[0] == 0.0f && v->moment_sun[1] == 0.6f && v->moment_sun[2] == -0.8f);
        CHECK(v->responses[0][0] == 0.25f && v->responses[0][15] == 4.0f && v->responses[1][0] == -0.5f &&
              v->responses[1][15] == -8.0f);
        CHECK(v->probes[1][14] == 0.15f); /* and the volume as it was */
    }
    NuGScnPCFree(s);
    build(&b);
    add_volume(&b, 2, 1.0f);
    add_responses(&b, 3, 1.0f);
    refuse(assemble(&b, file, false), "IRRR: 3 rows, one a probe (2) expected");
    build(&b);
    add_volume(&b, 2, 1.0f);
    add_responses(&b, 2, 1.0f);
    b.count--; /* no IRRR */
    refuse(assemble(&b, file, false), "IRRM without IRRR");
    build(&b);
    add_responses(&b, 2, 1.0f);
    refuse(assemble(&b, file, false), "responses of no volume");
    build(&b);
    add_volume(&b, 2, 1.0f);
    add_responses(&b, 2, -1.0f);
    refuse(assemble(&b, file, false), "IRRM row 0: value 12");
    build(&b);
    add_volume(&b, 2, 1.0f);
    add_responses(&b, 2, 1.0f);
    memcpy(b.body[b.count - 1].data + 8 + 64 + 4 * 5, &(float){ NAN }, 4);
    refuse(assemble(&b, file, false), "IRRR row 1: value 5 not finite");
    build(&b);
    add_volume(&b, 3, 1.0f);
    refuse(assemble(&b, file, false), "2 x 1 x 1 = 2 expected");
    build(&b);
    add_volume(&b, 2, 1.5f);
    refuse(assemble(&b, file, false), "IRRP row 1: w");
    build(&b);
    add_volume(&b, 2, 1.0f);
    b.count--; /* no IRRP */
    refuse(assemble(&b, file, false), "IRRV without IRRP");
    build(&b);
    add_volume(&b, 2, 1.0f);
    memcpy(b.body[b.count - 2].data + 8 + 16, &(uint32_t){ 0 }, 4); /* nx = 0 */
    refuse(assemble(&b, file, false), "nx is 0");
    build(&b);
    add_volume(&b, 2, 1.0f);
    memcpy(b.body[b.count - 2].data + 8 + 12, &(float){ 0.0f }, 4); /* cell 0 */
    refuse(assemble(&b, file, false), "cell 0");
    build(&b);
    add_volume(&b, 2, 1.0f);
    memcpy(b.body[b.count - 2].data + 8 + 16, &(uint32_t){ 1u << 13 }, 4);
    memcpy(b.body[b.count - 2].data + 8 + 20, &(uint32_t){ 1u << 12 }, 4); /* 2^25 probes */
    refuse(assemble(&b, file, false), "more than");
}

static void test_material_options(void)
{
    Builder b;
    build(&b);
    Bytes *p = block(&b, "PBRM");
    head(p, 1, 16); u32(p, 0); f32(p, 0.25f); f32(p, 0.75f); u32(p, 1);
    NUCOREPCERROR_s error = { { 0 } };
    NUGSCNPC_s *s = load(assemble(&b, file, true), &error);
    CHECK(s && s->materials[0].physical && s->materials[0].roughness == 0.25f && s->materials[0].metallic == 0.75f);
    if (s) NuGScnPCFree(s);
    float bad = NAN;
    memcpy(p->data + 12, &bad, 4);
    refuse(assemble(&b, file, true), "PBRM: factors");
    set_maps(&b, NUGSCNPC_TEX_DATA, NUGSCNPC_TEX_NORMAL);
    p = block(&b, "WATR");
    head(p, 1, 32); u32(p, 0); u32(p, 0); u32(p, NUGSCNPC_NONE); u32(p, 0);
    f32(p, 1); f32(p, 1); f32(p, 0.5f); f32(p, 0.1f);
    s = load(assemble(&b, file, true), &error);
    CHECK(s && s->materials[0].flow_map == 0 && s->materials[0].water[2] == 0.5f);
    if (s) NuGScnPCFree(s);
    float negative = -1;
    memcpy(p->data + 8 + 20, &negative, 4);
    refuse(assemble(&b, file, true), "WATR: parameters");
}

static Bytes *find_block(Builder *b,const char *id)
{
    for (int i=0;i<b->count;i++) if (!memcmp(b->ids[i],id,4)) return &b->body[i];
    return NULL;
}

static void test_environment(void)
{
    Builder b; build(&b);
    Bytes *tex=find_block(&b,"TEXR"), *data=find_block(&b,"TEXD"), *mat=find_block(&b,"MATL");
    tex->data[8+12]=NUGSCNPC_FMT_RGBA16F; tex->data[8+14]=NUGSCNPC_TEX_CUBE|NUGSCNPC_TEX_DATA;
    uint32_t size=240,none=NUGSCNPC_NONE;
    memcpy(tex->data+8+24,&size,4); memcpy(mat->data+8+4,&none,4);
    data->size=0; for (int i=0;i<120;i++) u16(data,0x3c00); /* 2x2 + 1x1, six faces, RGBA16F white */
    Bytes *env=block(&b,"ENVM"); head(env,1,16); u32(env,0); f32(env,2); f32(env,0.5f); u32(env,0);
    NUCOREPCERROR_s error={0}; NUGSCNPC_s *s=load(assemble(&b,file,true),&error);
    CHECK(s && s->has_environment && s->environment_strength==2 && s->environment_yaw==0.5f);
    if (s) NuGScnPCFree(s);
    float negative=-1; memcpy(env->data+12,&negative,4); refuse(assemble(&b,file,true),"ENVM: invalid");
    float two=2; memcpy(env->data+12,&two,4);
    tex->data[8+14]=NUGSCNPC_TEX_CUBE; refuse(assemble(&b,file,true),"ENVM: a linear");
    tex->data[8+14]=NUGSCNPC_TEX_CUBE|NUGSCNPC_TEX_DATA;
    uint16_t infinity=0x7c00; memcpy(data->data,&infinity,2); refuse(assemble(&b,file,true),"ENVM: nonfinite");
    uint16_t white=0x3c00;memcpy(data->data,&white,2);
    Bytes *probe=block(&b,"PROB");head(probe,1,64);
    u32(probe,45);u32(probe,0);f32(probe,0);f32(probe,0);f32(probe,0);f32(probe,1);
    for (int j=0;j<6;j++) f32(probe,j<3 ? -2:2);
    f32(probe,0.5f);f32(probe,0);u32(probe,10);u32(probe,0);
    s=load(assemble(&b,file,true),&error);
    CHECK(s && s->probe_count==1 && s->probes[0].priority==10 && s->probes[0].blend==0.5f);
    if (s) NuGScnPCFree(s);
    float outside=3;memcpy(probe->data+8+8,&outside,4);refuse(assemble(&b,file,true),"PROB: capture");
    float zero=0;memcpy(probe->data+8+8,&zero,4);
    uint32_t bad=4;memcpy(probe->data+8+4,&bad,4);refuse(assemble(&b,file,true),"PROB");
    memcpy(probe->data+8+4,&zero,4);
    float too_large=3;memcpy(probe->data+8+48,&too_large,4);refuse(assemble(&b,file,true),"PROB: capture");
}

static void test_room_blocks(void)
{
    Builder b; build(&b);
    Bytes *room=block(&b,"ROOM"); head(room,2,32);
    for (int i=0;i<2;i++) { f32(room,-5);f32(room,-5);f32(room,(float)i*10);f32(room,5);f32(room,5);f32(room,(float)(i+1)*10);u32(room,0);u32(room,1); }
    Bytes *members=block(&b,"RMND"); head(members,1,4); u32(members,0);
    Bytes *port=block(&b,"PORT"); head(port,1,32);
    u32(port,45);u32(port,0);u32(port,1);u32(port,0);u32(port,4);u32(port,1);u32(port,0);u32(port,0);
    Bytes *points=block(&b,"PRTV");head(points,4,12);
    for (int i=0;i<4;i++) { f32(points,(i==1 || i==2)?1:-1);f32(points,i>=2?1:-1);f32(points,10); }
    Bytes *pvs=block(&b,"PVSR");head(pvs,2,8);u32(pvs,0);u32(pvs,2);u32(pvs,2);u32(pvs,2);
    Bytes *list=block(&b,"PVSI");head(list,4,4);u32(list,0);u32(list,1);u32(list,0);u32(list,1);
    NUCOREPCERROR_s error={0}; NUGSCNPC_s *s=load(assemble(&b,file,true),&error);
    CHECK(s && s->room_count==2 && s->portal_count==1 && s->has_pvs && s->has_portals);
    if (s) NuGScnPCFree(s);
    uint32_t invalid=2;memcpy(port->data+16,&invalid,4);refuse(assemble(&b,file,true),"PORT room");
    uint32_t one=1;memcpy(port->data+16,&one,4);
    float bad=11;memcpy(points->data+8+36+8,&bad,4);refuse(assemble(&b,file,true),"PORT: polygon is not planar");
    float ten=10;memcpy(points->data+8+36+8,&ten,4);
    memcpy(list->data+8+4,&invalid,4);refuse(assemble(&b,file,true),"PVSI room");
}

/* --- Real files ---------------------------------------------------------------------------------------------------- */

static void test_folder(const char *folder)
{
    int count = 0;
    char **list = SDL_GlobDirectory(folder, "*.GSP", SDL_GLOB_CASEINSENSITIVE, &count);
    int loaded = 0;
    for (int i = 0; list && i < count; i++) {
        char path[1024];
        SDL_snprintf(path, sizeof(path), "%s/%s", folder, list[i]);
        size_t size = 0;
        void *data = SDL_LoadFile(path, &size);
        NUCOREPCERROR_s error = { { 0 } };
        NUGSCNPC_s *s = data ? NuGScnPCLoad(data, size, list[i], &error) : NULL;
        if (!s) {
            fprintf(stderr, "%s: %s\n", path, data ? error.text : SDL_GetError());
            failures++;
        } else {
            loaded++;
            float w[12];
            for (uint32_t n = 0; n < s->node_count; n++) {
                NuGScnPCNodeWorld(s, n, NULL, w);
            }
            for (uint32_t c = 0; c < s->clip_count; c++) {
                NuGScnPCClipMatrix(&s->clips[c], 1.0f, w);
            }
        }
        NuGScnPCFree(s);
        SDL_free(data);
    }
    SDL_free(list);
    printf("%s: %d of %d GSP loaded\n", folder, loaded, count);
}

int main(int argc, char **argv)
{
    test_read_back();
    test_refused();
    test_maps();
    test_material_options();
    test_volume();
    test_environment();
    test_room_blocks();
    if (argc > 1) {
        test_folder(argv[1]);
    }
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    printf("gsp: all good\n");
    return 0;
}
