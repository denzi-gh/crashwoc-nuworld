#include <math.h>

#include "game/cut.h"
#include "port/opening/internal.h"
#include "port/gcutpc/nugcutpc_player.h"
#include "port/opening/logos.h"
#include "port/signals.h"
#include "port/cutrules.h"
#include "port/wide.h"
#include "port/subtitles.h"
#include "gfx/interp.h"
#include "gfx/rndr.h"
#include "gameplay/gameplay.h"

typedef struct LogoSkeleton {
    struct NUHGOBJ_s *model;
    NUGCUTPCBONE_s *bones;
    unsigned face_layers;
    uint64_t rig_signature;
} LogoSkeleton;

typedef struct NativeShot {
    struct NativeShot *next;
    NUGCUTPCSCENE_s *clip;
    bool borrowed; /* clip belongs to the PC player's movie */
    LogoSkeleton *skeletons;
    float *frame; /* its cut.NAME.frame signal */
    const NUGCUTPCCONFIG_s *config; /* its TXT, when it has one */
    NUGCUTPCCONFIG_s *own;          /* config, when the shot read it itself */
    struct NUGCUTSCENE_s definition;
    struct NUGCUTRIGIDSYS_s rigid_sys;
    struct NUGCUTCHARSYS_s char_sys;
    struct NUGCUTCAMSYS_s camera_sys;
    struct NUGCUTLOCATORSYS_s locator_sys;
} NativeShot;

static NativeShot title, *title_shots, *intro_shots;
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
static struct NUGCUTSCENE_s *load_shot(const char *path, struct csc_s *models, NativeShot **list, const char *sequence,
                                       const NUGCUTPCCONFIG_s *config, const NUGCUTPCSCENE_s *scene);

static void release_shot(NativeShot *shot)
{
    if (shot->skeletons) {
        for (unsigned i = 0; i < shot->char_sys.count; i++) SDL_free(shot->skeletons[i].bones);
        SDL_free(shot->skeletons);
    }
    SDL_free(shot->rigid_sys.rigids);
    SDL_free(shot->char_sys.chars);
    SDL_free(shot->locator_sys.locators);
    SDL_free(shot->locator_sys.types);
    if (!shot->borrowed) NuGCutPCSceneFree(shot->clip);
    NuGCutPCConfigFree(shot->own);
    SDL_zerop(shot);
}

static void release_shots(NativeShot **list)
{
    while (*list) {
        NativeShot *shot = *list;
        *list = shot->next;
        release_shot(shot);
        SDL_free(shot);
    }
}

void nw_logos_release_clip(void)
{
    instNuGCutPCMovieDestroy(title_player);
    title_player = NULL;
    speed_held = NULL;
    nw_csp_signals_restore();
    nw_csp_lens_restore();
    release_shot(&title);
    release_shots(&title_shots);
    awaiting_cast = false;
    next_fallback = NULL;
}

void nw_csp_release_intro_shots(void)
{
    release_shots(&intro_shots);
}

static void shot_csp_path(const char *cut, char *path, size_t size)
{
    SDL_snprintf(path, size, "%.*s.csp", (int)SDL_strlen(cut) - 4, cut);
}


static NativeShot *find_shot(const struct NUGCUTSCENE_s *def)
{
    if (title.definition.camdef && def == &title.definition) return &title;
    NativeShot *lists[] = {title_shots, intro_shots};
    for (unsigned i = 0; i < SDL_arraysize(lists); i++)
        for (NativeShot *shot = lists[i]; shot; shot = shot->next)
            if (def == &shot->definition) return shot;
    return NULL;
}

typedef struct CutSignal {
    float *output;
    float previous;
} CutSignal;

static CutSignal *cut_signals;
static uint32_t cut_signal_capacity, cut_signal_count;

void nw_csp_signals_restore(void)
{
    for (uint32_t i = 0; i < cut_signal_count; i++)
        *cut_signals[i].output = cut_signals[i].previous;
    cut_signal_count = 0;
}

static void publish(float *output, float value)
{
    cut_signals[cut_signal_count++] = (CutSignal){output, *output};
    *output = value;
}

/* The clip a main shot plays from, with its frame signal and its TXT; NULL for a shot the PS2 cutscenes play. */
static const NUGCUTPCSCENE_s *main_clip(const struct instNUGCUTSCENE_s *current, float **frame,
                                        const NUGCUTPCCONFIG_s **txt)
{
    NativeShot *shot = find_shot(current->def);
    *frame = shot ? shot->frame : NULL;
    *txt = shot ? shot->config : NULL;
    return shot ? shot->clip : nw_csp_intro_station(current, frame, txt);
}

void nw_csp_signals_apply(const struct instNUGCUTSCENE_s *current)
{
    nw_csp_signals_restore();
    if (!current) return;
    float *frame;
    const NUGCUTPCCONFIG_s *txt;
    const NUGCUTPCSCENE_s *clip = main_clip(current, &frame, &txt);
    uint32_t count = NuGCutPCSignalCount(clip);
    if (count + 1 > cut_signal_capacity) {
        CutSignal *grown = SDL_realloc(cut_signals, ((size_t)count + 1) * sizeof(*cut_signals));
        if (!grown) return;
        cut_signals = grown;
        cut_signal_capacity = count + 1;
    }
    if (frame) publish(frame, current->time);
    for (uint32_t i = 0; i < count; i++) {
        float value;
        if (!NuGCutPCSignalAt(clip, i, current->time, &value) || !isfinite(value)) continue;
        float *output = nw_signal(NuGCutPCSignalName(clip, i));
        if (output) publish(output, value);
    }
}

/* The game camera's lens while a native shot sets its own. */
static struct { bool held; float fov, nearclip, farclip; } game_lens;

void nw_csp_lens_restore(void)
{
    if (game_lens.held && pNuCam) {
        pNuCam->fov = game_lens.fov;
        pNuCam->nearclip = game_lens.nearclip;
        pNuCam->farclip = game_lens.farclip;
    }
    game_lens.held = false;
}

