/* The bridge between the game's character animations and the PC animation clips: see animpc.h. The game's side
   is InstAnimDataLoad / InstAnimDataDestroy / InstClose (game/inst.c) and the four NuHGobjEval… that turn an
   animation into a pose or into blend shape weights (nu3d/nurndr.c); each is wrapped here and falls back to the
   game's own code (<name>__retail) for an animation without a clip.

   What belongs to the PS2 game and not to the clips is kept here, each under its own name: the scale blended the
   wrong way round, the joint offsets (NUJOINTANIM) with their limits in 65536ths of a turn, the angles in those
   same steps, the end of an animation sampled a hundredth of a frame early. The last two are only used to compare. */
#include "port/animpc.h"
#include "port/animpc_internal.h"

#include <math.h>
#include <SDL3/SDL.h>

#include "nu3d/nuanim.h"
#include "nu3d/nuhgobj.h"
#include "numath/numtx.h"
#include "platform/log.h"
#include "port/nuanimpc/nuanimpc.h"
#include "shim/shim.h"
#include "vfs/vfs.h"

#define MAX_JOINTS 256
#define MAX_SHAPES 4096       /* a model's layer takes any number of the clip's weights: the renderer bounds them */
#define WEIGHTS_AT 6          /* where the weights start in the packet NuRndrCreateBlendShapeDeformerWeightsArray makes */
#define CLIP_EXTENSION ".anp"
#define SHAPES_EXTENSION ".bsa"
#define RETAIL_END_BACKOFF 0.01f
#define RETAIL_ANGLE_STEPS 10430.378f /* 65536 steps a turn, a radian's worth */
#define TURN_STEPS 65536

/* NUJOINTANIM_s.flags: what a joint offset adds, and which of its angles it limits. */
enum { OFFSET_ROTATION = 0x1, OFFSET_POSITION = 0x2, OFFSET_SCALE = 0x4, LIMIT_RX = 0x8, LIMIT_RY = 0x10,
       LIMIT_RZ = 0x20 };

struct nuanimdata_s *InstAnimDataLoad__retail(char *name);
void InstAnimDataDestroy__retail(struct nuanimdata_s *animdata);
void InstClose__retail(void);
void NuHGobjEvalAnim__retail(struct NUHGOBJ_s *, struct nuanimdata_s *, float, int, struct NUJOINTANIM_s *,
                             struct numtx_s *);
void NuHGobjEvalAnimBlend__retail(struct NUHGOBJ_s *, struct nuanimdata_s *, float, struct nuanimdata_s *, float,
                                  float, int, struct NUJOINTANIM_s *, struct numtx_s *);
void NuMtxMulVU0(struct numtx_s *dst, struct numtx_s *a, struct numtx_s *b);
float **NuHGobjEvalDwa__retail(int nlayers, short *layer, struct nuanimdata_s *animdata, float time);
float **NuHGobjEvalDwaBlend__retail(int nlayers, short *layer, struct nuanimdata_s *animdata1, float time1,
                                    struct nuanimdata_s *animdata2, float time2, float blend);
void NuHGobjEval(struct NUHGOBJ_s *hobj, int njanims, struct NUJOINTANIM_s *janim, struct numtx_s *mtx_array);
void *NuRndrStreamAlloc(int qwc);
unsigned int *NuRndrCreateBlendShapeDeformerWeightsArray(unsigned int count);

typedef enum Mode { MODE_UNREAD, MODE_OFF, MODE_ON, MODE_COMPARE } Mode;
typedef enum Part { PART_JOINTS, PART_SHAPES, PART_COUNT } Part; /* what a .ani and a .bsa hold */

/* A clip bound to one of the models that play it. */
typedef struct ModelBind {
    const struct NUHGOBJ_s *model;
    const char *path;     /* the clip's, for the report */
    NUANIMPCBIND_s *bind; /* NULL: the clip does not bind to this model */
    NUANIMPCBONE_s *bones;
} ModelBind;

/* The animation the game holds for one part of a clip: its own, which the clip rides on, or one made here for a
   clip that has no .ani or .bsa (only its length is the game's to read). */
typedef struct Rider {
    const struct nuanimdata_s *legacy;
    struct nuanimdata_s *made;
    unsigned uses;
} Rider;

typedef struct Attached {
    char *path;
    NUANIMPCCLIP_s *clip;
    Rider riders[PART_COUNT];
    ModelBind *binds;
    unsigned bind_count;
} Attached;

static Mode mode = MODE_UNREAD;
static Attached *attached;
static unsigned attached_count;
static NwAnimPCReport report;

