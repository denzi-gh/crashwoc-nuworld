#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "data/image.h"
#include "gfx/packet.h"
#include "gfx/interp.h"
#include "gfx/vif.h"
#include "gamelib/terrain.h"
#include "nu3d/nuanim.h"
#include "nu3d/nugscn.h"
#include "nu3d/numtl.h"
#include "nu3d/nutex.h"
#include "nucore/nufile.h"
#include "numath/numtx.h"
#include "numath/nuvec.h"
#include "port/game.h"
#include "port/nugscn.h"
#include "port/objpc.h"
#include "port/objpc_retail.h"
#include "shim/shim.h"
#include "vfs/canon.h"
#include "vfs/manifest.h"
#include "vfs/vfs.h"

struct edobjinstance_s {
    struct numtx_s mtx;
    int id;
    struct nuinstflags_s flags;
    struct nuinstanim_s *anim;
    char pad4c[0x50 - 0x4C];
};

/* As in decomp/src/gamelib/edanim.c. */
struct edanimparam_s {
    int id;
    int particle_count;
    int sound_count;
    int switch_type;
    int switch_id;
    float switch_var;
    float switch_delay;
    char particle_name[8][16];
    int particle_type[8];
    int particle_rate[8];
    int particle_switch[8];
    struct nuvec_s particle_pos[8];
    short particle_rotz[8];
    short particle_roty[8];
    float sound_last_time;
    char sound_name[8][16];
    int sound_type[8];
    int sound_switch[8];
    float sound_timing[8];
    struct nuvec_s sound_pos[8];
    int bouncy_instance;
    float bouncy_player_grav;
    float bouncy_tension;
    float bouncy_damping;
};
_Static_assert(sizeof(struct edanimparam_s) * 64 == 0xB400, "retail AnimParams");

/* As in decomp/src/gamelib/edgra.c. */
struct grassclump_s {
    int type;
    int size;
    struct nuvec_s pos;
    float radius;
    float wind;
    int reactive;
    float height;
};
_Static_assert(sizeof(struct grassclump_s) * 64 == 0x900, "retail GrassClumps");

/* As in decomp/src/gamelib/edptl.c. */
struct edppptl_s {
    struct nuvec_s pos;
    int type;
    int debris;
    short rotz;
    short roty;
    short emitrotz;
    short emitroty;
    int offset;
    char name[0x10];
    int switchtype;
    int switchid;
    float switchvar;
    short refrotz;
    short refroty;
    float bounceoffset;
    float bouncefactor;
    short group;
    char pad4A[0x2];
};
_Static_assert(sizeof(struct edppptl_s) * 256 == 0x4C00, "retail edpp_ptls");

extern struct edobject_s ObjectPath[64];
extern struct edobjinstance_s ObjectInstance[64];
extern struct nuanimdata_s *ObjectAnim[64];
void NuTrigInit(void);
void NuRndrInitWorld(void);
void buildBitCountTable(void);
void edobjRegisterBaseScene(struct nugscn_s *scene);
void edobjObjectReset(void);
int edobjFileLoadObjects(char *file);
void edobjUpdateObjects(float dt);
extern struct edanimparam_s AnimParams[64];
void edanimRegisterBaseScene(struct nugscn_s *scene);
void edanimParamReset(void);
int edanimFileLoad(char *filename);
void edanimUpdateObjects(float dt);
void nw_animpc_amt_contact(int platform);
extern unsigned char object_switches[128];
int __real_edbitsLookupSoundFX(char *name);
void __real_edbitsSoundPlay(struct nuvec_s *pos, int id);
extern struct grassclump_s GrassClumps[64];
extern int edgra_units_used, NuWindGCount, NuWindMtxIndex;
extern struct numtx_s NuWindMtxs[1024];
void edbitsRegisterBaseScene(struct nugscn_s *scene);
void edgraClumpsReset(void);
int edgraFileLoad(char *filename);
void NuWindUpdate(struct nuvec_s *pos);
extern struct edppptl_s edpp_ptls[256];
extern int effect_types_used;
int LookupDebrisEffect(char *name);
void DebrisSetup(void);
void ParticleReset(void);
void edppDestroyAllParticles(void);
void edppDestroyAllEffects(void);
int edppLoadEffects(char *filename, signed char list);
int edppMergeEffects(char *filename, signed char list);
void edppRestartAllEffectsInLevel(void);

static int failures;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

typedef struct Census {
    unsigned files, bad, versions[16], entries, n[4], nonfinite;
} Census;

typedef struct Mode {
    const char *name, *ext, *count, *labels[4];
    bool (*level)(char *file, struct nugscn_s *sc, int count, unsigned n[4], unsigned *nonfinite);
    bool scene;
} Mode;