/* The main shot's lens on the game camera until the next restore. The field of view and the clip planes of the
   camera shown (CSP) come first; a plane it leaves to the game is the TXT's: the latest settings block the shot has
   reached that gives it, else the file's own nearclip or farclip. What neither gives stays the game's. */
void nw_csp_lens_apply(const struct instNUGCUTSCENE_s *current)
{
    nw_csp_lens_restore();
    if (!current || !pNuCam) return;
    float *frame, fov = 0, nearclip = 0, farclip = 0;
    const NUGCUTPCCONFIG_s *txt;
    const NUGCUTPCSCENE_s *clip = main_clip(current, &frame, &txt);
    if (!clip) return;
    int camera = NuGCutPCCameraShown(clip, current->time);
    if (camera >= 0) NuGCutPCCameraLens(clip, (uint32_t)camera, &fov, &nearclip, &farclip);
    float txt_near = txt ? txt->nearclip : NAN, txt_far = txt ? txt->farclip : NAN;
    for (uint32_t i = 0; txt && i < txt->settings_count; i++) {
        const NUGCUTPCSETTINGS_s *s = &txt->settings[i];
        if (!(s->frame <= current->time)) continue; /* a block without a frame: none */
        if (!isnan(s->nearclip)) txt_near = s->nearclip;
        if (!isnan(s->farclip)) txt_far = s->farclip;
    }
    if (!(fov > 0 && fov < 3.1f)) fov = pNuCam->fov;
    if (!(nearclip > 0)) nearclip = txt_near > 0 ? txt_near : pNuCam->nearclip;
    if (!(farclip > 0)) farclip = txt_far > 0 ? txt_far : pNuCam->farclip;
    if (!isfinite(nearclip) || !isfinite(farclip) || farclip - nearclip <= 0.01f) return; /* the projection's limit */
    game_lens.fov = pNuCam->fov;
    game_lens.nearclip = pNuCam->nearclip;
    game_lens.farclip = pNuCam->farclip;
    game_lens.held = true;
    pNuCam->fov = fov;
    pNuCam->nearclip = nearclip;
    pNuCam->farclip = farclip;
}

/* The line the main shot's TXT shows now (subtitle blocks: frames of the shot; no start is its first frame, no end
   its last), in the language for a text_id: the port's subtitles draw it when no voice has a line. */
bool nw_csp_subtitle(int language, NwSubtitleShown *out)
{
    const struct instNUGCUTSCENE_s *current = cutmovie >= 0 && cutworldix >= 0 ? CutInst[cutworldix] : NULL;
    if (!current) return false;
    float *frame;
    const NUGCUTPCCONFIG_s *txt;
    if (!main_clip(current, &frame, &txt) || !txt) return false;
    for (uint32_t i = 0; i < txt->subtitle_count; i++) {
        const NUGCUTPCSUBTITLE_s *s = &txt->subtitles[i];
        if (current->time < s->start_time || current->time >= s->end_time) continue; /* NAN: no bound */
        const char *text = s->text ? s->text : nw_subtitles_text(language, s->text_id);
        if (!text || !*text) continue;
        *out = (NwSubtitleShown){ .text = text, .block = s,
            .since = isnan(s->start_time) ? INFINITY : (current->time - s->start_time) / txt->fpsec,
            .left = isnan(s->end_time) ? INFINITY : (s->end_time - current->time) / txt->fpsec };
        return true;
    }
    return false;
}

/* The TXT beside a CSP, NULL (logged when it does not read) without one. */
static NUGCUTPCCONFIG_s *read_sidecar(const char *csp_path)
{
    const char *dot = SDL_strrchr(csp_path, '.');
    char txt[256];
    NwTexAnimFile file;
    const NwTexAnimIO *io = &nw_opening_io;
    if (!dot || SDL_snprintf(txt, sizeof(txt), "%.*s.txt", (int)(dot - csp_path), csp_path) >= (int)sizeof(txt) ||
        !io->read(io->context, txt, &file)) return NULL;
    NUGCUTPCERROR_s error = {0};
    NUGCUTPCCONFIG_s *config = NuGCutPCConfigure(file.bytes, file.size, txt, &error);
    io->release(io->context, &file);
    if (!config) SDL_Log("opening: %s: %s", txt, error.text);
    return config;
}

/* The shot's frame as the signal cut.NAME.frame (NAME: the CSP's file name), written while it is the main shot and
   below every frame otherwise, and the events of its TXT (config, which may be NULL): each happens when that frame
   first reaches its own, once until the events are reset. */
float *nw_csp_events(const char *csp_path, const NUGCUTPCCONFIG_s *config)
{
    const char *base = csp_path, *dot = SDL_strrchr(csp_path, '.');
    for (const char *c = csp_path; *c; c++)
        if (*c == '\\' || *c == '/') base = c + 1;
    if (!dot || dot < base) dot = csp_path + SDL_strlen(csp_path);
    char name[64];
    if (SDL_snprintf(name, sizeof(name), "cut.%.*s.frame", (int)(dot - base), base) >= (int)sizeof(name)) return NULL;
    SDL_strlwr(name);
    bool made = !nw_signal_find(name);
    float *frame = nw_signal(name);
    if (!frame) return NULL;
    if (made) *frame = -1e9f;
    for (uint32_t i = 0; config && i < config->event_count; i++)
        if (!nw_signal_event(config->events[i].name, NW_EVENT_REACH, frame, config->events[i].frame, 0))
            SDL_Log("opening: %s: event %s: %s", csp_path, config->events[i].name, SDL_GetError());
    return frame;
}

void nw_logos_close(void)
{
    nw_logos_release_clip();
    SDL_free(cut_signals);
    cut_signals = NULL;
    cut_signal_capacity = 0;
    /* The shared model and scene caches borrow paths from the TXTs until movie close. */
    NuGCutPCMovieFree(title_movie);
    title_movie = NULL;
    config = next_config = NULL;
}

/* CSP 1.x joint channels and the GHG orientation/pivot use authoring coordinates.
   The renderer and GHG bind matrices use game coordinates. The Z reflection is its own inverse. */
