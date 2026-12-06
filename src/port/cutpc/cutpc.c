/* NXG CUT shots played by the game's cut runtime (port/cutpc/cutpc.h). */
#include "port/cutpc/cutpc.h"

#include <math.h>

#include <SDL3/SDL.h>

#include "nu_types.h"
#include "numath/numtx.h"
#include "numath/nuvec.h"
#include "nu3d/nucamera.h"
#include "nu3d/nuhgobj.h"
#include "nu3d/nugscn.h"
#include "gamelib/gcutscn.h"
#include "gamelib/gcutscn.retail.h"
#include "game/cut.h"
#include "game/cut.retail.h"
#include "gfx/interp.h"
#include "gfx/rndr.h"
#include "port/cutplay.h"
#include "port/cutrules.h"
#include "port/nutexanm.h"
#include "port/signals.h"
#include "port/subtitles.h"
#include "port/wide.h"
#include "port/gcutpc/nugcutpc_config.h"

/* The game's, in no header. */
extern s32 cutmovie, cutworldix, fade_rate, set_cutscenecammtx;
extern struct instNUGCUTSCENE_s *CutInst[];
extern struct numtx_s cutscenecammtx;
extern struct nucamera_s *pNuCam;
extern const NwTexAnimIO nw_opening_io; /* port/opening/config.c: disc first, then the built-in assets */

typedef struct NxgSkeleton {
    struct NUHGOBJ_s *model;
    NUGCUTPCBONE_s *bones;
    unsigned face_layers;
} NxgSkeleton;

struct NwNxgShot {
    struct NwNxgShot *next;
    const char *group;
    NUGCUTPCSCENE_s *clip;
    bool borrowed; /* clip belongs to the caller */
    NxgSkeleton *skeletons;
    float *frame; /* its cut.NAME.frame signal */
    const NUGCUTPCCONFIG_s *config; /* its TXT, when it has one */
    NUGCUTPCCONFIG_s *own;          /* config, when the shot read it itself */
    struct NUGCUTSCENE_s definition;
    struct NUGCUTRIGIDSYS_s rigid_sys;
    struct NUGCUTCHARSYS_s char_sys;
    struct NUGCUTCAMSYS_s camera_sys;
    struct NUGCUTLOCATORSYS_s locator_sys;
};

static NwNxgShot *shots; /* the registry */
static NwNxgUnlistedFn unlisted;

static void free_shot(NwNxgShot *shot)
{
    nw_cut_rules_bind(&shot->definition, NULL); /* its TXT, borrowed by the rules, goes with it */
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
    SDL_free(shot);
}

void nw_cutpc_release(NwNxgShot *shot)
{
    if (!shot) return;
    for (NwNxgShot **at = &shots; *at; at = &(*at)->next) {
        if (*at == shot) {
            *at = shot->next;
            break;
        }
    }
    free_shot(shot);
}

void nw_cutpc_release_group(const char *group)
{
    for (NwNxgShot **at = &shots; *at;) {
        NwNxgShot *shot = *at;
        if (!shot->group || !group || SDL_strcmp(shot->group, group)) {
            at = &shot->next;
            continue;
        }
        *at = shot->next;
        free_shot(shot);
    }
}

NwNxgShot *nw_cutpc_shot(const struct NUGCUTSCENE_s *def)
{
    for (NwNxgShot *shot = shots; def && shot; shot = shot->next)
        if (def == &shot->definition) return shot;
    return NULL;
}

bool nw_cutpc_owns(const struct NUGCUTSCENE_s *def) { return nw_cutpc_shot(def) != NULL; }

struct NUGCUTSCENE_s *nw_cutpc_definition(NwNxgShot *shot) { return shot ? &shot->definition : NULL; }

unsigned nw_cutpc_character_count(const NwNxgShot *shot) { return shot ? shot->char_sys.count : 0; }

const NUGCUTPCCONFIG_s *nw_cutpc_shot_config(const struct NUGCUTSCENE_s *def)
{
    NwNxgShot *shot = nw_cutpc_shot(def);
    return shot ? shot->config : NULL;
}

