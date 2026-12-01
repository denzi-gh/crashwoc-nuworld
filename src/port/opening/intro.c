/* The enhanced title and the intro share the station GSC. Park the intro's inactive
   shots while loading the title, then change ownership between updates of the scene list. */
#include "port/opening/internal.h"
#include "port/opening/logos.h"
#include "port/gcutpc/nugcutpc_config.h"
#include "game/cut.h"

extern struct csc_s *CutChar;
extern struct csccache_s ghg_insts[];
extern struct scenecache_s scene_insts[];
extern s32 ghg_inst_count, scene_inst_count, gamesfx_channel, set_cutscenecammtx;
s32 NuSoundKeyStatus(unsigned channel);
void CutSceneEndFunction(struct instNUGCUTSCENE_s *instance);
void CutSceneNextFunction(struct instNUGCUTSCENE_s *instance);
extern struct game_s Game;
s32 LoadCutComponents(struct cutscenedesc_s *shots, struct csc_s *cast);
s32 NuSoundStopStream(s32 channel);
void GameSfx(s32 sound, struct nuvec_s *position);
void *NuDatOpen(char *name, char **memory, s32 *used);
struct nudathdr_s;
void NuDatSet(struct nudathdr_s *archive);
void NuDatClose(struct nudathdr_s *archive);
void edppDestroyAllParticles(void);

enum { SLOTS = 32 }; /* game/cut.c's shot and asset cache capacities */
typedef struct ShotSlots {
    struct nugscn_s *world[SLOTS];
    struct NUGCUTSCENE_s *def[SLOTS];
    struct instNUGCUTSCENE_s *inst[SLOTS];
    s32 audio[SLOTS], group[SLOTS];
} ShotSlots;

static ShotSlots parked;
static struct csc_s cast[SLOTS + 1];
static NUGCUTPCSCENE_s *clip;
static NUGCUTPCCONFIG_s *config;
static NUGCUTPCCONFIG_s *following[SLOTS];
static char following_cuts[SLOTS][256];
static bool ready, playing, sound_requested;
static int pending_shot;
static Uint64 previous_tick;
static Uint64 worst_load_frame;
static bool loaded_last_tick;
/* A clock and an end callback for the existing movie chain. The geometry and camera
   of this shot are evaluated entirely by the PC player. */
static struct NUGCUTSCENE_s timeline;
typedef struct StationRigid {
    struct nuinstance_s *target;
    struct numtx_s inverse_start, carry, last_title;
} StationRigid;
static StationRigid *rigids;
static struct numtx_s camera_offset;
static char clip_path[256];
static float *station_frame; /* the station shot's cut.NAME.frame signal */

static void swap_shots(ShotSlots *slots)
{
    for (unsigned i = 0; i < SLOTS; i++) {
#define EXCHANGE(type, live, field) do { type t = live[i]; live[i] = slots->field[i]; slots->field[i] = t; } while (0)
        EXCHANGE(struct nugscn_s *, world_scene, world);
        EXCHANGE(struct NUGCUTSCENE_s *, CutScene, def);
        EXCHANGE(struct instNUGCUTSCENE_s *, CutInst, inst);
        EXCHANGE(s32, CutAudio, audio);
        EXCHANGE(s32, cutdebgroups, group);
#undef EXCHANGE
    }
}

static void discard_parked(void)
{
    for (unsigned i = 0; i < SLOTS; i++)
        if (parked.inst[i]) instNuGCutSceneDestroy(parked.inst[i]);
    SDL_zero(parked);
}

static void release_intro(void)
{
    pending_shot = 0;
    previous_tick = 0;
    worst_load_frame = 0;
    loaded_last_tick = false;
    discard_parked();
    nw_csp_release_intro_shots();
    NuGCutPCSceneFree(clip);
    NuGCutPCConfigFree(config);
    for (int i = 1; i < SLOTS; i++) {
        NuGCutPCConfigFree(following[i]);
        following[i] = NULL;
    }
    clip = NULL;
    config = NULL;
    station_frame = NULL;
    SDL_free(rigids);
    rigids = NULL;
    playing = ready = sound_requested = false;
}

void CloseCutMovie(s32 all)
{
    if (cutmovie == 0 && nw_go.phase == NW_GO_HOLDING) nw_opening_keep_station();
    nw_csp_signals_restore();
    nw_csp_lens_restore();
    CloseCutMovie__retail(all);
    nw_logos_close();
    release_intro();
    nw_op.station = -1;
    if (nw_go.phase != NW_GO_HOLDING || next_cut_movie != 1) nw_go.phase = NW_GO_NONE;
    nw_intro.on = false;
}

