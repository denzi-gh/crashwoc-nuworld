#include "game/cut.h"
#include "port/opening/internal.h"
#include "port/gcutpc/nugcutpc_config.h"
#include "port/opening/logos.h"
#include "gfx/interp.h"
#include "gfx/rndr.h"
#include "gameplay/gameplay.h"

typedef struct LogoSkeleton {
    struct NUHGOBJ_s *model;
    NUGCUTPCBONE_s *bones;
    unsigned face_layers;
} LogoSkeleton;

typedef struct NativeShot {
    struct NativeShot *next;
    NUGCUTPCSCENE_s *clip;
    LogoSkeleton *skeletons;
    struct NUGCUTSCENE_s definition;
    struct NUGCUTRIGIDSYS_s rigid_sys;
    struct NUGCUTCHARSYS_s char_sys;
    struct NUGCUTCAMSYS_s camera_sys;
    struct NUGCUTLOCATORSYS_s locator_sys;
} NativeShot;

static NativeShot title, *title_shots, *intro_shots;
static bool awaiting_cast;
static NUGCUTPCCONFIG_s *config;
static struct csc_s cast[33];
static char clip_path[256], next_cut[256], beside_cut[256];
static char *next_fallback;
static struct NUGCUTSCENE_s *load_shot(const char *path, struct csc_s *models, NativeShot **list, const char *sequence);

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
    NuGCutPCSceneFree(shot->clip);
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

