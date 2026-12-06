#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "gamelib/terrain.h"
#include "game/gametypes.h"
#include "game/creature.h"
#include "gfx/rndr.h"
#include "gfx/vif.h"
#include "nu3d/nugscn.h"
#include "nu3d/nuhgobj.h"
#include "nu3d/numtl.h"
#include "nu3d/nutex.h"
#include "nucore/nufile.h"
#include "numath/nutrig.h"
#include "nw_ps2types.h"
#include "port/game.h"
#include "port/terrainpc_bridge.h"
#include "port/nugscn.h"
#include "shim/shim.h"
#include "vfs/extract.h"
#include "vfs/manifest.h"
#include "vfs/vfs.h"

#include "ter_builder.h"
#include "terp_fixture.h"

/* Declared by no header. */
s32 ReadTerrain(char *name, s32 situ, short **store, TerrainSetType *terrset);
void NuRndrInitWorld(void);
void *NuScratchAlloc32(u32 size);
void NuScratchRelease(void);
void buildBitCountTable(void);
extern void *crashdata;
extern s32 situtotal;
extern s32 terraincnt;
extern s32 TempScanStack[0x1000];
extern void *TempStackPtr;
extern TerrainSetType *CurTerr;
extern float ShadRoofY;
extern struct tersurface_s TerSurface[], TerLayer[];

static int failures;
static _Alignas(16) char ter_heap[1 << 20];

#define BESIDE(p) ((char *)(p) < ter_heap || (char *)(p) >= ter_heap + sizeof(ter_heap))
static TerrainSetType ter_set;
static TerrainSituType ter_terr[0x800];

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

static WallSplineType *next_wall(WallSplineType *w)
{
    return ((WallSplineType **)w)[-1];
}

static void test_read(const GscBuild *b, const TerFile *f)
{
    memset(&ter_set, 0, sizeof(ter_set));
    memset(ter_terr, 0, sizeof(ter_terr));
    ter_set.terr = ter_terr;
    short *store = (short *)ter_heap;
    char *file = ter_heap;
    CHECK(ReadTerrain("test", 0, &store, &ter_set) == 2);
    CHECK(memcmp(file, b->buf, b->len) == 0);

    TerrainSituType *t = ter_terr;
    CHECK(t[0].type == 0 && t[0].id == 5 && t[0].info == 3 && t[0].flags == 2 && t[0].Location.x == 10.0f);
    CHECK(t[0].model == (s16 *)(file + f->model[0]));
    CHECK(t[1].type == 1 && t[1].id == 6 && t[1].info == 0 && t[1].flags == 1 && t[1].Location.x == 20.0f);
    CHECK(t[1].model == (s16 *)(file + f->model[1]) && t[2].type == 0 && t[2].model == NULL);
    CHECK(crashdata == file + f->crash);

    WallSplineType *w1 = ter_set.wallinfo, *w0 = w1 ? next_wall(w1) : NULL;
    CHECK(w1 && w0 && next_wall(w0) == NULL);
    if (w1 && w0) {
        CHECK(BESIDE(w0) && BESIDE(w1));
        CHECK(((uintptr_t)w0 & 7) == 0 && ((uintptr_t)w1 & 7) == 0);
        CHECK(w0->count == 17 && w0->val == 7 && w1->count == 2 && w1->val == 9);
        CHECK(w0->spl[0].y == 0.0f && w0->spl[1].y == 16.0f && w0->spl[2].y == 0.0f && w0->spl[3].y == 32.0f);
        CHECK(w0->spl[4].y == 0.0f && w0->spl[16].y == 2147483647.0f && w0->spl[17].x == 17.0f);
        CHECK(w1->spl[0].y == 2147483647.0f && w1->spl[2].z == 4.0f);
    }
    CHECK((char *)store == file + f->dir);

    short *keep = store;
    CHECK(ReadTerrain("missing", 0, &store, &ter_set) == -1 && store == keep);
}

static void test_dense_handles(TerrainSetType *terrain, bool bvh)
{
    enum { RECORDS = 700, POINTER_SHORTS = sizeof(tertype *) / sizeof(short) };
    TerrainSituType *piece = &terrain->terr[0];
    s16 *original = piece->model;
    const TerrainGroupType *old = (const TerrainGroupType *)original;
    const tertype *ground = (const tertype *)(old + 1) + 1;
    TerrainGroupType *group = SDL_calloc(1, sizeof(*group) + RECORDS * sizeof(*ground) + sizeof(s32));
    CHECK(group);
    if (!group) {
        return;
    }
    *group = *old;
    group->count = RECORDS;
    group->bounds[1] = 32.0f;
    tertype *records = (tertype *)(group + 1);
    for (int k = 0; k < RECORDS; k++) {
        records[k] = *ground;
        if (k + 1 < RECORDS) {
            /* Conservative bounds include the probe, while the actual floor is farther away. */
            records[k].maxx = 32.0f;
            records[k].miny = -20.0f;
            for (int vertex = 0; vertex < 4; vertex++) {
                records[k].pnts[vertex].x += 30.0f;
                records[k].pnts[vertex].y -= 20.0f;
            }
        }
    }
    ((short *)(records + RECORDS))[0] = -1;
    piece->model = (s16 *)group;
    struct nuvec_s from = { 10.5f, 2.0f, 0.5f }, down = { 0.0f, -3.0f, 0.0f };
    CHECK((NewRayCast(&from, &down, 0.1f) != 0) == bvh);
    down = (struct nuvec_s){ 0.0f, -3.0f, 0.0f };
    NewScanInit();
    short *first = NewScanHandel(&from, &down, 0, NULL, 0.1f);
    CHECK(first && first[0] == (bvh ? RECORDS : 508) && first[1] == 0);
    for (int i = 0; bvh && first && i < 6; i++) {
        short *next = NewScanHandel(&from, &down, 0, first, 0.1f);
        CHECK(next && next[0] == RECORDS && next[1] == 0);
    }
    if (first) {
        tertype *const *items = (tertype *const *)(first + POINTER_SHORTS);
        if (bvh && first[0] == RECORDS) {
            CHECK(items[RECORDS - 1] == &records[RECORDS - 1]);
        }
        CHECK((NewRayCastSetHandel(&from, &down, 0.1f, 0.01f, 0.0f, first) != 0) == bvh);
    }
    NewScanInit();
    piece->model = original;
    SDL_free(group);
}