static bool load_files(void)
{
    const NwTexAnimIO *io = &nw_opening_io;
    NwTexAnimFile file;
    const char *index = "levels/b/movies.txt";
    NUGCUTPCERROR_s error = {0};
    if (!io->read(io->context, index, &file)) return false;
    NUGCUTPCMOVIES_s *movies = NuGCutPCMoviesRead(file.bytes, file.size, index, &error);
    io->release(io->context, &file);
    const char *base = movies ? NuGCutPCMovieCut(movies, 1) : NULL;
    char txt[256];
    bool fits = base && SDL_snprintf(clip_path, sizeof(clip_path), "%s.csp", base) < (int)sizeof(clip_path);
    if (fits) {
        SDL_snprintf(txt, sizeof(txt), "%s.txt", base);
    }
    NuGCutPCMoviesFree(movies);
    if (!fits || !io->read(io->context, clip_path, &file)) return false;
    clip = NuGCutPCSceneLoad(file.bytes, file.size, &error);
    io->release(io->context, &file);
    if (clip && io->read(io->context, txt, &file)) {
        config = NuGCutPCConfigure(file.bytes, file.size, txt, &error);
        io->release(io->context, &file);
    }
    if (!config) SDL_Log("opening: %s: %s", clip_path, error.text);
    else {
        extern f32 NuTrigTable[65536];
        station_frame = nw_csp_events(clip_path, config);
        NuGCutPCSceneAngleTable(clip, config->engine_angles ? NuTrigTable : NULL);
    }
    return config && NuGCutPCCameraShown(clip, 1) >= 0;
}

static void shot_csp_path(const char *cut, char *path, size_t size)
{
    SDL_snprintf(path, size, "%.*s.csp", (int)SDL_strlen(cut) - 4, cut);
}

/* Only the descriptors owned by the intro may substitute a native shot here. */
struct NUGCUTSCENE_s *nw_intro_shot_definition(char **name)
{
    for (int i = 1; i < SLOTS && following[i]; i++) {
        if (*name != following_cuts[i]) continue;
        char path[sizeof following_cuts[i]];
        shot_csp_path(*name, path, sizeof(path));
        struct NUGCUTSCENE_s *def = nw_csp_load_intro_shot(path, cast, following[i]);
        if (!def && NuFileSize(*name) <= 0) {
            SDL_Log("opening: no playable definition for %s", path);
            *name = NULL;
        }
        return def;
    }
    return NULL;
}

/* Each sidecar selects its scene, render group, stream and successor. */
static bool read_following(struct cutscenedesc_s *shots)
{
    const NwTexAnimIO *io = &nw_opening_io;
    const NUGCUTPCCONFIG_s *previous = config;
    for (int i = 1; i < SLOTS; i++) {
        const char *base = previous->next_cut_scene;
        char txt[256];
        if (!base || SDL_snprintf(txt, sizeof(txt), "%s.txt", base) >= (int)sizeof(txt) ||
            SDL_strlen(base) + 4 < 16) return false; /* legacy instance name is the trailing 16 bytes */
        SDL_snprintf(following_cuts[i], sizeof(following_cuts[i]), "%s.cut", base);
        for (int j = 1; j < i; j++)
            if (!SDL_strcasecmp(following_cuts[j], following_cuts[i])) return false;
        NwTexAnimFile file;
        if (!io->read(io->context, txt, &file)) return false;
        NUGCUTPCERROR_s error = {0};
        NUGCUTPCCONFIG_s *shot = NuGCutPCConfigure(file.bytes, file.size, txt, &error);
        io->release(io->context, &file);
        following[i] = shot;
        if (!shot || shot->scene_count != 1 || shot->sfx_count > 1 || !isfinite(shot->fpsec) || shot->fpsec <= 0) return false;
        if (shot->sfx_count && (!shot->sfx->per_language || !isnan(shot->sfx->frame) ||
            !isnan(shot->sfx->pos[0]) || shot->sfx->id < 0 || shot->sfx->id > INT32_MAX - 1024)) return false;
        shots[i] = (struct cutscenedesc_s){ (char *)shot->scenes[0].path, following_cuts[i],
            shot->sfx_count ? shot->sfx->id : -1, shot->render_group };
        if (NuFileSize(shots[i].gscname) <= 0) return false;
        if (NuFileSize(shots[i].cutname) <= 0) {
            char path[sizeof following_cuts[i]];
            shot_csp_path(shots[i].cutname, path, sizeof(path));
            if (!io->read(io->context, path, &file)) return false;
            io->release(io->context, &file);
        }
        if (shot->on_end == NUGCUTPC_END_MOVIE)
            return !shot->next_cut_scene && scene_inst_count + i <= SLOTS;
        if (shot->on_end != NUGCUTPC_END_NEXT) return false;
        previous = shot;
    }
    return false;
}

