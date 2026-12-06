#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "data/image.h"
#include "gfx/pcsky.h"
#include "gfx/packet.h"
#include "gfx/pcvolume.h"
#include "gfx/pcvolume_internal.h"
#include "gfx/pcworld.h"
#include "gfx/interp.h"
#include "gfx/vif.h"
#include "game/gametypes.h"
#include "gamelib/debris.h"
#include "gamelib/terrain.h"
#include "nu3d/nuanim.h"
#include "nu3d/nugscn.h"
#include "nu3d/numtl.h"
#include "nu3d/nutex.h"
#include "nucore/nufile.h"
#include "numath/numtx.h"
#include "numath/nuvec.h"
#include "port/game.h"
#include "port/lightpc.h"
#include "port/lightpc_option.h"
#include "port/nugscn.h"
#include "port/objpc.h"
#include "port/objpc_retail.h"
#include "port/signals.h"
#include "port/skypc.h"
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
extern struct debinfo_s effecttypes[128];
void GenericDebinfoDmaTypeUpdate(struct debinfo_s *info);

void LoadLights(void);
void ResetLights(struct Nearest_Light_s *nl);
void GetLights(struct nuvec_s *pos, struct Nearest_Light_s *nl, int search_mode);
extern char LevelFileName[];
extern int LIGHTCOUNT, AMBIENTCOUNT, DIRECTCOUNT, POINTCOUNT;
extern struct lights_s Lights[];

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
/* PTL 22 (docs/formats/ptl.md): with NUWORLD_PTLPC_TEST_OVERLAY, every level's effects are loaded from the disc and then
   from the overlay's NAME_PC.PTL, GENERAL_PC.PTL and NAME_PC.CPT, and the game's tables compared: every field the
   game reads, the 64-step table GenericDebinfoDmaTypeUpdate builds of each effect, and the placed emitters. */
static const char *ptl_overlay;
static unsigned ptl_levels, ptl_same, ptl_types, ptl_samples, ptl_emitters;

typedef struct PtlSnap {
    int used;
    struct debinfo_s types[128];
    struct debdma_s lut[128];
    struct edppptl_s ptls[256];
} PtlSnap;
static PtlSnap ptl_snaps[2];

static bool edptl_load(char *file, char *cpt)
{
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
    return !nw_manifest_find(&nw_disc_manifest, manifest_cpt) || edppMergeEffects(cpt, 5);
}

static void ptl_take(PtlSnap *snap)
{
    snap->used = effect_types_used;
    memcpy(snap->types, effecttypes, sizeof(snap->types));
    memset(snap->lut, 0, sizeof(snap->lut));
    for (int i = 1; i < effect_types_used; i++) {
        effecttypes[i].DmaDebTypePointer = &snap->lut[i];
        GenericDebinfoDmaTypeUpdate(&effecttypes[i]);
        effecttypes[i].DmaDebTypePointer = 0;
    }
    memcpy(snap->ptls, edpp_ptls, sizeof(snap->ptls));
}

/* The collision sphere's radius at age nt, as DebrisCollisionCheck finds it; NAN where it would read past the table. */
static float ptl_sphere(const struct debinfo_s *d, float nt)
{
    int k = 0;
    while (k < 7 && !(d->sphereslot[k].t <= nt && nt <= d->sphereslot[k + 1].t)) {
        k++;
    }
    if (k == 7) {
        return NAN;
    }
    return d->sphereslot[k].value + (nt - d->sphereslot[k].t) / (d->sphereslot[k + 1].t - d->sphereslot[k].t) *
                                        (d->sphereslot[k + 1].value - d->sphereslot[k].value);
}

#define PTL_SAME(field) (memcmp(&a->field, &b->field, sizeof(a->field)) == 0)

static bool ptl_type_same(const char *file, const struct debinfo_s *a, const struct debinfo_s *b,
                          const struct debdma_s *la, const struct debdma_s *lb)
{
    const char *bad = NULL;
    int ga = a->generate == -1 ? 1 : a->generate, gb = b->generate == -1 ? 1 : b->generate; /* the same for the game */
    if (strncmp(a->id, b->id, 16) != 0) {
        bad = "id";
    } else if (!PTL_SAME(listid) || ga != gb || !PTL_SAME(debnum) || !PTL_SAME(ival_on) || !PTL_SAME(ival_on_ran) ||
               !PTL_SAME(ival_off) || !PTL_SAME(ival_off_ran) || !PTL_SAME(gensort) || !PTL_SAME(mat)) {
        bad = "emission or material";
    } else if (!PTL_SAME(cuton) || !PTL_SAME(cutoff) || !PTL_SAME(drawcutoff) || !PTL_SAME(emitmag) ||
               !PTL_SAME(grav) || !PTL_SAME(etime) || !PTL_SAME(jibxfreq) || !PTL_SAME(jibxamp) ||
               !PTL_SAME(jibyfreq) || !PTL_SAME(jibyamp) || !PTL_SAME(u1) || !PTL_SAME(v1) || !PTL_SAME(u2) ||
               !PTL_SAME(v2) || !PTL_SAME(numspheres)) {
        bad = "ranges, motion, wobble or texture";
    } else {
        /* the components of the random ranges each generator reads (debris.c GenDebIndex*) */
        bool radial = a->gensort == 6 || a->gensort == 7, ellipsoid = a->gensort == 8;
        if (!PTL_SAME(variable_start) || !PTL_SAME(variable_emit) ||
            (!radial && !ellipsoid && !PTL_SAME(variable_start_ranscale)) ||
            (a->gensort != 7 && !PTL_SAME(variable_emit_ranscale)) ||
            (a->gensort == 7 && !PTL_SAME(variable_emit_ranscale.x))) {
            bad = "random ranges";
        }
    }
    if (!bad && memcmp(la, lb, sizeof(*la)) != 0) {
        bad = "64-step table";
    }
    for (int i = 0; !bad && a->numspheres && i <= 256; i++) {
        float x = ptl_sphere(a, (float)i / 256.0f), y = ptl_sphere(b, (float)i / 256.0f);
        if (memcmp(&x, &y, sizeof(x)) != 0) {
            bad = "sphere radius";
        }
    }
    int sa[4][3], sb[4][3], na = 0, nb = 0;
    for (int i = 0; i < 4; i++) {
        if (a->sounds[i].id != -1) {
            int delay = a->sounds[i].type == 3 || a->sounds[i].type == 4 ? a->sounds[i].delay : 0;
            int s3[3] = { a->sounds[i].id, a->sounds[i].type, delay };
            memcpy(sa[na++], s3, sizeof(s3));
        }
        if (b->sounds[i].id != -1) {
            int delay = b->sounds[i].type == 3 || b->sounds[i].type == 4 ? b->sounds[i].delay : 0;
            int s3[3] = { b->sounds[i].id, b->sounds[i].type, delay };
            memcpy(sb[nb++], s3, sizeof(s3));
        }
    }
    if (!bad && (na != nb || memcmp(sa, sb, sizeof(sa[0]) * (size_t)na) != 0)) {
        bad = "sounds";
    }
    if (bad) {
        fprintf(stderr, "%s: effect %.16s: %s differs\n", file, a->id, bad);
    }
    return !bad;
}

static bool ptl_compare(const char *file, const PtlSnap *disc, const PtlSnap *pc)
{
    bool same = true;
    int j = 1;
    for (int i = 1; i < disc->used; i++) {
        bool twice = false;
        for (int k = 1; k < i && !twice; k++) {
            twice = disc->types[k].listid == disc->types[i].listid &&
                    strncmp(disc->types[k].id, disc->types[i].id, 16) == 0;
        }
        if (twice) {
            continue; /* the game finds the first of two effects with one name; the converter keeps that one */
        }
        if (j >= pc->used) {
            fprintf(stderr, "%s: %d effects from the PC files, more on the disc\n", file, pc->used - 1);
            return false;
        }
        same = ptl_type_same(file, &disc->types[i], &pc->types[j], &disc->lut[i], &pc->lut[j]) && same;
        ptl_types++;
        ptl_samples += 64;
        j++;
    }
    if (j != pc->used) {
        fprintf(stderr, "%s: %d effects from the PC files, %d from the disc\n", file, pc->used - 1, j - 1);
        return false;
    }
    for (int k = 0; k < 256; k++) {
        const struct edppptl_s *a = &disc->ptls[k], *b = &pc->ptls[k];
        if ((a->debris == -1) != (b->debris == -1)) {
            fprintf(stderr, "%s: emitter %d is in one load only\n", file, k);
            return false;
        }
        if (a->debris == -1) {
            continue;
        }
        ptl_emitters++;
        const char *ta = a->type >= 0 ? disc->types[a->type].id : "", *tb = b->type >= 0 ? pc->types[b->type].id : "";
        if (!PTL_SAME(pos) || !PTL_SAME(debris) || !PTL_SAME(rotz) || !PTL_SAME(roty) || !PTL_SAME(emitrotz) ||
            !PTL_SAME(emitroty) || !PTL_SAME(offset) || strncmp(a->name, b->name, 16) != 0 || !PTL_SAME(switchtype) ||
            !PTL_SAME(switchid) || !PTL_SAME(switchvar) || !PTL_SAME(refrotz) || !PTL_SAME(refroty) ||
            !PTL_SAME(bounceoffset) || !PTL_SAME(bouncefactor) || !PTL_SAME(group) || strncmp(ta, tb, 16) != 0) {
            fprintf(stderr, "%s: emitter %d differs\n", file, k);
            same = false;
        }
    }
    return same;
}
#undef PTL_SAME