static void test_init(const TerFile *f, bool bvh)
{
    static struct nuinstance_s inst[1];
    struct nugscn_s scene;
    memset(&scene, 0, sizeof(scene));
    memset(inst, 0, sizeof(inst));
    inst[0].flags.visible = 1;
    scene.numinstance = 1;
    scene.instances = inst;
    short *store = (short *)ter_heap;
    TerrainSetCur(ter_heap);
    TerrainSetType *set = (TerrainSetType *)terraininit(0, &store, (short *)(ter_heap + sizeof(ter_heap)), 0, "test",
                                                        &scene, 0);
    char *file = ter_heap + sizeof(nw_ps2_TerrainSetType) + 0x880 * sizeof(nw_ps2_TerrainSituType);
    CHECK(set && BESIDE(set) && BESIDE(set->terr) && CurTerr == set);
    CHECK(situtotal == 2 && terraincnt == 2 && set->miny == 0);

    TerrainSituType *t = set->terr;
    CHECK(t[0].model == (s16 *)(file + f->model[0]) && t[0].radius == 2.0f);
    CHECK(t[0].min.x == 9.0f && t[0].max.x == 11.0f && t[0].min.z == -1.0f && t[0].max.z == 1.0f);
    const tertype *ter = (const tertype *)((const char *)t[0].model + sizeof(TerrainGroupType));
    CHECK(ter->info[0] == 6 && ter->info[1] == 0 && ter->info[2] == 0x81);
    CHECK(set->terrgroupcnt == 1 && set->terrgroup[0].count == 1 && set->terrlist[set->terrgroup[0].start] == 0);

    CHECK(t[1].type == 1 && t[1].info == 0 && t[1].min.x == 0.0f && t[1].max.x == 1.0f);
    CHECK(set->terrgroup[256].count == 1 && set->terrlist[set->terrgroup[256].start] == 1);
    CHECK(set->platdata[0].curmtx == &inst[0].mtx && set->platdata[0].instance == 0);
    CHECK(set->platdata[0].terrno == 1 && set->platdata[0].status.bit.rotate == 1);

    NewScanInit();
    struct nuvec_s above = { 10.0f, 1.0f, 0.5f }, beside = { 50.0f, 1.0f, 0.0f };
    CHECK(NewShadow(&above, 0.1f) == 0.0f && NewShadow(&beside, 0.1f) == 2000000.0f);
    struct nuvec_s from = { 10.5f, 2.0f, 0.5f }, down = { 0.0f, -3.0f, 0.0f }, part = { 0.0f, -1.0f, 0.0f };
    CHECK(NewRayCast(&from, &down, 0.1f) != 0 && NewRayCast(&from, &part, 0.1f) == 0);

    /* A cast that hits leaves its velocity at the impact, so each gets its own. */
    struct nuvec_s scan = { 0.0f, -3.0f, 0.0f }, hit = scan, miss = part;
    NewScanInit();
    short *handle = NewScanHandel(&from, &scan, 0, NULL, 0.1f);
    CHECK(handle && handle[0] == 1 && handle[1] == 0 && (bvh || handle == (short *)TempScanStack));
    CHECK(handle && NewRayCastSetHandel(&from, &hit, 0.1f, 0.01f, 0.0f, handle) != 0);
    CHECK(handle && NewRayCastSetHandel(&from, &miss, 0.1f, 0.01f, 0.0f, handle) == 0);
    test_dense_handles(set, bvh);
    if (!bvh) {
        TempStackPtr = (tertype **)TempScanStack + 0x800 - 50;
        CHECK(NewScanHandel(&from, &scan, 0, NULL, 0.1f) == NULL);
    }
    NewScanInit();
}

static void test_scratch(void)
{
    char *a = NuScratchAlloc32(10), *b = NuScratchAlloc32(0x930), *c = NuScratchAlloc32(4);
    CHECK(((uintptr_t)a & 3) == 0 && ((uintptr_t)b & 3) == 0 && b >= a + 12 && c >= b + 0x930);
    NuScratchRelease();
    CHECK(NuScratchAlloc32(4) == c);
    NuScratchRelease();
    NuScratchRelease();
    CHECK(NuScratchAlloc32(0x930) == b);
    NuScratchRelease();
    NuScratchRelease();
    CHECK(NuScratchAlloc32(10) == a);
    NuScratchRelease();
}

static bool cast_platform_handle(struct nuvec_s from, short *handle)
{
    struct nuvec_s down = { 0, -6, 0 };
    return handle && NewRayCastSetHandel(&from, &down, 0.1f, 0, 0, handle) != 0;
}