static Mode current_mode(void)
{
    if (mode == MODE_UNREAD) {
        const char *env = SDL_getenv("NUWORLD_ANIMPC");
        mode = !env ? MODE_OFF : !SDL_strcasecmp(env, "on") ? MODE_ON : !SDL_strcasecmp(env, "compare") ? MODE_COMPARE
                                                                                                         : MODE_OFF;
    }
    return mode;
}

bool nw_animpc_enabled(void)
{
    return current_mode() != MODE_OFF;
}

bool nw_animpc_comparing(void)
{
    return current_mode() == MODE_COMPARE;
}

/* Attaching. */

static void free_attached(Attached *a)
{
    for (unsigned i = 0; i < a->bind_count; i++) {
        NuAnimPCBindFree(a->binds[i].bind);
        SDL_free(a->binds[i].bones);
    }
    for (int part = 0; part < PART_COUNT; part++) {
        SDL_free(a->riders[part].made);
    }
    SDL_free(a->binds);
    SDL_free(a->path);
    NuAnimPCClipFree(a->clip);
}

static Attached *find_path(const char *path)
{
    for (unsigned i = 0; i < attached_count; i++) {
        if (!SDL_strcasecmp(attached[i].path, path)) {
            return &attached[i];
        }
    }
    return NULL;
}

/* The clip the game's animation stands for, and which part of it. */
static Attached *find_legacy(const struct nuanimdata_s *legacy, Part *part)
{
    for (unsigned i = 0; legacy && i < attached_count; i++) {
        for (int p = 0; p < PART_COUNT; p++) {
            if (attached[i].riders[p].legacy == legacy) {
                if (part) {
                    *part = (Part)p;
                }
                return &attached[i];
            }
        }
    }
    return NULL;
}

static bool is_made(const struct nuanimdata_s *legacy)
{
    Part part;
    Attached *a = find_legacy(legacy, &part);
    return a && a->riders[part].made == legacy;
}

/* The clip's file for one of the game's animations: the same path, the clip's extension. */
static bool clip_path(const char *name, char *out, size_t size, Part *part)
{
    const char *dot = SDL_strrchr(name, '.');
    size_t stem = dot ? (size_t)(dot - name) : SDL_strlen(name);
    *part = dot && !SDL_strcasecmp(dot, SHAPES_EXTENSION) ? PART_SHAPES : PART_JOINTS;
    return SDL_snprintf(out, size, "%.*s" CLIP_EXTENSION, (int)stem, name) < (int)size;
}

/* The files the port ships for the characters (assets/chars: their .TXT), by their place under CHARS/. */
struct nw_embed_file {
    const char *name;
    const unsigned char *data;
    size_t size;
};
extern const struct nw_embed_file nw_chars_assets[];
extern const size_t nw_chars_assets_count;

/* A copy of the built-in file with that disc key, or NULL. */
static void *built_in(const char *key, size_t *size)
{
    static const char folder[] = "CHARS/";
    if (SDL_strncasecmp(key, folder, sizeof(folder) - 1) != 0) {
        return NULL;
    }
    for (size_t i = 0; i < nw_chars_assets_count; i++) {
        if (!SDL_strcasecmp(key + sizeof(folder) - 1, nw_chars_assets[i].name)) {
            void *copy = SDL_malloc(nw_chars_assets[i].size ? nw_chars_assets[i].size : 1);
            if (copy) {
                SDL_memcpy(copy, nw_chars_assets[i].data, nw_chars_assets[i].size);
                *size = nw_chars_assets[i].size;
            }
            return copy;
        }
    }
    return NULL;
}

void *nw_animpc_read(const char *path, size_t *size)
{
    char key[NW_VFS_PATH_MAX];
    NwVfsDevice device;
    const NwVfs *vfs = nw_shim_file_vfs();
    if (!vfs || !nw_vfs_map(path, &device, key) || device != NW_VFS_CDROM) {
        return NULL;
    }
    char *file = nw_vfs_resolve(vfs, key);
    void *bytes = file ? SDL_LoadFile(file, size) : NULL;
    SDL_free(file);
    return bytes ? bytes : built_in(key, size);
}

/* The clip as a loose file of the data folder or of an overlay; NULL without a reason when there is none. */
static NUANIMPCCLIP_s *load_clip(const char *path)
{
    size_t size;
    void *bytes = nw_animpc_read(path, &size);
    if (!bytes) {
        return NULL;
    }
    NUCOREPCERROR_s error;
    NUANIMPCCLIP_s *clip = NuAnimPCClipLoad(bytes, size, &error);
    SDL_free(bytes);
    if (!clip) {
        nw_log_warn(NW_LOG_LOAD, "animpc: %s: %s", path, error.text);
    }
    return clip;
}

