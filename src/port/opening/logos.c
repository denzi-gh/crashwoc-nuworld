#include <math.h>

#include "game/cut.h"
#include "port/opening/internal.h"
#include "port/gcutpc/nugcutpc_player.h"
#include "port/opening/logos.h"
#include "port/cutpc/cutpc.h"
#include "gameplay/gameplay.h"

/* The titles' NXG CUT shots (port/cutpc): the logos (title), the title after them and the station beside them, in the
   group "title"; the intro's are in "intro". */
static NwNxgShot *title;
static NUGCUTPCSCENE_s *title_clip; /* the logos' NXG CUT, as the PC player's movie read it */

static bool awaiting_cast;
/* Movie 0 as the PC player reads it: the logos (title, config), the title after them (next_config), the station
   beside both; the player keeps their clocks and says when the logos end, the title loops, the station goes round.
   The game's cut instances only draw each shot at the player's time. */
static NUGCUTPCMOVIEDEF_s *title_movie;
static instNUGCUTPCMOVIE_s *title_player;
static bool station_looped;
/* The speed the game gave the instance updating now: 0 for its update alone (the player moves it), then back, for
   what reads it after (the late revision's title texture animations wait while the shot drawn has speed 0). */
static struct instNUGCUTSCENE_s *speed_held;
static float held_speed;
static const NUGCUTPCCONFIG_s *config, *next_config; /* the title's TXT and the next shot's */
static bool title_loading;  /* LoadCutMovie(0) is loading the titles: their shots come from MOVIES.TXT */
static char *title_fallback; /* the game's own first title cut, played when the native title cannot be */
static struct csc_s cast[33];
static char clip_path[256], next_cut[256], beside_cut[256];
static char *next_fallback;

void nw_logos_release_clip(void)
{
    instNuGCutPCMovieDestroy(title_player);
    title_player = NULL;
    speed_held = NULL;
    nw_cutpc_signals_restore();
    nw_cutpc_lens_restore();
    nw_cutpc_release(title);
    title = NULL;
    title_clip = NULL;
    nw_cutpc_release_group("title");
    awaiting_cast = false;
    next_fallback = NULL;
}

static void shot_nxg_path(const char *cut, char *path, size_t size)
{
    SDL_snprintf(path, size, "%.*s_nxg.cut", (int)SDL_strlen(cut) - 4, cut);
}

void nw_logos_close(void)
{
    nw_logos_release_clip();
    nw_cutpc_close();
    /* The shared model and scene caches borrow paths from the TXTs until movie close. */
    NuGCutPCMovieFree(title_movie);
    title_movie = NULL;
    config = next_config = NULL;
}

static bool read_title(void)
{
    NwTexAnimFile file;
    NUGCUTPCERROR_s error = {0};
    const NwTexAnimIO *io = &nw_opening_io;
    const char *index = "levels/b/movies.txt";
    if (!io->read(io->context, index, &file)) return false;
    NUGCUTPCMOVIES_s *movies = NuGCutPCMoviesRead(file.bytes, file.size, index, &error);
    io->release(io->context, &file);
    NuGCutPCMovieFree(title_movie);
    title_movie = movies ? NuGCutPCMovieOpen(movies, 0, &nw_opening_movie_files, &error) : NULL;
    NuGCutPCMoviesFree(movies);
    const NUGCUTPCSHOT_s *logos = NuGCutPCMovieShot(title_movie, 0), *after = NuGCutPCMovieShot(title_movie, 1);
    if (!title_movie) SDL_Log("opening: movie 0: %s", error.text);
    if (!logos || !after || NuGCutPCMovieShotCount(title_movie) != 2 || logos->beside_count != 1 ||
        SDL_snprintf(clip_path, sizeof clip_path, "%s_nxg.cut", logos->base) >= (int)sizeof clip_path ||
        SDL_strlen(clip_path) < 16) return false;
    title_clip = logos->scene;
    config = logos->config;
    next_config = after->config;
    if ( config->scene_count != 1 || !config->character_count || config->character_count > 32 ||
        config->sfx_count > 1 || config->on_end != NUGCUTPC_END_TITLE_MENU || !config->next_cut_scene ||
        SDL_snprintf(next_cut, sizeof next_cut, "%s.cut", config->next_cut_scene) >= (int)sizeof next_cut ||
        SDL_strlen(next_cut) < 16 || NuFileSize((char *)config->scenes[0].path) <= 0)
        return false;
    if (config->beside_count != 1 || SDL_snprintf(beside_cut, sizeof beside_cut, "%s.cut", config->beside[0].cut)
        >= (int)sizeof beside_cut) return false;
    if (next_config->sfx_count > 1) return false;
    SDL_zero(cast);
    for (unsigned i = 0; i < config->character_count; i++) {
        const NUGCUTPCMODEL_s *model = &config->characters[i];
        if (NuFileSize((char *)model->path) <= 0) return false;
        cast[i] = (struct csc_s){NULL, (char *)model->path, (char *)model->name};
    }
    return true;
}