static void test_platform_pool(TerrainSetType *set, bool bvh, struct numtx_s pose)
{
    enum { CLONES = 4100 };
    struct numtx_s *matrices = SDL_malloc(CLONES * sizeof(*matrices));
    CHECK(matrices);
    if (!matrices) {
        return;
    }

    int base_count = set->terrgroup[256].count;
    int base_pieces = situtotal;
    int limit = bvh ? CLONES : TerrainPlatformCapacity(set) - base_count;
    int created = 0;
    for (; created < limit; created++) {
        matrices[created] = pose;
        int id = NewPlatInst(&matrices[created], 0);
        CHECK(id == base_count + created);
        if (id != base_count + created) {
            break;
        }
    }
    CHECK(created == limit);
    CHECK(situtotal == base_pieces + created && set->terrgroup[256].count == base_count + created);
    if (!bvh) {
        CHECK(NewPlatInst(&pose, 0) == -1);
    }
    if (created) {
        int last = base_count + created - 1;
        int situ = TerrainPlatforms(set)[last].terrno;
        CHECK(TerrainPieceList(set)[set->terrgroup[256].start + last] == situ);
        CHECK(set->terr[situ].model == set->terr[TerrainPlatforms(set)[0].terrno].model);
        CHECK(TerrainPlatforms(set)[last].curmtx == &matrices[created - 1]);
    }
    while (created > 0) {
        created--;
        CHECK(DeletePlatinst(base_count + created));
    }
    CHECK(situtotal == base_pieces && set->terrgroup[256].count == base_count && FindPlatInst(0) == 0);
    SDL_free(matrices);
}

static void test_platform_clones(TerrainSetType *set, bool bvh)
{
    struct numtx_s pose = { ._00 = 1, ._11 = 1, ._22 = 1, ._30 = 40, ._31 = 1, ._33 = 1 };
    struct numtx_s survivor_pose = pose;
    survivor_pose._30 = 50;
    CHECK(NewPlatInst(NULL, 0) == -1 && NewPlatInst(&pose, 99) == -1);
    CHECK(FindPlatInst(0) == 0 && !DeletePlatinst(0));
    int first = NewPlatInst(&pose, 0);
    int survivor = NewPlatInst(&survivor_pose, 0);
    CHECK(first > 0 && survivor > first);
    if (first < 0 || survivor < 0) {
        if (first >= 0) CHECK(DeletePlatinst(first));
        return;
    }
    PlatInstRotate(first, 1);
    PlatInstRotate(survivor, 1);
    int first_situ = TerrainPlatforms(set)[first].terrno;
    int survivor_situ = TerrainPlatforms(set)[survivor].terrno;
    u32 generation = TerrainPlatGeneration(first);
    struct numtx_s *old, *current;
    TerrainPlatGetMtx(first, &old, &current);
    CHECK(current == &pose && old && old->_30 == pose._30 && old->_31 == pose._31);

    struct nuvec_s player = { 43, 4, 0 }, drop = { 0, -3, 0 };
    uint8_t flags[2] = { 0 };
    NewTerrainScaleY(&player, &drop, flags, -1, 0, 0.25f, 1);
    CHECK(flags[1] && fabsf(player.y - 2) < 0.1f && PlatInstGetHit(first));
    CHECK(set->TrackInfo[0].ptrid == flags && set->TrackInfo[0].platid == first);
    TerrainPlatformOldUpdate();
    pose._30 += 0.5f;
    TerrainPlatformNewUpdate();
    drop = (struct nuvec_s){ 0, -0.1f, 0 };
    NewTerrainScaleY(&player, &drop, flags, -1, 0, 0.25f, 1);
    CHECK(fabsf(player.x - 43.5f) < 0.05f && flags[1]);

    NewScanInit();
    struct nuvec_s from = { 43.5f, 5, 0 }, scan = { 0, -6, 0 };
    short *saved = NewScanHandel(&from, &scan, 1, NULL, 0.1f);
    CHECK(cast_platform_handle(from, saved));
    CHECK(DeletePlatinst(first) && !DeletePlatinst(first));
    CHECK(!set->TrackInfo[0].ptrid && TerrainPlatId() == -1);
    CHECK(TerrainPlatforms(set)[survivor].terrno == survivor_situ && FindPlatInst(0) == 0);
    CHECK(!cast_platform_handle(from, saved));

    struct numtx_s replacement_pose = pose;
    int replacement = NewPlatInst(&replacement_pose, 0);
    CHECK(replacement == first && TerrainPlatforms(set)[first].terrno == first_situ);
    CHECK(TerrainPlatGeneration(first) != generation && !PlatInstGetHit(first));
    PlatInstRotate(replacement, 1);
    CHECK(!cast_platform_handle(from, saved));
    short *subset = saved ? NewScanHandel(&from, &scan, 1, saved, 0.1f) : NULL;
    CHECK(subset && !cast_platform_handle(from, subset));
    short *fresh = NewScanHandel(&from, &scan, 1, NULL, 0.1f);
    CHECK(cast_platform_handle(from, fresh) && TerrainPlatId() == replacement);
    struct nuvec_s above_survivor = { 53, 5, 0 };
    CHECK(fabsf(NewShadowPlat(&above_survivor, 0.1f) - 2) < 0.001f);

    TerrainPlatformOldUpdate();
    replacement_pose._30 += 5;
    TerrainPlatformNewUpdate();
    drop = (struct nuvec_s){ 0, -0.1f, 0 };
    NewTerrainScaleY(&player, &drop, flags, -1, 0, 0.25f, 1);
    CHECK(fabsf(player.x - 43.5f) < 0.05f && !flags[1] && !set->TrackInfo[0].ptrid);
    CHECK(DeletePlatinst(replacement) && DeletePlatinst(survivor));
    NewScanInit();
    test_platform_pool(set, bvh, pose);
}