static NwVfs retail_vfs;
static Census census;
static const char *obj_reference;
static const char *obj_overlay;
static TerrainSetType *level_terrain;
static unsigned obj_platform_checks, obj_rider_checks;
static unsigned obj_controls[10], obj_configured;
static int obj_refresh, obj_refresh_tick;
static uint64_t obj_event_hash;
static unsigned obj_events[2];

static void obj_hash(uint64_t *hash, const void *bytes, size_t size)
{
    const uint8_t *p = bytes;
    for (size_t i = 0; i < size; i++) {
        *hash = (*hash ^ p[i]) * UINT64_C(1099511628211);
    }
}

static bool trace_obj_event(int object, bool sound, int resource, int count, const struct nuvec_s *position)
{
    int data[] = { obj_refresh_tick, object, sound, resource, count };
    obj_hash(&obj_event_hash, data, sizeof(data));
    obj_hash(&obj_event_hash, position, sizeof(*position));
    obj_events[sound]++;
    return false; /* The scheduler ran; the headless test owns the synthetic resources. */
}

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

static void game_path(char *out, size_t size, const char *path, const char *ext)
{
    SDL_strlcpy(out, path, size);
    if (ext) {
        SDL_strlcpy(strrchr(out, '.'), ext, size - (size_t)(strrchr(out, '.') - out));
    }
    for (char *c = out; *c; c++) {
        *c = *c == '/' ? '\\' : *c;
    }
}

static bool header(const char *path, int *version, int *count)
{
    NwVfsFile *f = nw_vfs_open(&retail_vfs, path, NW_VFS_READ);
    int32_t w[2] = { 0, 0 };
    bool ok = f && nw_vfs_read(f, w, sizeof(w)) == sizeof(w);
    if (f) {
        nw_vfs_close(f);
    }
    *version = w[0];
    *count = w[1];
    return ok;
}

static bool finite_mtx(const struct numtx_s *m)
{
    const float *f = &m->_00;
    for (int i = 0; i < 16; i++) {
        if (!isfinite(f[i])) {
            return false;
        }
    }
    return true;
}

static struct numtx_s obj_retail_pose(int index, struct nuanimdata_s *animation, float time)
{
    struct nuanimtime_s atime;
    struct numtx_s pose;
    NuAnimDataCalcTime(animation, time, &atime);
    NuAnimCurveSetApplyToMatrix(animation->chunks[atime.chunk]->animcurvesets[0], &atime, &pose);
    NuMtxTranslate(&pose, &ObjectPath[index].waypoints[0]);
    return pose;
}

static void obj_pose_reference(const char *file, int index, struct nuanimdata_s *animation, float time)
{
    struct numtx_s pose = obj_retail_pose(index, animation, time);
    float elements[16];
    memcpy(elements, &pose, sizeof(elements));
    printf("OBJPOSE %s %d", file, index + 1);
    for (unsigned i = 0; i < SDL_arraysize(elements); i++) {
        printf(" %.9g", elements[i]);
    }
    putchar('\n');
}

static bool obj_rider_start(TerrainSetType *terrain, int platform, struct numtx_s *pose,
                            struct nuvec_s *pos, u8 *flags)
{
    const TerrainSituType *situ = &terrain->terr[terrain->platdata[platform].terrno];
    if (!situ->model) {
        return false;
    }
    for (const TerrainGroupType *group = (const TerrainGroupType *)situ->model; group->start >= 0;
         group = (const TerrainGroupType *)((const tertype *)(group + 1) + group->count)) {
        const tertype *polygons = (const tertype *)(group + 1);
        for (int i = 0; i < group->count; i++) {
            const tertype *poly = &polygons[i];
            if (poly->norm[0].y < 0.9f) {
                continue;
            }
            struct nuvec_s local = {
                (poly->pnts[0].x + poly->pnts[1].x + poly->pnts[2].x) / 3,
                (poly->pnts[0].y + poly->pnts[1].y + poly->pnts[2].y) / 3,
                (poly->pnts[0].z + poly->pnts[1].z + poly->pnts[2].z) / 3,
            };
            NuVecMtxTransform(pos, &local, pose);
            pos->y += 0.2f;
            struct nuvec_s velocity = { 0, -0.3f, 0 };
            SDL_memset(flags, 0, 8);
            for (int j = 0; j < 4; j++) {
                if (terrain->TrackInfo[j].ptrid == flags) {
                    terrain->TrackInfo[j].ptrid = NULL;
                }
            }
            NewTerrainScaleY(pos, &velocity, flags, 0, 0.001f, 0.05f, 1.0f);
            for (int j = 0; j < 4; j++) {
                if (terrain->TrackInfo[j].ptrid == flags && terrain->TrackInfo[j].platid == platform &&
                    (terrain->TrackInfo[j].platinf & 1)) {
                    return true;
                }
            }
        }
    }
    return false;
}