static bool edptl_level(char *file, struct nugscn_s *sc, int count, unsigned n[4], unsigned *nonfinite)
{
    (void)sc, (void)count;
    char cpt[NW_VFS_PATH_MAX];
    game_path(cpt, sizeof(cpt), file, ".CPT");
    if (ptl_overlay) {
        SDL_setenv_unsafe("NUWORLD_PTLPC", "off", 1);
        bool disc = edptl_load(file, cpt);
        ptl_take(&ptl_snaps[0]);
        ParticleReset(); /* the emitters were loaded, never started: nothing to free */
        SDL_unsetenv_unsafe("NUWORLD_PTLPC");
        bool pc = edptl_load(file, cpt);
        ptl_take(&ptl_snaps[1]);
        ParticleReset();
        ptl_levels++;
        bool same = disc && pc && ptl_compare(file, &ptl_snaps[0], &ptl_snaps[1]);
        ptl_same += same;
        printf("%s ptlpc=%s\n", file, same ? "same" : "DIFFERENT");
    }
    if (!edptl_load(file, cpt)) {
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
    { "edlgt", ".LGT", "lights", { "", "", "", "" }, NULL, false },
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

/* docs/lgt-spec.md, paragraph 6: every disc .LGT through retail's LoadLights, and with the overlay its NAME_PC.LGT
   too; both tables must hold what the game reads, bit for bit, and give the same GetLights everywhere. */
typedef struct LgtTable {
    int count, counts[3];
    struct lights_s lights[256];
} LgtTable;

static const char *lgt_overlay;
static unsigned lgt_files, lgt_lights, lgt_samples, lgt_same;

static void lgt_take(LgtTable *t)
{
    t->count = LIGHTCOUNT;
    t->counts[0] = AMBIENTCOUNT;
    t->counts[1] = DIRECTCOUNT;
    t->counts[2] = POINTCOUNT;
    memcpy(t->lights, Lights, sizeof(t->lights));
}

static void lgt_put(const LgtTable *t)
{
    LIGHTCOUNT = t->count;
    memcpy(Lights, t->lights, sizeof(t->lights));
}

/* A light as the game reads it: what no function outside the editor looks at is cleared. */
static struct lights_s lgt_read_part(const struct lights_s *l)
{
    struct lights_s r = *l;
    static const struct nuvec_s zero = { 0.0f, 0.0f, 0.0f };
    if (r.globalflag == 4) {
        r.pos = zero;
        r.radius = 0.0f;
    }
    if (r.type == 3) {
        r.r = r.g = r.b = 0;
        r.brightness = 7;
    }
    if (r.type != 1) {
        r.direction = zero;
    }
    r.radius_pos = zero;
    r.colour.r = r.colour.g = r.colour.b = 0.0f;
    return r;
}

static uint32_t lgt_random(uint32_t *state)
{
    *state = *state * 1664525u + 1013904223u;
    return *state >> 8;
}

static float lgt_between(uint32_t *state, float lo, float hi)
{
    return lo + (hi - lo) * (float)lgt_random(state) / (float)(1u << 24);
}

static void lgt_record(uint8_t **out, const struct Nearest_Light_s *nl)
{
    const struct pdir_s *d[3] = { nl->pDir1st, nl->pDir2nd, nl->pDir3rd };
    memcpy(*out, &nl->AmbIndex, 4), *out += 4;
    memcpy(*out, &nl->AmbCol, 12), *out += 12;
    memcpy(*out, &nl->negativeindex, 4), *out += 4;
    for (int k = 0; k < 3; k++) {
        memcpy(*out, d[k], sizeof(*d[k])), *out += sizeof(*d[k]);
    }
}

enum { LGT_STILL = 256, LGT_WALK = 1024, LGT_RECORD = 4 + 12 + 4 + 3 * 32 };

/* The box the level's local lights reach, at least 20 units wide. */
static void lgt_bounds(const LgtTable *shape, float lo[3], float hi[3])
{
    for (int k = 0; k < 3; k++) {
        lo[k] = -10.0f;
        hi[k] = 10.0f;
    }
    for (int i = 0; i < shape->count; i++) {
        const struct lights_s *l = &shape->lights[i];
        if (l->globalflag != 4) {
            const float p[3] = { l->pos.x, l->pos.y, l->pos.z };
            for (int k = 0; k < 3; k++) {
                lo[k] = SDL_min(lo[k], p[k] - l->radius);
                hi[k] = SDL_max(hi[k], p[k] + l->radius);
            }
        }
    }
}

/* GetLights at still points with the full search, then along a walk with the game's 16-a-frame search. */
static size_t lgt_probe(const LgtTable *t, const LgtTable *shape, uint8_t *out)
{
    uint8_t *start = out;
    float lo[3], hi[3];
    lgt_bounds(shape, lo, hi);
    lgt_put(t);
    uint32_t state = 0x1ee7u;
    struct Nearest_Light_s nl;
    for (int i = 0; i < LGT_STILL; i++) {
        struct nuvec_s pos = { lgt_between(&state, lo[0], hi[0]), lgt_between(&state, lo[1], hi[1]),
                               lgt_between(&state, lo[2], hi[2]) };
        if (i < shape->count && shape->lights[i].globalflag != 4) {
            pos = shape->lights[i].pos; /* on a light, and below half of its radius */
            pos.x += shape->lights[i].radius * 0.5f * (float)(i & 1);
        }
        memset(&nl, 0, sizeof(nl));
        ResetLights(&nl);
        GetLights(&pos, &nl, 0);
        lgt_record(&out, &nl);
    }
    memset(&nl, 0, sizeof(nl));
    ResetLights(&nl);
    struct nuvec_s pos = { (lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f }, goal = pos;
    for (int i = 0; i < LGT_WALK; i++) {
        if (i % 64 == 0) {
            goal = (struct nuvec_s){ lgt_between(&state, lo[0], hi[0]), lgt_between(&state, lo[1], hi[1]),
                                     lgt_between(&state, lo[2], hi[2]) };
        }
        pos.x += (goal.x - pos.x) * 0.05f;
        pos.y += (goal.y - pos.y) * 0.05f;
        pos.z += (goal.z - pos.z) * 0.05f;
        GetLights(&pos, &nl, 1);
        lgt_record(&out, &nl);
    }
    return (size_t)(out - start);
}

/* Mode pc (docs/lgt-spec.md, paragraph 7): GetLights through lightpc_eval.c, and the block the PC render path takes
   (gfx/pclit.h). */
extern struct gtimer_s GameTimer;
enum { LGT_PC_STILL = 256, LGT_PC_WALK = 512, LGT_PC_TARGETS = 8, LGT_PC_RECORD = (int)sizeof(NwPcLights) };
static unsigned lgt_pc_levels, lgt_pc_samples, lgt_pc_bad, lgt_pc_same, lgt_pc_converged, lgt_pc_points;
static float lgt_pc_step; /* the biggest change of an ambient channel from one frame to the next, walking */

static bool lgt_finite(const float *v, int n, float lo)
{
    for (int i = 0; i < n; i++) {
        if (!isfinite(v[i]) || v[i] < lo) {
            return false;
        }
    }
    return true;
}

/* nl's block; false when there is none, a value is not finite, a colour is negative, a direction is not of length 1
   or the points are more than 8. */
static bool lgt_pc_block(const struct Nearest_Light_s *nl, NwPcLights *b)
{
    memset(b, 0, sizeof(*b));
    bool ok = nw_lightpc_block(nl, 1.0f, b) && lgt_finite(b->ambient, 3, 0.0f) && b->points <= NW_PCLIT_POINTS;
    for (int k = 0; ok && k < 3; k++) {
        float len = sqrtf(b->dir[k][0] * b->dir[k][0] + b->dir[k][1] * b->dir[k][1] + b->dir[k][2] * b->dir[k][2]);
        ok = fabsf(len - 1.0f) < 1e-3f && lgt_finite(b->col[k], 3, 0.0f);
    }
    for (uint32_t i = 0; ok && i < b->points; i++) {
        ok = lgt_finite(b->point[i][0], 3, -1e30f) && b->point[i][0][3] > 0.0f && lgt_finite(b->point[i][1], 4, 0.0f);
    }
    lgt_pc_points += ok ? b->points : 0;
    return ok;
}

static bool lgt_pc_record(uint8_t **out, const struct Nearest_Light_s *nl)
{
    NwPcLights b;
    bool ok = lgt_pc_block(nl, &b);
    memcpy(*out, &b, sizeof(b)), *out += sizeof(b);
    return ok;
}

static void lgt_pc_get(struct nuvec_s *pos, struct Nearest_Light_s *nl, bool fresh)
{
    if (fresh) {
        nw_lightpc_eval_reset();
        memset(nl, 0, sizeof(*nl));
        ResetLights(nl);
    }
    GameTimer.frame++;
    GetLights(pos, nl, fresh ? 0 : 1);
}

/* The ambient and the three colours of a block. */
static void lgt_pc_colours(const NwPcLights *b, float out[12])
{
    memcpy(out, b->ambient, 12);
    for (int k = 0; k < 3; k++) {
        memcpy(&out[3 + 3 * k], b->col[k], 12);
    }
}

/* Still points, each lit fresh; targets reached by smoothing, which must end where a fresh light is; a walk. */
static size_t lgt_pc_probe(const LgtTable *shape, uint8_t *out, unsigned *bad)
{
    uint8_t *start = out;
    float lo[3], hi[3];
    lgt_bounds(shape, lo, hi);
    uint32_t state = 0x5eedu;
    struct Nearest_Light_s nl, ref;
    NwPcLights b;
    for (int i = 0; i < LGT_PC_STILL; i++) {
        struct nuvec_s pos = { lgt_between(&state, lo[0], hi[0]), lgt_between(&state, lo[1], hi[1]),
                               lgt_between(&state, lo[2], hi[2]) };
        if (i < shape->count && shape->lights[i].globalflag != 4) {
            pos = shape->lights[i].pos;
            pos.x += shape->lights[i].radius * 0.5f * (float)(i & 1);
        }
        lgt_pc_get(&pos, &nl, true);
        *bad += !lgt_pc_record(&out, &nl);
    }
    for (int i = 0; i < LGT_PC_TARGETS; i++) {
        struct nuvec_s target = { lgt_between(&state, lo[0], hi[0]), lgt_between(&state, lo[1], hi[1]),
                                  lgt_between(&state, lo[2], hi[2]) };
        lgt_pc_get(&target, &ref, true);
        float want[12], got[12];
        *bad += !lgt_pc_block(&ref, &b);
        lgt_pc_colours(&b, want);
        struct nuvec_s from = { target.x + 3.0f, target.y, target.z }; /* near: smoothed, not a teleport */
        lgt_pc_get(&from, &nl, true);
        for (int f = 0; f < 400; f++) {
            lgt_pc_get(&target, &nl, false);
        }
        *bad += !lgt_pc_block(&nl, &b);
        lgt_pc_colours(&b, got);
        bool converged = true;
        for (int k = 0; k < 12; k++) {
            converged = converged && fabsf(got[k] - want[k]) <= 1e-3f * (1.0f + fabsf(want[k]));
        }
        lgt_pc_converged += converged;
        *bad += !converged;
    }
    struct nuvec_s pos = { (lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f }, goal = pos;
    lgt_pc_get(&pos, &nl, true);
    lgt_pc_block(&nl, &b);
    float last[3] = { b.ambient[0], b.ambient[1], b.ambient[2] };
    for (int i = 0; i < LGT_PC_WALK; i++) {
        if (i % 64 == 0) {
            goal = (struct nuvec_s){ lgt_between(&state, lo[0], hi[0]), lgt_between(&state, lo[1], hi[1]),
                                     lgt_between(&state, lo[2], hi[2]) };
        }
        /* At most 0.2 units a frame, about Crash running. */
        struct nuvec_s step = { goal.x - pos.x, goal.y - pos.y, goal.z - pos.z };
        float len = sqrtf(step.x * step.x + step.y * step.y + step.z * step.z), f = len > 0.2f ? 0.2f / len : 1.0f;
        pos.x += step.x * f;
        pos.y += step.y * f;
        pos.z += step.z * f;
        lgt_pc_get(&pos, &nl, false);
        *bad += !lgt_pc_record(&out, &nl);
        nw_lightpc_block(&nl, 1.0f, &b);
        for (int k = 0; k < 3; k++) {
            lgt_pc_step = SDL_max(lgt_pc_step, fabsf(b.ambient[k] - last[k]));
            last[k] = b.ambient[k];
        }
    }
    lgt_pc_samples += LGT_PC_STILL + LGT_PC_WALK;
    return (size_t)(out - start);
}

static void check_lgt_levels(void)
{
    LgtTable *retail = SDL_calloc(2, sizeof(LgtTable)), *pc = retail + 1;
    uint8_t *a = SDL_malloc((LGT_STILL + LGT_WALK) * LGT_RECORD), *b = SDL_malloc((LGT_STILL + LGT_WALK) * LGT_RECORD);
    uint8_t *pa = SDL_malloc((LGT_PC_STILL + LGT_PC_WALK) * LGT_PC_RECORD);
    uint8_t *pb = SDL_malloc((LGT_PC_STILL + LGT_PC_WALK) * LGT_PC_RECORD);
    CHECK(retail && a && b && pa && pb);
    for (size_t i = 0; retail && a && b && pa && pb && i < nw_disc_manifest.count; i++) {
        const NwManifestEntry *e = &nw_disc_manifest.entries[i];
        size_t n = strlen(e->path);
        if (n < 4 || SDL_strcasecmp(e->path + n - 4, ".LGT") != 0 || (e->flags & NW_MANIFEST_SKIP)) {
            continue;
        }
        game_path(LevelFileName, NW_VFS_PATH_MAX, e->path, "");
        SDL_setenv_unsafe("NUWORLD_LIGHTPC", "off", 1);
        LoadLights();
        lgt_take(retail);
        lgt_files++;
        lgt_lights += (unsigned)retail->count;
        bool same = true;
        if (lgt_overlay) {
            SDL_unsetenv_unsafe("NUWORLD_LIGHTPC");
            LoadLights();
            lgt_take(pc);
            uint32_t loaded;
            nw_lightpc_lights(&loaded);
            same = nw_lightpc_loaded() && (int)loaded == retail->count &&
                   pc->count == retail->count && !memcmp(pc->counts, retail->counts, sizeof(pc->counts));
            for (int k = 0; same && k < 256; k++) {
                if (k >= retail->count) {
                    same = pc->lights[k].type == -1;
                    continue;
                }
                struct lights_s x = lgt_read_part(&retail->lights[k]), y = lgt_read_part(&pc->lights[k]);
                same = !memcmp(&x, &y, sizeof(x));
                if (!same) {
                    fprintf(stderr, "%s: light %d differs\n", LevelFileName, k + 1);
                }
            }
            size_t sa = lgt_probe(retail, retail, a), sb = lgt_probe(pc, retail, b);
            lgt_samples += (unsigned)(sa / LGT_RECORD);
            if (same && (sa != sb || memcmp(a, b, sa))) {
                fprintf(stderr, "%s: GetLights differs\n", LevelFileName);
                same = false;
            }
        }
        lgt_same += same;
        /* Mode pc from the disc's table, then from the converted file: the same model, so the same light. */
        SDL_setenv_unsafe("NUWORLD_LIGHTPC", "pc", 1);
        unsigned bad = 0;
        bool pc_ok = nw_lightpc_from_retail(retail->lights, retail->count) && nw_lightpc_pc();
        size_t qa = pc_ok ? lgt_pc_probe(retail, pa, &bad) : 0;
        bool pc_same = true;
        if (lgt_overlay) {
            LoadLights();
            pc_ok = pc_ok && nw_lightpc_from_file() && nw_lightpc_pc();
            size_t qb = pc_ok ? lgt_pc_probe(retail, pb, &bad) : 0;
            pc_same = qa == qb && !memcmp(pa, pb, qa);
        }
        lgt_pc_levels += pc_ok;
        lgt_pc_bad += bad;
        lgt_pc_same += pc_ok && pc_same;
        printf("%s lights=%d ambient=%d direct=%d point=%d%s pcmode=%s\n", LevelFileName, retail->count,
               retail->counts[0], retail->counts[1], retail->counts[2],
               lgt_overlay ? (same ? " pc=same" : " pc=DIFFERENT") : "",
               !pc_ok ? "NOT-LOADED" : bad ? "BAD" : !pc_same ? "FILE-DIFFERS" : "ok");
    }
    SDL_unsetenv_unsafe("NUWORLD_LIGHTPC");
    nw_lightpc_reset();
    SDL_free(retail);
    SDL_free(a);
    SDL_free(b);
    SDL_free(pa);
    SDL_free(pb);
}

/* Phase 4 of docs/lgt-format.md: the words of spots, animation and signals read and checked, the live factors at
   known times, and a spot lighting only what its cone reaches. Fixtures written to a temporary overlay. */
static const char lgt_p4_header[] = "lgt 2\nmode pc\n"
                                    "light {\n name \"amb\"\n type ambient\n scope global\n colour 0.2 0.2 0.2\n}\n";
static const char *const lgt_p4_bad[] = {
    "light {\n name \"s\"\n type spot\n pos 0 4 0\n aim 0 1 0\n cone 30 20\n radius 8\n colour 1 1 1\n}\n",
    "light {\n name \"s\"\n type spot\n pos 0 4 0\n aim 0 2 0\n cone 10 20\n radius 8\n colour 1 1 1\n}\n",
    "light {\n name \"s\"\n type spot\n pos 0 4 0\n cone 10 20\n radius 8\n colour 1 1 1\n}\n",
    "light {\n name \"p\"\n type point\n pos 0 1 0\n radius 3\n colour 1 1 1\n speed 2\n}\n",
    "light {\n name \"p\"\n type point\n pos 0 1 0\n radius 3\n colour 1 1 1\n animate pulse\n amount 2\n}\n",
    "light {\n name \"p\"\n type point\n pos 0 1 0\n radius 3\n colour 1 1 1\n animate curve\n key 0.5 1\n key 1 0\n}\n",
    "light {\n name \"p\"\n type point\n pos 0 1 0\n radius 3\n colour 1 1 1\n animate pulse\n key 0 1\n}\n",
    "light {\n name \"p\"\n type point\n pos 0 1 0\n radius 3\n colour 1 1 1\n while a.b\n unless a.b\n}\n",
    "light {\n name \"p\"\n type ambient\n pos 0 1 0\n radius 3\n colour 1 1 1\n shadow on\n}\n",
    "light {\n name \"p\"\n type shade\n pos 0 1 0\n radius 3\n shadow on\n}\n",
    /* Numbers whose use would not be numbers: a time past a float, a reach of nothing at a place past the grid, a
       colour times an intensity past a float. (Each fixture takes a level of the disc: three, not one a bound.) */
    "light {\n name \"p\"\n type point\n pos 0 1 0\n radius 3\n colour 1 1 1\n animate pulse\n speed 1001\n}\n",
    "light {\n name \"p\"\n type point\n pos 0 1 2000000\n radius 0.0001\n colour 1 1 1\n}\n",
    "light {\n name \"p\"\n type point\n pos 0 1 0\n radius 3\n colour 2000000 1 1\n intensity 8\n}\n",
    "level {\n exposure 9\n}\n",
    "level {\n hdr maybe\n}\n",
    "level {\n indirect 1\n}\n",
    "level {\n bloom_strength -0.1\n}\n",
    "level {\n bloom_threshold 0\n}\n",
    "level {\n bloom_knee 2\n}\n",
    "level {\n auto_exposure maybe\n}\n",
    "level {\n exposure_min 5\n}\n",
    "level {\n exposure_max -6\n}\n",
    "level {\n exposure_min 2\n exposure_max 1\n}\n",
    "level {\n exposure_speed 0\n}\n",
    "level {\n exposure_key 0\n}\n",
};

/* The k-th level with lights on the disc, as LEVELS/X/NAME/NAME without the extension: an overlay takes a
   NAME_PC.LGT only beside a level's .LGT. */
static bool lgt_p4_level(int k, char *out, size_t size)
{
    for (size_t i = 0; i < nw_disc_manifest.count; i++) {
        const NwManifestEntry *e = &nw_disc_manifest.entries[i];
        size_t n = strlen(e->path);
        if (n < 4 || SDL_strcasecmp(e->path + n - 4, ".LGT") != 0 || (e->flags & NW_MANIFEST_SKIP) || k-- > 0) {
            continue;
        }
        SDL_snprintf(out, size, "%.*s", (int)(n - 4), e->path);
        for (char *c = out; *c; c++) {
            *c = *c == '\\' ? '/' : *c;
        }
        return true;
    }
    return false;
}

static bool lgt_p4_write(const char *dir, int k, const char *header, const char *body)
{
    char level[512], path[1024], text[2048];
    if (!lgt_p4_level(k, level, sizeof(level))) {
        return false;
    }
    SDL_snprintf(path, sizeof(path), "%s/%s", dir, level);
    char *slash = strrchr(path, '/');
    *slash = '\0';
    if (!SDL_CreateDirectory(path)) {
        return false;
    }
    *slash = '/';
    SDL_strlcat(path, "_PC.LGT", sizeof(path));
    SDL_snprintf(text, sizeof(text), "%s%s", header, body);
    return SDL_SaveFile(path, text, strlen(text));
}

/* A NAME_PC.SKY beside the k-th fixture's lights (written after them: the folder is there). */
static bool sky_write(const char *dir, int k, const char *text)
{
    char level[512], path[1024];
    if (!lgt_p4_level(k, level, sizeof(level))) {
        return false;
    }
    SDL_snprintf(path, sizeof(path), "%s/%s_PC.SKY", dir, level);
    return SDL_SaveFile(path, text, strlen(text));
}

/* Takes away the k-th fixture and the folders it leaves empty, up to dir itself. */
static void lgt_p4_remove(const char *dir, int k)
{
    char level[512], path[1024];
    if (!lgt_p4_level(k, level, sizeof(level))) {
        return;
    }
    SDL_snprintf(path, sizeof(path), "%s/%s_PC.LGT", dir, level);
    SDL_RemovePath(path);
    SDL_snprintf(path, sizeof(path), "%s/%s_PC.SKY", dir, level);
    SDL_RemovePath(path);
    SDL_snprintf(path, sizeof(path), "%s/%s_PC.LGT", dir, level);
    for (char *slash = strrchr(path, '/'); slash && slash > path + strlen(dir); slash = strrchr(path, '/')) {
        *slash = '\0';
        SDL_RemovePath(path); /* fails while the folder still holds another fixture */
    }
}

static bool lgt_p4_load(int k)
{
    char level[512];
    return lgt_p4_level(k, level, sizeof(level)) && nw_lightpc_load(level);
}

static const NwLightPC *lgt_p4_find(const char *name)
{
    uint32_t count;
    const NwLightPC *l = nw_lightpc_lights(&count);
    for (uint32_t i = 0; i < count; i++) {
        if (!strcmp(l[i].name, name)) {
            return &l[i];
        }
    }
    return NULL;
}

/* Phase 5's irradiance volume: the lookup on a 2 x 2 x 2 grid, and the copy handed to the render thread. */
static void check_pcvolume(void)
{
    static float probe[8][16];
    for (int i = 0; i < 8; i++) {
        float x = (float)(i & 1);
        float w = i == 7 ? 0.0f : 1.0f; /* the far corner inside geometry: says nothing */
        float row[16] = { 0.2f + 0.6f * x, 0.3f, 0.4f, 1.0f, 0.1f, 0.0f, 0.0f, 0.0f,
                          0.0f, 0.2f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        for (int k = 0; k < 16; k++) {
            probe[i][k] = row[k] * w;
        }
    }
    NwPcVolume v = { .origin = { 10.0f, 0.0f, 0.0f }, .cell = 4.0f, .n = { 2, 2, 2 }, .probe = probe, .serial = 7 };
    float e[3], up[3] = { 0.0f, 1.0f, 0.0f }, side[3] = { 1.0f, 0.0f, 0.0f };
    CHECK(nw_pcvolume_sample(&v, (const float[3]){ 10.0f, 0.0f, 0.0f }, up, e));
    CHECK(fabsf(e[0] - 0.2f) < 1e-6f && fabsf(e[1] - 0.5f) < 1e-6f && fabsf(e[2] - 0.4f) < 1e-6f);
    CHECK(nw_pcvolume_sample(&v, (const float[3]){ 12.0f, 0.0f, 0.0f }, side, e)); /* halfway along x */
    CHECK(fabsf(e[0] - 0.6f) < 1e-6f && fabsf(e[1] - 0.3f) < 1e-6f);
    CHECK(nw_pcvolume_sample(&v, (const float[3]){ 99.0f, -5.0f, 0.0f }, up, e)); /* clamped to the edge */
    CHECK(fabsf(e[0] - 0.8f) < 1e-6f);
    CHECK(!nw_pcvolume_sample(&v, (const float[3]){ 14.0f, 4.0f, 4.0f }, up, e)); /* the invalid corner */
    /* Near it the valid corners still speak, renormalised: x at 0.75 gives 0.2 + 0.6 x 0.75 less the dead corner's
       share, which weighed 0.75 x 0.75 x 0.75 at x = 1. */
    CHECK(nw_pcvolume_sample(&v, (const float[3]){ 13.0f, 3.0f, 3.0f }, up, e));
    float dead = 0.75f * 0.75f * 0.75f, xs = 0.75f - dead;
    CHECK(fabsf(e[0] - (0.2f + 0.6f * xs / (1.0f - dead))) < 1e-5f);
    /* The hand-off: a planar copy once per serial, the packet told which volume is current. */
    SDL_free(nw_pcvolume_take());
    nw_rndr_pc_volume(&v);
    NwPcVolumeData *d = nw_pcvolume_take();
    CHECK(d && d->volume.serial == 7 && d->volume.probe == NULL && nw_packet_building()->pcvolume.serial == 7);
    if (d) {
        CHECK(d->planes[3 * 8 * 4 + 7 * 4 + 0] == 0.0f && d->planes[1 * 8 * 4 + 0] == 0.1f && d->planes[4] == 0.8f);
        SDL_free(d);
    }
    nw_rndr_pc_volume(&v);
    CHECK(!nw_pcvolume_take()); /* the same serial: nothing new */
    nw_rndr_pc_volume(NULL);
    CHECK(nw_packet_building()->pcvolume.serial == 0);
    /* A volume with its responses to the sky: their planes after the probes', a colour of the sky each; and the
       sky's colours of the frame, when the game gives them. A probe weighed again is the bake plus each colour's
       change times its response. */
    static float response[8][16];
    for (int i = 0; i < 8; i++) {
        for (int k = 0; k < 16; k++) {
            response[i][k] = (float)(i * 16 + k) / 64.0f;
        }
    }
    v.serial = 8;
    v.response = response;
    v.moment[NW_PCVOLUME_HORIZON][1] = 0.5f;
    v.moment[NW_PCVOLUME_SUN][2] = 2.0f;
    CHECK(!nw_packet_building()->pcvolume.sky);
    nw_rndr_pc_volume(&v);
    d = nw_pcvolume_take();
    CHECK(d && d->volume.serial == 8 && d->volume.response && d->volume.moment[NW_PCVOLUME_SUN][2] == 2.0f);
    if (d) {
        CHECK(d->planes[4] == 0.8f); /* the probes as before */
        /* plane 4 + t, probe i: the response's four floats of colour t */
        CHECK(d->planes[(4 + 0) * 8 * 4 + 0] == 0.0f && d->planes[(4 + 2) * 8 * 4 + 5 * 4 + 3] == (5 * 16 + 11) / 64.0f &&
              d->planes[(4 + 3) * 8 * 4 + 7 * 4 + 3] == 127.0f / 64.0f);
        SDL_free(d);
    }
    const float now[NW_PCVOLUME_COLOURS][3] = { { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.75f, 0.0f }, { 0.0f, 0.0f, 0.0f },
                                                { 0.0f, 0.0f, 1.0f } };
    nw_rndr_pc_volume_sky(now);
    CHECK(nw_packet_building()->pcvolume.sky && nw_packet_building()->pcvolume.colour[1][1] == 0.75f &&
          nw_packet_building()->pcvolume.colour[3][2] == 1.0f);
    float weighed[16];
    nw_pcvolume_weigh(probe[1], response[1], v.moment, now, weighed);
    /* (the horizon's green rose by 0.25, the sun's blue fell by 1: coefficient j of green and of blue) */
    for (int j = 0; j < 4; j++) {
        CHECK(weighed[4 * j + 0] == probe[1][4 * j + 0] && weighed[4 * j + 3] == probe[1][4 * j + 3]);
        CHECK(fabsf(weighed[4 * j + 1] - (probe[1][4 * j + 1] + 0.25f * response[1][4 * NW_PCVOLUME_HORIZON + j])) < 1e-6f);
        CHECK(fabsf(weighed[4 * j + 2] - (probe[1][4 * j + 2] - 1.0f * response[1][4 * NW_PCVOLUME_SUN + j])) < 1e-6f);
    }
    nw_pcvolume_weigh(probe[1], response[1], v.moment, v.moment, weighed);
    CHECK(!memcmp(weighed, probe[1], sizeof(weighed))); /* the bake's sky: the bake */
    nw_rndr_pc_volume(NULL);
    ((NwPacket *)nw_packet_building())->pcvolume.sky = false; /* as a new frame's packet starts */
}

/* docs/formats/sky.md, step 3: the level's sun has one answer (nw_lightpc_sun) for the objects' lights, the world's
   and the shadow maps; a sky profile's hold moves it without touching the lights, never twice, and goes with them. */
static void check_sun(int sunny, int shadow_dir)
{
    CHECK(lgt_p4_load(sunny) && nw_lightpc_pc());
    nw_lightpc_animate();
    NwLightPCSun sun;
    nw_lightpc_sun(&sun);
    CHECK(sun.present && sun.lit && sun.dir.y == 1.0f && sun.shadow_dir.y == 1.0f);
    CHECK(sun.colour[0] == 1.0f && sun.colour[1] == 0.5f && sun.colour[2] == 0.25f); /* x intensity 2 x scale 0.5 */
    uint32_t count;
    const NwLightPC *lights = nw_lightpc_lights(&count);
    NwLightPC before[8];
    CHECK(count == 3);
    memcpy(before, lights, count * sizeof(*lights));

    NwLightPCSunHold hold = { .has_dir = true, .dir = { 0.6f, 0.8f, 0.0f }, .strength = 2.0f,
                              .tint = { 1.0f, 0.5f, 0.0f }, .lit = true };
    nw_lightpc_sun_hold(&hold);
    for (int again = 0; again < 3; again++) { /* asked again, the same: nothing accumulates */
        nw_lightpc_sun(&sun);
        CHECK(sun.lit && sun.dir.x == 0.6f && sun.dir.y == 0.8f && sun.shadow_dir.x == 0.6f);
        CHECK(sun.colour[0] == 2.0f && sun.colour[1] == 0.5f && sun.colour[2] == 0.0f);
    }
    CHECK(!memcmp(before, lights, count * sizeof(*lights))); /* the lights loaded are as they were */
    /* The three who ask get that sun: an object's lights, the world's, the shadow maps. */
    struct Nearest_Light_s nl;
    NwPcLights b;
    struct nuvec_s far_off = { 500.0f, 0.0f, 0.0f };
    memset(&nl, 0, sizeof(nl));
    nw_lightpc_eval_reset();
    nw_lightpc_get(&far_off, &nl, 1);
    CHECK(nw_lightpc_block(&nl, 1.0f, &b) && b.dir[0][0] == 0.6f && b.dir[0][1] == 0.8f && b.col[0][0] == 2.0f &&
          b.col[0][1] == 0.5f && b.col[0][2] == 0.0f && b.points == 0);
    nw_lightpc_world();
    const NwPacket *p = nw_packet_building();
    CHECK(p->pcworld.on && p->pcworld.sun_dir[0] == 0.6f && p->pcworld.sun_dir[1] == 0.8f &&
          p->pcworld.sun_col[0] == 2.0f && p->pcworld.sun_col[1] == 0.5f && p->pcworld.sun_col[2] == 0.0f);
    CHECK(p->pcworld.count == 1 && p->pcworld.light[0].col[0] == 1.0f); /* the lamp is as it was */
    CHECK(p->pcshadow.on && p->pcshadow.dir[0] == 0.6f && p->pcshadow.dir[1] == 0.8f);
    CHECK(p->pcshadow.points == 1 && p->pcshadow.point[0].pos[0] == 5.0f); /* the lamp's shadow beside the sun's */
    /* Under the horizon: no direct light, no shadows of it. */
    hold.lit = false;
    nw_lightpc_sun_hold(&hold);
    nw_lightpc_sun(&sun);
    CHECK(sun.present && !sun.lit && sun.colour[0] == 0.0f && sun.colour[1] == 0.0f && sun.colour[2] == 0.0f);
    ((NwPacket *)nw_packet_building())->pcshadow.on = false; /* as a new frame's packet starts */
    nw_lightpc_world();
    CHECK(!nw_packet_building()->pcshadow.on && nw_packet_building()->pcworld.sun_col[0] == 0.0f);
    /* The hold goes with the lights it was made for. */
    CHECK(lgt_p4_load(sunny));
    nw_lightpc_animate();
    nw_lightpc_sun(&sun);
    CHECK(sun.lit && sun.dir.y == 1.0f && sun.colour[0] == 1.0f);
    /* A file's own shadow_dir is its author's word: the shadows keep it whatever holds the sun. */
    CHECK(lgt_p4_load(shadow_dir));
    nw_lightpc_animate();
    hold.lit = true;
    nw_lightpc_sun_hold(&hold);
    nw_lightpc_sun(&sun);
    CHECK(sun.dir.x == 0.6f && sun.shadow_dir.x == 1.0f && sun.shadow_dir.y == 0.0f);
    nw_lightpc_world();
    CHECK(nw_packet_building()->pcshadow.dir[0] == 1.0f && nw_packet_building()->pcworld.sun_dir[0] == 0.6f);
    nw_lightpc_sun_hold(NULL);
    nw_lightpc_sun(&sun);
    CHECK(sun.dir.y == 1.0f && sun.colour[0] == 2.0f); /* no sun_scale word in mode pc: 1 */
}

/* docs/formats/sky.md, step 2: the bridge. The game's fog is published as signals; a level's profile is read when
   its lights are, applies whole or not at all, and goes when the level does. */
static void check_skypc(int file_fog, int game_fog, int gradient, int bad_word, int bad_version, int none)
{
    NwPcFog fog;
    NwPcSky sky;
    const uint32_t submitted = 0x27002060u, haze = 0x30804020u; /* 0xAABBGGRR */
    CHECK(lgt_p4_load(file_fog));
    nw_skypc_submitted(4.0f, 16.0f, submitted, haze);
    const float *near = nw_signal_find("game.fog.near"), *far = nw_signal_find("game.fog.far");
    const float *r = nw_signal_find("game.fog.r"), *g = nw_signal_find("game.fog.g"), *b = nw_signal_find("game.fog.b");
    const float *opacity = nw_signal_find("game.fog.opacity"), *haze_r = nw_signal_find("game.haze.r");
    const float *haze_opacity = nw_signal_find("game.haze.opacity");
    CHECK(near && far && r && g && b && opacity && haze_r && haze_opacity);
    if (near && far && r && g && b && opacity && haze_r && haze_opacity) {
        CHECK(*near == 4.0f && *far == 16.0f && fabsf(*r - 96.0f / 255.0f) < 1e-6f && fabsf(*g - 32.0f / 255.0f) < 1e-6f &&
              *b == 0.0f && fabsf(*opacity - 39.0f / 128.0f) < 1e-6f);
        CHECK(fabsf(*haze_r - 32.0f / 255.0f) < 1e-6f && fabsf(*haze_opacity - 48.0f / 128.0f) < 1e-6f);
    }
    /* The file's fog, its drive's signal not there yet: the file's value stays. */
    CHECK(nw_skypc_active() && nw_skypc_fog(&fog) && fog.on && fog.model == NW_PCFOG_COSINE && fog.near == 3.0f &&
          fog.far == 16.0f && fog.opacity == 0.5f && !fog.sky);
    CHECK(fabsf(fog.colour[0] - powf(0.5f, 2.2f)) < 1e-6f && fabsf(fog.colour[1] - powf(0.25f, 2.2f)) < 1e-6f &&
          fog.colour[2] == 0.0f);
    CHECK(!nw_skypc_background(&sky) && !sky.on);
    float volume_sky[4][3];
    CHECK(!nw_skypc_volume(volume_sky)); /* no gradient: a volume has no sky to follow */
    /* The signal's owner makes it: the drive reads it from the next evaluation (here, the lights read again). */
    static float driven = 0.5f;
    CHECK(nw_signal_bind("test.sky.far", &driven));
    CHECK(lgt_p4_load(file_fog));
    CHECK(!nw_skypc_active()); /* lights read again: the profile waits to be read with them */
    nw_skypc_submitted(4.0f, 16.0f, submitted, haze);
    CHECK(nw_skypc_fog(&fog) && fabsf(fog.far - 20.0f) < 1e-5f && fog.near == 3.0f);
    /* Off for the player: the level keeps its own fog. */
    SDL_setenv_unsafe("NUWORLD_SKYPC", "off", 1);
    CHECK(lgt_p4_load(file_fog));
    nw_skypc_submitted(4.0f, 16.0f, submitted, haze);
    CHECK(!nw_skypc_active() && !nw_skypc_fog(&fog));
    SDL_unsetenv_unsafe("NUWORLD_SKYPC");
    nw_skypc_set_option(false);
    CHECK(lgt_p4_load(file_fog));
    nw_skypc_submitted(4.0f, 16.0f, submitted, haze);
    CHECK(!nw_skypc_active());
    nw_skypc_set_option(true);

    /* source game: what the game submitted, as dense as its own blend makes it; the game's "no fog" is no fog. */
    CHECK(lgt_p4_load(game_fog));
    nw_skypc_submitted(4.0f, 16.0f, submitted, haze);
    CHECK(nw_skypc_fog(&fog) && fog.on && fog.near == 4.0f && fog.far == 16.0f && fog.sky &&
          fabsf(fog.opacity - 19.0f * 255.0f / 16384.0f) < 1e-6f &&
          fabsf(fog.colour[0] - powf(96.0f / 255.0f, 2.2f)) < 1e-6f);
    CHECK(lgt_p4_load(game_fog));
    nw_skypc_submitted(16.0f, 16.0f, submitted, haze);
    CHECK(nw_skypc_fog(&fog) && !fog.on);

    /* Not half a profile: a gradient with no PC scene to stand for, a word the fog's source forbids, another
       version. Each leaves the level its own sky and fog, the fog block of the same file too. */
    const int refused[] = { gradient, bad_word, bad_version, none };
    for (size_t i = 0; i < SDL_arraysize(refused); i++) {
        CHECK(lgt_p4_load(game_fog));
        nw_skypc_submitted(4.0f, 16.0f, submitted, haze);
        CHECK(nw_skypc_active());
        /* ... and the level before is gone with its lights. */
        CHECK(lgt_p4_load(refused[i]));
        CHECK(!nw_skypc_active());
        nw_skypc_submitted(4.0f, 16.0f, submitted, haze);
        CHECK(!nw_skypc_active() && !nw_skypc_fog(&fog) && !nw_skypc_background(&sky) && !nw_skypc_volume(volume_sky));
    }
}

static void check_lgt_phase4(void)
{
    char dir[1024];
    const char *tmp = getenv("TEMP") ? getenv("TEMP") : getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
    SDL_snprintf(dir, sizeof(dir), "%s/nw_lgt_p4_%u", tmp, (unsigned)SDL_GetTicksNS());
    CHECK(SDL_CreateDirectory(dir));
    static const char good[] =
        "light {\n name \"spot\"\n type spot\n pos 0 4 0\n aim 0 -1 0\n cone 10 20\n radius 10\n colour 0 0 1\n"
        " intensity 2\n shadow on\n}\n"
        "light {\n name \"pulse\"\n type point\n pos 50 0 0\n radius 3\n colour 1 0 0\n animate pulse\n speed 0.5\n"
        " amount 1\n}\n"
        "light {\n name \"strobe\"\n type point\n pos 60 0 0\n radius 3\n colour 1 0 0\n animate strobe\n amount 0.25\n}\n"
        "light {\n name \"flicker\"\n type point\n pos 70 0 0\n radius 3\n colour 1 0 0\n animate flicker\n"
        " amount 0.5\n speed 3\n}\n"
        "light {\n name \"curve\"\n type point\n pos 80 0 0\n radius 3\n colour 1 0 0\n animate curve\n key 0 1\n"
        " key 1 0\n key 2 1\n}\n"
        "light {\n name \"gated\"\n type point\n pos 90 0 0\n radius 3\n colour 0 1 0\n while test.lgt.lamp\n}\n"
        "light {\n name \"ungated\"\n type shade\n pos 100 0 0\n radius 3\n unless test.lgt.lamp\n}\n"
        "light {\n name \"lantern\"\n type point\n pos 0 1 30\n radius 4\n colour 1 1 0\n shadow on\n}\n"
        "light {\n name \"bulb\"\n type point\n pos 0 1 60\n radius 4\n colour 1 1 0\n}\n"
        "light {\n name \"lantern2\"\n type point\n pos 0 1 90\n radius 5\n colour 1 1 0\n shadow on\n}\n";
    enum { GOOD = 0, RETAIL = 1, TONED = 2, BAD = 3 };
    CHECK(lgt_p4_write(dir, GOOD, lgt_p4_header, good));
    CHECK(lgt_p4_write(dir, RETAIL, "lgt 2\nmode retail\n",
                       "light {\n name \"s\"\n type spot\n pos 0 4 0\n aim 0 -1 0\n cone 10 20\n radius 8\n"
                       " colour 1 1 1\n}\n"));
    CHECK(lgt_p4_write(dir, TONED, lgt_p4_header, "level {\n hdr off\n exposure -1.5\n indirect off\n}\n"));
    for (size_t i = 0; i < SDL_arraysize(lgt_p4_bad); i++) {
        CHECK(lgt_p4_write(dir, BAD + (int)i, lgt_p4_header, lgt_p4_bad[i]));
    }
    const int POST = BAD + (int)SDL_arraysize(lgt_p4_bad), POST_OFF = POST + 1;
    CHECK(lgt_p4_write(dir, POST, lgt_p4_header,
                       "level {\n bloom on\n bloom_strength 0.12\n bloom_threshold 1.4\n"
                       " bloom_knee 0.3\n auto_exposure on\n exposure_key 0.2\n exposure_min -2\n "
                       "exposure_max 3\n exposure_speed 2\n}\n"));
    CHECK(lgt_p4_write(dir, POST_OFF, lgt_p4_header, "level {\n bloom off\n auto_exposure off\n}\n"));
    /* The sun and the sky profile (docs/formats/sky.md): lights with a global sun, one with its own shadow_dir,
       and profiles beside some of the fixtures. */
    const int SUNNY = POST_OFF + 1, SHADOW_DIR = POST_OFF + 2, SKY_GAME = POST_OFF + 3, CAPPED = POST_OFF + 4;
    static const char sunny[] =
        "light {\n name \"sun\"\n type directional\n scope global\n dir 0 1 0\n colour 1 0.5 0.25\n intensity 2\n}\n"
        "light {\n name \"lamp\"\n type point\n pos 5 0 0\n radius 3\n colour 1 1 1\n shadow on\n}\n";
    char sunny_text[1024];
    SDL_snprintf(sunny_text, sizeof(sunny_text), "%slevel {\n sun_scale 0.5\n}\n", sunny);
    CHECK(lgt_p4_write(dir, SUNNY, lgt_p4_header, sunny_text));
    SDL_snprintf(sunny_text, sizeof(sunny_text), "%slevel {\n shadow_dir 1 0 0\n}\n", sunny);
    CHECK(lgt_p4_write(dir, SHADOW_DIR, lgt_p4_header, sunny_text));
    CHECK(lgt_p4_write(dir, SKY_GAME, lgt_p4_header, ""));
    SDL_snprintf(sunny_text, sizeof(sunny_text), "%slevel {\n points 0\n}\n", sunny);
    CHECK(lgt_p4_write(dir, CAPPED, lgt_p4_header, sunny_text));
    const int RETAIL_SHADOW = CAPPED + 1, RETAIL_PLAIN = CAPPED + 2; /* a point light's shadow needs mode pc */
    CHECK(lgt_p4_write(dir, RETAIL_SHADOW, "lgt 2\nmode retail\n",
                       "light {\n name \"p\"\n type point\n pos 0 1 0\n radius 3\n colour 1 1 1\n shadow on\n}\n"));
    CHECK(lgt_p4_write(dir, RETAIL_PLAIN, "lgt 2\nmode retail\n",
                       "light {\n name \"p\"\n type point\n pos 0 1 0\n radius 3\n colour 1 1 1\n}\n"));
    CHECK(sky_write(dir, GOOD, "sky 1\nfog {\n source file\n near 3\n far 16\n colour 0.5 0.25 0\n opacity 0.5\n}\n"
                               "drive {\n target \"fog.far\"\n signal \"test.sky.far\"\n key 0 10\n key 1 30\n}\n"));
    CHECK(sky_write(dir, SKY_GAME, "sky 1\nfog {\n source game\n affect_sky on\n}\n"));
    CHECK(sky_write(dir, TONED, "sky 1\nbackground {\n model gradient\n zenith 0 0 1\n horizon 1 1 1\n ground 0 0 0\n}\n"
                                "fog {\n source game\n}\n"));
    CHECK(sky_write(dir, POST, "sky 1\nfog {\n source game\n near 3\n}\n"));
    CHECK(sky_write(dir, SUNNY, "sky 2\n"));
    CHECK(nw_vfs_overlay(&retail_vfs, dir, NULL, NULL));
    SDL_unsetenv_unsafe("NUWORLD_LIGHTPC");

    CHECK(!lgt_p4_load(RETAIL));
    CHECK(!lgt_p4_load(RETAIL_SHADOW) && lgt_p4_load(RETAIL_PLAIN));
    for (size_t i = 0; i < SDL_arraysize(lgt_p4_bad); i++) {
        if (lgt_p4_load(BAD + (int)i)) {
            fprintf(stderr, "lgt phase 4: bad fixture %u was accepted\n", (unsigned)i);
            failures++;
        }
    }
    nw_lightpc_set_bloom(false);
    nw_lightpc_set_auto_exposure(false);
    uint32_t generation_before = nw_lightpc_generation();
    CHECK(lgt_p4_load(POST) && nw_lightpc_generation() != generation_before);
    CHECK(nw_lightpc_bloom() && nw_lightpc_auto_exposure());
    const NwLightPCLevel *post = nw_lightpc_level();
    CHECK(fabsf(post->bloom_strength - 0.12f) < 1e-6f && post->exposure_min == -2 &&
          post->exposure_max == 3 && post->exposure_speed == 2);
    SDL_setenv_unsafe("NUWORLD_PCBLOOM", "off", 1);
    SDL_setenv_unsafe("NUWORLD_PCAUTOEXPOSURE", "off", 1);
    CHECK(!nw_lightpc_bloom() && !nw_lightpc_auto_exposure());
    SDL_unsetenv_unsafe("NUWORLD_PCBLOOM");
    SDL_unsetenv_unsafe("NUWORLD_PCAUTOEXPOSURE");
    nw_lightpc_set_bloom(true);
    nw_lightpc_set_auto_exposure(true);
    CHECK(lgt_p4_load(POST_OFF) && !nw_lightpc_bloom() && !nw_lightpc_auto_exposure());
    SDL_setenv_unsafe("NUWORLD_PCBLOOM", "on", 1);
    SDL_setenv_unsafe("NUWORLD_PCAUTOEXPOSURE", "on", 1);
    CHECK(nw_lightpc_bloom() && nw_lightpc_auto_exposure());
    SDL_unsetenv_unsafe("NUWORLD_PCBLOOM");
    SDL_unsetenv_unsafe("NUWORLD_PCAUTOEXPOSURE");
    nw_lightpc_set_bloom(false);
    nw_lightpc_set_auto_exposure(false);
    /* Phase 5's words: a level that turns the tone and the volume off, then the defaults of mode pc and the
     * options. */
    CHECK(lgt_p4_load(TONED) && nw_lightpc_level()->exposure == -1.5f);
    nw_lightpc_set_hdr(true);
    nw_lightpc_set_indirect(true);
    CHECK(!nw_lightpc_hdr() && nw_lightpc_indirect() == 0); /* the level's word wins over the options */
    SDL_setenv_unsafe("NUWORLD_PCHDR", "on", 1);
    CHECK(nw_lightpc_hdr());
    SDL_unsetenv_unsafe("NUWORLD_PCHDR");
    nw_lightpc_set_hdr(false);
    nw_lightpc_set_indirect(false);
    CHECK(lgt_p4_load(GOOD) && nw_lightpc_pc());
    CHECK(nw_lightpc_hdr() && nw_lightpc_level()->exposure == 0.0f && nw_lightpc_indirect() == 1);
    nw_lightpc_set_indirect(true);
    CHECK(nw_lightpc_indirect() == 2);
    SDL_setenv_unsafe("NUWORLD_PCINDIRECT", "off", 1);
    CHECK(nw_lightpc_indirect() == 0);
    SDL_unsetenv_unsafe("NUWORLD_PCINDIRECT");
    nw_lightpc_set_indirect(false);
    const NwLightPC *spot = lgt_p4_find("spot"), *pulse = lgt_p4_find("pulse"), *strobe = lgt_p4_find("strobe");
    const NwLightPC *flicker = lgt_p4_find("flicker"), *curve = lgt_p4_find("curve"), *gated = lgt_p4_find("gated");
    const NwLightPC *ungated = lgt_p4_find("ungated");
    CHECK(spot && pulse && strobe && flicker && curve && gated && ungated);
    if (spot && pulse && strobe && flicker && curve && gated && ungated) {
        CHECK(spot->type == NW_LIGHTPC_SPOT && spot->shadow && spot->cone[0] == 10.0f && spot->cone[1] == 20.0f);
        CHECK(fabsf(nw_lightpc_live(pulse, 1, 0.0f) - 1.0f) < 1e-5f);
        CHECK(fabsf(nw_lightpc_live(pulse, 1, 1.0f)) < 1e-5f);   /* speed 0.5: half a cycle, down by all */
        CHECK(fabsf(nw_lightpc_live(strobe, 2, 0.25f) - 1.0f) < 1e-6f);
        CHECK(fabsf(nw_lightpc_live(strobe, 2, 0.75f) - 0.75f) < 1e-6f);
        CHECK(fabsf(nw_lightpc_live(curve, 4, 0.5f) - 0.5f) < 1e-5f);
        CHECK(fabsf(nw_lightpc_live(curve, 4, 2.5f) - 0.5f) < 1e-5f); /* looped */
        float lo = 1.0f, hi = 0.0f;
        for (int f = 0; f < 600; f++) {
            float v = nw_lightpc_live(flicker, 3, (float)f / 60.0f);
            lo = SDL_min(lo, v);
            hi = SDL_max(hi, v);
        }
        CHECK(lo >= 0.5f - 1e-6f && hi <= 1.0f + 1e-6f && hi - lo > 0.1f); /* moves, within amount */
        CHECK(nw_lightpc_live(gated, 5, 0.0f) == 0.0f && nw_lightpc_live(ungated, 6, 0.0f) == 1.0f); /* no signal: 0 */
        static float lamp = 0.25f;
        CHECK(nw_signal_bind("test.lgt.lamp", &lamp));
        ((NwLightPC *)gated)->signal_value = &lamp;
        ((NwLightPC *)ungated)->signal_value = &lamp;
        CHECK(fabsf(nw_lightpc_live(gated, 5, 0.0f) - 0.25f) < 1e-6f);
        CHECK(fabsf(nw_lightpc_live(ungated, 6, 0.0f) - 0.75f) < 1e-6f);
        /* Under the spot: one light with a cone and the first shadow; 3 units aside, outside the cone: none. */
        struct Nearest_Light_s nl;
        NwPcLights b;
        struct nuvec_s under = { 0.0f, 1.0f, 0.0f }, aside = { 3.0f, 1.0f, 0.0f };
        memset(&nl, 0, sizeof(nl));
        nw_lightpc_eval_reset();
        nw_lightpc_get(&under, &nl, 1);
        CHECK(nw_lightpc_block(&nl, 1.0f, &b) && b.points == 1 && b.shadow[0] == 0 && b.cone[0][3] > 0.0f &&
              b.cone[0][1] < 0.0f && b.point[0][1][2] > 0.0f);
        nw_lightpc_eval_reset();
        nw_lightpc_get(&aside, &nl, 1);
        CHECK(nw_lightpc_block(&nl, 1.0f, &b) && b.points == 0);
        /* A point light with a shadow is the level's second shadowed point, after the spots' places; one without
           has none. The renderer's list has the spot and both points, and the world's lights name the same places. */
        struct nuvec_s lit = { 0.0f, 1.0f, 91.0f }, plain = { 0.0f, 1.0f, 61.0f };
        nw_lightpc_eval_reset();
        nw_lightpc_get(&lit, &nl, 1);
        CHECK(nw_lightpc_block(&nl, 1.0f, &b) && b.points == 1 && b.shadow[0] == NW_PCSHADOW_SPOTS + 1 &&
              b.cone[0][3] == -1.0f);
        nw_lightpc_eval_reset();
        nw_lightpc_get(&plain, &nl, 1);
        CHECK(nw_lightpc_block(&nl, 1.0f, &b) && b.points == 1 && b.shadow[0] == -1);
        nw_lightpc_world();
        const NwPacket *p = nw_packet_building();
        CHECK(!p->pcshadow.on && p->pcshadow.spots == 1 && p->pcshadow.points == 2 &&
              p->pcshadow.point_maps == NW_PCSHADOW_POINT_MAPS);
        CHECK(p->pcshadow.point[0].pos[2] == 30.0f && p->pcshadow.point[0].radius == 4.0f &&
              p->pcshadow.point[1].pos[2] == 90.0f && p->pcshadow.point[1].radius == 5.0f &&
              p->pcshadow.point[1].live > 0.0f);
        int named = 0;
        for (uint32_t i = 0; i < p->pcworld.count; i++) {
            const NwPcWorldLight *l = &p->pcworld.light[i];
            named += (l->pos[2] == 30.0f && l->kind[1] == (float)NW_PCSHADOW_SPOTS) ||
                     (l->pos[2] == 90.0f && l->kind[1] == (float)NW_PCSHADOW_SPOTS + 1.0f) ||
                     (l->pos[1] == 4.0f && l->kind[1] == 0.0f) || (l->pos[2] == 60.0f && l->kind[1] == -1.0f);
        }
        CHECK(named == 4);
        ((NwPacket *)nw_packet_building())->pcshadow.spots = 0; /* as a new frame's packet starts */
        ((NwPacket *)nw_packet_building())->pcshadow.points = 0;
    }
    /* Phase 5: the world grid lists a light in the cells it reaches, strongest first, and no other. */
    static NwPcWorld w;
    static uint16_t cells[NW_PCWORLD_GRID * NW_PCWORLD_GRID * NW_PCWORLD_STRIDE];
    memset(&w, 0, sizeof(w));
    w.count = 3;
    const float lights[3][4] = { { 10.0f, 0.0f, 10.0f, 1.0f / 3.0f }, { 11.0f, 0.0f, 10.0f, 1.0f / 6.0f },
                                 { -90.0f, 0.0f, 40.0f, 1.0f / 2.0f } };
    for (int i = 0; i < 3; i++) {
        memcpy(w.light[i].pos, lights[i], sizeof(lights[i]));
        w.light[i].col[0] = w.light[i].col[1] = w.light[i].col[2] = i == 0 ? 2.0f : 1.0f;
        w.light[i].cone[3] = -1.0f;
        w.light[i].kind[1] = -1.0f;
    }
    float origin[2];
    nw_pcworld_bin(&w, (const float[3]){ 0.0f, 5.0f, 0.0f }, origin, cells);
    CHECK(origin[0] == -128.0f && origin[1] == -128.0f);
    const float cell = NW_PCWORLD_CELL;
    int at = (int)((10.0f - origin[1]) / cell) * NW_PCWORLD_GRID + (int)((10.0f - origin[0]) / cell);
    const uint16_t *list = &cells[at * NW_PCWORLD_STRIDE];
    CHECK(list[0] == 2 && list[1] == 0 && list[2] == 1); /* both, the brighter and nearer first */
    int far = (int)((40.0f - origin[1]) / cell) * NW_PCWORLD_GRID + (int)((-90.0f - origin[0]) / cell);
    CHECK(cells[far * NW_PCWORLD_STRIDE] == 1 && cells[far * NW_PCWORLD_STRIDE + 1] == 2);
    int empty = (int)((-60.0f - origin[1]) / cell) * NW_PCWORLD_GRID + (int)((60.0f - origin[0]) / cell);
    CHECK(cells[empty * NW_PCWORLD_STRIDE] == 0);
    unsigned listed = 0;
    for (int c = 0; c < NW_PCWORLD_GRID * NW_PCWORLD_GRID; c++) {
        listed += cells[c * NW_PCWORLD_STRIDE];
    }
    CHECK(listed > 3 && listed < 40); /* a few cells each, not the whole grid */
    /* The view the grid and the shadows follow: that of the first lit draw; with no object lit, the view most of
       the PC scene is drawn in, not the world's origin; with neither, none. */
    {
        static NwCmd draws[6];
        NwPacket frame;
        memset(&frame, 0, sizeof(frame));
        memset(draws, 0, sizeof(draws));
        frame.cmds = draws;
        frame.ncmds = 6;
        for (int i = 0; i < 6; i++) {
            draws[i].op = NW_CMD_DRAW;
            draws[i].pclight = NW_PCLIGHT_NONE;
        }
        CHECK(nw_pcworld_view(&frame) == UINT32_MAX);
        draws[0].op = NW_CMD_SCENEPC; /* the sky's view */
        draws[0].view = 2;
        for (int i = 1; i < 4; i++) { /* the level's */
            draws[i].op = NW_CMD_SCENEPC;
            draws[i].view = 1;
        }
        CHECK(nw_pcworld_view(&frame) == 1);
        draws[5].view = 3; /* an object lit, last of all: its view, whatever the scene's */
        draws[5].pclight = 0;
        CHECK(nw_pcworld_view(&frame) == 3);
        draws[4].view = 0; /* and of two, the first drawn */
        draws[4].pclight = 0;
        CHECK(nw_pcworld_view(&frame) == 0);
        frame.ncmds = 0;
        CHECK(nw_pcworld_view(&frame) == UINT32_MAX);
    }
    check_pcvolume();
    check_sun(SUNNY, SHADOW_DIR);
    check_skypc(GOOD, SKY_GAME, TONED, POST, SUNNY, POST_OFF);
    /* An object takes the level's lights in the world, with its fade, and the block's own choice beside them for
       where the grid does not reach; a file that wrote points keeps the object to that choice. */
    {
        struct Nearest_Light_s nl;
        NwPcLights b;
        struct nuvec_s lamp = { 5.0f, 0.0f, 0.0f };
        memset(&nl, 0, sizeof(nl));
        CHECK(lgt_p4_load(SUNNY) && !nw_lightpc_level()->chosen && nw_lightpc_level()->points == 8);
        nw_lightpc_eval_reset();
        nw_lightpc_get(&lamp, &nl, 1);
        CHECK(nw_lightpc_block(&nl, 0.5f, &b) && b.world[0] == 1.0f && b.world[1] == 0.5f && b.points == 1);
        CHECK(nw_lightpc_at((const float[3]){ 5.0f, 0.0f, 0.0f }, &b) && b.world[0] == 1.0f && b.world[1] == 1.0f);
        /* Many objects, as the game lights them: all asked first, all drawn after. Each has its own lights, those
           of its place (under the lamp or out of its reach), however many there are in the frame and however many
           have come and gone before; and one that is there all along keeps its smoothing through it. */
        {
            enum { CROWD = 1500, FIRST = 600 };
            static struct Nearest_Light_s crowd[CROWD], steady;
            const struct nuvec_s out = { 5.0f, 0.0f, 4.5f }; /* past the lamp's reach, less than a jump away */
            NwPcLights under, away, got;
            CHECK(nw_lightpc_at((const float[3]){ 5.0f, 0.0f, 0.0f }, &under) && under.points == 1);
            CHECK(nw_lightpc_at((const float[3]){ 5.0f, 0.0f, 4.5f }, &away) && away.points == 0);
            nw_lightpc_eval_reset();
            int wrong = 0;
            nw_lightpc_get(&lamp, &steady, 10);
            for (int i = 0; i < FIRST; i++) {
                nw_lightpc_get(i & 1 ? &lamp : &out, &crowd[i], 10);
            }
            for (int i = 0; i < FIRST; i++) {
                wrong += !nw_lightpc_block(&crowd[i], 1.0f, &got) || memcmp(&got, i & 1 ? &under : &away, sizeof(got));
            }
            CHECK(wrong == 0);
            /* Long after, as many again and half as many more: the first lot has left the table to them. */
            nw_lightpc_get(&lamp, &steady, 400);
            for (int i = FIRST; i < CROWD; i++) {
                nw_lightpc_get(i & 1 ? &lamp : &out, &crowd[i], 400);
            }
            for (int i = FIRST; i < CROWD; i++) {
                wrong += !nw_lightpc_block(&crowd[i], 1.0f, &got) || memcmp(&got, i & 1 ? &under : &away, sizeof(got));
            }
            CHECK(wrong == 0);
            /* The one lit in every frame steps out of the lamp's light: the lamp fades on it, it does not snap. */
            nw_lightpc_get(&out, &steady, 401);
            CHECK(nw_lightpc_block(&steady, 1.0f, &got) && got.points == 1 && got.point[0][1][0] > 0.5f &&
                  got.point[0][1][0] < under.point[0][1][0]);
            /* And one of the first lot, back after its state was given away, is lit afresh for where it is. */
            nw_lightpc_get(&out, &crowd[1], 401);
            CHECK(nw_lightpc_block(&crowd[1], 1.0f, &got) && !memcmp(&got, &away, sizeof(got)));
        }
        CHECK(lgt_p4_load(CAPPED) && nw_lightpc_level()->chosen && nw_lightpc_level()->points == 0);
        nw_lightpc_eval_reset();
        nw_lightpc_get(&lamp, &nl, 1);
        CHECK(nw_lightpc_block(&nl, 0.5f, &b) && b.world[0] == 0.0f && b.points == 0);
    }
    nw_lightpc_reset();
    for (int k = 0; k < BAD + (int)SDL_arraysize(lgt_p4_bad) + 8; k++) {
        lgt_p4_remove(dir, k);
    }
    SDL_RemovePath(dir);
    printf("lgt phase 4 and 5: %u bad fixtures refused, live factors, spot, shadowed points, world grid, objects in the world's lights, "
           "tone words and volume checked\n",
           (unsigned)SDL_arraysize(lgt_p4_bad) + 1);
}

static int retail_main(int argc, char **argv)
{
    (void)argc, (void)argv;
    if (!mode->level) {
        NuFileInitEx(1, 1);
        check_lgt_levels();
        check_lgt_phase4();
        return 0;
    }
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
        fprintf(stderr, "usage: test_edunits edobj|edanim|edgra|edptl|edlgt\n");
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
    if (mode->level == edptl_level) {
        ptl_overlay = getenv("NUWORLD_PTLPC_TEST_OVERLAY");
        if (ptl_overlay && !nw_vfs_overlay(&retail_vfs, ptl_overlay, NULL, NULL)) {
            fprintf(stderr, "PTL test overlay: %s\n", SDL_GetError());
            SDL_free(elf);
            return 1;
        }
        if (ptl_overlay) {
            /* The PC files are converted from the files as the default revision reads them. */
            retail_vfs.manifest = &nw_disc_manifest;
            retail_vfs.canon = &nw_canon_table;
        }
    }
    if (!mode->level) {
        lgt_overlay = getenv("NUWORLD_LIGHTPC_TEST_OVERLAY");
        if (lgt_overlay && !nw_vfs_overlay(&retail_vfs, lgt_overlay, NULL, NULL)) {
            fprintf(stderr, "LGT test overlay: %s\n", SDL_GetError());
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
    if (!mode->level) {
        CHECK(state == NW_GAME_RETURNED);
        printf("TOTAL files=%u lights=%u", lgt_files, lgt_lights);
        if (lgt_overlay) {
            printf(" pc_same=%u getlights_samples=%u", lgt_same, lgt_samples);
        }
        printf(" pcmode_levels=%u pcmode_samples=%u pcmode_points=%u pcmode_converged=%u/%u pcmode_bad=%u"
               " pcmode_file_same=%u pcmode_max_ambient_step=%.4f\n", lgt_pc_levels, lgt_pc_samples, lgt_pc_points,
               lgt_pc_converged, lgt_pc_levels * LGT_PC_TARGETS * (lgt_overlay ? 2u : 1u), lgt_pc_bad, lgt_pc_same,
               lgt_pc_step);
        CHECK(!lgt_overlay || lgt_same == lgt_files);
        CHECK(lgt_pc_levels == lgt_files && lgt_pc_bad == 0 && lgt_pc_same == lgt_files);
        CHECK(lgt_pc_step < 0.1f); /* smoothed: no jump of light from one frame to the next */
        if (!retail_vfs.canon) {
            CHECK(lgt_files == 37 && lgt_lights == 931);
        }
        return failures ? 1 : 0;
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
            puts("OBJ native fixture: 65 objects by special and node name, reordered scene, contact 0, long path and shared terrain pose");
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
    } else if (mode->level == edptl_level && ptl_overlay) {
        printf("PTLPC levels=%u same=%u effects=%u samples=%u emitters=%u\n", ptl_levels, ptl_same, ptl_types,
               ptl_samples, ptl_emitters);
        CHECK(ptl_levels == census.files && ptl_same == ptl_levels);
    } else if (mode->level == edptl_level) {
        /* No file is older than version 4, which reads a table of PS2 pointers. */
        CHECK(census.files == 39 && census.entries == 596 && c[0] == 3106 && c[1] == 2890 && c[2] == 2890);
        CHECK(c[3] == 2890 && v[10] == 2 && v[11] == 2 && v[13] == 6 && v[15] == 29);
    }
    return failures ? 1 : 0;
}