static void change_joint_basis(NUGCUTPCMTX_s *matrix)
{
    for (unsigned i = 0; i < 4; i++) {
        if (i == 2) continue;
        matrix->m[4*i + 2] = -matrix->m[4*i + 2];
        matrix->m[8 + i] = -matrix->m[8 + i];
    }
}

static bool bind_scene(NativeShot *shot, struct csc_s *models)
{
    shot->skeletons = SDL_calloc(shot->char_sys.count, sizeof(*shot->skeletons));
    if (shot->char_sys.count && !shot->skeletons) return false;
    for (unsigned i = 0; i < shot->char_sys.count; i++) {
        struct NUGCUTCHAR_s *c = &shot->char_sys.chars[i];
        for (struct csc_s *entry = models; entry->path; entry++)
            if (!SDL_strcasecmp(c->name, entry->name)) { c->character = entry->obj; break; }
        struct NUHGOBJ_s *model = c->character;
        NUGCUTPCCHARPOSE_s p;
        if (!NuGCutPCCharacterSample(shot->clip, i, 1, &p) || !p.name || !c->name || SDL_strcmp(p.name, c->name) ||
            !model || model->num_layers > 8 || !model->T || !model->joints || p.face_layer_count > (unsigned)model->num_layers || c->face_anim ||
            model->num_joints <= 0 || model->num_joints > 255 || p.joint_count > (unsigned)model->num_joints) return false;
        shot->skeletons[i].model = model;
        shot->skeletons[i].face_layers = p.face_layer_count;
        shot->skeletons[i].bones = SDL_calloc(model->num_joints, sizeof(NUGCUTPCBONE_s));
        if (!shot->skeletons[i].bones) return false;
        const char *names[256];
        for (int j = 0; j < model->num_joints; j++) {
            NUGCUTPCBONE_s *bone = &shot->skeletons[i].bones[j];
            const struct NUJOINTDATA_s *joint = &model->joints[j];
            names[j] = joint->name;
            unsigned parent = (unsigned char)joint->parent_ix;
            if (parent != 255 && parent >= (unsigned)j) return false;
            bone->parent = parent == 255 ? NUGCUTPC_NO_JOINT : parent;
            bone->has_pivot = (joint->flags & 8) != 0;
            SDL_memcpy(bone->pivot, &joint->locator_offset, sizeof(bone->pivot));
            SDL_memcpy(&bone->bind_local, &model->T[j], sizeof(bone->bind_local));
            change_joint_basis(&bone->bind_local);
            SDL_memcpy(&bone->orientation, &joint->orient, sizeof(bone->orientation));
        }
        shot->skeletons[i].rig_signature = NuGCutPCRigSignature(shot->skeletons[i].bones, names, model->num_joints);
    }
    for (unsigned i = 0; i < shot->locator_sys.count; i++) {
        NUGCUTPCLOCATORPOSE_s pose;
        NuGCutPCLocatorSample(shot->clip, i, 1, &pose);
        if (pose.parent_kind == NUGCUTPC_PARENT_CHARACTER && pose.joint != NUGCUTPC_NO_JOINT &&
            pose.joint >= (unsigned)shot->skeletons[pose.parent].model->num_joints) return false;
    }
    return true;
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
        SDL_snprintf(clip_path, sizeof clip_path, "%s.csp", logos->base) >= (int)sizeof clip_path ||
        SDL_strlen(clip_path) < 16) return false;
    title.clip = logos->scene;
    title.borrowed = true;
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

static bool build_definition(NativeShot *shot)
{
    unsigned nr = NuGCutPCRigidCount(shot->clip), nc = NuGCutPCCharacterCount(shot->clip);
    unsigned nl = NuGCutPCLocatorCount(shot->clip), cams = NuGCutPCCameraCount(shot->clip);
    if (nr > UINT16_MAX || nc > 32 || nl > UINT8_MAX || !cams || cams > 127) return false;
    shot->rigid_sys.count = nr;
    shot->char_sys.count = nc;
    shot->locator_sys.count = nl;
    shot->camera_sys = (struct NUGCUTCAMSYS_s){.ncutcams = cams, .initial_camid = NuGCutPCCameraShown(shot->clip, 1)};
    shot->rigid_sys.rigids = SDL_calloc(nr, sizeof(*shot->rigid_sys.rigids));
    shot->char_sys.chars = SDL_calloc(nc, sizeof(*shot->char_sys.chars));
    shot->locator_sys.types = SDL_calloc(nl, sizeof(*shot->locator_sys.types));
    shot->locator_sys.locators = SDL_calloc(nl, sizeof(*shot->locator_sys.locators));
    if ((nr && !shot->rigid_sys.rigids) || (nc && !shot->char_sys.chars) ||
        (nl && (!shot->locator_sys.types || !shot->locator_sys.locators))) return false;
    shot->definition = (struct NUGCUTSCENE_s){.duration = NuGCutPCSceneDuration(shot->clip), .chardef = nc ? &shot->char_sys : NULL,
        .camdef = &shot->camera_sys, .rigiddef = nr ? &shot->rigid_sys : NULL,
        .locatordef = nl ? &shot->locator_sys : NULL};
    for (unsigned i = 0; i < nr; i++) {
        struct NUGCUTRIGID_s *r = &shot->rigid_sys.rigids[i];
        r->first_locator = UINT8_MAX;
        r->name = (char *)NuGCutPCRigidName(shot->clip, i);
        if (!r->name) return false;
        r->flags = NuGCutPCRigidVisible(shot->clip, i, 1);
        NUGCUTPCMTX_s m;
        NuGCutPCRigidMatrix(shot->clip, i, 1, &m);
        SDL_memcpy(&r->mtx, &m, sizeof(m));
    }
    for (unsigned i = 0; i < nc; i++) {
        NUGCUTPCCHARPOSE_s p;
        struct NUGCUTCHAR_s *c = &shot->char_sys.chars[i];
        if (!NuGCutPCCharacterSample(shot->clip, i, 1, &p) || !p.name ||
            p.joint_count > 255) return false;
        c->first_locator = UINT8_MAX;
        c->name = (char *)p.name;
        c->type = p.type;
        c->flags = p.visible;
        NuGCutPCCharacterBase(shot->clip, i, &p.matrix);
        SDL_memcpy(&c->mtx, &p.matrix, sizeof(c->mtx));
    }
    for (unsigned i = 0; i < nl; i++) {
        NUGCUTPCLOCATORPOSE_s p;
        if (!NuGCutPCLocatorSample(shot->clip, i, 1, &p) || !p.type_name)
            return false;
        struct NUGCUTLOCATOR_s *loc = &shot->locator_sys.locators[i];
        loc->locator_type = i;
        loc->flags = p.flags & ~3u;
        loc->joint_ix = UINT8_MAX;
        if (p.parent_kind == NUGCUTPC_PARENT_RIGID) {
            struct NUGCUTRIGID_s *parent = &shot->rigid_sys.rigids[p.parent];
            if (!parent->nlocators) {
                parent->first_locator = i;
                parent->locators = (void *)(uintptr_t)i; /* NuGCutRigidSysFixUp resolves the index. */
            }
            if (i != (unsigned)parent->first_locator + parent->nlocators) return false;
            parent->nlocators++;
            loc->flags |= 1u;
        } else if (p.parent_kind == NUGCUTPC_PARENT_CHARACTER) {
            struct NUGCUTCHAR_s *parent = &shot->char_sys.chars[p.parent];
            if (!parent->nlocators) {
                parent->first_locator = i;
                parent->locators = (void *)(uintptr_t)i;
            }
            if (i != (unsigned)parent->first_locator + parent->nlocators) return false;
            parent->nlocators++;
            loc->flags |= 2u;
            if (p.joint != NUGCUTPC_NO_JOINT) {
                if (p.joint >= UINT8_MAX) return false;
                loc->joint_ix = p.joint;
            }
        }
        loc->param1 = p.param1;
        loc->param2 = p.param2;
        shot->locator_sys.types[i].name = (char *)p.type_name;
        shot->locator_sys.types[i].flags = p.type_flags;
    }
    shot->locator_sys.ntypes = nl;
    return true;
}