static void obj_check_platform(const char *file, int index)
{
    struct nuanimdata_s *animation = ObjectAnim[index];
    float position = 0, rotation = 0;
    int half_frames = (int)((animation->time - 1.0f) * 2.0f) + 1;
    for (int i = 0; i < half_frames + 2; i++) {
        float time = i < half_frames ? 1.0f + i * 0.5f :
                     animation->time - (i == half_frames ? 0.01f : 0.005f);
        struct numtx_s retail = obj_retail_pose(index, animation, time), pc;
        if (!nw_objpc_pose(index, time, &pc)) {
            CHECK(!"OBP did not sample the bound record");
            return;
        }
        float a[16], b[16];
        memcpy(a, &retail, sizeof(a));
        memcpy(b, &pc, sizeof(b));
        for (int i = 0; i < 12; i++) {
            rotation = fmaxf(rotation, fabsf(a[i] - b[i]));
        }
        for (int i = 12; i < 15; i++) {
            position = fmaxf(position, fabsf(a[i] - b[i]));
        }
    }
    CHECK(position < 0.0005f && rotation < 0.0003f);

    int platform = ObjectPath[index].platinst;
    struct numtx_s *previous = NULL, *current = NULL;
    TerrainPlatGetMtx(platform, &previous, &current);
    CHECK(current == &ObjectInstance[index].anim->mtx);
    if (!previous || !current) {
        return;
    }
    TerrainPlatformOldUpdate();
    TerrainPlatformNewUpdate();
    struct nuvec_s rider;
    u8 flags[8] = {0};
    bool attached = obj_rider_start(level_terrain, platform, current, &rider, flags);
    struct numtx_s start = *current;
    bool moved = false, carried = false;
    uint64_t simulation = UINT64_C(14695981039346656037);
    int draws = 0, hz = retail_vfs.canon ? 60 : 50;
    if (obj_refresh) {
        /* Reserve a periodic sound and a particle slot in the isolated scheduler fixture. */
        struct edobject_s *object = &ObjectPath[index];
        object->num_particles = 1;
        object->particle_type[0] = 0;
        object->particle_rate[0] = -3;
        object->particle_switch[0] = 0;
        object->particle_pos[0] = (struct nuvec_s){0};
        object->num_sounds = 1;
        object->sound_id[0] = 0;
        object->sound_type[0] = 1;
        object->sound_timing[0] = 4;
        object->sound_pos[0] = (struct nuvec_s){0};
        SDL_zeroa(obj_events);
        obj_event_hash = simulation;
        nw_objpc_effect_observer(trace_obj_event);
    }
    for (int tick = 0; tick < (obj_refresh ? 120 : 60) && (obj_refresh || !(moved && carried)); tick++) {
        obj_refresh_tick = tick;
        TerrainPlatformOldUpdate();
        edobjUpdateObjects(1.0f);
        TerrainPlatformNewUpdate();
        moved |= SDL_memcmp(current, &start, sizeof(start)) != 0;
        if (attached) {
            struct nuvec_s before = rider, local, expected;
            NuVecInvMtxTransform(&local, &before, previous);
            NuVecMtxTransform(&expected, &local, current);
            struct nuvec_s velocity = { 0, -0.001f, 0 };
            NewTerrainScaleY(&rider, &velocity, flags, 0, 0.001f, 0.05f, 1.0f);
            float delta = fabsf(expected.x - before.x) + fabsf(expected.y - before.y) +
                          fabsf(expected.z - before.z);
            float error = fabsf(rider.x - expected.x) + fabsf(rider.y - expected.y) + fabsf(rider.z - expected.z);
            carried |= delta > 0.005f && error < 0.002f;
        }
        if (obj_refresh) {
            obj_hash(&simulation, current, sizeof(*current));
            if (attached) {
                obj_hash(&simulation, &rider, sizeof(rider));
                obj_hash(&simulation, flags, sizeof(flags));
            }
            while ((draws + 1) * hz <= (tick + 1) * obj_refresh) {
                float a[16], b[16], draw[16];
                SDL_memcpy(a, previous, sizeof(a));
                SDL_memcpy(b, current, sizeof(b));
                float alpha = (float)((draws + 1) * hz - tick * obj_refresh) / obj_refresh;
                nw_interp_mtx(draw, a, b, alpha);
                CHECK(isfinite(draw[12]) && isfinite(draw[13]) && isfinite(draw[14]));
                draws++;
            }
        }
    }
    if (obj_refresh) {
        nw_objpc_effect_observer(NULL);
        CHECK(obj_events[0] > 0 && obj_events[1] > 0);
        printf("OBJREFRESH %s ticks=120 draw=%d sim=%016llx effects=%016llx particles=%u sounds=%u\n",
               file, draws, (unsigned long long)simulation, (unsigned long long)obj_event_hash,
               obj_events[0], obj_events[1]);
    }
    obj_platform_checks += moved;
    obj_rider_checks += moved && carried;
    printf("OBJPLATFORM %s record=%d shared=%d moved=%d contact=%d carried=%d pos=%.9g rot=%.9g\n",
           file, index + 1, current == &ObjectInstance[index].anim->mtx, moved, attached, carried, position, rotation);
}