/* Only the descriptor supplied below resolves to this definition. Other shots use their own loaders. */
struct NUGCUTSCENE_s *nw_logos_definition(char **name)
{
    if (*name == next_cut && next_fallback) {
        char path[sizeof next_cut];
        shot_nxg_path(next_cut, path, sizeof(path));
        const NUGCUTPCSHOT_s *after = NuGCutPCMovieShot(title_movie, 1);
        struct NUGCUTSCENE_s *def = after ? nw_cutpc_load(path, cast, "title", "title", after->config, after->scene)
                                          : NULL;
        if (!def) *name = next_fallback; /* the game's own title cut */
        return def;
    }
    if (!awaiting_cast || *name != clip_path) return NULL;
    awaiting_cast = false;
    if (nw_cutpc_bind(title, cast)) {
        SDL_Log("opening: native title %s with %u GHG skeletons", clip_path, nw_cutpc_character_count(title));
        return nw_cutpc_definition(title);
    }
    nw_cutpc_release(title);
    title = NULL;
    SDL_Log("opening: incompatible GHG for %s, using the disk title", clip_path);
    *name = title_fallback;
    return NULL;
}


struct NUGCUTSCENE_s *nw_logos_beside_definition(const char *cut)
{
    char path[sizeof beside_cut];
    shot_nxg_path(cut, path, sizeof(path));
    const NUGCUTPCSHOT_s *logos = NuGCutPCMovieShot(title_movie, 0);
    const NUGCUTPCSHOT_s *station = logos && logos->beside_count ? logos->beside[0] : NULL;
    return station ? nw_cutpc_load(path, cast, "title", "title", station->config, station->scene) : NULL;
}

/* The player's host for the titles: what the game's cut chain did (instNuGCutSceneUpdate's chain and loop,
   CutSceneNextLogoFunction), now when the player says so, in the same update. */
void NewMenu(void *cursor, s32 a, s32 b, s32 c);
void GameMusic(s32 sfx, s32 i);
void instNuGCutSceneUpdate__retail(struct instNUGCUTSCENE_s *scene, int paused);
extern s32 logos_played;

/* The logos end: the title becomes the shot drawn, and the menu opens. */
static void title_shot_end(void *context, uint32_t shot, NuGCutPCOnEnd how)
{
    (void)context;
    if (shot + 1 >= NuGCutPCMovieShotCount(title_movie) || shot + 1 >= 32 || !CutInst[shot + 1]) return;
    cutworldix = (s32)(shot + 1);
    if (how == NUGCUTPC_END_TITLE_MENU) NewMenu(&Cursor, 0, 0, -1);
}

/* The logos' instance ends; the title's starts at the player's time, already started, brought up to it as a paused
   update does. */