static bool prepare_resources(struct cutscenedesc_s *shots)
{
    if (config->scene_count != 1 || config->on_end != NUGCUTPC_END_NEXT ||
        !config->character_count || config->character_count > SLOTS ||
        config->sfx_count > 1 || !isfinite(config->fpsec) || config->fpsec <= 0 ||
        (config->sfx_count && (!isnan(config->sfx[0].frame) || !isnan(config->sfx[0].pos[0])))) return false;
    char *shared = NULL;
    for (int i = 0; i < scene_inst_count; i++) {
        if (scene_insts[i].scene == nw_op.station_scene &&
            !SDL_strcasecmp(nw_opening_data(scene_insts[i].path), config->scenes[0].path)) shared = scene_insts[i].path;
    }
    if (!shared || NuGCutPCCharacterCount(clip) || NuGCutPCLocatorCount(clip)) return false;
    if (config->sfx_count && (config->sfx[0].id < 0 || config->sfx[0].id > INT32_MAX - 1024)) return false;
    uint32_t count = NuGCutPCRigidCount(clip);
    rigids = SDL_calloc(count, sizeof(*rigids));
    if (count && !rigids) return false;
    for (uint32_t j = 0; j < count; j++) {
        const char *name = NuGCutPCRigidName(clip, j);
        struct nuhspecial_s special;
        if (!name || !NuSpecialFind(nw_op.station_scene, &special, (char *)name) ||
            !special.special || !special.special->instance) return false;
        rigids[j].target = special.special->instance;
        NUGCUTPCMTX_s first;
        NuGCutPCRigidMatrix(clip, j, 1, &first);
        struct numtx_s m;
        SDL_memcpy(&m, first.m, sizeof(m));
        nw_affine_inverse(&rigids[j].inverse_start, &m);
    }
    unsigned models = ghg_inst_count;
    for (unsigned i = 0; i < config->character_count; i++) {
        const NUGCUTPCMODEL_s *model = &config->characters[i];
        bool cached = false;
        for (int j = 0; j < ghg_inst_count; j++) cached |= !SDL_strcasecmp(model->path, ghg_insts[j].path);
        for (unsigned j = 0; j < i; j++) cached |= !SDL_strcasecmp(model->path, cast[j].path);
        if (!cached && (++models > SLOTS || NuFileSize((char *)model->path) <= 0)) return false;
        cast[i] = (struct csc_s){NULL, (char *)model->path, (char *)model->name};
    }
    cast[config->character_count] = (struct csc_s){0};
    shots[0].debgroup = config->render_group;
    return read_following(shots);
}

