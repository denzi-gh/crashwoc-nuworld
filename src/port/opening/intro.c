/* The enhanced title and the intro share the station GSC. Park the intro's inactive
   shots while loading the title, then change ownership between updates of the scene list. */
#include "port/opening/internal.h"
#include "port/opening/logos.h"
#include "port/cutpc/cutpc.h"
#include "port/gcutpc/nugcutpc_player.h"
#include "game/cut.h"

extern struct csc_s *CutChar;
extern struct csccache_s ghg_insts[];
extern struct scenecache_s scene_insts[];
extern s32 ghg_inst_count, scene_inst_count, gamesfx_channel, set_cutscenecammtx;
s32 NuSoundKeyStatus(unsigned channel);
void instNuGCutSceneUpdate__retail(struct instNUGCUTSCENE_s *scene, int paused);
int sceGsSyncV(int mode);
void NuSoundUpdate(void);
extern s32 cut_on;
extern int nw_hz; /* the game's ticks a second: 50 or 60 (src/port/hz.c) */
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
/* Movie 1 as the PC player reads it: the station shot (clip, config) and the TXTs of the shots after it, all
   owned by movie. The player keeps the intro's clock and decides when a shot ends, which comes next and when its
   voice plays; the game's cut instances only draw each shot at the player's time. */
static NUGCUTPCMOVIEDEF_s *movie;
static instNUGCUTPCMOVIE_s *player;
static const NUGCUTPCSCENE_s *clip;
static const NUGCUTPCCONFIG_s *config;
static const NUGCUTPCCONFIG_s *following[SLOTS];
static char following_cuts[SLOTS][256];
static bool ready, playing, sound_requested;
/* The station's cut instance has nothing to play: a duration for the game's cut system. Its camera and objects
   are sampled from the NXG CUT at the player's time (nw_opening_sample_intro). */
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
    discard_parked();
    nw_cutpc_release_group("intro");
    instNuGCutPCMovieDestroy(player);
    player = NULL;
    NuGCutPCMovieFree(movie);
    movie = NULL;
    SDL_zeroa(following);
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
    nw_cutpc_signals_restore();
    nw_cutpc_lens_restore();
    CloseCutMovie__retail(all);
    nw_cutpc_release_group("movie"); /* the NXG cuts played beside their .cut (port/gcutscn.c) */
    nw_logos_close();
    release_intro();
    nw_op.station = -1;
    if (nw_go.phase != NW_GO_HOLDING || next_cut_movie != 1) nw_go.phase = NW_GO_NONE;
    nw_intro.on = false;
}

extern s32 Paused;

static bool load_files(void)
{
    const NwTexAnimIO *io = &nw_opening_io;
    NwTexAnimFile file;
    const char *index = "levels/b/movies.txt";
    NUGCUTPCERROR_s error = {0};
    if (!io->read(io->context, index, &file)) return false;
    NUGCUTPCMOVIES_s *movies = NuGCutPCMoviesRead(file.bytes, file.size, index, &error);
    io->release(io->context, &file);
    movie = movies ? NuGCutPCMovieOpen(movies, 1, &nw_opening_movie_files, &error) : NULL;
    NuGCutPCMoviesFree(movies);
    const NUGCUTPCSHOT_s *station = NuGCutPCMovieShot(movie, 0);
    if (!station || SDL_snprintf(clip_path, sizeof(clip_path), "%s_nxg.cut", station->base) >= (int)sizeof(clip_path)) {
        SDL_Log("opening: movie 1: %s", movie ? "path too long" : error.text);
        return false;
    }
    clip = station->scene;
    config = station->config;
    for (uint32_t i = 1; i < SLOTS && i < NuGCutPCMovieShotCount(movie); i++)
        following[i] = NuGCutPCMovieShot(movie, i)->config;
    station_frame = nw_cutpc_events(clip_path, config);
    nw_cutpc_set_unlisted(nw_nxg_intro_station); /* the station plays on the resident scene, not as an NXG CUT shot */
    return NuGCutPCCameraShown(clip, 1) >= 0;
}