static bool edobj_level(char *file, struct nugscn_s *sc, int count, unsigned n[4], unsigned *nonfinite)
{
    edobjRegisterBaseScene(sc);
    edobjObjectReset();
    if (!edobjFileLoadObjects(file)) {
        return false;
    }
    for (int i = 0; i < count && i < 64; i++) {
        if (nw_objpc_configured(i)) {
            obj_configured++;
            if (ObjectPath[i].switch_type >= 0 && ObjectPath[i].switch_type < 10) {
                obj_controls[ObjectPath[i].switch_type]++;
            }
        }
        n[0] += ObjectPath[i].instance != -1;
        n[1] += ObjectPath[i].num_waypoints;
        n[2] += ObjectPath[i].num_particles;
        n[3] += ObjectPath[i].num_sounds;
        if (obj_reference && ObjectPath[i].instance != -1 && ObjectInstance[i].anim && ObjectAnim[i]) {
            struct nuanimdata_s *animation = ObjectAnim[i];
            for (float time = 1.0f; time <= animation->time; time += 0.5f) {
                obj_pose_reference(file, i, animation, time);
            }
            obj_pose_reference(file, i, animation, animation->time - 0.01f);
            obj_pose_reference(file, i, animation, animation->time - 0.005f);
        }
    }
    edobjUpdateObjects(0.0f);
    int bound = nw_objpc_record();
    if (obj_overlay && bound >= 0) {
        obj_check_platform(file, bound);
    }
    for (int i = 0; i < 64; i++) {
        *nonfinite += ObjectInstance[i].id != -1 && !finite_mtx(&ObjectInstance[i].mtx);
    }
    return true;
}

static bool edanim_level(char *file, struct nugscn_s *sc, int count, unsigned n[4], unsigned *nonfinite)
{
    edanimRegisterBaseScene(sc);
    edanimParamReset();
    if (!edanimFileLoad(file)) {
        return false;
    }
    for (int i = 0; i < count && i < 64; i++) {
        n[0] += AnimParams[i].id != -1;
        n[1] += AnimParams[i].switch_type != 0;
        n[2] += AnimParams[i].particle_count;
        n[3] += AnimParams[i].sound_count;
    }
    edanimUpdateObjects(0.0f);
    for (int i = 0; i < count && i < 64; i++) {
        struct nuinstance_s *inst = AnimParams[i].id != -1 ? sc->specials[AnimParams[i].id].instance : NULL;
        *nonfinite += inst && inst->anim && !finite_mtx(&inst->anim->mtx);
    }
    return true;
}

/* edgraInitAllClumps scatters a clump's points into a local array of 256. */
static bool edgra_level(char *file, struct nugscn_s *sc, int count, unsigned n[4], unsigned *nonfinite)
{
    struct nuvec_s player = { 0.0f, 0.0f, 0.0f };
    edbitsRegisterBaseScene(sc);
    edgraClumpsReset();
    if (!edgraFileLoad(file)) {
        return false;
    }
    for (int i = 0; i < count && i < 64; i++) {
        n[0] += GrassClumps[i].type != -1;
        *nonfinite += GrassClumps[i].size > 256;
    }
    n[1] = (unsigned)edgra_units_used;
    n[2] = (unsigned)NuWindGCount;
    n[3] = (unsigned)NuWindMtxIndex;
    NuWindUpdate(&player);
    for (int i = 0; i < NuWindMtxIndex; i++) {
        *nonfinite += !finite_mtx(&NuWindMtxs[i]);
    }
    return true;
}