void nw_intro_prepare(void)
{
    struct cutscenedesc_s shots[SLOTS + 1] = {0};
    if (!load_files() || !prepare_resources(shots)) {
        release_intro();
        return;
    }
    /* Bind the intro programs before the scenes. Store their bytecode for the lifetime of this movie. */
    struct nudathdr_s *archive = NuDatOpen("ats.dat", NULL, NULL);
    NuDatSet(archive);
    for (unsigned i = 0; i < config->ats_count; i++)
        NuTexAnimProgReadScript(&superbuffer_ptr, (char *)config->ats[i]);
    NuDatSet(NULL);
    if (archive) NuDatClose(archive);
    struct csc_s *title_cast = CutChar;
    swap_shots(&parked);
    const char *mode = SDL_getenv("NUWORLD_INTRO_PROGRESSIVE");
    if (mode && !SDL_strcmp(mode, "1") && shots[2].cutname) {
        shots[2] = (struct cutscenedesc_s){0};
        pending_shot = 2;
    }
    int count = LoadCutComponents(shots + 1, cast);
    swap_shots(&parked);
    CutChar = title_cast;
    /* The shared GHG cache now borrows the cast paths until CloseCutMovie. */
    if (count < 1 || count >= SLOTS) { discard_parked(); return; }
    for (int i = count; i > 0; i--) {
        parked.inst[i] = parked.inst[i - 1];
        parked.def[i] = parked.def[i - 1];
        parked.world[i] = parked.world[i - 1];
        parked.group[i] = parked.group[i - 1];
        parked.audio[i] = parked.audio[i - 1];
    }
    timeline = (struct NUGCUTSCENE_s){ .duration = NuGCutPCSceneDuration(clip) };
    parked.inst[0] = instNuGCutSceneCreate(&timeline, NULL, NULL, "station", &superbuffer_ptr);
    parked.def[0] = &timeline;
    parked.world[0] = nw_op.station_scene;
    parked.group[0] = shots[0].debgroup;
    parked.audio[0] = -1;
    ready = true;
    for (int i = 0; i <= count; i++) ready = ready && parked.inst[i] && parked.world[i];
    if (!ready) { discard_parked(); return; }
    parked.inst[0]->chain = parked.inst[1];
    instNuGCutSceneSetEndCallback(parked.inst[0], CutSceneNextFunction);
    SDL_Log("opening: prepared %s and %d shots on the resident station", clip_path, count + 1);
}

bool nw_intro_ready(void) { return ready; }

void nw_opening_commit_intro(void)
{
    if (nw_go.phase != NW_GO_READY || !ready || cutmovie != 0) return;
    if (!sound_requested) {
        for (int i = 0; i < 5; i++) NuSoundStopStream(i);
        if (config->sfx_count) {
            const NUGCUTPCSFX_s *sfx = config->sfx;
            gamesfx_channel = 4;
            GameSfx(sfx->id + (sfx->per_language ? Game.language * 4 : 0), NULL);
        }
        sound_requested = true;
    }
    /* While the voice starts, STATIONT keeps turning in the title's normal update. */
    if (config->holdaudio && config->sfx_count && NuSoundKeyStatus(4) != 1) return;
    for (uint32_t i = 0; i < NuGCutPCRigidCount(clip); i++) {
        rigids[i].last_title = rigids[i].target->mtx;
        nw_mul(&rigids[i].carry, &rigids[i].inverse_start, &rigids[i].last_title);
    }
    NUGCUTPCMTX_s first;
    NuGCutPCCameraMatrix(clip, (uint32_t)NuGCutPCCameraShown(clip, 1), 1, &first);
    struct numtx_s m, inv;
    SDL_memcpy(&m, first.m, sizeof(m));
    nw_inverse_rigid(&inv, &m);
    nw_mul(&camera_offset, &inv, &nw_op.real);
    swap_shots(&parked);
    discard_parked();
    nw_logos_release_clip();
    CutChar = cast;
    cutmovie = 1;
    next_cut_movie = -1;
    cutworldix = 0;
    nw_go.phase = NW_GO_NONE;
    ready = false;
    playing = nw_intro.on = true;
    nw_intro.frames = -1;
    nw_op.station = -1;
    nw_op.logos_scene = NULL;
    nw_op.film_mix = 1;
    nw_opening_looks_off();
    edppDestroyAllParticles();
    StartCutMovie(); /* parked.audio[0] is silent because the intro's voice is already playing */
    if (config->sfx_count) CutAudio[0] = config->sfx[0].id;
    fade_rate = fadeval = 0;
    SDL_Log("opening: New Game started the resident intro");
}

/* Only the game thread can publish GSC materials, fix up the cast and link the
   instance into the scene list. Run between scene updates, ahead of its first use. */