static Attached *attach_clip(const char *path)
{
    Attached *found = find_path(path);
    if (found) {
        return found;
    }
    NUANIMPCCLIP_s *clip = load_clip(path);
    Attached *more = clip ? SDL_realloc(attached, (attached_count + 1) * sizeof(*attached)) : NULL;
    if (!more) {
        NuAnimPCClipFree(clip);
        return NULL;
    }
    attached = more;
    attached[attached_count] = (Attached){ .path = SDL_strdup(path), .clip = clip };
    return &attached[attached_count++];
}

static bool clip_has(const Attached *a, Part part)
{
    return part == PART_JOINTS ? NuAnimPCClipJointCount(a->clip) > 0 : NuAnimPCClipLayerCount(a->clip) > 0;
}

bool nw_animpc_clip_parts(const char *path, bool *joints, bool *shapes)
{
    const Attached *a = attach_clip(path);
    if (a) {
        *joints = clip_has(a, PART_JOINTS);
        *shapes = clip_has(a, PART_SHAPES);
    }
    return a != NULL;
}

/* The animation of a clip the game has no file for: all the game reads of it is how long it lasts. */
static struct nuanimdata_s *made_animation(Attached *a, Part part)
{
    Rider *rider = &a->riders[part];
    if (!rider->made && clip_has(a, part)) {
        rider->made = SDL_calloc(1, sizeof(*rider->made));
        if (rider->made) {
            rider->made->time = NuAnimPCClipDuration(a->clip);
            rider->legacy = rider->made;
        }
    }
    rider->uses += rider->made != NULL;
    return rider->made;
}

/* The clip alone for the game's animation: the game's own file is not read. */
static struct nuanimdata_s *clip_alone(Attached *a, Part part, const char *name)
{
    struct nuanimdata_s *made = made_animation(a, part);
    if (made && a->riders[part].uses == 1) {
        nw_log_info(NW_LOG_LOAD, "animpc: %s plays for %s", a->path, name);
    }
    return made;
}

/* When the clips drive the characters, a clip that has the part asked for is all that is loaded: the .ani or
   the .bsa is left on the disc. To compare, the game's file is loaded and the clip rides on it. */
struct nuanimdata_s *InstAnimDataLoad(char *name)
{
    char path[NW_VFS_PATH_MAX];
    Part part;
    Attached *a = nw_animpc_enabled() && clip_path(name, path, sizeof(path), &part) ? attach_clip(path) : NULL;
    if (a && current_mode() == MODE_ON && clip_has(a, part)) {
        return clip_alone(a, part, name);
    }
    struct nuanimdata_s *legacy = InstAnimDataLoad__retail(name);
    if (!a) {
        return legacy;
    }
    if (!legacy) {
        return clip_alone(a, part, name);
    }
    if (a->riders[part].legacy != legacy) {
        a->riders[part].legacy = legacy;
        nw_log_info(NW_LOG_LOAD, "animpc: %s rides on %s", path, name);
    }
    return legacy;
}

static void detach(Attached *a)
{
    free_attached(a);
    *a = attached[--attached_count];
}

static bool unused(const Attached *a)
{
    return !a->riders[PART_JOINTS].legacy && !a->riders[PART_SHAPES].legacy;
}

void InstAnimDataDestroy(struct nuanimdata_s *animdata)
{
    Part part;
    Attached *a = find_legacy(animdata, &part);
    bool made = a && a->riders[part].made == animdata;
    if (made && --a->riders[part].uses > 0) {
        return;
    }
    if (a) {
        SDL_free(a->riders[part].made);
        a->riders[part] = (Rider){ 0 };
        if (unused(a)) {
            detach(a);
        }
    }
    if (!made) {
        InstAnimDataDestroy__retail(animdata);
    }
}

void InstClose(void)
{
    nw_animpc_log_report();
    while (attached_count) {
        detach(&attached[attached_count - 1]);
    }
    nw_animpc_tables_free();
    InstClose__retail();
}

/* Binding a clip to a model, once. */

/* The game's joint matrices and the clips' differ in the sign of the z axis: a matrix from one to the other. */
static void change_basis(struct numtx_s *m)
{
    float *v = (float *)m;
    for (unsigned i = 0; i < 4; i++) {
        if (i != 2) {
            v[4 * i + 2] = -v[4 * i + 2];
            v[8 + i] = -v[8 + i];
        }
    }
}