static void test_extensions(bool bvh)
{
    struct nuinstance_s instance = { .mtx = { ._00 = 1, ._11 = 1, ._22 = 1, ._30 = 20, ._31 = 3, ._33 = 1 } };
    instance.flags.visible = -1;
    struct nuspecial_s special = { .name = "lift", .instance = &instance };
    struct nugscn_s scene = { .numinstance = 1, .instances = &instance, .numspecial = 1, .specials = &special };
    short *store = (short *)ter_heap;
    TerrainSetCur(ter_heap);
    TerrainSetType *set = (TerrainSetType *)terraininit(0, &store, (short *)(ter_heap + sizeof(ter_heap)), 0,
                                                        "extensions", &scene, 0);
    CHECK(set != NULL && set == CurTerr && situtotal == 5 && set->miny == -2);
    if (!set || situtotal != 5) {
        return;
    }

    NewScanInit();
    const struct nuvec_s across = { -4, 0, 0 };
    for (int i = 0; i < 3; i++) {
        struct nuvec_s pos = { -3, 0.5f + i, 0 }, move = across;
        CHECK((NewRayCast(&pos, &move, 0.1f) != 0) == (i == 1));
    }
    struct nuvec_s wall_pos = { -3, 1.5f, 0 }, wall_move = across, scan = across;
    NewScanInit();
    short *handle = NewScanHandel(&wall_pos, &scan, 0, NULL, 0.1f);
    CHECK(handle && NewRayCastSetHandel(&wall_pos, &wall_move, 0.1f, 0, 0, handle) != 0);
    NewScanInit();

    const struct nuvec_s down = { 0, -6, 0 };
    for (int i = 0; i < 3; i++) {
        struct nuvec_s pos = { i * 4, 4, 0 }, move = down;
        const float top = i == NUTERRPC_CAPSULE ? 2 : 1;
        CHECK(fabsf(NewShadow(&pos, 0.1f) - top) < 1e-4f && ShadowInfo() == 4);
        CHECK(NewRayCastSet(&pos, &move, 0.1f, 0, 0, 0) != 0);
        CHECK(fabsf(pos.y + move.y - (top + 0.1f)) < 1e-4f);
    }
    struct nuvec_s layer = { 12, 4, 0 }, move = down;
    CHECK(NewRayCast(&layer, &move, 0.1f) == 0);
    move = down;
    CHECK(NewRayCastMask(&layer, &move, 0.1f, 1) != 0);
    CHECK(NewShadowMask(&layer, 0.1f, 1) == 2000000.0f && EShadowInfo() == 1);
    struct nuvec_s roof = { 0, -2, 0 };
    NewShadow(&roof, 0.1f);
    CHECK(fabsf(ShadRoofY + 1) < 1e-4f && ShadowRoofInfo() == 4);

    struct nuvec_s player = { 0, 3, 0 }, drop = { 0, -3, 0 };
    uint8_t flags[2] = { 0 };
    NewTerrainScaleY(&player, &drop, flags, -1, 0, 0.25f, 2);
    CHECK(flags[1] && player.y >= 1 && player.y < 1.1f);

    struct nuvec_s before = { 23, 6, 0 };
    move = down;
    CHECK(NewRayCastSet(&before, &move, 0.1f, 0, 0, 1) != 0);
    TerrainPlatformOldUpdate();
    instance.mtx = (struct numtx_s){ ._02 = -1, ._11 = 1, ._20 = 1, ._30 = 25, ._31 = 4, ._33 = 1 };
    TerrainPlatformNewUpdate();
    move = down;
    CHECK(NewRayCastSet(&before, &move, 0.1f, 0, 0, 1) == 0);
    struct nuvec_s after = { 25, 7, -3 };
    CHECK(fabsf(NewShadowPlat(&after, 0.1f) - 5) < 1e-4f);
    move = down;
    CHECK(NewRayCastSet(&after, &move, 0.1f, 0, 0, 1) != 0);
    CHECK(fabsf(after.y + move.y - 5.1f) < 1e-4f);
    NewScanInit();
    move = down;
    handle = NewScanHandel(&after, &move, 1, NULL, 0.1f);
    move = down;
    CHECK(handle && NewRayCastSetHandel(&after, &move, 0.1f, 0, 0, handle) != 0);
    test_platform_clones(set, bvh);
    TerrainSetCur(NULL);
}

static int overflow_main(int argc, char **argv)
{
    (void)argc, (void)argv;
    NuScratchAlloc32(0x20000);
    return 0;
}

static void test_seams(const char *name, bool smooth)
{
    short *store = (short *)ter_heap;
    TerrainSetCur(ter_heap);
    TerrainSetType *set = (TerrainSetType *)terraininit(0, &store, (short *)(ter_heap + sizeof(ter_heap)), 0,
                                                        (char *)name, NULL, 0);
    CHECK(set != NULL && set == CurTerr && situtotal == 1);
    if (!set) {
        return;
    }
    const struct nuvec_s across = { 1.2f, 0, 0 };
    struct nuvec_s pos = { -0.6f, 0.25f, 0 }, move = across;
    int seam_hit = NewRayCastSet(&pos, &move, 0.25f, 0, 1e-5f, 0);
    if ((seam_hit != 0) == smooth) {
        const TerrainGroupType *group = (const TerrainGroupType *)set->terr[0].model;
        const tertype *record = (const tertype *)(group + 1);
        fprintf(stderr, "%s: seam hit=%d x=%f tag=0x%x EDGE=%d\n",
                name, seam_hit, pos.x + move.x, record->info[3], nw_terpc_has_edges(set));
    }
    CHECK((seam_hit != 0) == !smooth);
    pos = (struct nuvec_s){ -3.4f, 0.25f, 0 };
    move = across;
    CHECK(NewRayCastSet(&pos, &move, 0.25f, 0, 1e-5f, 0) != 0);
    pos = (struct nuvec_s){ -0.6f, 1, 0 };
    move = (struct nuvec_s){ 0, -2, 0 };
    CHECK(NewRayCastSet(&pos, &move, 0.25f, 0, 1e-5f, 0) != 0);
    TerrainSetCur(NULL);
}