/* The shot (and the index in it) whose character or rigid table holds desc. */
static NwNxgShot *find_track(const void *desc, bool character, unsigned *index)
{
    for (NwNxgShot *shot = shots; shot; shot = shot->next) {
        unsigned count = character ? shot->char_sys.count : shot->rigid_sys.count;
        size_t stride = character ? sizeof(struct NUGCUTCHAR_s) : sizeof(struct NUGCUTRIGID_s);
        const void *first = character ? (const void *)shot->char_sys.chars : shot->rigid_sys.rigids;
        uintptr_t offset = (uintptr_t)desc - (uintptr_t)first;
        if (offset < count * stride && offset % stride == 0) {
            *index = offset / stride;
            return shot;
        }
    }
    return NULL;
}

/* ---- The descriptor ---- */

static bool build_definition(NwNxgShot *shot)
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

NwNxgShot *nw_cutpc_open(NUGCUTPCSCENE_s *clip, bool borrowed, const char *group)
{
    NwNxgShot *shot = clip ? SDL_calloc(1, sizeof(*shot)) : NULL;
    if (!shot) {
        if (clip && !borrowed) NuGCutPCSceneFree(clip);
        return NULL;
    }
    shot->clip = clip;
    shot->borrowed = borrowed;
    shot->group = group;
    if (!build_definition(shot)) {
        free_shot(shot);
        return NULL;
    }
    shot->next = shots;
    shots = shot;
    return shot;
}

/* NXG CUT 1.0 joint channels and the GHG orientation/pivot use authoring coordinates; the renderer and GHG bind matrices
   use game coordinates. The Z reflection is its own inverse. */
static void change_joint_basis(NUGCUTPCMTX_s *matrix)
{
    for (unsigned i = 0; i < 4; i++) {
        if (i == 2) continue;
        matrix->m[4*i + 2] = -matrix->m[4*i + 2];
        matrix->m[8 + i] = -matrix->m[8 + i];
    }
}

bool nw_cutpc_bind(NwNxgShot *shot, struct csc_s *models)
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
        for (int j = 0; j < model->num_joints; j++) {
            NUGCUTPCBONE_s *bone = &shot->skeletons[i].bones[j];
            const struct NUJOINTDATA_s *joint = &model->joints[j];
            unsigned parent = (unsigned char)joint->parent_ix;
            if (parent != 255 && parent >= (unsigned)j) return false;
            bone->parent = parent == 255 ? NUGCUTPC_NO_JOINT : parent;
            bone->has_pivot = (joint->flags & 8) != 0;
            SDL_memcpy(bone->pivot, &joint->locator_offset, sizeof(bone->pivot));
            SDL_memcpy(&bone->bind_local, &model->T[j], sizeof(bone->bind_local));
            change_joint_basis(&bone->bind_local);
            SDL_memcpy(&bone->orientation, &joint->orient, sizeof(bone->orientation));
        }
    }
    for (unsigned i = 0; i < shot->locator_sys.count; i++) {
        NUGCUTPCLOCATORPOSE_s pose;
        NuGCutPCLocatorSample(shot->clip, i, 1, &pose);
        if (pose.parent_kind == NUGCUTPC_PARENT_CHARACTER && pose.joint != NUGCUTPC_NO_JOINT &&
            pose.joint >= (unsigned)shot->skeletons[pose.parent].model->num_joints) return false;
    }
    return true;
}