static bool prepare_next_shot(int i, Uint64 *scene_ready)
{
    const NUGCUTPCCONFIG_s *shot = following[i];
    char *cut = following_cuts[i];
    char *path = (char *)shot->scenes[0].path;
    struct nugscn_s *world = NULL;
    for (int n = 0; n < scene_inst_count; n++) {
        if (!SDL_strcasecmp(path, scene_insts[n].path)) {
            world = scene_insts[n].scene;
            break;
        }
    }
    if (!world) {
        if (scene_inst_count >= SLOTS || NuFileSize(path) <= 0) return false;
        world = NuGScnRead(&superbuffer_ptr.charptr, superbuffer_end.charptr, path);
        if (!world) return false;
        scene_insts[scene_inst_count++] = (struct scenecache_s){path, world};
    }
    *scene_ready = SDL_GetTicksNS();
    struct NUGCUTSCENE_s *def = NuGCutSceneLoad(cut, &superbuffer_ptr, &superbuffer_end);
    if (!def) return false;
    NuGCutSceneFixUp(def, world, NULL);
    struct instNUGCUTSCENE_s *inst = instNuGCutSceneCreate(def, NULL, NULL,
        cut + (SDL_strlen(cut) - 16), &superbuffer_ptr);
    if (!inst) return false;
    inst->speed = 0.6f;
    instNuGCutSceneSetEndCallback(inst, CutSceneEndFunction);
    CutInst[i] = inst;
    CutScene[i] = def;
    world_scene[i] = world;
    CutAudio[i] = shot->sfx_count ? shot->sfx->id : -1;
    cutdebgroups[i] = shot->render_group;
    CutInst[i - 1]->chain = inst;
    instNuGCutSceneSetEndCallback(CutInst[i - 1], CutSceneNextFunction);
    return true;
}

static void advance_preload(void)
{
    if (!pending_shot && !loaded_last_tick) return;
    Uint64 now = SDL_GetTicksNS();
    if (loaded_last_tick) {
        Uint64 elapsed = now - previous_tick;
        if (elapsed > worst_load_frame) {
            worst_load_frame = elapsed;
            SDL_Log("opening: longest update interval containing a shot load %llu us",
                    (unsigned long long)(elapsed / 1000));
        }
        loaded_last_tick = false;
    }
    /* Leave the first presented frame and its audio handoff untouched. */
    if (!pending_shot || pending_shot > cutworldix + 2 || CutInst[cutworldix]->time <= 1) return;
    int i = pending_shot;
    previous_tick = now;
    loaded_last_tick = true;
    Uint64 scene_ready;
    if (!prepare_next_shot(i, &scene_ready)) {
        SDL_Log("opening: could not prepare %s, ending after the last ready shot", following_cuts[i]);
        pending_shot = 0;
        return;
    }
    SDL_Log("opening: prepared shot %d %s in %llu us (scene %llu us)", i, following_cuts[i],
            (unsigned long long)((SDL_GetTicksNS() - now) / 1000),
            (unsigned long long)((scene_ready - now) / 1000));
    pending_shot = i + 1 < SLOTS && following[i + 1] ? i + 1 : 0;
}

void nw_intro_apply_rate(void)
{
    if (playing && cutmovie == 1 && cutworldix >= 0 && cutworldix < SLOTS) {
        advance_preload();
        const NUGCUTPCCONFIG_s *shot = cutworldix ? following[cutworldix] : config;
        if (shot) CutInst[cutworldix]->speed *= shot->fpsec / 30.0f;
    }
}

const NUGCUTPCSCENE_s *nw_csp_intro_station(const struct instNUGCUTSCENE_s *scene, float **frame,
                                            const NUGCUTPCCONFIG_s **txt)
{
    if (!playing || cutmovie != 1 || cutworldix != 0 || scene != CutInst[0]) return NULL;
    *frame = station_frame;
    *txt = config;
    return clip;
}

void nw_opening_sample_intro(struct instNUGCUTSCENE_s *scene)
{
    if (!playing || cutmovie != 1 || cutworldix != 0 || scene != CutInst[0]) return;
    float time = scene->time;
    int camera = NuGCutPCCameraShown(clip, time);
    NUGCUTPCMTX_s sample;
    struct numtx_s m;
    if (camera >= 0) {
        NuGCutPCCameraMatrix(clip, (uint32_t)camera, time, &sample);
        SDL_memcpy(&m, sample.m, sizeof(m));
        nw_mul(&cutscenecammtx, &m, &camera_offset);
        set_cutscenecammtx = 1;
    }
    for (uint32_t i = 0; i < NuGCutPCRigidCount(clip); i++) {
        struct nuinstance_s *target = rigids[i].target;
        if (NuGCutPCRigidVisible(clip, i, time)) target->flagword |= 1;
        else target->flagword &= ~1;
        if (time == 1) target->mtx = rigids[i].last_title;
        else {
            NuGCutPCRigidMatrix(clip, i, time, &sample);
            SDL_memcpy(&m, sample.m, sizeof(m));
            nw_mul(&target->mtx, &m, &rigids[i].carry);
        }
    }
    nw_texanim_scene_cut(scene);
    nw_opening_intro_frame();
}