static void test_named_layers(void)
{
    struct nuinstance_s instance = { .mtx = { ._00 = 1, ._11 = 1, ._22 = 1, ._33 = 1 } };
    instance.flags.visible = -1;
    struct nuspecial_s special = { .name = "lift", .instance = &instance };
    struct nugscn_s scene = { .numinstance = 1, .instances = &instance, .numspecial = 1, .specials = &special };
    short *store = (short *)ter_heap;
    TerrainSetCur(ter_heap);
    TerrainSetType *set = (TerrainSetType *)terraininit(0, &store, (short *)(ter_heap + sizeof(ter_heap)), 0,
                                                        "layerbits", &scene, 0);
    CHECK(set != NULL && set == CurTerr && situtotal == 5);
    if (!set) {
        return;
    }
    const u64 mist = nw_terpc_layer_mask("mist"), other = nw_terpc_layer_mask("trigger");
    const u64 water = nw_terpc_layer_mask("water");
    CHECK(mist == ((u64)1 << 63) && other == ((u64)1 << 32));
    CHECK(TerrainLayerMatches(1, water) && !TerrainLayerMatches(3, water) && TerrainLayerMatches(3, 1));
    CHECK(!TerrainLayerMatches(63, 1) && TerrainLayerMatches(63, mist | other));
    CHECK(nw_terpc_footstep(0, 63, 1) == 46);
    struct nuvec_s pos = { 12, 4, 0 }, move = { 0, -6, 0 };
    CHECK(NewRayCastMask(&pos, &move, 0.1f, water | other) == 0);
    CHECK(NewRayCastMask(&pos, &move, 0.1f, mist) != 0);
    move = (struct nuvec_s){ 0, -6, 0 };
    CHECK(NewRayCast(&pos, &move, 0.1f) != 0);
    CHECK(NewShadowMask(&pos, 0.1f, mist) == 2000000.0f && EShadowInfo() == 63);
    CHECK(NewShadowMask(&pos, 0.1f, water) == 2000000.0f && EShadowInfo() == -1);
    move = (struct nuvec_s){ 0, -6, 0 };
    NewScanInit();
    short *handle = NewScanHandel(&pos, &move, 0, NULL, 0.1f);
    CHECK(handle && NewRayCastSetHandel(&pos, &move, 0.1f, 0.01f, 0, handle) != 0);
    TerrainSetCur(NULL);
}

static const struct numtx_s skin_identity = { ._00 = 1, ._11 = 1, ._22 = 1, ._33 = 1 };

static void test_scene_skin(void)
{
    struct nuinstanim_s root_anim = { .mtx = skin_identity }, bend_anim = { .mtx = skin_identity };
    struct nuinstance_s bones[] = {
        { .mtx = skin_identity, .anim = &root_anim }, { .mtx = skin_identity, .anim = &bend_anim },
    };
    struct nuspecial_s specials[] = {
        { .name = "root", .instance = &bones[0] }, { .name = "bend", .instance = &bones[1] },
    };
    struct nugscn_s scene = { .instances = bones, .numinstance = 2, .specials = specials, .numspecial = 2 };
    short *store = (short *)ter_heap;
    TerrainSetCur(ter_heap);
    TerrainSetType *set = (TerrainSetType *)terraininit(0, &store, (short *)(ter_heap + sizeof(ter_heap)), 0,
                                                        "skinscene", &scene, 0);
    CHECK(set != NULL && set == CurTerr && situtotal == 1 && set->terrgroupcnt == 1);
    if (!set) {
        return;
    }
    struct nuvec_s old = { -1.5f, 4, 0 };
    CHECK(fabsf(NewShadow(&old, 0.1f)) < 1e-4f);
    bend_anim.mtx._31 = 2;
    TerrainPlatformNewUpdate();
    CHECK(fabsf(NewShadow(&old, 0.1f) - 0.5f) < 1e-4f);
    root_anim.mtx._30 = bend_anim.mtx._30 = 12;
    TerrainPlatformNewUpdate();
    struct nuvec_s moved = { 13.5f, 5, 0 }, down = { 0, -6, 0 };
    CHECK(NewShadow(&old, 0.1f) == 2000000.0f);
    CHECK(fabsf(NewShadow(&moved, 0.1f) - 1.5f) < 1e-4f);
    NewScanInit();
    short *handle = NewScanHandel(&moved, &down, 0, NULL, 0.1f);
    CHECK(handle && NewRayCastSetHandel(&moved, &down, 0.1f, 0.01f, 0, handle) != 0);
    root_anim.mtx._30 = 3;
    bend_anim.mtx._30 = -3;
    bend_anim.mtx._31 = 0;
    TerrainPlatformNewUpdate();
    struct nuvec_s collapsed = { 0, 4, 0 };
    down = (struct nuvec_s){ 0, -6, 0 };
    CHECK(NewRayCast(&collapsed, &down, 0.25f) == 0 && NewShadow(&collapsed, 0.1f) == 2000000.0f);
    TerrainSetCur(NULL);
}