static NUANIMPCBONE_s *model_bones(const struct NUHGOBJ_s *model)
{
    NUANIMPCBONE_s *bones = SDL_calloc(model->num_joints ? model->num_joints : 1, sizeof(*bones));
    for (int j = 0; bones && j < model->num_joints; j++) {
        const struct NUJOINTDATA_s *joint = &model->joints[j];
        unsigned parent = (unsigned char)joint->parent_ix;
        bones[j].parent = parent == 255 ? NUANIMPC_NO_JOINT : parent;
        bones[j].has_pivot = (joint->flags & 8) != 0;
        SDL_memcpy(bones[j].pivot, &joint->locator_offset, sizeof(bones[j].pivot));
        SDL_memcpy(&bones[j].bind_local, &model->T[j], sizeof(bones[j].bind_local));
        change_basis((struct numtx_s *)&bones[j].bind_local);
        SDL_memcpy(&bones[j].orientation, &joint->orient, sizeof(bones[j].orientation));
    }
    return bones;
}

static NUANIMPCBIND_s *bind_model(const Attached *a, const struct NUHGOBJ_s *model)
{
    const char *joint_names[MAX_JOINTS], *layer_names[MAX_JOINTS];
    uint32_t layer_shapes[MAX_JOINTS];
    for (int j = 0; j < model->num_joints; j++) {
        joint_names[j] = model->joints[j].name;
    }
    for (int l = 0; l < model->num_layers; l++) {
        layer_names[l] = model->layers[l].name;
        layer_shapes[l] = MAX_SHAPES;
    }
    const NUANIMPCMODEL_s names = { joint_names, model->num_joints, layer_names, layer_shapes, model->num_layers };
    NUCOREPCERROR_s error;
    NUANIMPCBIND_s *bind = NuAnimPCBindCreate(a->clip, &names, &error);
    if (!bind) {
        nw_log_warn(NW_LOG_LOAD, "animpc: %s does not bind to its model: %s", a->path, error.text);
    }
    return bind;
}

/* The clip on this model; NULL when it does not bind (said once, when it is first asked). */
static const ModelBind *model_bind(Attached *a, const struct NUHGOBJ_s *model)
{
    for (unsigned i = 0; i < a->bind_count; i++) {
        if (a->binds[i].model == model) {
            return a->binds[i].bind ? &a->binds[i] : NULL;
        }
    }
    ModelBind *more = SDL_realloc(a->binds, (a->bind_count + 1) * sizeof(*more));
    if (!more) {
        return NULL;
    }
    a->binds = more;
    ModelBind *made = &a->binds[a->bind_count++];
    *made = (ModelBind){ .model = model, .path = a->path, .bind = bind_model(a, model), .bones = model_bones(model) };
    return made->bind && made->bones ? made : NULL;
}

/* What the PS2 game does to a joint that a clip does not. */

/* The game blends a joint's scale the wrong way round (nu3d/nuanim.c, NuAnimCurveSetApplyBlendToJoint2: the first
   animation's by the blend, the second's by what is left). It is what the game shows, so the bridge shows it. */
static void retail_scale_blend(const NUANIMPCJOINT_s *from, const NUANIMPCJOINT_s *to, float blend,
                               NUANIMPCJOINT_s *out)
{
    for (int c = NUANIMPC_SX; c <= NUANIMPC_SZ; c++) {
        out->v[c] = from->v[c] * blend + to->v[c] * (1 - blend);
    }
}

/* An angle held between the limits of a joint offset, which are in 65536ths of a turn from -32768 to 32767. */
static float limited_angle(float angle, short low, short high)
{
    int steps = (int)(angle * RETAIL_ANGLE_STEPS) & (TURN_STEPS - 1);
    if (steps >= TURN_STEPS / 2) {
        steps -= TURN_STEPS;
    }
    steps = steps > high ? high : steps < low ? low : steps;
    return (float)steps / RETAIL_ANGLE_STEPS;
}