void NuHGobjEvalAnim2__retail(struct NUHGOBJ_s *, struct nuanimdata2_s *, float, int, struct NUJOINTANIM_s *, struct numtx_s *);
void NuGCutRigidCalcMtx__retail(struct NUGCUTRIGID_s *rigid, float time, struct numtx_s *mtx);
void NuGCutCharAnimProcess__retail(struct NUGCUTCHAR_s *desc, float time, struct numtx_s *mtx, int *is_visible,
                                   unsigned int *animix, float *animrate, float *blendframes);

static void write_matrix(SDL_IOStream *out, const float *m)
{
    for (int k = 0; k < 16; k++) SDL_IOprintf(out, " %.9g", m[k]);
}

/* Whether two runs of floats show the same: equal numbers, a zero of either sign. */
static bool same_floats(const float *a, const float *b, int count)
{
    for (int k = 0; k < count; k++)
        if (a[k] != b[k]) return false;
    return true;
}

/* How far two runs of floats are apart, each number by its own size (1 for those smaller than 1). */
static float floats_apart(const float *a, const float *b, int count)
{
    float worst = 0;
    for (int k = 0; k < count; k++)
        worst = SDL_max(worst, SDL_fabsf(a[k] - b[k]) / SDL_max(1.0f, SDL_fabsf(a[k])));
    return worst;
}

/* The fidelity samples of the CSP at csp_path, measured from the CUT it was made from: each step frames, the
   matrix of the camera the CSP shows, as the CUT's own curves give it, and, with palettes, the skeleton of every
   character both have, in the CSP's joint space with its rig's signature. A sample is written only where the
   curves of the CSP do not already give the CUT's very numbers:
   with all, everywhere. A skeleton, which is heavy, is also left to the curves when every number of it is within
   tolerance of the CUT's (0: only when equal). One line a sample:

       camera INDEX TIME 16 values
       rigid INDEX TIME 16 values          (the objects the CUT animates)
       palette CHARACTER TIME SIGNATURE JOINTS, then 16 values a joint */