static void test_actor_skin(void)
{
    struct numtx_s pose[] = { skin_identity, skin_identity };
    struct numtx_s inverse[] = { skin_identity, skin_identity };
    struct NUJOINTDATA_s joints[] = { { .name = "root", .parent_ix = -1 }, { .name = "bend", .parent_ix = 0 } };
    struct NUHGOBJ_s rig = { .joints = joints, .T = pose, .INV_WT = inverse, .num_joints = 2 };
    struct CharacterModel model = { .character = 42, .obj = &rig };
    struct creature_s *actor = &Character[1];
    short *store = (short *)ter_heap;
    TerrainSetCur(ter_heap);
    TerrainSetType *set = (TerrainSetType *)terraininit(0, &store, (short *)(ter_heap + sizeof(ter_heap)), 0,
                                                        "skinactor", NULL, 0);
    CHECK(set != NULL && set == CurTerr && situtotal == 1 && set->terr[0].type == -1);
    if (!set) {
        return;
    }
    actor->used = actor->on = 1;
    actor->obj.model = &model;
    actor->obj.vehicle = -1;
    actor->obj.SCALE = 1;
    actor->obj.hdg = 0x8000;
    actor->obj.pos = (struct nuvec_s){ 20, 0, 0 };
    pose[1]._31 = 2;
    TerrainPlatformNewUpdate();
    struct nuvec_s p = { 21.5f, 5, 0 }, move = { 0, -6, 0 };
    CHECK(fabsf(NewShadow(&p, 0.1f) - 1.5f) < 1e-4f);
    CHECK(NewRayCast(&p, &move, 0.1f) != 0);
    uint8_t flags[2] = { 0 };
    move = (struct nuvec_s){ 0, -6, 0 };
    NewTerrainScaleY(&p, &move, flags, 1, 0, 0.25f, 1);
    CHECK(p.y < 0);
    actor->on = 0;
    TerrainPlatformNewUpdate();
    CHECK(NewShadow(&p, 0.1f) == 2000000.0f);
    memset(actor, 0, sizeof(*actor));
    TerrainSetCur(NULL);
}

static int corrupt_main(int argc, char **argv)
{
    (void)argc, (void)argv;
    short *store = (short *)ter_heap;
    ter_set.terr = ter_terr;
    ReadTerrain("bad", 0, &store, &ter_set);
    return 0;
}

static void test_load(const char *scratch, bool bvh)
{
    char *root = NULL, *disc = NULL, *path = NULL;
    GscBuild b;
    TerFile f;
    NwVfs vfs;

    SDL_asprintf(&root, "%sterrain/", scratch);
    SDL_asprintf(&disc, "%s" NW_DISC_DIR "/", root);
    SDL_RemovePath(root);
    CHECK(SDL_CreateDirectory(disc));
    SDL_asprintf(&path, "%s" NW_DISC_STAMP, disc);
    CHECK(SDL_SaveFile(path, "", 0));
    SDL_free(path);
    char *terrain_dir;
    SDL_asprintf(&terrain_dir, "%sTERRAIN", disc);
    CHECK(SDL_CreateDirectory(terrain_dir));
    SDL_asprintf(&path, "%s/SURFACES.TXT", terrain_dir);
    static const char materials[] =
        ";@ surface_props ground friction 0.4 flags reflect+slide+ice step 9 10 dust 2 3 0.125 1 4\n"
        ";@ layer_props water transition 70 72 flags ripple+ignore_layer\n"
        ";@ layer_bit mist 31 water\n;@ layer_bit trigger 0\n"
        ";@ layer_query ray mist\n;@ layer_query handle mist\n";
    CHECK(SDL_SaveFile(path, materials, sizeof(materials) - 1));
    SDL_free(path);
    SDL_free(terrain_dir);
    ter_build(&b, &f);
    SDL_asprintf(&path, "%sTEST.TER", disc);
    CHECK(SDL_SaveFile(path, b.buf, b.len));
    SDL_free(path);
    /* The directory says 7 entries; the file ends after 3. */
    SDL_asprintf(&path, "%sBAD.TER", disc);
    CHECK(SDL_SaveFile(path, b.buf, f.dir + 4 + 3 * sizeof(OffType)));
    SDL_free(path);
    TerpFixture extensions = terp_fixture();
    SDL_asprintf(&path, "%sEXTENSIONS_PC.TER", disc);
    CHECK(SDL_SaveFile(path, extensions.bytes, extensions.size));
    SDL_free(path);
    uint32_t strings;
    memcpy(&strings, extensions.bytes + 40, sizeof(strings));
    /* Preserve STRS offsets after shortening the name. The original slot is five bytes. */
    memcpy(extensions.bytes + strings + 8, "mist", 5);
    terp_seal(&extensions);
    SDL_asprintf(&path, "%sLAYERBITS_PC.TER", disc);
    CHECK(SDL_SaveFile(path, extensions.bytes, extensions.size));
    SDL_free(path);
    const char *names[] = { "hardseams", "seams", "pairedseams" };
    for (int i = 0; i < 3; i++) {
        TerpFixture seams = terp_seam_fixture(i != 0, i == 2);
        SDL_asprintf(&path, "%s%s_pc.ter", disc, names[i]);
        CHECK(SDL_SaveFile(path, seams.bytes, seams.size));
        SDL_free(path);
    }
    for (int i = 1; i <= 2; i++) {
        TerpFixture skin = terp_mesh_fixture(false, true, i);
        SDL_asprintf(&path, "%s%s_pc.ter", disc, i == 1 ? "skinscene" : "skinactor");
        CHECK(SDL_SaveFile(path, skin.bytes, skin.size));
        SDL_free(path);
    }

    CHECK(nw_vfs_init(&vfs, root));
    nw_shim_file_init(&vfs);
    NuFileInitEx(1, 1);
    struct tersurface_s retail_surfaces[16], retail_layers[11];
    memcpy(retail_surfaces, TerSurface, sizeof(retail_surfaces));
    memcpy(retail_layers, TerLayer, sizeof(retail_layers));
    nw_terpc_surfaces_init();
    CHECK(TerSurface[0].friction == 0.4f && TerSurface[0].flags == 0x24);
    CHECK(TerSurface[1].friction == 0.15f && TerSurface[1].flags == 0x28 && TerLayer[1].flags == 0x40);
    CHECK(memcmp(retail_surfaces + 1, TerSurface + 1, sizeof(retail_surfaces) - sizeof(*TerSurface)) == 0);
    CHECK(memcmp(retail_layers + 2, TerLayer + 2, sizeof(retail_layers) - 2 * sizeof(*TerLayer)) == 0);
    CHECK(nw_terpc_material_flags(0, 0) & NW_TERPC_MAT_ICE);
    CHECK(nw_terpc_footstep(0, -1, 0) == 9 && nw_terpc_footstep(0, 1, 1) == 46);
    CHECK(nw_terpc_material_sound(1, 1, NW_TERPC_SOUND_EXIT) == 72);
    float dust_y = 0;
    int period;
    CHECK(nw_terpc_material_dust(0, 0, 1, 0, &period, &dust_y) == -1);
    CHECK(nw_terpc_material_dust(0, 0, 0, 4, &period, &dust_y) == -1);
    CHECK(nw_terpc_material_dust(0, 0, 0, 0, &period, &dust_y) == 2);
    CHECK(period == 3 && dust_y == 0.125f);
    test_read(&b, &f);
    test_init(&f, bvh);
    test_extensions(bvh);
    test_named_layers();
    NuTrigInit();
    test_scene_skin();
    test_actor_skin();
    for (int i = 0; i < 3; i++) {
        test_seams(names[i], i != 0);
    }

    CHECK(nw_game_init(NW_CLOCK_REALTIME, 50));
    CHECK(nw_game_start(corrupt_main, 0, NULL));
    NwGameState state;
    while ((state = nw_game_state()) == NW_GAME_RUNNING) {
        SDL_Delay(10);
    }
    CHECK(state == NW_GAME_FATAL && strstr(nw_game_error(), "terrain.c(787) : terrain <bad.ter>: directory"));
    CHECK(nw_game_start(overflow_main, 0, NULL));
    while ((state = nw_game_state()) == NW_GAME_RUNNING) {
        SDL_Delay(10);
    }
    CHECK(state == NW_GAME_FATAL && strstr(nw_game_error(), "NuScratchAlloc32: 131072 bytes overflow the scratchpad"));

    nw_shim_file_init(NULL);
    nw_vfs_shutdown(&vfs);
    SDL_RemovePath(root);
    gsc_free(&b);
    SDL_free(disc);
    SDL_free(root);
}