/* The TXT beside an NXG CUT, NULL (logged when it does not read) without one. */
static NUGCUTPCCONFIG_s *read_sidecar(const char *nxg_path)
{
    const char *dot = SDL_strrchr(nxg_path, '.');
    if (dot && dot - nxg_path >= 4 && SDL_strncasecmp(dot - 4, "_nxg", 4) == 0) dot -= 4;
    char txt[256];
    NwTexAnimFile file;
    const NwTexAnimIO *io = &nw_opening_io;
    if (!dot || SDL_snprintf(txt, sizeof(txt), "%.*s.txt", (int)(dot - nxg_path), nxg_path) >= (int)sizeof(txt) ||
        !io->read(io->context, txt, &file)) return NULL;
    NUGCUTPCERROR_s error = {0};
    NUGCUTPCCONFIG_s *config = NuGCutPCConfigure(file.bytes, file.size, txt, &error);
    io->release(io->context, &file);
    if (!config) SDL_Log("opening: %s: %s", txt, error.text);
    return config;
}

void nw_cutpc_configure(NwNxgShot *shot, const char *path, const NUGCUTPCCONFIG_s *config)
{
    shot->config = config ? config : (shot->own = read_sidecar(path));
    nw_cut_rules_bind(&shot->definition, shot->config);
    shot->frame = nw_cutpc_events(path, shot->config);
}

struct NUGCUTSCENE_s *nw_cutpc_load(const char *path, struct csc_s *models, const char *group, const char *label,
                                    const NUGCUTPCCONFIG_s *config, const NUGCUTPCSCENE_s *scene)
{
    NUGCUTPCERROR_s error = {0};
    NUGCUTPCSCENE_s *clip = (NUGCUTPCSCENE_s *)scene;
    if (!clip) {
        const NwTexAnimIO *io = &nw_opening_io;
        NwTexAnimFile file;
        if (io->read(io->context, path, &file)) {
            clip = NuGCutPCSceneLoad(file.bytes, file.size, &error);
            io->release(io->context, &file);
        }
    }
    NwNxgShot *shot = nw_cutpc_open(clip, scene != NULL, group);
    if (shot && nw_cutpc_bind(shot, models)) {
        nw_cutpc_configure(shot, path, config);
        SDL_Log("opening: native %s shot %s with %u GHG skeletons", label, path, shot->char_sys.count);
        return &shot->definition;
    }
    SDL_Log("opening: cannot bind %s: %s", path, error.text[0] ? error.text : "unsupported scene or cast");
    nw_cutpc_release(shot);
    return NULL;
}

/* ---- What the cut runtime asks for ---- */

bool nw_cutpc_camera(struct NUGCUTSCENE_s *def, int index, float time, struct numtx_s *out)
{
    NwNxgShot *shot = nw_cutpc_shot(def);
    if (!shot) return false;
    if (index == -1) index = NuGCutPCCameraShown(shot->clip, time);
    if ((unsigned)index >= NuGCutPCCameraCount(shot->clip)) return false;
    NUGCUTPCMTX_s matrix;
    NuGCutPCCameraMatrix(shot->clip, index, time, &matrix);
    SDL_memcpy(out, &matrix, sizeof(*out));
    return true;
}

/* Widescreen: the shot's wide_lead lines (its TXT, port/cutrules.h). Before at, the object is already flying: its way
   at at, back along its speed over the 10 frames after (held at from's place before from). offset: how far that
   moves it from where the shot has it at time. False: no lead now. */
#define NW_WIDE_LEAD_SPEED_FRAMES 10.0f
static const NwCutLead *wide_lead(NwNxgShot *shot, float time, float offset[3], uint32_t *rigid)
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
static bool wide_lead_visible(NwNxgShot *shot, uint32_t rigid, float time, bool visible)
{
    float offset[3];
    uint32_t r;
    const NwCutLead *lead = wide_lead(shot, time, offset, &r);
    return visible || (lead && r == rigid && time >= lead->from);
}

bool nw_cutpc_body(struct NUGCUTCHAR_s *desc, float time, NUGCUTPCCHARPOSE_s *pose)
{
    unsigned index;
    NwNxgShot *shot = find_track(desc, true, &index);
    return shot && NuGCutPCCharacterSample(shot->clip, index, time, pose);
}