/* A level's .PTL with STUFF/GENERAL.PTL and its .CPT merged, as InitWorld loads them over the previous level's. */
static bool edptl_level(char *file, struct nugscn_s *sc, int count, unsigned n[4], unsigned *nonfinite)
{
    (void)sc, (void)count;
    char cpt[NW_VFS_PATH_MAX];
    game_path(cpt, sizeof(cpt), file, ".CPT");
    edppDestroyAllParticles();
    edppDestroyAllEffects();
    if (!edppLoadEffects(file, 1) || !edppMergeEffects("stuff\\general.ptl", 0)) {
        return false;
    }
    char manifest_cpt[NW_VFS_PATH_MAX];
    SDL_strlcpy(manifest_cpt, cpt, sizeof(manifest_cpt));
    for (char *c = manifest_cpt; *c; c++) {
        *c = *c == '\\' ? '/' : *c;
    }
    if (nw_manifest_find(&nw_disc_manifest, manifest_cpt) && !edppMergeEffects(cpt, 5)) {
        return false;
    }
    n[0] = (unsigned)effect_types_used;
    for (int i = 0; i < 256; i++) {
        if (edpp_ptls[i].debris == -1) {
            continue;
        }
        n[1]++;
        n[2] += edpp_ptls[i].name[0] && LookupDebrisEffect(edpp_ptls[i].name) != -1;
        *nonfinite += !(isfinite(edpp_ptls[i].pos.x) && isfinite(edpp_ptls[i].pos.y) && isfinite(edpp_ptls[i].pos.z));
    }
    edppRestartAllEffectsInLevel();
    for (int i = 0; i < 256; i++) {
        n[3] += edpp_ptls[i].debris != -1;
    }
    return true;
}

static const Mode modes[] = {
    { "edobj", ".OBJ", "objects", { "resolved", "waypoints", "particles", "sounds" }, edobj_level, true },
    { "edanim", ".ANM", "params", { "resolved", "switched", "particles", "sounds" }, edanim_level, true },
    { "edgra", ".GRA", "clumps", { "resolved", "points", "groups", "matrices" }, edgra_level, true },
    { "edptl", ".PTL", "types", { "effects", "placed", "resolved", "started" }, edptl_level, false },
};
static const Mode *mode;
static bool native_fixture;
static const char *amt_overlay;
#ifdef NW_TEST_WRAP_AMT_SOUND
static bool trace_amt_sound;
static struct nuvec_s amt_sound_pos[2];
static unsigned amt_sound_count[2];

int __wrap_edbitsLookupSoundFX(char *name)
{
    if (!trace_amt_sound) {
        return __real_edbitsLookupSoundFX(name);
    }
    return !strcmp(name, "amt_left") ? 0 : !strcmp(name, "amt_right") ? 1 : -1;
}

void __wrap_edbitsSoundPlay(struct nuvec_s *pos, int id)
{
    if (!trace_amt_sound) {
        __real_edbitsSoundPlay(pos, id);
    } else if (id >= 0 && id < 2) {
        amt_sound_pos[id] = *pos;
        amt_sound_count[id]++;
    }
}
#endif

static void check_amt_fixture(char *path)
{
    struct nuinstanim_s anim[4] = {0};
    struct nuinstance_s instance[5] = {0};
    char names[5][16] = { "amt_gate", "amt_once", "amt_loop", "amt_switch", "amt_audio" };
    struct nuspecial_s special[5] = {0};
    struct nugscn_s scene = {
        .instances = instance, .numinstance = 5, .specials = special, .numspecial = 5,
    };
    TerrainSetType *terrain = SDL_calloc(1, sizeof(*terrain));
    CHECK(terrain != NULL);
    if (!terrain) {
        return;
    }
    for (int i = 0; i < 5; i++) {
        NuMtxSetIdentity(&instance[i].mtx);
        NuMtxSetIdentity(&special[i].mtx);
        special[i].instance = &instance[i];
        special[i].name = names[i];
        if (i < 4) {
            NuMtxSetIdentity(&anim[i].mtx);
            anim[i].ltime = 1;
            anim[i].playing = 1;
            instance[i].anim = &anim[i];
        }
        if (i < 3) {
            terrain->platdata[i].instance = i;
            terrain->platdata[i].curmtx = &anim[i].mtx;
        }
    }
    instance[4].mtx._30 = 10;
    TerrainSetCur(terrain);
    edanimRegisterBaseScene(&scene);
    edanimParamReset();
#ifdef NW_TEST_WRAP_AMT_SOUND
    trace_amt_sound = true;
    SDL_zeroa(amt_sound_count);
#endif
    CHECK(edanimFileLoad(path));
    edanimUpdateObjects(0);
    CHECK(!anim[0].playing && !anim[1].playing && !anim[2].playing && !anim[3].playing);
    nw_animpc_amt_contact(0);
    edanimUpdateObjects(1);
    CHECK(!anim[0].playing);
    edanimUpdateObjects(1);
    CHECK(!anim[0].playing);
    for (int i = 0; i < 3; i++) {
        nw_animpc_amt_contact(0);
        edanimUpdateObjects(1);
        CHECK((bool)anim[0].playing == (i == 2));
    }
    edanimUpdateObjects(1);
    CHECK(!anim[0].playing);

    nw_animpc_amt_contact(1);
    object_switches[3] = 1;
    edanimUpdateObjects(1);
    CHECK(!anim[1].playing && !anim[3].playing);
    edanimUpdateObjects(1);
    CHECK(!anim[1].playing && !anim[3].playing);
    edanimUpdateObjects(1);
    CHECK(anim[1].playing && !anim[1].repeating && anim[1].ltime == 1);
    CHECK(anim[3].playing && !anim[3].repeating && anim[3].ltime == 1);
    object_switches[3] = 0;
    nw_animpc_amt_contact(2);
    edanimUpdateObjects(1);
    CHECK(anim[2].playing && anim[2].repeating);
    edanimUpdateObjects(1);
    CHECK(anim[2].playing);
#ifdef NW_TEST_WRAP_AMT_SOUND
    CHECK(amt_sound_count[0] > 0 && amt_sound_count[1] > 0);
    CHECK(amt_sound_pos[0].x == 8 && amt_sound_pos[1].x == 13);
    trace_amt_sound = false;
#endif
    edanimParamReset();
    edanimRegisterBaseScene(NULL);
    TerrainSetCur(NULL);
    SDL_free(terrain);
}