bool nw_csp_fidelity(const char *csp_path, struct NUGCUTSCENE_s *cut, struct csc_s *models, float step, bool palettes,
                     bool all, float tolerance, SDL_IOStream *out, unsigned *cameras, unsigned *objects,
                     unsigned *poses)
{
    NativeShot *list = NULL;
    if (!palettes) models = (struct csc_s[]){{0}};
    const NwTexAnimIO *io = &nw_opening_io;
    NwTexAnimFile file;
    if (!io->read(io->context, csp_path, &file)) return false;
    NUGCUTPCERROR_s error = {0};
    NUGCUTPCSCENE_s *clip = NuGCutPCSceneLoad(file.bytes, file.size, &error);
    io->release(io->context, &file);
    if (!clip) return SDL_SetError("%s: %s", csp_path, error.text);
    unsigned seen[3] = {0};
    float pose_apart = 0;
    bool ok = true;
    if (palettes && NuGCutPCCharacterCount(clip) && !load_shot(csp_path, models, &list, "fidelity", NULL, NULL))
        ok = SDL_SetError("%s: its characters do not fit the models", csp_path);
    struct NUGCUTCAMSYS_s *cams = cut->camdef;
    float duration = SDL_min(NuGCutPCSceneDuration(clip), cut->duration);
    *cameras = *objects = *poses = 0;
    enum { REPORTED = 64 };
    float rigid_off[REPORTED] = {0}, root_off[REPORTED] = {0};
    float rigid_at[REPORTED] = {0};
    int rigid_part[REPORTED] = {0};
    unsigned root_hidden[REPORTED] = {0};
    bool root_seen[REPORTED] = {0}, root_clip[REPORTED] = {0};
    for (unsigned n = 0; ok; n++) {
        float t = 1 + n * step;
        if (t > duration) break;
        int shown = NuGCutPCCameraShown(clip, t);
        if (cams && shown >= 0 && (unsigned)shown < cams->ncutcams) {
            struct NUGCUTCAM_s *camera = &cams->cutcams[shown];
            struct numtx_s m = camera->mtx;
            struct nuanimdata2_s *anim = cams->camanim;
            if ((camera->flags & 1u) && anim && camera->anim_ix < anim->nnodes && t <= anim->time) {
                struct nuanimtime_s at;
                NuAnimData2CalcTime(anim, t, &at);
                NuAnimCurve2SetApplyToMatrix(&anim->curves[anim->ncurves * camera->anim_ix],
                    &anim->curveflags[anim->ncurves * camera->anim_ix], anim->curvesetflags[camera->anim_ix], &at, &m);
            }
            NUGCUTPCMTX_s ours;
            NuGCutPCCameraMatrix(clip, (uint32_t)shown, t, &ours);
            seen[0]++;
            if (all || !same_floats(&m._00, ours.m, 16)) {
                SDL_IOprintf(out, "camera %d %.9g", shown, t);
                write_matrix(out, &m._00);
                SDL_IOprintf(out, "\n");
                ++*cameras;
            }
        }
        for (unsigned i = 0; list && i < list->char_sys.count; i++) {
            const LogoSkeleton *skeleton = &list->skeletons[i];
            struct NUGCUTCHAR_s *theirs = NULL;
            for (unsigned j = 0; cut->chardef && j < cut->chardef->count; j++)
                if (cut->chardef->chars[j].name && !SDL_strcmp(cut->chardef->chars[j].name, list->char_sys.chars[i].name))
                    theirs = &cut->chardef->chars[j];
            int joints = skeleton->model->num_joints;
            /* Past the end of its own animation the CUT goes on evaluating it, and shows its last pose. */
            if (!theirs || !theirs->joint_anim || theirs->joint_anim->nnodes < joints) continue;
            struct numtx_s pose[256];
            NuHGobjEvalAnim2__retail(skeleton->model, theirs->joint_anim, t, 0, NULL, pose);
            NUGCUTPCMTX_s ours[256];
            float scales[256][3];
            seen[2]++;
            bool same = NuGCutPCCharacterPalette(list->clip, i, t, skeleton->bones, joints, skeleton->rig_signature,
                                                 ours, scales);
            float apart = 0;
            for (int j = 0; j < joints; j++) {
                change_joint_basis((NUGCUTPCMTX_s *)&pose[j]); /* the CSP's joint space */
                same = same && same_floats(&pose[j]._00, ours[j].m, 16);
                apart = SDL_max(apart, floats_apart(&pose[j]._00, ours[j].m, 16));
            }
            pose_apart = SDL_max(pose_apart, apart);
            /* A skeleton is heavy: within the tolerance asked for, the curves stand for it. */
            if (!all && (same || apart <= tolerance)) continue;
            SDL_IOprintf(out, "palette %u %.9g %016llx %d", i, t, (unsigned long long)skeleton->rig_signature, joints);
            for (int j = 0; j < joints; j++) write_matrix(out, &pose[j]._00);
            SDL_IOprintf(out, "\n");
            ++*poses;
        }
        /* What the curves of the CSP give against the CUT, for the report: objects and character roots. */
        for (unsigned i = 0; i < NuGCutPCRigidCount(clip) && i < REPORTED; i++) {
            struct NUGCUTRIGID_s *theirs = NULL;
            for (unsigned j = 0; cut->rigiddef && j < cut->rigiddef->count; j++)
                if (cut->rigiddef->rigids[j].name && !SDL_strcmp(cut->rigiddef->rigids[j].name, NuGCutPCRigidName(clip, i)))
                    theirs = &cut->rigiddef->rigids[j];
            if (!theirs) continue;
            struct numtx_s m;
            NUGCUTPCMTX_s ours;
            NuGCutRigidCalcMtx__retail(theirs, t, &m);
            NuGCutPCRigidMatrix(clip, i, t, &ours);
            seen[1] += theirs->anim != NULL;
            if (theirs->anim && (all || !same_floats(&m._00, ours.m, 16))) { /* a still object is its matrix in both */
                SDL_IOprintf(out, "rigid %u %.9g", i, t);
                write_matrix(out, &m._00);
                SDL_IOprintf(out, "\n");
                ++*objects;
            }
            for (int k = 0; k < 16; k++) {
                float off = SDL_fabsf((&m._00)[k] - ours.m[k]);
                if (off > rigid_off[i]) {
                    rigid_off[i] = off;
                    rigid_at[i] = t;
                    rigid_part[i] = k;
                }
            }
        }
        for (unsigned i = 0; i < NuGCutPCCharacterCount(clip) && i < REPORTED; i++) {
            NUGCUTPCCHARPOSE_s pose;
            if (!NuGCutPCCharacterSample(clip, i, t, &pose)) continue;
            struct NUGCUTCHAR_s *theirs = NULL;
            for (unsigned j = 0; cut->chardef && j < cut->chardef->count; j++)
                if (cut->chardef->chars[j].name && !SDL_strcmp(cut->chardef->chars[j].name, pose.name))
                    theirs = &cut->chardef->chars[j];
            if (!theirs) continue;
            struct numtx_s m;
            int visible = 0;
            unsigned animix = 255;
            float rate = 0, blend = 0;
            NuGCutCharAnimProcess__retail(theirs, t, &m, &visible, &animix, &rate, &blend);
            root_seen[i] |= visible != 0;
            root_clip[i] |= visible && animix != 255;
            root_hidden[i] += (visible != 0) != pose.visible;
            if (!visible || !pose.visible) continue;
            for (int k = 0; k < 16; k++) root_off[i] = SDL_max(root_off[i], SDL_fabsf((&m._00)[k] - pose.matrix.m[k]));
        }
    }
    for (unsigned i = 0; ok && i < NuGCutPCRigidCount(clip) && i < REPORTED; i++)
        if (rigid_off[i] > 1e-6f)
            SDL_Log("report: object %s: curves off by %.3g (most at frame %g, matrix value %d)", NuGCutPCRigidName(clip, i),
                    rigid_off[i], rigid_at[i], rigid_part[i]);
    for (unsigned i = 0; ok && i < NuGCutPCCharacterCount(clip) && i < REPORTED; i++) {
        NUGCUTPCCHARPOSE_s pose;
        if (!NuGCutPCCharacterSample(clip, i, 1, &pose) || !root_seen[i]) continue;
        SDL_Log("report: character %s: root off by %.3g, visibility differs at %u times%s", pose.name, root_off[i],
                root_hidden[i], root_clip[i] ? ", plays a game animation clip" : "");
    }
    SDL_Log("report: the curves already give the CUT's numbers for %u of %u camera, %u of %u object and %u of %u "
            "skeleton samples (the skeletons at most %.3g apart, tolerance %.3g)",
            seen[0] - *cameras, seen[0], seen[1] - *objects, seen[1], seen[2] - *poses, seen[2], pose_apart, tolerance);
    release_shots(&list);
    NuGCutPCSceneFree(clip);
    return ok;
}