static void title_shot_start(void *context, uint32_t shot)
{
    (void)context;
    if (shot == 0 || shot >= 32 || !CutInst[shot]) return;
    instNuGCutSceneEnd(CutInst[shot - 1]);
    struct instNUGCUTSCENE_s *next = CutInst[shot];
    instNuGCutSceneStart(next);
    next->time = instNuGCutPCMovieTime(title_player);
    next->flags |= NUGCUTSCENE_STARTED | NUGCUTSCENE_UPDATED;
    instNuGCutSceneUpdate__retail(next, 1);
}

/* The title went round: its instance starts again at the player's time. */
static void title_shot_loop(void *context, uint32_t shot)
{
    (void)context;
    struct instNUGCUTSCENE_s *inst = shot < 32 ? CutInst[shot] : NULL;
    if (!inst) return;
    instNuGCutSceneStart(inst);
    inst->time = instNuGCutPCMovieTime(title_player);
    inst->flags |= NUGCUTSCENE_STARTED;
}

static void title_beside_loop(void *context, uint32_t beside)
{
    (void)context;
    if (beside == 0) station_looped = true;
}

/* The title's music, unless it already plays: the logos seen (StartCutMovie) or skipped (nw_opening_skip). */
static void title_music(void *context, int32_t id)
{
    (void)context;
    if (!logos_played) GameMusic(id, 0);
}

/* The logos' sound and its wait stay StartCutMovie's: it plays them only when the logos play from the start. */
static const NUGCUTPCPLAYHOST_s title_host = {
    .shot_start = title_shot_start,
    .shot_end = title_shot_end,
    .music = title_music,
    .shot_loop = title_shot_loop,
    .beside_loop = title_beside_loop,
};

extern s32 cutmovie_hold, texanimbits, gamesfx_channel;
extern struct game_s Game;
void GameSfx(s32 sound, struct nuvec_s *position);
s32 NuSoundStopStream(s32 channel);

/* The logos' TXT's tex_anim lines (the texture animations' signals, texanimbits); resuming, each the other way. */
static void title_tex_anim(bool resuming)
{
    for (uint32_t i = 0; i < config->tex_anim_count; i++) {
        bool on = config->tex_anim[i].on != resuming;
        texanimbits = on ? texanimbits | config->tex_anim[i].bit : texanimbits & ~config->tex_anim[i].bit;
    }
}

/* StartCutMovie for the titles, as their TXTs say. Back at the title with the logos seen (logos_played), they
   resume resume_before_end seconds before their end with the title's music (the next shot's music line); else from
   their start with their sound (sfx), holding for it with holdaudio (UpdateCutMovie's cutmovie_hold). The player
   starts with them. False: not the PC titles, StartCutMovie's own. */
bool nw_logos_start_movie(void)
{
    if (cutmovie != 0 || !title || !title_movie || title_player || !CutInst[0] || !CutScene[0])
        return false;
    title_player = instNuGCutPCMovieCreate(title_movie, &title_host);
    if (!title_player) return false;
    struct instNUGCUTSCENE_s *logos = CutInst[0];
    cutmovie_hold = 0;
    instNuGCutSceneStart(logos);
    logos->chain = NULL; /* the player chains the titles */
    instNuGCutSceneSetEndCallback(logos, NULL);
    instNuGCutPCMovieStart(title_player); /* its sounds are this function's (title_host has none) */
    if (logos_played && !isnan(config->resume_before_end)) {
        if (next_config->music != NUGCUTPC_NOT_GIVEN) GameMusic(next_config->music, 0);
        logos->time = CutScene[0]->duration - config->resume_before_end * config->fpsec;
        title_tex_anim(true);
        instNuGCutPCMovieSeek(title_player, logos->time);
        return true;
    }
    title_tex_anim(false);
    for (uint32_t i = 0; !logos_played && i < config->sfx_count; i++) {
        const NUGCUTPCSFX_s *sfx = &config->sfx[i];
        NuSoundStopStream(4);
        gamesfx_channel = 4;
        GameSfx(sfx->id + (sfx->per_language ? Game.language * 4 : 0), NULL);
        if (config->holdaudio) cutmovie_hold = 1;
    }
    return true;
}