/* Fixture IDs address a scene whose physical instance indices run backwards. */
static void check_native_fixture(void)
{
    enum { count = 65 };
    struct nuinstance_s instance[count] = {0};
    struct nuspecial_s special[count] = {0};
    char name[count][24];
    struct nugscn_s scene = {
        .instances = instance, .numinstance = count, .specials = special, .numspecial = count,
    };
    TerrainSituType surface = { .type = -1 };
    TerrainSetType *terrain = SDL_calloc(1, sizeof(*terrain));
    CHECK(terrain != NULL);
    if (!terrain) {
        return;
    }
    for (int i = 0; i < count; i++) {
        NuMtxSetIdentity(&instance[i].mtx);
        SDL_snprintf(name[i], sizeof(name[i]), "native_fixture_%d", i);
        special[i].name = name[i];
        special[i].instance = &instance[count - 1 - i];
    }
    terrain->platdata[0].instance = 0;
    terrain->terr = &surface;
    terrain->platdata[0].curmtx = &instance[0].mtx;
    TerrainSetCur(terrain);
    char level[] = "LEVELS/A/CASTLE_C/CASTLE_C.OBJ";
    NwVfsFile *legacy = nw_vfs_open(&retail_vfs, level, NW_VFS_READ);
    CHECK(legacy && nw_vfs_size(legacy) == 0);
    if (legacy) {
        nw_vfs_close(legacy);
    }
    CHECK(nw_objpc_load_native(level, &scene));
    CHECK(nw_objpc_configured(64) && !nw_objpc_configured(65));
    nw_objpc_native_update(1);
    CHECK(instance[0].mtx._30 == 0);
    nw_objpc_native_contact(0);
    for (int i = 0; i < 150; i++) {
        nw_objpc_native_update(1);
    }
    CHECK(fabsf(instance[0].mtx._30 - 6) < 0.0001f && instance[64].mtx._30 == 0);
    CHECK(terrain->platdata[0].curmtx == &instance[0].mtx);
    CHECK(surface.type == 1 && instance[0].flags.visible);
    nw_objpc_native_reset();
    CHECK(!nw_objpc_configured(64));
    TerrainSetCur(NULL);
    SDL_free(terrain);
}