typedef struct RetailStats {
    unsigned files, objects, platforms, bound, triangles, walls, points, crash, casts, ground, rays, handles, bad;
} RetailStats;

static NwVfs retail_vfs;
static RetailStats retail;

static void drain_gpu(void)
{
    NwGpuJob *jobs = NULL;
    uint32_t cap = 0, n = nw_gpu_take(UINT64_MAX, &jobs, &cap);
    for (uint32_t i = 0; i < n; i++) {
        if (jobs[i].op == NW_GPU_FREE_MESH) {
            nw_vif_free(&((NwGpuMesh *)jobs[i].obj)->mesh);
        } else if (jobs[i].op == NW_GPU_FREE_SPRITES) {
            nw_vif_sprites_free(&((NwGpuSprites *)jobs[i].obj)->sprites);
        }
        if (jobs[i].op >= NW_GPU_FREE_MESH && jobs[i].op != NW_GPU_FREE_TEX) {
            SDL_free(jobs[i].obj);
        }
    }
    SDL_free(jobs);
}

static void retail_casts(const TerrainSetType *set)
{
    float lo[2] = { 1e9f, 1e9f }, hi[2] = { -1e9f, -1e9f };
    for (int g = 0; g < set->terrgroupcnt; g++) {
        const float *b = set->terrgroup[g].bounds; /* minx, minz, maxx, maxz */
        lo[0] = b[0] < lo[0] ? b[0] : lo[0];
        lo[1] = b[1] < lo[1] ? b[1] : lo[1];
        hi[0] = b[2] > hi[0] ? b[2] : hi[0];
        hi[1] = b[3] > hi[1] ? b[3] : hi[1];
    }
    NewScanInit();
    for (int i = 0; i < 24 * 24 && lo[0] <= hi[0]; i++) {
        struct nuvec_s pos = { lo[0] + (hi[0] - lo[0]) * ((float)(i % 24) + 0.5f) / 24.0f, 100000.0f,
                               lo[1] + (hi[1] - lo[1]) * ((float)(i / 24) + 0.5f) / 24.0f };
        float y = NewShadow(&pos, 0.1f);
        retail.casts++;
        if (y >= 2000000.0f) {
            continue;
        }
        retail.ground++;
        struct nuvec_s from = { pos.x, y + 1.0f, pos.z }, down = { 0.0f, -2.0f, 0.0f };
        retail.rays += NewRayCast(&from, &down, 0.1f) != 0;
        struct nuvec_s scan = { 0.0f, -2.0f, 0.0f }, hit = scan;
        NewScanInit();
        short *handle = NewScanHandel(&from, &scan, 1, NULL, 0.1f);
        retail.handles += handle && NewRayCastSetHandel(&from, &hit, 0.1f, 0.01f, 0.0f, handle) != 0;
    }
}