/* Only the descriptor supplied below resolves to this definition. Other shots use their own loaders. */
struct NUGCUTSCENE_s *nw_logos_definition(char **name)
{
    if (*name == next_cut && next_fallback) {
        char path[sizeof next_cut];
        shot_csp_path(next_cut, path, sizeof(path));
        const NUGCUTPCSHOT_s *after = NuGCutPCMovieShot(title_movie, 1);
        struct NUGCUTSCENE_s *def = after ? load_shot(path, cast, &title_shots, "title", after->config, after->scene)
                                          : NULL;
        if (!def) *name = next_fallback; /* the game's own title cut */
        return def;
    }
    if (!awaiting_cast || *name != clip_path) return NULL;
    awaiting_cast = false;
    if (bind_scene(&title, cast)) {
        SDL_Log("opening: native title %s with %u GHG skeletons", clip_path, title.char_sys.count);
        return &title.definition;
    }
    release_shot(&title);
    SDL_Log("opening: incompatible GHG for %s, using the disk title", clip_path);
    *name = title_fallback;
    return NULL;
}

/* The shot at path: its CSP read here, or scene, borrowed, when the PC player's movie has already read it. */
static struct NUGCUTSCENE_s *load_shot(const char *path, struct csc_s *models, NativeShot **list, const char *sequence,
                                       const NUGCUTPCCONFIG_s *config, const NUGCUTPCSCENE_s *scene)
{
    NativeShot *shot = SDL_calloc(1, sizeof(*shot));
    NUGCUTPCERROR_s error = {0};
    if (shot && scene) {
        shot->clip = (NUGCUTPCSCENE_s *)scene;
        shot->borrowed = true;
    } else if (shot) {
        const NwTexAnimIO *io = &nw_opening_io;
        NwTexAnimFile file;
        if (io->read(io->context, path, &file)) {
            shot->clip = NuGCutPCSceneLoad(file.bytes, file.size, &error);
            io->release(io->context, &file);
        }
    }
    if (shot && shot->clip && build_definition(shot) && bind_scene(shot, models)) {
        shot->config = config ? config : (shot->own = read_sidecar(path));
        nw_cut_rules_bind(&shot->definition, shot->config);
        shot->frame = nw_csp_events(path, shot->config);
        shot->next = *list;
        *list = shot;
        SDL_Log("opening: native %s shot %s with %u GHG skeletons", sequence, path, shot->char_sys.count);
        return &shot->definition;
    }
    SDL_Log("opening: cannot bind %s: %s", path, error.text[0] ? error.text : "unsupported scene or cast");
    if (shot) {
        release_shot(shot);
        SDL_free(shot);
    }
    return NULL;
}

struct NUGCUTSCENE_s *nw_csp_load_intro_shot(const char *path, struct csc_s *models, const NUGCUTPCCONFIG_s *config,
                                             const NUGCUTPCSCENE_s *scene)
{
    return load_shot(path, models, &intro_shots, "intro", config, scene);
}