bool nw_cutpc_rigid(struct NUGCUTRIGID_s *desc, float time, struct numtx_s *out)
{
    unsigned index;
    NwNxgShot *shot = find_track(desc, false, &index);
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

bool nw_cutpc_palette(struct NUGCUTCHAR_s *character, float time, struct numtx_s *out)
{
    unsigned index;
    NwNxgShot *shot = find_track(character, true, &index);
    if (!shot || !shot->skeletons) return false;
    NxgSkeleton *skeleton = &shot->skeletons[index];
    int joints = skeleton->model->num_joints;
    NUGCUTPCMTX_s palette[256];
    float scales[256][3];
    if (!NuGCutPCCharacterPalette(shot->clip, index, time, skeleton->bones, joints, palette, scales)) return false;
    for (int j = 0; j < joints; j++) change_joint_basis(&palette[j]);
    SDL_memcpy(out, palette, joints * sizeof(*out));
    return true;
}

bool nw_cutpc_locator(struct NUGCUTSCENE_s *def, unsigned index, float time, NUGCUTPCLOCATORPOSE_s *pose)
{
    NwNxgShot *shot = nw_cutpc_shot(def);
    return shot && NuGCutPCLocatorSample(shot->clip, index, time, pose);
}

bool nw_cutpc_update_camera(struct instNUGCUTSCENE_s *scene, float time)
{
    NwNxgShot *shot = nw_cutpc_shot(scene->def);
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
        nw_cutpc_camera(scene->def, camera, time, &cutscenecammtx);
        if (scene->flags & NUGCUTSCENE_MATRIXSET) NuMtxMul(&cutscenecammtx, &cutscenecammtx, &scene->mtx);
        set_cutscenecammtx = 1;
    }
    return true;
}

/* ---- The cut runtime's functions (port/units.toml wraps; the game's own are ...__retail) ---- */

/* The shot's TXT rules for an object (port/cutrules.h): widen, its axes with the picture's width. */
static void rigid_rules(struct NUGCUTRIGID_s *rigid, struct numtx_s *mtx)
{
    float factor = nw_cut_rules_widen(nw_cut_rules_of_rigid(rigid), rigid->name);
    if (factor <= 0) return;
    float scale = (float)nw_wide_width() / 640.0f * factor;
    for (int i = 0; i < 3; i++) {
        (&mtx->_00)[i] *= scale;
        (&mtx->_10)[i] *= scale;
        (&mtx->_20)[i] *= scale;
    }
}

/* The shot's TXT rules for a character shown (port/cutrules.h): root_scale, a root animation (which has no scale)
   keeping the scale of the character's file matrix. */
static void character_rules(struct NUGCUTCHAR_s *desc, struct numtx_s *mtx, int *is_visible, bool nxg)
{
    if (!is_visible || !*is_visible || !(nxg || desc->char_anim) ||
        !nw_cut_rules_root_scale(nw_cut_rules_of_character(desc), desc->name)) return;
    for (int i = 0; i < 3; i++) {
        const float *axis = &desc->mtx._00 + 4 * i;
        float l = sqrtf(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]); /* as the opening measured it */
        if (SDL_fabsf(l - 1) > 1e-3f) {
            for (int j = 0; j < 3; j++) (&mtx->_00)[4 * i + j] *= l;
        }
    }
}

void NuGCutRigidCalcMtx(struct NUGCUTRIGID_s *rigid, float time, struct numtx_s *mtx)
{
    if (!nw_cutpc_rigid(rigid, time, mtx)) NuGCutRigidCalcMtx__retail(rigid, time, mtx);
    rigid_rules(rigid, mtx);
    if (nw_cutpc_rules.rigid) nw_cutpc_rules.rigid(rigid, time, mtx);
}