static void retail_file(const char *base, char *buffer, size_t size)
{
    char gsc[NW_VFS_PATH_MAX];
    SDL_snprintf(gsc, sizeof(gsc), "%s.GSC", base);
    char *buf = buffer;
    NuRndrInitWorld();
    struct nugscn_s *sc = NuGScnRead(&buf, buffer + size, gsc);
    if (!sc) {
        fprintf(stderr, "retail: %s does not load\n", gsc);
        retail.bad++;
        return;
    }
    buf = (char *)(((uintptr_t)buf + 15) & ~(uintptr_t)15);
    TerrainSetCur(buf);
    short *store = (short *)buf;
    TerrainSetType *set = (TerrainSetType *)terraininit(0, &store, (short *)(buffer + size), 0, (char *)base, sc, 0);
    RetailStats was = retail;
    for (int i = 0; i < 0x800; i++) {
        TerrainSituType *t = &set->terr[i];
        if (!t->model) {
            continue;
        }
        retail.objects += t->type == 0;
        for (const TerrainGroupType *g = (const TerrainGroupType *)t->model; g->start >= 0;
             g = (const TerrainGroupType *)((const tertype *)(g + 1) + g->count)) {
            retail.triangles += (unsigned)g->count;
        }
    }
    retail.platforms += (unsigned)set->terrgroup[256].count;
    for (int i = 0; i < set->terrgroup[256].count; i++) {
        retail.bound += set->terr[set->terrlist[set->terrgroup[256].start + i]].type == 1;
    }
    for (WallSplineType *w = set->wallinfo; w; w = next_wall(w)) {
        retail.walls++;
        retail.points += w->count + 1u;
    }
    retail.crash += crashdata != NULL;
    retail_casts(set);
    retail.files++;
    if (situtotal <= 0) {
        fprintf(stderr, "retail: %s: no terrain objects\n", base);
        retail.bad++;
    }
    printf("TER %s objects=%u platforms=%u bound=%u triangles=%u walls=%u points=%u crash=%u ground=%u rays=%u "
           "handles=%u\n", base, retail.objects - was.objects, retail.platforms - was.platforms,
           retail.bound - was.bound, retail.triangles - was.triangles, retail.walls - was.walls,
           retail.points - was.points, retail.crash - was.crash, retail.ground - was.ground, retail.rays - was.rays,
           retail.handles - was.handles);
    nw_gscn_remove(sc);
    drain_gpu();
}

/* On the game thread: a load error is fatal there. */
static int retail_main(int argc, char **argv)
{
    (void)argc, (void)argv;
    size_t size = 0x1200000; /* main's superbuffer */
    char *buffer = SDL_malloc(size);
    nw_shim_file_init(&retail_vfs);
    NuFileInitEx(1, 1);
    NuTexInit();
    NuMtlInit();
    buildBitCountTable();
    for (size_t i = 0; buffer && i < nw_disc_manifest.count; i++) {
        const NwManifestEntry *e = &nw_disc_manifest.entries[i];
        size_t n = strlen(e->path);
        if (n < 4 || SDL_strcasecmp(e->path + n - 4, ".TER") != 0 || (e->flags & NW_MANIFEST_SKIP)) {
            continue;
        }
        char base[NW_VFS_PATH_MAX];
        SDL_strlcpy(base, e->path, n - 4 + 1 < sizeof(base) ? n - 4 + 1 : sizeof(base));
        for (char *c = base; *c; c++) {
            *c = *c == '/' ? '\\' : *c;
        }
        retail_file(base, buffer, size);
    }
    SDL_free(buffer);
    return 0;
}

static int test_retail(void)
{
    const char *dir = getenv("NUWORLD_TEST_DATA");
    if (!dir) {
        printf("NUWORLD_TEST_DATA is not set: skipped\n");
        return 77;
    }
    CHECK(nw_vfs_mount(&retail_vfs, NW_VFS_DISC, dir));
    CHECK(nw_game_init(NW_CLOCK_REALTIME, 50));
    CHECK(nw_game_start(retail_main, 0, NULL));
    NwGameState state;
    while ((state = nw_game_state()) == NW_GAME_RUNNING) {
        SDL_Delay(10);
    }
    if (state == NW_GAME_FATAL) {
        fprintf(stderr, "retail: %s\n", nw_game_error());
    }
    printf("TOTAL files=%u objects=%u platforms=%u bound=%u triangles=%u walls=%u points=%u crash=%u casts=%u "
           "ground=%u rays=%u handles=%u bad=%u\n", retail.files, retail.objects, retail.platforms, retail.bound,
           retail.triangles, retail.walls, retail.points, retail.crash, retail.casts, retail.ground, retail.rays,
           retail.handles, retail.bad);
    CHECK(state == NW_GAME_RETURNED && retail.files == 40 && retail.bad == 0);
    CHECK(retail.objects == 2460 && retail.platforms == 275 && retail.bound == 175 && retail.triangles == 199369);
    CHECK(retail.walls == 243 && retail.points == 14103 && retail.crash == 0);
    CHECK(retail.casts == 23040 && retail.ground == 10459 && retail.rays == 10459 && retail.handles == 10459);
    return failures ? 1 : 0;
}

int main(int argc, char *argv[])
{
    if (argc > 1 && strcmp(argv[1], "retail") == 0) {
        return test_retail();
    }
    bool bvh = argc == 3 && strcmp(argv[2], "bvh") == 0;
    if (argc != 2 && !bvh) {
        fprintf(stderr, "usage: test_terrain <scratch dir> [bvh] | retail\n");
        return 2;
    }
    SDL_setenv_unsafe("NUWORLD_TERPC_BROADPHASE", bvh ? "bvh" : "retail", 1);
    char *scratch = NULL;
    SDL_asprintf(&scratch, "%s/", argv[1]);
    SDL_CreateDirectory(scratch);
    test_scratch();
    test_load(scratch, bvh);
    SDL_free(scratch);
    printf("%s\n", failures ? "FAILED" : "terrain: all checks passed");
    return failures ? 1 : 0;
}