static int retail_main(int argc, char **argv)
{
    (void)argc, (void)argv;
    if (native_fixture) {
        NuFileInitEx(1, 1);
        check_native_fixture();
        return 0;
    }
    if (amt_overlay) {
        NuFileInitEx(1, 1);
        char compact[] = "LEVELS/A/CASTLE_C/CASTLE_C.ANM";
        char dynamic[] = "LEVELS/A/CASTLE/CASTLE.ANM";
        check_amt_fixture(compact);
        check_amt_fixture(dynamic);
        return 0;
    }
    size_t size = 0x2400000; /* the scene viewer's buffer */
    char *buffer = SDL_malloc(size);
    NuFileInitEx(1, 1);
    NuTexInit();
    NuMtlInit();
    buildBitCountTable();
    if (obj_reference || obj_overlay) {
        NuTrigInit();
    }
    if (!mode->scene) {
        DebrisSetup();
        ParticleReset();
    }
    for (size_t i = 0; buffer && i < nw_disc_manifest.count; i++) {
        const NwManifestEntry *e = &nw_disc_manifest.entries[i];
        size_t n = strlen(e->path);
        /* STUFF/GENERAL.PTL is only ever merged into a level's effects. */
        if (n < 4 || SDL_strcasecmp(e->path + n - 4, mode->ext) != 0 || (e->flags & NW_MANIFEST_SKIP) ||
            SDL_strcasecmp(e->path, "STUFF/GENERAL.PTL") == 0) {
            continue;
        }
        char file[NW_VFS_PATH_MAX], gsc[NW_VFS_PATH_MAX];
        game_path(file, sizeof(file), e->path, NULL);
        game_path(gsc, sizeof(gsc), e->path, ".GSC");
        census.files++;
        char *buf = buffer;
        NuRndrInitWorld();
        struct nugscn_s *sc = mode->scene ? NuGScnRead(&buf, buffer + size, gsc) : NULL;
        if (mode->scene && !sc) {
            fprintf(stderr, "retail: %s does not load\n", gsc);
            census.bad++;
            continue;
        }
        /* The level's terrain over the scene, as InitWorld loads it: an empty set where there is no .ter. */
        char ter[NW_VFS_PATH_MAX];
        game_path(ter, sizeof(ter), e->path, "");
        noterraininit();
        buf = (char *)(((uintptr_t)buf + 15) & ~(uintptr_t)15);
        TerrainSetCur(buf);
        short *store = (short *)buf;
        if (sc) {
            level_terrain = (TerrainSetType *)terraininit(0, &store, (short *)(buffer + size), 0, ter, sc, 0);
        }
        int version, count;
        unsigned c[4] = { 0, 0, 0, 0 }, nonfinite = 0;
        if (!header(file, &version, &count) || version < 0 || version > 15 || count < 0 ||
            !mode->level(file, sc, count, c, &nonfinite)) {
            fprintf(stderr, "retail: %s does not load\n", file);
            census.bad++;
        } else {
            printf("%s v%d %s=%d %s=%u %s=%u %s=%u %s=%u\n", file, version, mode->count, count, mode->labels[0], c[0],
                   mode->labels[1], c[1], mode->labels[2], c[2], mode->labels[3], c[3]);
            census.versions[version]++;
            census.entries += (unsigned)count;
            for (int k = 0; k < 4; k++) {
                census.n[k] += c[k];
            }
            census.nonfinite += nonfinite;
        }
        if (sc) {
            nw_gscn_remove(sc);
        }
        drain_gpu();
    }
    SDL_free(buffer);
    return 0;
}