/* A joint offset (the game turns a head towards something, stretches a limb): added to the joint's channels. */
static void apply_offset(const struct NUJOINTANIM_s *offset, NUANIMPCJOINT_s *joint)
{
    if (offset->flags & OFFSET_ROTATION) {
        if (joint->turned) { /* the game's offsets and limits are angles: the clip's quaternion as angles */
            NuAnimPCQuatEuler(joint->q, &joint->v[NUANIMPC_RX]);
            joint->turned = false;
        }
        joint->flags |= NUANIMPC_ROTATES;
        joint->v[NUANIMPC_RX] += offset->rx;
        joint->v[NUANIMPC_RY] += offset->ry;
        joint->v[NUANIMPC_RZ] += offset->rz;
        if (offset->flags & LIMIT_RX) {
            joint->v[NUANIMPC_RX] = limited_angle(joint->v[NUANIMPC_RX], offset->min_rx, offset->max_rx);
        }
        if (offset->flags & LIMIT_RY) {
            joint->v[NUANIMPC_RY] = limited_angle(joint->v[NUANIMPC_RY], offset->min_ry, offset->max_ry);
        }
        if (offset->flags & LIMIT_RZ) {
            joint->v[NUANIMPC_RZ] = limited_angle(joint->v[NUANIMPC_RZ], offset->min_rz, offset->max_rz);
        }
    }
    if (offset->flags & OFFSET_SCALE) {
        joint->flags |= NUANIMPC_SCALES;
        joint->v[NUANIMPC_SX] += offset->sx;
        joint->v[NUANIMPC_SY] += offset->sy;
        joint->v[NUANIMPC_SZ] += offset->sz;
    }
    if (offset->flags & OFFSET_POSITION) {
        joint->v[NUANIMPC_TX] += offset->tx;
        joint->v[NUANIMPC_TY] += offset->ty;
        joint->v[NUANIMPC_TZ] += offset->tz;
    }
}

/* The game's angles, in whole 65536ths of a turn. Used only to compare: to tell this from other differences. */
static void retail_angle_steps(NUANIMPCJOINT_s *joint)
{
    for (int c = NUANIMPC_RX; c <= NUANIMPC_RZ; c++) {
        joint->v[c] = (float)(int)(joint->v[c] * RETAIL_ANGLE_STEPS) / RETAIL_ANGLE_STEPS;
    }
}

/* Poses. */

/* One clip, or two being blended, on a model, with the joint offsets the game asks. */
typedef struct PoseSource {
    const ModelBind *from, *to; /* to: NULL without a blend */
    float from_time, to_time, blend;
    const struct NUJOINTANIM_s *offsets[MAX_JOINTS]; /* by the model's joint, NULL for none */
    bool as_retail; /* compare: sampled and rounded as the game does */
} PoseSource;

/* The time a clip is sampled at. The game samples an animation's end a hundredth of a frame before it
   (NuAnimDataCalcTime); a clip is sampled on its last frame. */
static float sample_time(const NUANIMPCCLIP_s *clip, float time, bool as_retail)
{
    float last = NuAnimPCClipDuration(clip);
    if (as_retail && time >= last && last > NUANIMPC_FIRST_FRAME) {
        return last - RETAIL_END_BACKOFF;
    }
    return NuAnimPCClipTime(clip, time);
}

static bool sample_bound(const ModelBind *bound, uint32_t joint, float time, bool as_retail, NUANIMPCJOINT_s *out)
{
    const NUANIMPCTRANSFORM_s *track = NuAnimPCBindTrack(bound->bind, joint);
    if (track) {
        NuAnimPCJointSample(track, sample_time(NuAnimPCBindClip(bound->bind), time, as_retail), out);
    }
    return track != NULL;
}

static bool source_joint(const void *owner, uint32_t joint, NUANIMPCJOINT_s *out)
{
    const PoseSource *source = owner;
    if (!source->to) {
        if (!sample_bound(source->from, joint, source->from_time, source->as_retail, out)) {
            return false;
        }
    } else {
        NUANIMPCJOINT_s from, to;
        if (!sample_bound(source->from, joint, source->from_time, source->as_retail, &from) ||
            !sample_bound(source->to, joint, source->to_time, source->as_retail, &to)) {
            return false;
        }
        NuAnimPCJointBlend(&from, &to, source->blend, out);
        retail_scale_blend(&from, &to, source->blend, out);
    }
    if (source->offsets[joint]) {
        apply_offset(source->offsets[joint], out);
    }
    if (source->as_retail) {
        retail_angle_steps(out);
    }
    return true;
}

/* The joint offsets the game asks, by the model's joint (nu3d/nurndr.c does the same lookup). */
static void find_offsets(const struct NUHGOBJ_s *model, int count, struct NUJOINTANIM_s *offsets, PoseSource *source)
{
    SDL_memset(source->offsets, 0, sizeof(source->offsets));
    for (int i = 0; i < count; i++) {
        if (offsets[i].joint_id < model->num_joint_ixs && model->joint_ixs[offsets[i].joint_id] != 0xFF) {
            source->offsets[model->joint_ixs[offsets[i].joint_id]] = &offsets[i];
        }
    }
}