void NuGCutCharAnimProcess(struct NUGCUTCHAR_s *desc, float time, struct numtx_s *mtx, int *is_visible,
                           unsigned int *animix, float *animrate, float *blendframes)
{
    NUGCUTPCCHARPOSE_s pose;
    bool nxg = nw_cutpc_body(desc, time, &pose);
    if (nxg) {
        SDL_memcpy(mtx, &pose.matrix, sizeof(*mtx));
        if (is_visible) *is_visible = pose.visible;
        if (animix) *animix = pose.animix >= 0 && pose.animix <= 255 ? (unsigned)pose.animix : 255;
        if (animrate) *animrate = pose.animrate;
        if (blendframes) *blendframes = pose.blendframes;
    } else NuGCutCharAnimProcess__retail(desc, time, mtx, is_visible, animix, animrate, blendframes);
    character_rules(desc, mtx, is_visible, nxg);
    if (nw_cutpc_rules.character) nw_cutpc_rules.character(desc, time, mtx, is_visible, nxg);
}

extern s32 fade_rate, fadeval;
extern int nw_hz; /* the game's ticks a second: 50 or 60 (src/port/hz.c) */
static bool movie_starting;                       /* StartCutMovie has run; the first shot's camera not yet */
static const struct instNUGCUTSCENE_s *wiping;    /* the shot fading out (wipe_out) */

void nw_cutpc_movie_started(void)
{
    movie_starting = true;
    wiping = NULL;
}

/* The shot drawn's fades from its TXT, before the frame's UpdateFade. fade_in: the movie's first shot comes in from
   black over that many seconds, in place of PlayCutMovie's own fade in (the black and 10 a tick at 50 Hz, 8 at 60:
   0.51 s); a fade something else has set since (the opening's) is left alone.
   wipe_out: the shot goes out to black over its last 0.51 s, as locatorfn_fadeout does (the next shot, if any, fades
   in as CutSceneNextFunction does). snap_out, or neither: the cut as the game makes it. */
static void shot_fades(struct instNUGCUTSCENE_s *scene)
{
    if (cutworldix < 0 || cutworldix >= 32 || scene != CutInst[cutworldix]) return;
    const NUGCUTPCCONFIG_s *txt = nw_cut_config(scene->def);
    if (movie_starting) {
        movie_starting = false;
        if (txt && isfinite(txt->fade_in) && txt->fade_in > 0 && fadeval == 0xFF &&
            fade_rate == (nw_hz == 60 ? -8 : -10)) {
            float ticks = txt->fade_in * (float)nw_hz;
            fade_rate = ticks <= 1.0f ? -255 : -SDL_max(1, (int)(255.0f / ticks));
        }
    }
    if (!txt || !txt->wipe_out || wiping == scene || !isfinite(txt->fpsec) || !(txt->fpsec > 0)) return;
    float left = (scene->def->duration - scene->time) / txt->fpsec * (float)nw_hz; /* game ticks */
    if (left > 0.51f * (float)nw_hz) return;
    wiping = scene;
    fade_rate = SDL_max(1, (int)(255.0f / SDL_max(1.0f, left)));
}

/* Once a game frame, each cut's camera: the NXG CUT's or the game's, then the scene effects on the cut's time (ATS, before
   its objects are placed), the rules, the shot's fades, and the main shot's lens over the game camera's. */
void instNuGCutCamSysUpdate(struct instNUGCUTSCENE_s *scene, float time)
{
    shot_fades(scene);
    nw_cutpc_lens_restore();
    if (!nw_cutpc_update_camera(scene, time)) instNuGCutCamSysUpdate__retail(scene, time);
    nw_texanim_scene_cut(scene);
    if (nw_cutpc_rules.camera) nw_cutpc_rules.camera(scene, time);
    nw_cutpc_lens_apply(cutmovie >= 0 && cutworldix >= 0 ? CutInst[cutworldix] : NULL);
}

/* game/cut.c's lights of the shot drawn. */
extern struct nuvec_s cutdir[3], cutambcol;
extern struct nucolour3_s cutdircol[3];
extern struct NUGCUTSCENE_s *CutScene[];
void SetLights(struct nucolour3_s *col0, struct nuvec_s *dir0, struct nucolour3_s *col1, struct nuvec_s *dir1,
               struct nucolour3_s *col2, struct nuvec_s *dir2, struct nuvec_s *amb);