int main(int argc, char *argv[])
{
    for (size_t i = 0; argc == 2 && i < SDL_arraysize(modes); i++) {
        mode = strcmp(argv[1], modes[i].name) == 0 ? &modes[i] : mode;
    }
    if (!mode) {
        fprintf(stderr, "usage: test_edunits edobj|edanim|edgra|edptl\n");
        return 2;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    const char *dir = getenv("NUWORLD_TEST_DATA");
    if (!dir) {
        printf("NUWORLD_TEST_DATA is not set: skipped\n");
        return 77;
    }
    char path[1024], err[512];
    size_t size = 0;
    NwImageStats stats;
    SDL_snprintf(path, sizeof(path), "%s/SLES_503.86", dir);
    void *elf = SDL_LoadFile(path, &size);
    if (!elf || !nw_vfs_mount(&retail_vfs, NW_VFS_DISC, dir)) {
        fprintf(stderr, "NUWORLD_TEST_DATA: %s\n", SDL_GetError());
        return 1;
    }
    nw_shim_file_init(&retail_vfs);
    if (mode->level == edanim_level) {
        amt_overlay = getenv("NUWORLD_AMT_TEST_OVERLAY");
        if (amt_overlay && !nw_vfs_overlay(&retail_vfs, amt_overlay, NULL, NULL)) {
            fprintf(stderr, "AMT test overlay: %s\n", SDL_GetError());
            SDL_free(elf);
            return 1;
        }
    }
    if (mode->level == edobj_level) {
        obj_reference = getenv("NUWORLD_OBJ_REFERENCE");
        obj_overlay = getenv("NUWORLD_OBJPC_TEST_OVERLAY");
        native_fixture = getenv("NUWORLD_OBJPC_TEST_NATIVE") != NULL;
        const char *refresh = getenv("NUWORLD_OBJPC_TEST_REFRESH");
        if (refresh) {
            obj_refresh = atoi(refresh);
            if (!obj_overlay || (obj_refresh != 60 && obj_refresh != 144)) {
                fprintf(stderr, "OBJ refresh test requires an overlay and 60 or 144 Hz\n");
                SDL_free(elf);
                return 2;
            }
        }
        if (obj_overlay && !nw_vfs_overlay(&retail_vfs, obj_overlay, NULL, NULL)) {
            fprintf(stderr, "OBJ test overlay: %s\n", SDL_GetError());
            SDL_free(elf);
            return 1;
        }
        if (obj_reference && strcmp(obj_reference, "late") == 0) {
            retail_vfs.manifest = &nw_disc_manifest;
            retail_vfs.canon = &nw_canon_table;
        } else if (obj_reference && strcmp(obj_reference, "1.03") != 0) {
            fprintf(stderr, "NUWORLD_OBJ_REFERENCE must be 1.03 or late\n");
            SDL_free(elf);
            return 2;
        }
    }
    nw_newlib_init();
    bool loaded = nw_image_load(&nw_image_tables, elf, size, &stats, err, sizeof(err));
    SDL_free(elf);
    if (!loaded) {
        fprintf(stderr, "data image: %s\n", err);
        return 1;
    }
    CHECK(nw_game_init(NW_CLOCK_REALTIME, retail_vfs.canon ? 60 : 50));
    CHECK(nw_game_start(retail_main, 0, NULL));
    NwGameState state;
    while ((state = nw_game_state()) == NW_GAME_RUNNING) {
        SDL_Delay(10);
    }
    if (state == NW_GAME_FATAL) {
        fprintf(stderr, "retail: %s\n", nw_game_error());
    }
    if (amt_overlay) {
        CHECK(state == NW_GAME_RETURNED);
        if (!failures) {
            puts("AMT fixture: contact 0, contact gate, one-shot, loop and switch delay in both loaders");
#ifdef NW_TEST_WRAP_AMT_SOUND
            puts("AMT fixture: two sound positions in both loaders");
#endif
        }
        return failures ? 1 : 0;
    }
    if (native_fixture) {
        CHECK(state == NW_GAME_RETURNED);
        if (!failures) {
            puts("OBJ native fixture: 65 persistent bindings, reordered scene, contact 0, long path and shared terrain pose");
        }
        return failures ? 1 : 0;
    }
    printf("TOTAL files=%u %s=%u %s=%u %s=%u %s=%u %s=%u nonfinite=%u versions", census.files, mode->count,
           census.entries, mode->labels[0], census.n[0], mode->labels[1], census.n[1], mode->labels[2], census.n[2],
           mode->labels[3], census.n[3], census.nonfinite);
    for (int v = 0; v < 16; v++) {
        if (census.versions[v]) {
            printf(" v%d:%u", v, census.versions[v]);
        }
    }
    printf("\n");
    CHECK(state == NW_GAME_RETURNED && census.bad == 0 && census.nonfinite == 0);
    if (obj_overlay) {
        printf("OBJCONTROLS records=%u automatic=%u contact=%u contact_once=%u contact_loop=%u\n",
               obj_configured, obj_controls[0], obj_controls[7], obj_controls[8], obj_controls[9]);
        CHECK(obj_configured == census.n[0] && obj_platform_checks > 0 && obj_rider_checks > 0);
    }
    const unsigned *v = census.versions, *c = census.n;
    if (mode->level == edobj_level && !retail_vfs.canon) {
        /* SNOW.OBJ names 6 specials SNOW.GSC does not have. */
        CHECK(census.files == 18 && census.entries == 373 && c[0] == 367 && c[1] == 1020 && c[2] == 80 && c[3] == 76);
        CHECK(v[11] == 3 && v[12] == 4 && v[13] == 11);
    } else if (mode->level == edanim_level) {
        CHECK(census.files == 10 && census.entries == 35 && c[0] == 35 && c[1] == 0 && c[2] == 43 && c[3] == 0);
        CHECK(v[3] == 8 && v[4] == 2);
    } else if (mode->level == edgra_level) {
        CHECK(census.files == 8 && census.entries == 263 && c[0] == 263 && c[1] == 5178 && c[2] == 263);
        CHECK(c[3] == 5178 && v[1] == 1 && v[3] == 7);
    } else if (mode->level == edptl_level) {
        /* No file is older than version 4, which reads a table of PS2 pointers. */
        CHECK(census.files == 39 && census.entries == 596 && c[0] == 3106 && c[1] == 2890 && c[2] == 2890);
        CHECK(c[3] == 2890 && v[10] == 2 && v[11] == 2 && v[13] == 6 && v[15] == 29);
    }
    return failures ? 1 : 0;
}