static bool clip_pose(const struct NUHGOBJ_s *model, const PoseSource *source, struct numtx_s *out)
{
    NUANIMPCMTX_s palette[MAX_JOINTS];
    float scales[MAX_JOINTS][3];
    if (!NuAnimPCPoseJoints(source_joint, source, source->from->bones, model->num_joints, palette, scales)) {
        return false;
    }
    SDL_memcpy(out, palette, model->num_joints * sizeof(*out));
    for (int j = 0; j < model->num_joints; j++) {
        change_basis(&out[j]);
    }
    return true;
}

/* How far apart two sets of numbers are: relative to the value, or absolute below 1. */
static double difference(const float *have, const float *want, size_t count)
{
    double worst = 0;
    for (size_t i = 0; i < count; i++) {
        double error = fabs((double)have[i] - want[i]) / fmax(1.0, fabs(want[i]));
        worst = isfinite(error) ? fmax(worst, error) : INFINITY;
    }
    return worst;
}

/* The clip's pose against the game's, joint by joint: the worst so far is kept, with where it was. */
static double compare_joints(const struct NUHGOBJ_s *model, const PoseSource *source, const struct numtx_s *clip,
                             const struct numtx_s *game, double worst, char *where, size_t where_size)
{
    for (int j = 0; j < model->num_joints; j++) {
        double error = difference((const float *)&clip[j], (const float *)&game[j], sizeof(*clip) / sizeof(float));
        if (error > worst) {
            worst = error;
            SDL_snprintf(where, where_size, "%s joint %d (%s) frame %g%s", source->from->path, j,
                         model->joints[j].name ? model->joints[j].name : "?", source->from_time,
                         source->to ? ", blending" : "");
        }
    }
    return worst;
}

/* Compare: the clip as it is, and the clip sampled and rounded as the game does, each against the game's pose. */
static void compare_pose(const struct NUHGOBJ_s *model, PoseSource *source, const struct numtx_s *game)
{
    struct numtx_s pose[MAX_JOINTS];
    if (clip_pose(model, source, pose)) {
        report.worst_pose = compare_joints(model, source, pose, game, report.worst_pose, report.worst_pose_at,
                                           sizeof(report.worst_pose_at));
    }
    source->as_retail = true;
    if (clip_pose(model, source, pose)) {
        report.worst_pose_as_retail =
            compare_joints(model, source, pose, game, report.worst_pose_as_retail, report.worst_pose_as_retail_at,
                           sizeof(report.worst_pose_as_retail_at));
    }
}

static void count_pose(const PoseSource *source, int offsets)
{
    report.poses++;
    report.blends += source->to != NULL;
    report.offsets += offsets != 0;
}

/* The joints every chunk of a game animation holds a curve slot for. The game reads one slot per joint of the model
   and never checks: a model with joints past the animation's (one made with joints added, the game's own all have
   as many) would read past the end. */
static int legacy_joints(const struct nuanimdata_s *animdata)
{
    int n = 256;
    for (int c = 0; animdata && c < animdata->nchunks; c++) {
        if (animdata->chunks[c] && animdata->chunks[c]->numnodes < n) {
            n = animdata->chunks[c]->numnodes;
        }
    }
    return n;
}

/* Joints from `from` on, which no animation moves: at rest under their parents, as the game places a joint whose
   curve slot is empty. Added joints come after the model's own, so their parents are already placed. */
static void rest_joints(struct NUHGOBJ_s *hobj, int from, struct numtx_s *mtx_array)
{
    static const struct NUHGOBJ_s *said;
    if (said != hobj) { /* once per model in a row: what the game would have read past */
        said = hobj;
        nw_log_info(NW_LOG_LOAD, "animpc: a model with %d joints, its animation covers %d: the others rest",
                    hobj->num_joints, from);
    }
    for (int i = from; i < hobj->num_joints; i++) {
        u8 parent = (u8)hobj->joints[i].parent_ix;
        if (parent == 0xff) {
            mtx_array[i] = hobj->T[i];
        } else {
            NuMtxMulVU0(&mtx_array[i], &hobj->T[i], &mtx_array[parent]);
        }
    }
}

/* The game's evaluation, held to the joints the animations cover; the joints past them at rest. */
static void retail_eval(struct NUHGOBJ_s *hobj, struct nuanimdata_s *animdata, float time, int njanims,
                        struct NUJOINTANIM_s *janim, struct numtx_s *mtx_array)
{
    int all = hobj->num_joints, covered = legacy_joints(animdata);
    if (covered >= all) {
        NuHGobjEvalAnim__retail(hobj, animdata, time, njanims, janim, mtx_array);
        return;
    }
    hobj->num_joints = (u8)covered;
    NuHGobjEvalAnim__retail(hobj, animdata, time, njanims, janim, mtx_array);
    hobj->num_joints = (u8)all;
    rest_joints(hobj, covered, mtx_array);
}