struct NUGCUTSCENE_s *nw_logos_beside_definition(const char *cut)
{
    char path[sizeof beside_cut];
    shot_csp_path(cut, path, sizeof(path));
    const NUGCUTPCSHOT_s *logos = NuGCutPCMovieShot(title_movie, 0);
    const NUGCUTPCSHOT_s *station = logos && logos->beside_count ? logos->beside[0] : NULL;
    return station ? load_shot(path, cast, &title_shots, "title", station->config, station->scene) : NULL;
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
    if (cutmovie != 0 || !title.definition.camdef || !title_movie || title_player || !CutInst[0] || !CutScene[0])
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
        if (!isnan(sfx->frame)) continue;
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
    if (title_loading && !title.clip && nw_opening_on() && !nw_profile.title_menu && shots[0].cutname) {
        title_loading = false; /* the titles' one load: later loads in the same movie are the intro's */
        title_fallback = shots[0].cutname;
        if (read_title() && build_definition(&title)) {
            title.config = config;
            nw_cut_rules_bind(&title.definition, config);
            title.frame = nw_csp_events(clip_path, config);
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

bool nw_logos_camera(struct NUGCUTSCENE_s *def, int index, float time, struct numtx_s *out)
{
    NativeShot *shot = find_shot(def);
    if (!shot) return false;
    if (index == -1) index = NuGCutPCCameraShown(shot->clip, time);
    if ((unsigned)index >= NuGCutPCCameraCount(shot->clip)) return false;
    NUGCUTPCMTX_s matrix;
    NuGCutPCCameraMatrix(shot->clip, index, time, &matrix);
    SDL_memcpy(out, &matrix, sizeof(*out));
    return true;
}

static NativeShot *find_track(const void *desc, bool character, unsigned *index);

/* Widescreen: the shot's wide_lead lines (its TXT, port/cutrules.h). Before at, the object is already flying: its way
   at at, back along its speed over the 10 frames after (held at from's place before from). offset: how far that
   moves it from where the shot has it at time. False: no lead now. */
#define NW_WIDE_LEAD_SPEED_FRAMES 10.0f
static const NwCutLead *wide_lead(NativeShot *shot, float time, float offset[3], uint32_t *rigid)
{
    const NwCutRules *rules = nw_wide_on() ? nw_cut_rules(&shot->definition) : NULL;
    for (uint32_t i = 0; rules && i < rules->lead_count; i++) {
        const NwCutLead *lead = &rules->leads[i];
        if (time >= lead->at) continue;
        for (uint32_t r = 0; r < NuGCutPCRigidCount(shot->clip); r++) {
            const char *name = NuGCutPCRigidName(shot->clip, r);
            if (!name || SDL_strcmp(name, lead->rigid)) continue;
            NUGCUTPCMTX_s at, later, now;
            NuGCutPCRigidMatrix(shot->clip, r, lead->at, &at);
            NuGCutPCRigidMatrix(shot->clip, r, lead->at + NW_WIDE_LEAD_SPEED_FRAMES, &later);
            NuGCutPCRigidMatrix(shot->clip, r, time, &now);
            float back = SDL_max(time, lead->from) - lead->at;
            for (int k = 0; k < 3; k++) {
                float speed = (later.m[12 + k] - at.m[12 + k]) / NW_WIDE_LEAD_SPEED_FRAMES;
                offset[k] = at.m[12 + k] + speed * back - now.m[12 + k];
            }
            *rigid = r;
            return lead;
        }
    }
    return NULL;
}

/* The lead's object seen from from on, already flying. */
static bool wide_lead_visible(NativeShot *shot, uint32_t rigid, float time, bool visible)
{
    float offset[3];
    uint32_t r;
    const NwCutLead *lead = wide_lead(shot, time, offset, &r);
    return visible || (lead && r == rigid && time >= lead->from);
}

static NativeShot *find_track(const void *desc, bool character, unsigned *index)
{
    NativeShot *lists[] = {&title, title_shots, intro_shots};
    for (unsigned i = 0; i < SDL_arraysize(lists); i++) {
        for (NativeShot *shot = lists[i]; shot; shot = shot->next) {
            unsigned count = character ? shot->char_sys.count : shot->rigid_sys.count;
            size_t stride = character ? sizeof(struct NUGCUTCHAR_s) : sizeof(struct NUGCUTRIGID_s);
            const void *first = character ? (const void *)shot->char_sys.chars : shot->rigid_sys.rigids;
            uintptr_t offset = (uintptr_t)desc - (uintptr_t)first;
            if (offset < count * stride && offset % stride == 0) {
                *index = offset / stride;
                return shot;
            }
        }
    }
    return NULL;
}

bool nw_logos_body(struct NUGCUTCHAR_s *desc, float time, NUGCUTPCCHARPOSE_s *pose)
{
    unsigned index;
    NativeShot *shot = find_track(desc, true, &index);
    return shot && NuGCutPCCharacterSample(shot->clip, index, time, pose);
}

bool nw_logos_rigid(struct NUGCUTRIGID_s *desc, float time, struct numtx_s *out)
{
    unsigned index;
    NativeShot *shot = find_track(desc, false, &index);
    if (!shot) return false;
    NUGCUTPCMTX_s matrix;
    NuGCutPCRigidMatrix(shot->clip, index, time, &matrix);
    float offset[3];
    uint32_t rigid;
    if (wide_lead(shot, time, offset, &rigid) && rigid == index) {
        for (int k = 0; k < 3; k++) matrix.m[12 + k] += offset[k];
    }
    SDL_memcpy(out, &matrix, sizeof(*out));
    return true;
}

bool nw_logos_palette(struct NUGCUTCHAR_s *character, float time, struct numtx_s *out)
{
    unsigned index;
    NativeShot *shot = find_track(character, true, &index);
    if (!shot) return false;
    LogoSkeleton *skeleton = &shot->skeletons[index];
    int joints = skeleton->model->num_joints;
    NUGCUTPCMTX_s palette[256];
    float scales[256][3];
    if (!NuGCutPCCharacterPalette(shot->clip, index, time, skeleton->bones, joints, skeleton->rig_signature, palette, scales)) return false;
    for (int j = 0; j < joints; j++) change_joint_basis(&palette[j]);
    SDL_memcpy(out, palette, joints * sizeof(*out));
    return true;
}

bool nw_logos_locator(struct NUGCUTSCENE_s *def, unsigned index, float time, NUGCUTPCLOCATORPOSE_s *pose)
{
    NativeShot *shot = find_shot(def);
    return shot && NuGCutPCLocatorSample(shot->clip, index, time, pose);
}

bool nw_logos_update_camera(struct instNUGCUTSCENE_s *scene, float time)
{
    NativeShot *shot = find_shot(scene->def);
    if (!shot || !scene->camsys || scene->camsys->count) return false;
    for (unsigned i = 0; i < shot->rigid_sys.count; i++) {
        struct nuspecial_s *special = shot->rigid_sys.rigids[i].special.special;
        if (!special || !special->instance) continue;
        if (wide_lead_visible(shot, i, time, NuGCutPCRigidVisible(shot->clip, i, time))) special->instance->flagword |= 1;
        else special->instance->flagword &= ~1;
    }
    int camera = NuGCutPCCameraShown(shot->clip, time);
    if (scene->camsys->current != camera) {
        scene->camsys->current = camera;
        nw_interp_snap();
    }
    if (camera >= 0) {
        extern s32 set_cutscenecammtx;
        nw_logos_camera(scene->def, camera, time, &cutscenecammtx);
        if (scene->flags & NUGCUTSCENE_MATRIXSET) NuMtxMul(&cutscenecammtx, &cutscenecammtx, &scene->mtx);
        set_cutscenecammtx = 1;
    }
    return true;
}

/* Keep each emitter's fractional timer and the game's debris effect binding. */
void instNuGCutDebrisLocatorUpdate(struct NUGCUTLOCATORSYS_s *sys, struct instNUGCUTLOCATOR_s *instance,
                                   struct NUGCUTLOCATOR_s *data, float time, struct numtx_s *world)
{
    struct NUGCUTLOCATOR_s sampled;
    NUGCUTPCLOCATORPOSE_s pose;
    NativeShot *shot = NULL;
    NativeShot *lists[] = {&title, title_shots, intro_shots};
    for (unsigned i = 0; i < SDL_arraysize(lists) && !shot; i++)
        for (NativeShot *candidate = lists[i]; candidate; candidate = candidate->next)
            if (sys == &candidate->locator_sys) { shot = candidate; break; }
    if (shot && NuGCutPCLocatorSample(shot->clip, data - sys->locators, time, &pose)) {
        sampled = *data;
        sampled.anim = NULL;
        sampled.flags = (pose.flags & ~8u) | (pose.visible ? 8u : 0u);
        sampled.rate = pose.value;
        sampled.direction = pose.direction;
        SDL_memcpy(&sampled.pivot, pose.pivot, sizeof(sampled.pivot));
        SDL_memcpy(&sampled.mtx, &pose.local, sizeof(sampled.mtx));
        /* widescreen: a lead's exhaust goes with its object (wide_lead) */
        float offset[3];
        uint32_t rigid;
        const NwCutLead *lead = wide_lead(shot, time, offset, &rigid);
        for (uint32_t k = 0; lead && k < lead->locator_count; k++) {
            if (lead->locators[k] != (uint32_t)(data - sys->locators)) continue;
            sampled.mtx._30 += offset[0];
            sampled.mtx._31 += offset[1];
            sampled.mtx._32 += offset[2];
        }
        data = &sampled;
    }
    instNuGCutDebrisLocatorUpdate__retail(sys, instance, data, time, world);
}

/* The event is latched on its first visible frame so later samples cannot restart the fade. */
void locatorfn_fadeout(struct instNUGCUTSCENE_s *scene, struct NUGCUTLOCATORSYS_s *sys,
                       struct instNUGCUTLOCATOR_s *instance, struct NUGCUTLOCATOR_s *data,
                       float time, struct numtx_s *world)
{
    NativeShot *shot = find_shot(scene->def);
    if (!shot) {
        locatorfn_fadeout__retail(scene, sys, instance, data, time, world);
        return;
    }
    NUGCUTPCLOCATORPOSE_s pose;
    if (!instance->flags && NuGCutPCLocatorSample(shot->clip, data - sys->locators, time, &pose) && pose.visible) {
        instance->flags = 1;
        float remaining = SDL_max(1.0f, scene->def->duration - time);
        fade_rate = SDL_max(1, (int)(255.0f / remaining));
    }
}

bool nw_logos_owns(const struct NUGCUTSCENE_s *def) { return find_shot(def) != NULL; }

/* A CSP character's face weights at time, a layer each (as nw_rndr_hgobj takes them; frame memory). False: not a
   CSP's character. */
bool nw_logos_faces(struct NUGCUTCHAR_s *c, float time, NwMorphWeights *faces)
{
    unsigned character;
    NativeShot *shot = find_track(c, true, &character);
    if (!shot) return false;
    SDL_memset(faces, 0, 8 * sizeof(*faces));
    for (unsigned layer = 0; layer < shot->skeletons[character].face_layers && layer < 8; layer++) {
        uint32_t n = NuGCutPCFaceWeightCount(shot->clip, character, layer);
        if (!n) continue;
        float *values = nw_rndr_alloc((size_t)n * sizeof(*values));
        for (uint32_t channel = 0; channel < n; channel++) {
            NuGCutPCFaceLayerWeight(shot->clip, character, layer, channel, time, &values[channel]);
        }
        faces[layer] = (NwMorphWeights){values, n};
    }
    return true;
}

bool nw_logos_render(struct instNUGCUTSCENE_s *scene, struct NUGCUTCHAR_s *c, float time)
{
    NativeShot *shot = find_shot(scene->def);
    if (!shot) return false;
    int visible;
    struct numtx_s world, palette[256];
    /* as game/cut's AppCutSceneCharacterRender (70-widescreen): the root and visibility of the shot's wide_hold frame
       in widescreen, the pose of now */
    NuGCutCharAnimProcess(c, nw_wide_cut_frame(scene, c, time), &world, &visible, NULL, NULL, NULL);
    if (!visible) return true;
    if (scene->flags & NUGCUTSCENE_MATRIXSET) NuMtxMul(&world, &world, &scene->mtx);
    struct NUHGOBJ_s *model = c->character;
    if (nw_logos_palette(c, time, palette)) {
        nw_cutplay_overlay(model, time, palette);
        short layers[] = {0,1,2,3,4,5,6,7};
        NwMorphWeights faces[8];
        nw_logos_faces(c, time, faces);
        nw_rndr_hgobj(model, &world, model->num_layers, layers, palette, faces);
        for (unsigned i = c->first_locator; i < (unsigned)c->first_locator + c->nlocators; i++) {
            struct NUGCUTLOCATOR_s *loc = &shot->locator_sys.locators[i];
            struct numtx_s attached;
            struct numtx_s *parent = &world;
            if (loc->joint_ix != UINT8_MAX) {
                NuMtxMul(&attached, &palette[loc->joint_ix], &world);
                parent = &attached;
            }
            instNuGCutLocatorUpdate(scene, &shot->locator_sys, &scene->locatorsys->locators[i], loc, time, parent);
        }
    }
    return true;
}

bool nw_logos_skip(bool *on, float *to, float *hint)
{
    if (!title.definition.camdef || !title.config || !title.config->skip_given) return false;
    *on = title.config->skip_on;
    *to = title.config->skip_to;     /* NAN: not given */
    *hint = title.config->skip_hint; /* seconds, NAN: not given */
    return true;
}

char *nw_logos_beside(bool *loop)
{
    if (!title.definition.camdef) return NULL;
    *loop = config->beside[0].looping;
    return beside_cut;
}

const NUGCUTPCCONFIG_s *nw_logos_shot_config(const struct NUGCUTSCENE_s *def)
{
    NativeShot *shot = find_shot(def);
    return shot ? shot->config : NULL;
}