/* Each frame, the lights of the shot drawn: its TXT's when it gives them (ambient, light; tools/cut_txt.py wrote the
   game's own into the original shots'), set as the game sets its own (each direction made unit length); else the
   game's (the level's, or its code's). A light the TXT leaves out is dark, an ambient it leaves out black. */
void SetCutSceneLights(void)
{
    const NUGCUTPCCONFIG_s *txt = cutworldix >= 0 && cutworldix < 32 ? nw_cut_config(CutScene[cutworldix]) : NULL;
    if (!txt || (isnan(txt->ambient[0]) && !txt->light_count)) {
        SetCutSceneLights__retail();
        return;
    }
    for (int i = 0; i < 3; i++) {
        cutdircol[i].r = cutdircol[i].g = cutdircol[i].b = 0;
        cutdir[i].x = cutdir[i].y = cutdir[i].z = 0;
    }
    cutambcol.x = isnan(txt->ambient[0]) ? 0 : txt->ambient[0];
    cutambcol.y = isnan(txt->ambient[1]) ? 0 : txt->ambient[1];
    cutambcol.z = isnan(txt->ambient[2]) ? 0 : txt->ambient[2];
    for (uint32_t i = 0; i < txt->light_count; i++) {
        const NUGCUTPCLIGHT_s *l = &txt->lights[i];
        if (l->index < 0 || l->index > 2) continue;
        if (!isnan(l->colour[0])) {
            cutdircol[l->index].r = l->colour[0];
            cutdircol[l->index].g = l->colour[1];
            cutdircol[l->index].b = l->colour[2];
        }
        if (!isnan(l->dir[0])) {
            cutdir[l->index].x = l->dir[0];
            cutdir[l->index].y = l->dir[1];
            cutdir[l->index].z = l->dir[2];
            NuVecNorm(&cutdir[l->index], &cutdir[l->index]);
        }
    }
    SetLights(&cutdircol[0], &cutdir[0], &cutdircol[1], &cutdir[1], &cutdircol[2], &cutdir[2], &cutambcol);
}