static void retail_eval_blend(struct NUHGOBJ_s *hobj, struct nuanimdata_s *animdata1, float time1,
                              struct nuanimdata_s *animdata2, float time2, float blend, int njanims,
                              struct NUJOINTANIM_s *janim, struct numtx_s *mtx_array)
{
    int all = hobj->num_joints, covered = SDL_min(legacy_joints(animdata1), legacy_joints(animdata2));
    if (covered >= all) {
        NuHGobjEvalAnimBlend__retail(hobj, animdata1, time1, animdata2, time2, blend, njanims, janim, mtx_array);
        return;
    }
    hobj->num_joints = (u8)covered;
    NuHGobjEvalAnimBlend__retail(hobj, animdata1, time1, animdata2, time2, blend, njanims, janim, mtx_array);
    hobj->num_joints = (u8)all;
    rest_joints(hobj, covered, mtx_array);
}

void NuHGobjEvalAnim(struct NUHGOBJ_s *hobj, struct nuanimdata_s *animdata, float time, int njanims,
                     struct NUJOINTANIM_s *janim, struct numtx_s *mtx_array)
{
    Attached *a = find_legacy(animdata, NULL);
    const ModelBind *bound = a ? model_bind(a, hobj) : NULL;
    PoseSource source = { .from = bound, .from_time = time };
    if (bound) {
        find_offsets(hobj, njanims, janim, &source);
    }
    if (bound && current_mode() == MODE_ON && clip_pose(hobj, &source, mtx_array)) {
        count_pose(&source, njanims);
        return;
    }
    if (is_made(animdata)) { /* a clip that does not bind, and no animation of the game's to fall back to */
        NuHGobjEval(hobj, njanims, janim, mtx_array);
        report.fallbacks++;
        return;
    }
    retail_eval(hobj, animdata, time, njanims, janim, mtx_array);
    if (bound) {
        compare_pose(hobj, &source, mtx_array);
        count_pose(&source, njanims);
    } else {
        report.fallbacks += a != NULL;
    }
}

void NuHGobjEvalAnimBlend(struct NUHGOBJ_s *hobj, struct nuanimdata_s *animdata1, float time1,
                          struct nuanimdata_s *animdata2, float time2, float blend, int njanims,
                          struct NUJOINTANIM_s *janim, struct numtx_s *mtx_array)
{
    Attached *a1 = find_legacy(animdata1, NULL), *a2 = find_legacy(animdata2, NULL);
    const ModelBind *from = a1 && a2 ? model_bind(a1, hobj) : NULL;
    const ModelBind *to = from ? model_bind(a2, hobj) : NULL;
    PoseSource source = { .from = from, .to = to, .from_time = time1, .to_time = time2, .blend = blend };
    if (to) {
        find_offsets(hobj, njanims, janim, &source);
    }
    if (to && current_mode() == MODE_ON && clip_pose(hobj, &source, mtx_array)) {
        count_pose(&source, njanims);
        return;
    }
    if (is_made(animdata1) || is_made(animdata2)) {
        NuHGobjEval(hobj, njanims, janim, mtx_array);
        report.fallbacks++;
        return;
    }
    retail_eval_blend(hobj, animdata1, time1, animdata2, time2, blend, njanims, janim, mtx_array);
    if (to) {
        compare_pose(hobj, &source, mtx_array);
        count_pose(&source, njanims);
    } else {
        report.fallbacks += a1 || a2;
    }
}

/* Blend shape weights. The game asks by the animation's layer number, without the model: the clip's layers are in
   that same order (the converter keeps it), so here a layer is bound by its position. */

/* One clip's weights, or two being blended. */
typedef struct WeightSource {
    const Attached *from, *to; /* to: NULL without a blend */
    float from_time, to_time, blend;
} WeightSource;

static float clip_weight(const WeightSource *source, uint32_t layer, uint32_t shape, bool as_retail)
{
    float weight = NuAnimPCClipLayerWeight(source->from->clip, layer, shape,
                                           sample_time(source->from->clip, source->from_time, as_retail));
    if (source->to) {
        float other = NuAnimPCClipLayerWeight(source->to->clip, layer, shape,
                                              sample_time(source->to->clip, source->to_time, as_retail));
        weight += (other - weight) * source->blend;
    }
    return weight;
}

/* How many weights a layer has: the larger count of the two clips being blended; the shorter one's are 0. */
static uint32_t weight_count(const WeightSource *source, uint32_t layer)
{
    uint32_t from = NuAnimPCClipLayerWeightCount(source->from->clip, layer);
    uint32_t to = source->to ? NuAnimPCClipLayerWeightCount(source->to->clip, layer) : 0;
    return from > to ? from : to;
}