static void shot_nxg_path(const char *cut, char *path, size_t size)
{
    SDL_snprintf(path, size, "%.*s_nxg.cut", (int)SDL_strlen(cut) - 4, cut);
}

/* Only the descriptors owned by the intro may substitute a native shot here. */
struct NUGCUTSCENE_s *nw_intro_shot_definition(char **name)
{
    for (int i = 1; i < SLOTS && following[i]; i++) {
        if (*name != following_cuts[i]) continue;
        char path[sizeof following_cuts[i]];
        shot_nxg_path(*name, path, sizeof(path));
        struct NUGCUTSCENE_s *def = nw_cutpc_load(path, cast, "intro", "intro", following[i],
                                                 NuGCutPCMovieShot(movie, i)->scene);
        if (!def) {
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
    const NUGCUTPCCONFIG_s *previous = config;
    for (int i = 1; i < SLOTS; i++) {
        const char *base = previous->next_cut_scene;
        char txt[256];
        if (!base || SDL_snprintf(txt, sizeof(txt), "%s.txt", base) >= (int)sizeof(txt) ||
            SDL_strlen(base) + 4 < 16) return false; /* legacy instance name is the trailing 16 bytes */
        SDL_snprintf(following_cuts[i], sizeof(following_cuts[i]), "%s.cut", base);
        const NUGCUTPCCONFIG_s *shot = following[i]; /* the movie followed the same next_cut_scene */
        if (!shot || shot->scene_count != 1 || shot->sfx_count > 1 || !isfinite(shot->fpsec) || shot->fpsec <= 0) return false;
        if (shot->sfx_count && (!shot->sfx->per_language || shot->sfx->id < 0 || shot->sfx->id > INT32_MAX - 1024))
            return false;
        shots[i] = (struct cutscenedesc_s){ (char *)shot->scenes[0].path, following_cuts[i],
            shot->sfx_count ? shot->sfx->id : -1, shot->render_group };
        if (NuFileSize(shots[i].gscname) <= 0) return false;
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
        config->sfx_count > 1 || !isfinite(config->fpsec) || config->fpsec <= 0) return false;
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
    SDL_Log("opening: prepared %s and %d shots on the resident station", clip_path, count + 1);
}

bool nw_intro_ready(void) { return ready; }

/* The player's host. What the game's cut chain did at the end of a shot (instNuGCutSceneUpdate's chain, then
   CutSceneNextFunction and CutSceneEndFunction), now when the player says so, in the same update. */

/* Shot from the player's time on: the previous one ends, this one starts, already started, and is brought up to its
   time as a paused update does; the game draws it from now on. */
static void intro_shot_start(void *context, uint32_t shot)
{
    (void)context;
    if (shot == 0 || !playing) return; /* the station starts with the movie (StartCutMovie) */
    if (fadeval != 0) fade_rate = nw_hz == 60 ? -8 : -10; /* CutSceneNextFunction's -NW_HZ(10, 8) */
    struct instNUGCUTSCENE_s *old = CutInst[shot - 1];
    instNuGCutSceneEnd(old);
    struct instNUGCUTSCENE_s *next = shot < SLOTS ? CutInst[shot] : NULL;
    if (!next) { /* a shot the movie has and the game could not load: the movie ends there */
        cut_on = 0;
        return;
    }
    cutworldix = (s32)shot;
    instNuGCutSceneStart(next);
    next->time = instNuGCutPCMovieTime(player);
    next->speed = 0;
    next->flags |= NUGCUTSCENE_STARTED | NUGCUTSCENE_UPDATED;
    instNuGCutSceneUpdate__retail(next, 1);
}

/* The end of a shot. Before the next shows, as CutSceneNextFunction does it: the next shot becomes the one the game
   draws and, when it has a voice of its own, the stream playing is stopped and waited for (vblanks pass here). */
static void intro_shot_end(void *context, uint32_t shot, NuGCutPCOnEnd how)
{
    (void)context;
    if (how == NUGCUTPC_END_MOVIE) {
        cut_on = 0;
        return;
    }
    const NUGCUTPCSHOT_s *next = NuGCutPCMovieShot(movie, shot + 1);
    if (!playing || !next || shot + 1 >= SLOTS || !CutInst[shot + 1]) return;
    cutworldix = (s32)(shot + 1);
    if (!next->config->sfx_count) return; /* no voice of its own */
    NuSoundStopStream(4);
    do {
        NuSoundUpdate();
        if (NuSoundKeyStatus(4) == 1) sceGsSyncV(0);
    } while (NuSoundKeyStatus(4) == 1);
}

/* A shot's voice on stream 4, in the game's language (the stream before it already stopped: intro_shot_end). */
static void intro_sound(void *context, uint32_t shot, const NUGCUTPCSFX_s *sfx)
{
    (void)context;
    (void)shot;
    gamesfx_channel = 4;
    GameSfx(sfx->id + (sfx->per_language ? Game.language * 4 : 0), NULL);
}

static bool intro_audio_started(void *context, uint32_t shot)
{
    (void)context;
    (void)shot;
    return NuSoundKeyStatus(4) == 1;
}

static const NUGCUTPCPLAYHOST_s intro_host = {
    .shot_start = intro_shot_start,
    .shot_end = intro_shot_end,
    .sound = intro_sound,
    .audio_started = intro_audio_started,
};

void nw_opening_commit_intro(void)
{
    if (nw_go.phase != NW_GO_READY || !ready || cutmovie != 0) return;
    if (!sound_requested) {
        for (int i = 0; i < 5; i++) NuSoundStopStream(i);
        player = instNuGCutPCMovieCreate(movie, &intro_host);
        if (!player) return;
        instNuGCutPCMovieStart(player); /* the voice */
        sound_requested = true;
    }
    /* While the voice starts, STATIONT keeps turning in the title's normal update. */
    if (instNuGCutPCMovieHeld(player) && !intro_audio_started(NULL, 0)) return;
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
    for (int i = 0; i < SLOTS; i++) { /* the player chains the shots */
        if (!CutInst[i]) continue;
        CutInst[i]->chain = NULL;
        instNuGCutSceneSetEndCallback(CutInst[i], NULL);
    }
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

void nw_intro_apply_rate(void)
{
    if (playing && cutmovie == 1 && cutworldix >= 0 && cutworldix < SLOTS) {
        /* The player keeps the intro's clock, at SetCutMovieRate's speed; it may end the shot and start the next
           here (intro_shot_start). The game's instance of the shot now shown only follows its time. */
        if (!Paused) instNuGCutPCMovieUpdate(player, CutInst[cutworldix]->speed);
        struct instNUGCUTSCENE_s *shown = CutInst[cutworldix];
        if (shown && cut_on) {
            if (!(shown->flags & NUGCUTSCENE_UPDATED)) shown->time = instNuGCutPCMovieTime(player);
            shown->speed = 0;
        }
    }
}

const NUGCUTPCSCENE_s *nw_nxg_intro_station(const struct instNUGCUTSCENE_s *scene, float **frame,
                                            const NUGCUTPCCONFIG_s **txt)
{
    if (!playing || cutmovie != 1 || cutworldix != 0 || scene != CutInst[0]) return NULL;
    *frame = station_frame;
    *txt = config;
    return clip;
}

void nw_opening_sample_intro(struct instNUGCUTSCENE_s *scene, int paused)
{
    (void)paused;
    if (!playing || cutmovie != 1 || cutworldix != 0 || scene != CutInst[0]) return;
    float time = instNuGCutPCMovieTime(player);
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