static bool available(const char *cut)
{
    if (NuFileSize((char *)cut) > 0) return true;
    char path[256];
    shot_csp_path(cut, path, sizeof(path));
    const NwTexAnimIO *io = &nw_opening_io;
    NwTexAnimFile file;
    if (!io->read(io->context, path, &file)) return false;
    io->release(io->context, &file);
    return true;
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

void nw_logos_close(void)
{
    nw_logos_release_clip();
    /* The shared model and scene caches borrow paths from the TXT until movie close. */
    NuGCutPCConfigFree(config);
    config = NULL;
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

static bool read_title(void)
{
    NwTexAnimFile file;
    NUGCUTPCERROR_s error = {0};
    const NwTexAnimIO *io = &nw_opening_io;
    const char *index = "levels/b/movies.txt";
    if (!io->read(io->context, index, &file)) return false;
    NUGCUTPCMOVIES_s *movies = NuGCutPCMoviesRead(file.bytes, file.size, index, &error);
    io->release(io->context, &file);
    const char *base = movies ? NuGCutPCMovieCut(movies, 0) : NULL;
    char txt[sizeof clip_path];
    bool fits = base && SDL_snprintf(clip_path, sizeof clip_path, "%s.csp", base) < (int)sizeof clip_path &&
        SDL_strlen(clip_path) >= 16;
    if (fits) SDL_snprintf(txt, sizeof txt, "%s.txt", base);
    NuGCutPCMoviesFree(movies);
    if (!fits || !io->read(io->context, clip_path, &file)) return false;
    title.clip = NuGCutPCSceneLoad(file.bytes, file.size, &error);
    io->release(io->context, &file);
    if (!title.clip || !io->read(io->context, txt, &file)) return false;
    config = NuGCutPCConfigure(file.bytes, file.size, txt, &error);
    io->release(io->context, &file);
    if (!config || config->scene_count != 1 || !config->character_count || config->character_count > 32 ||
        config->sfx_count > 1 || config->on_end != NUGCUTPC_END_TITLE_MENU || !config->next_cut_scene ||
        SDL_snprintf(next_cut, sizeof next_cut, "%s.cut", config->next_cut_scene) >= (int)sizeof next_cut ||
        SDL_strlen(next_cut) < 16 || !available(next_cut) || NuFileSize((char *)config->scenes[0].path) <= 0)
        return false;
    if (config->beside_count != 1 || SDL_snprintf(beside_cut, sizeof beside_cut, "%s.cut", config->beside[0].cut)
        >= (int)sizeof beside_cut || !available(beside_cut)) return false;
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

/* Only the descriptor supplied below resolves to this definition. Other shots use their own loaders. */
struct NUGCUTSCENE_s *nw_logos_definition(char **name)
{
    if (*name == next_cut && next_fallback) {
        char path[sizeof next_cut];
        shot_csp_path(next_cut, path, sizeof(path));
        struct NUGCUTSCENE_s *def = load_shot(path, cast, &title_shots, "title");
        if (!def && NuFileSize(next_cut) <= 0) *name = next_fallback;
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
    *name = "levels\\b\\logos\\logos1.cut";
    return NULL;
}

static struct NUGCUTSCENE_s *load_shot(const char *path, struct csc_s *models, NativeShot **list, const char *sequence)
{
    const NwTexAnimIO *io = &nw_opening_io;
    NwTexAnimFile file;
    if (!io->read(io->context, path, &file)) return NULL;
    NativeShot *shot = SDL_calloc(1, sizeof(*shot));
    NUGCUTPCERROR_s error = {0};
    if (shot) shot->clip = NuGCutPCSceneLoad(file.bytes, file.size, &error);
    io->release(io->context, &file);
    if (shot && shot->clip && build_definition(shot) && bind_scene(shot, models)) {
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

struct NUGCUTSCENE_s *nw_csp_load_intro_shot(const char *path, struct csc_s *models)
{
    return load_shot(path, models, &intro_shots, "intro");
}

struct NUGCUTSCENE_s *nw_logos_beside_definition(const char *cut)
{
    char path[sizeof beside_cut];
    shot_csp_path(cut, path, sizeof(path));
    return load_shot(path, cast, &title_shots, "title");
}

s32 LoadCutComponents(struct cutscenedesc_s *shots, struct csc_s *characters)
{
    if (!title.clip && cutmovie == 0 && nw_opening_on() && !nw_profile.title_menu && shots[0].cutname &&
        !SDL_strcasecmp(shots[0].cutname, "levels\\b\\logos\\logos1.cut")) {
        if (read_title() && build_definition(&title)) {
            awaiting_cast = true;
            struct cutscenedesc_s native[] = {
                {(char *)config->scenes[0].path, clip_path, config->sfx_count ? config->sfx[0].id : -1, config->render_group},
                {(char *)config->scenes[0].path, next_cut, shots[1].sfxid, shots[1].debgroup}, {0}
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
    if (!NuGCutPCCharacterPalette(shot->clip, index, time, skeleton->bones, joints, palette, scales)) return false;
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
        if (NuGCutPCRigidVisible(shot->clip, i, time)) special->instance->flagword |= 1;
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

bool nw_logos_render(struct instNUGCUTSCENE_s *scene, struct NUGCUTCHAR_s *c, float time)
{
    NativeShot *shot = find_shot(scene->def);
    if (!shot) return false;
    int visible;
    struct numtx_s world, palette[256];
    NuGCutCharAnimProcess(c, time, &world, &visible, NULL, NULL, NULL);
    if (!visible) return true;
    if (scene->flags & NUGCUTSCENE_MATRIXSET) NuMtxMul(&world, &world, &scene->mtx);
    struct NUHGOBJ_s *model = c->character;
    if (nw_logos_palette(c, time, palette)) {
        nw_cutplay_overlay(model, time, palette);
        short layers[] = {0,1,2,3,4,5,6,7};
        unsigned character = (unsigned)(c - shot->char_sys.chars);
        NwMorphWeights faces[8] = {0};
        for (unsigned layer = 0; layer < shot->skeletons[character].face_layers; layer++) {
            uint32_t n = NuGCutPCFaceWeightCount(shot->clip, character, layer);
            if (!n) continue;
            float *values = nw_rndr_alloc((size_t)n * sizeof(*values));
            for (uint32_t channel = 0; channel < n; channel++) {
                NuGCutPCFaceLayerWeight(shot->clip, character, layer, channel, time, &values[channel]);
            }
            faces[layer] = (NwMorphWeights){values, n};
        }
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

char *nw_logos_beside(bool *loop)
{
    if (!title.definition.camdef) return NULL;
    *loop = config->beside[0].looping;
    return beside_cut;
}