/* The game moved the logos to time (the skip): the player jumps there. */
void nw_logos_seek(float time)
{
    if (title_player && cutworldix == 0) instNuGCutPCMovieSeek(title_player, time);
}

/* Before the shot drawn updates, at the speed the game gave it (SetCutMovieRate's, 0 while the logos wait for their
   sound): one update of the player, which may end the logos and start the title here (title_shot_start); then the
   instance follows the player's time. */
static void title_before_update(struct instNUGCUTSCENE_s *scene, int paused)
{
    if (instNuGCutPCMovieShotIndex(title_player) != (uint32_t)cutworldix) return;
    if (!paused) instNuGCutPCMovieUpdateShot(title_player, scene->speed);
    struct instNUGCUTSCENE_s *shown = CutInst[cutworldix];
    if (shown == scene) scene->time = instNuGCutPCMovieTime(title_player);
    speed_held = scene;
    held_speed = scene->speed;
    scene->speed = 0;
}

/* Before the titles' instances update: the shot drawn (title_before_update); the station, on the player's clock at
   its own rate (it plays on while the logos wait for their sound), started again at the player's time when it went
   round. */
void nw_logos_before_update(struct instNUGCUTSCENE_s *scene, int paused)
{
    if (!title_player || cutmovie != 0) return;
    if (cutworldix >= 0 && cutworldix <= 1 && scene == CutInst[cutworldix]) {
        title_before_update(scene, paused);
        return;
    }
    if (nw_op.station < 0 || scene != CutInst[nw_op.station] || !instNuGCutPCMovieBesideCount(title_player)) return;
    station_looped = false;
    if (!paused) instNuGCutPCMovieUpdateBeside(title_player, NW_CUT_RATE);
    if (station_looped) {
        instNuGCutSceneStart(scene);
        scene->flags |= NUGCUTSCENE_STARTED;
    }
    scene->time = instNuGCutPCMovieBesideTime(title_player, 0);
    speed_held = scene;
    held_speed = scene->speed;
    scene->speed = 0;
}

void nw_logos_after_update(struct instNUGCUTSCENE_s *scene)
{
    if (scene != speed_held) return;
    scene->speed = held_speed;
    speed_held = NULL;
}

void nw_logos_title_loading(bool on)
{
    title_loading = on;
}

s32 LoadCutComponents(struct cutscenedesc_s *shots, struct csc_s *characters)
{
    if (title_loading && !title && nw_opening_on() && !nw_profile.title_menu && shots[0].cutname) {
        title_loading = false; /* the titles' one load: later loads in the same movie are the intro's */
        title_fallback = shots[0].cutname;
        if (read_title() && (title = nw_cutpc_open(title_clip, true, "title"))) {
            nw_cutpc_configure(title, clip_path, config);
            awaiting_cast = true;
            struct cutscenedesc_s native[] = {
                {(char *)config->scenes[0].path, clip_path, config->sfx_count ? config->sfx[0].id : -1, config->render_group},
                {(char *)config->scenes[0].path, next_cut, next_config->sfx_count ? next_config->sfx[0].id : -1,
                 next_config->render_group}, {0}
            };
            next_fallback = shots[1].cutname;
            int count = LoadCutComponents__retail(native, cast);
            next_fallback = NULL;
            return count;
        }
        nw_logos_release_clip();
    }
    return LoadCutComponents__retail(shots, characters);
}

bool nw_logos_skip(bool *on, float *to, float *hint)
{
    const NUGCUTPCCONFIG_s *txt = title ? nw_cutpc_shot_config(nw_cutpc_definition(title)) : NULL;
    if (!txt || !txt->skip_given) return false;
    *on = txt->skip_on;
    *to = txt->skip_to;     /* NAN: not given */
    *hint = txt->skip_hint; /* seconds, NAN: not given */
    return true;
}

char *nw_logos_beside(bool *loop)
{
    if (!title) return NULL;
    *loop = config->beside[0].looping;
    return beside_cut;
}