/* The weights of one layer of the game's packet, replaced or compared. */
static void answer_layer(float *packet, uint32_t layer, const WeightSource *source)
{
    bool compare = current_mode() == MODE_COMPARE;
    uint32_t count = ((uint32_t *)packet)[WEIGHTS_AT - 1];
    uint32_t have = weight_count(source, layer);
    if (count > have) {
        if (!report.fallbacks++) {
            nw_log_warn(NW_LOG_LOAD, "animpc: %s: the game asks %u weights of layer %u, the clip has %u",
                        source->from->path, count, layer, have);
        }
        return;
    }
    for (uint32_t shape = 0; shape < count; shape++) {
        float weight = clip_weight(source, layer, shape, compare);
        float *slot = &packet[WEIGHTS_AT + shape];
        if (compare) {
            report.worst_weight = fmax(report.worst_weight, difference(&weight, slot, 1));
        } else {
            *slot = weight;
        }
    }
    report.weights++;
}

static void answer_weights(float **dwa, int nlayers, const short *layer, const WeightSource *source)
{
    for (int i = 0; dwa && i < (layer ? nlayers : 1); i++) {
        int index = layer ? layer[i] : 0;
        if (index >= 0 && dwa[i]) {
            answer_layer(dwa[i], (uint32_t)index, source);
        }
    }
}

/* The packets the game's own code would make, for a clip the game has no .bsa of: a layer of the clip each. */
static float **made_weights(int nlayers, const short *layer, const WeightSource *source)
{
    int count = layer ? nlayers : 1;
    float **dwa = count > 0 ? NuRndrStreamAlloc(count) : NULL; /* a quadword a pointer: room to spare */
    for (int i = 0; dwa && i < count; i++) {
        int index = layer ? layer[i] : 0;
        uint32_t shapes = index >= 0 ? weight_count(source, (uint32_t)index) : 0;
        dwa[i] = (float *)NuRndrCreateBlendShapeDeformerWeightsArray(shapes);
        for (uint32_t shape = 0; dwa[i] && shape < shapes; shape++) {
            dwa[i][WEIGHTS_AT + shape] = clip_weight(source, (uint32_t)index, shape, false);
        }
    }
    report.weights += dwa != NULL;
    return dwa;
}

float **NuHGobjEvalDwa(int nlayers, short *layer, struct nuanimdata_s *animdata, float time)
{
    const WeightSource source = { .from = find_legacy(animdata, NULL), .from_time = time };
    if (is_made(animdata)) {
        return made_weights(nlayers, layer, &source);
    }
    float **dwa = NuHGobjEvalDwa__retail(nlayers, layer, animdata, time);
    if (source.from) {
        answer_weights(dwa, nlayers, layer, &source);
    }
    return dwa;
}

float **NuHGobjEvalDwaBlend(int nlayers, short *layer, struct nuanimdata_s *animdata1, float time1,
                            struct nuanimdata_s *animdata2, float time2, float blend)
{
    const WeightSource source = { .from = find_legacy(animdata1, NULL), .to = find_legacy(animdata2, NULL),
                                  .from_time = time1, .to_time = time2, .blend = blend };
    bool both = source.from && source.to;
    if (is_made(animdata1) || is_made(animdata2)) {
        return both ? made_weights(nlayers, layer, &source) : NULL;
    }
    float **dwa = NuHGobjEvalDwaBlend__retail(nlayers, layer, animdata1, time1, animdata2, time2, blend);
    if (both) {
        answer_weights(dwa, nlayers, layer, &source);
    }
    return dwa;
}

/* The report. */

void nw_animpc_report(NwAnimPCReport *out)
{
    *out = report;
    out->clips = attached_count;
}

void nw_animpc_log_report(void)
{
    if (!report.poses && !report.weights && !report.fallbacks) {
        return;
    }
    nw_log_info(NW_LOG_LOAD,
                "animpc: %u clips, %lu poses (%lu blended, %lu with joint offsets), %lu weight sets, %lu left to the "
                "game; worst pose %.2e (%s), as the game rounds %.2e (%s), worst weight %.2e",
                attached_count, report.poses, report.blends, report.offsets, report.weights, report.fallbacks,
                report.worst_pose, report.worst_pose_at[0] ? report.worst_pose_at : "none",
                report.worst_pose_as_retail,
                report.worst_pose_as_retail_at[0] ? report.worst_pose_as_retail_at : "none", report.worst_weight);
}