/* Keep each emitter's fractional timer and the game's debris effect binding. */
void instNuGCutDebrisLocatorUpdate(struct NUGCUTLOCATORSYS_s *sys, struct instNUGCUTLOCATOR_s *instance,
                                   struct NUGCUTLOCATOR_s *data, float time, struct numtx_s *world)
{
    struct NUGCUTLOCATOR_s sampled;
    NUGCUTPCLOCATORPOSE_s pose;
    NwNxgShot *shot = NULL;
    for (NwNxgShot *candidate = shots; candidate && !shot; candidate = candidate->next)
        if (sys == &candidate->locator_sys) shot = candidate;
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
    NwNxgShot *shot = nw_cutpc_shot(scene->def);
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

/* An NXG CUT character's face weights at time, a layer each (as nw_rndr_hgobj takes them; frame memory). False: not a
   NXG CUT's character. */
bool nw_cutpc_faces(struct NUGCUTCHAR_s *c, float time, NwMorphWeights *faces)
{
    unsigned character;
    NwNxgShot *shot = find_track(c, true, &character);
    if (!shot || !shot->skeletons) return false;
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

bool nw_cutpc_render(struct instNUGCUTSCENE_s *scene, struct NUGCUTCHAR_s *c, float time)
{
    NwNxgShot *shot = nw_cutpc_shot(scene->def);
    if (!shot) return false;
    int visible;
    struct numtx_s world, palette[256];
    /* as game/cut's AppCutSceneCharacterRender (70-widescreen): the root and visibility of the shot's wide_hold frame
       in widescreen, the pose of now */
    NuGCutCharAnimProcess(c, nw_wide_cut_frame(scene, c, time), &world, &visible, NULL, NULL, NULL);
    if (!visible) return true;
    if (scene->flags & NUGCUTSCENE_MATRIXSET) NuMtxMul(&world, &world, &scene->mtx);
    struct NUHGOBJ_s *model = c->character;
    if (nw_cutpc_palette(c, time, palette)) {
        nw_cutplay_overlay(model, time, palette);
        short layers[] = {0,1,2,3,4,5,6,7};
        NwMorphWeights faces[8];
        nw_cutpc_faces(c, time, faces);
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

/* ---- The main shot: signals, lens, subtitles, events ---- */

void nw_cutpc_set_unlisted(NwNxgUnlistedFn source) { unlisted = source; }

typedef struct CutSignal {
    float *output;
    float previous;
} CutSignal;

static CutSignal *cut_signals;
static uint32_t cut_signal_capacity, cut_signal_count;

void nw_cutpc_signals_restore(void)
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

/* The clip a main shot plays from, with its frame signal and its TXT; NULL for a shot a CUT plays. */
static const NUGCUTPCSCENE_s *main_clip(const struct instNUGCUTSCENE_s *current, float **frame,
                                        const NUGCUTPCCONFIG_s **txt)
{
    NwNxgShot *shot = nw_cutpc_shot(current->def);
    *frame = shot ? shot->frame : NULL;
    *txt = shot ? shot->config : NULL;
    if (shot) return shot->clip;
    return unlisted ? unlisted(current, frame, txt) : NULL;
}

void nw_cutpc_signals_apply(const struct instNUGCUTSCENE_s *current)
{
    nw_cutpc_signals_restore();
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

/* The game camera's lens while an NXG CUT shot sets its own. */
static struct { bool held; float fov, nearclip, farclip; } game_lens;

void nw_cutpc_lens_restore(void)
{
    if (game_lens.held && pNuCam) {
        pNuCam->fov = game_lens.fov;
        pNuCam->nearclip = game_lens.nearclip;
        pNuCam->farclip = game_lens.farclip;
    }
    game_lens.held = false;
}

/* The main shot's lens on the game camera until the next restore. The field of view and the clip planes of the
   camera shown (NXG CUT) come first; a plane it leaves to the game is the TXT's: the latest settings block the shot has
   reached that gives it, else the file's own nearclip or farclip. What neither gives stays the game's. */
void nw_cutpc_lens_apply(const struct instNUGCUTSCENE_s *current)
{
    nw_cutpc_lens_restore();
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
bool nw_cutpc_subtitle(int language, NwSubtitleShown *out)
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

/* The shot's frame as the signal cut.NAME.frame (NAME: the NXG CUT's file name), written while it is the main shot and
   below every frame otherwise, and the events of its TXT (config, which may be NULL): each happens when that frame
   first reaches its own, once until the events are reset. */
float *nw_cutpc_events(const char *nxg_path, const NUGCUTPCCONFIG_s *config)
{
    const char *base = nxg_path, *dot = SDL_strrchr(nxg_path, '.');
    for (const char *c = nxg_path; *c; c++)
        if (*c == '\\' || *c == '/') base = c + 1;
    if (!dot || dot < base) dot = nxg_path + SDL_strlen(nxg_path);
    if (dot - base >= 4 && SDL_strncasecmp(dot - 4, "_nxg", 4) == 0) dot -= 4;
    char name[64];
    if (SDL_snprintf(name, sizeof(name), "cut.%.*s.frame", (int)(dot - base), base) >= (int)sizeof(name)) return NULL;
    SDL_strlwr(name);
    bool made = !nw_signal_find(name);
    float *frame = nw_signal(name);
    if (!frame) return NULL;
    if (made) *frame = -1e9f;
    for (uint32_t i = 0; config && i < config->event_count; i++)
        if (!nw_signal_event(config->events[i].name, NW_EVENT_REACH, frame, config->events[i].frame, 0))
            SDL_Log("opening: %s: event %s: %s", nxg_path, config->events[i].name, SDL_GetError());
    return frame;
}

void nw_cutpc_close(void)
{
    SDL_free(cut_signals);
    cut_signals = NULL;
    cut_signal_capacity = 0;
}
