/* An animation clip: a loaded .ANP (docs/anp-spec.md). The container, the curves and the transforms are read by
   the code the cutscenes use; a clip adds its two small tables, the joints and the shape layers. */
#include <string.h>
#include <math.h>

#include "port/nuanimpc/nuanimpc.h"

#define DEFAULT_FPS 30.0f

static const NUCOREPCFORMAT_s anp_format = { "ANIP", "ANP", 1 };

typedef struct AnimRecord {
    const char *name;
    float duration, fps;
} AnimRecord;

/* A row of JNTS or of SHPS: the two tables have the same fields. */
typedef struct TrackRecord {
    const char *name;
    uint32_t transform;
    const NUANIMPCTRANSFORM_s *track;
} TrackRecord;

static const NUCOREPCFIELD_s anim_fields[] = {
    NUCOREPC_FIELD(AnimRecord, name, NUCOREPC_STR, 1, 0),
    NUCOREPC_FIELD(AnimRecord, duration, NUCOREPC_F32, 1, 0),
    NUCOREPC_FIELD(AnimRecord, fps, NUCOREPC_F32, 1, DEFAULT_FPS),
};
static const NUCOREPCFIELD_s track_fields[] = {
    NUCOREPC_FIELD(TrackRecord, name, NUCOREPC_STR, 1, 0),
    NUCOREPC_FIELD(TrackRecord, transform, NUCOREPC_REF, 1, 0),
};
static const NUCOREPCRECORD_s anim_record = NUCOREPC_RECORD("anim", AnimRecord, anim_fields);
static const NUCOREPCRECORD_s joint_record = NUCOREPC_RECORD("joint", TrackRecord, track_fields);
static const NUCOREPCRECORD_s layer_record = NUCOREPC_RECORD("shape_layer", TrackRecord, track_fields);

struct NUANIMPCCLIP_s {
    NUCOREPCARENA_s *arena;
    const char *name;
    float duration, fps;
    NUANIMPCSET_s anim;
    TrackRecord *joints, *layers;
    uint32_t joint_count, layer_count;
};

static bool load_meta(NUCOREPCFILE_s *file, NUANIMPCCLIP_s *clip)
{
    void *records;
    uint32_t count;
    if (!NuCorePCTableRead(file, "META", &anim_record, &records, &count)) {
        return false;
    }
    if (count != 1) {
        return NuCorePCFail(file->error, "META: %u anim records, one expected", count);
    }
    const AnimRecord *anim = records;
    if (!(anim->duration >= NUANIMPC_FIRST_FRAME) || !isfinite(anim->duration)) {
        return NuCorePCFail(file->error, "META: a duration of %g frames", anim->duration);
    }
    if (!(anim->fps > 0) || !isfinite(anim->fps)) {
        return NuCorePCFail(file->error, "META: %g frames a second", anim->fps);
    }
    clip->name = anim->name;
    clip->duration = anim->duration;
    clip->fps = anim->fps;
    return true;
}

/* In a table the names are all there or none is, and no name comes twice. */
static bool check_names(NUCOREPCFILE_s *file, const TrackRecord *rows, uint32_t count, const char *what)
{
    uint32_t named = 0;
    for (uint32_t i = 0; i < count; i++) {
        named += rows[i].name != NULL;
    }
    if (named != 0 && named != count) {
        return NuCorePCFail(file->error, "%u of %u %ss have a name: all or none must", named, count, what);
    }
    for (uint32_t i = 0; named && i < count; i++) {
        for (uint32_t j = 0; j < i; j++) {
            if (strcmp(rows[i].name, rows[j].name) == 0) {
                return NuCorePCFail(file->error, "two %ss named \"%s\"", what, rows[i].name);
            }
        }
    }
    return true;
}

static bool load_tracks(NUCOREPCFILE_s *file, NUANIMPCCLIP_s *clip, const char *section,
                        const NUCOREPCRECORD_s *record, NuAnimPCTransformKind kind, const char *what,
                        TrackRecord **rows, uint32_t *count)
{
    void *records;
    if (!NuCorePCTableRead(file, section, record, &records, count)) {
        return false;
    }
    *rows = records;
    for (uint32_t i = 0; i < *count; i++) {
        TrackRecord *row = &(*rows)[i];
        if (!NuAnimPCTransformRef(file, &clip->anim, row->transform, kind, what, &row->track)) {
            return false;
        }
        if (!row->track && kind == NUANIMPC_FACE) {
            return NuCorePCFail(file->error, "%s %u has no transform", what, i);
        }
    }
    return check_names(file, *rows, *count, what);
}

static bool load_joints(NUCOREPCFILE_s *file, NUANIMPCCLIP_s *clip)
{
    return load_tracks(file, clip, "JNTS", &joint_record, NUANIMPC_JOINT, "joint", &clip->joints,
                       &clip->joint_count);
}

static bool load_layers(NUCOREPCFILE_s *file, NUANIMPCCLIP_s *clip)
{
    return load_tracks(file, clip, "SHPS", &layer_record, NUANIMPC_FACE, "shape layer", &clip->layers,
                       &clip->layer_count);
}

/* An ANP holds the transforms of joints and of shape layers, and no other kind (the cutscenes' are NXG CUT's). */
static bool load_curves(NUCOREPCFILE_s *file, NUANIMPCCLIP_s *clip)
{
    if (!NuAnimPCCurvesLoad(file, &clip->anim) || !NuAnimPCTransformsLoad(file, &clip->anim)) {
        return false;
    }
    for (uint32_t i = 0; i < clip->anim.transform_count; i++) {
        NuAnimPCTransformKind kind = clip->anim.transforms[i].kind;
        if (kind != NUANIMPC_JOINT && kind != NUANIMPC_FACE) {
            return NuCorePCFail(file->error, "transform %u: not a kind an ANP holds", i);
        }
    }
    return true;
}

/* Each loader may use what those before it loaded. */
typedef bool (*SectionLoader)(NUCOREPCFILE_s *file, NUANIMPCCLIP_s *clip);
static const SectionLoader loaders[] = { load_meta, load_curves, load_joints, load_layers };

NUANIMPCCLIP_s *NuAnimPCClipLoad(const void *data, size_t size, NUCOREPCERROR_s *error)
{
    NUCOREPCERROR_s ignored;
    error = error ? error : &ignored;
    error->text[0] = '\0';
    NUCOREPCARENA_s *arena = NuCorePCArenaCreate();
    NUANIMPCCLIP_s *clip = arena ? NuCorePCArenaAlloc(arena, 1, sizeof(*clip)) : NULL;
    if (!clip) {
        NuCorePCArenaDestroy(arena);
        NuCorePCFail(error, "out of memory");
        return NULL;
    }
    clip->arena = arena;
    NUCOREPCFILE_s file;
    bool ok = NuCorePCFileOpen(&file, &anp_format, data, size, arena, error);
    for (size_t i = 0; ok && i < sizeof(loaders) / sizeof(*loaders); i++) {
        ok = loaders[i](&file, clip);
    }
    if (!ok) {
        NuCorePCArenaDestroy(arena);
        return NULL;
    }
    return clip;
}

void NuAnimPCClipFree(NUANIMPCCLIP_s *clip)
{
    if (clip) {
        NuCorePCArenaDestroy(clip->arena); /* the clip lives in its own arena */
    }
}

const char *NuAnimPCClipName(const NUANIMPCCLIP_s *clip)
{
    return clip->name;
}

float NuAnimPCClipDuration(const NUANIMPCCLIP_s *clip)
{
    return clip->duration;
}

float NuAnimPCClipFps(const NUANIMPCCLIP_s *clip)
{
    return clip->fps;
}

float NuAnimPCClipTime(const NUANIMPCCLIP_s *clip, float time)
{
    return fminf(fmaxf(time, NUANIMPC_FIRST_FRAME), clip->duration);
}

/* Joints. */

uint32_t NuAnimPCClipJointCount(const NUANIMPCCLIP_s *clip)
{
    return clip->joint_count;
}

const char *NuAnimPCClipJointName(const NUANIMPCCLIP_s *clip, uint32_t joint)
{
    return joint < clip->joint_count ? clip->joints[joint].name : NULL;
}

const NUANIMPCTRANSFORM_s *NuAnimPCClipJointTrack(const NUANIMPCCLIP_s *clip, uint32_t joint)
{
    return joint < clip->joint_count ? clip->joints[joint].track : NULL;
}

bool NuAnimPCClipJointValues(const NUANIMPCCLIP_s *clip, uint32_t joint, float time,
                             float out[NUANIMPC_JOINT_CHANNELS])
{
    const NUANIMPCTRANSFORM_s *track = NuAnimPCClipJointTrack(clip, joint);
    if (!track || !out) {
        return false;
    }
    time = NuAnimPCClipTime(clip, time);
    for (uint32_t c = 0; c < NUANIMPC_JOINT_CHANNELS; c++) {
        bool is_scale = c >= NUANIMPC_SX, is_rotation = c >= NUANIMPC_RX && !is_scale;
        float rest = is_scale ? 1.0f : 0.0f;
        bool left_out = (is_rotation && !(track->flags & NUANIMPC_ROTATES)) ||
                        (is_scale && !(track->flags & NUANIMPC_SCALES));
        out[c] = left_out ? rest : NuAnimPCChannelValue(track, c, time, rest);
    }
    /* Vector curves stand in for their channels; a quaternion as its angles (NuAnimPCClipJointQuat gives it). */
    time = fminf(time, track->length);
    float vector[NUANIMPC_VECTOR_MAX];
    if (track->translation) {
        NuAnimPCVectorEval(track->translation, time, vector);
        memcpy(&out[NUANIMPC_TX], vector, 3 * sizeof(float));
    }
    if (track->scale) {
        NuAnimPCVectorEval(track->scale, time, vector);
        memcpy(&out[NUANIMPC_SX], vector, 3 * sizeof(float));
    }
    if (track->rotation) {
        NuAnimPCVectorEval(track->rotation, time, vector);
        NuAnimPCQuatEuler(vector, &out[NUANIMPC_RX]);
    }
    return true;
}

bool NuAnimPCClipJointQuat(const NUANIMPCCLIP_s *clip, uint32_t joint, float time, float q[4])
{
    const NUANIMPCTRANSFORM_s *track = NuAnimPCClipJointTrack(clip, joint);
    if (!track || !track->rotation || !q) {
        return false;
    }
    NuAnimPCVectorEval(track->rotation, fminf(NuAnimPCClipTime(clip, time), track->length), q);
    return true;
}

/* Shape layers. */

uint32_t NuAnimPCClipLayerCount(const NUANIMPCCLIP_s *clip)
{
    return clip->layer_count;
}

const char *NuAnimPCClipLayerName(const NUANIMPCCLIP_s *clip, uint32_t layer)
{
    return layer < clip->layer_count ? clip->layers[layer].name : NULL;
}

uint32_t NuAnimPCClipLayerWeightCount(const NUANIMPCCLIP_s *clip, uint32_t layer)
{
    return layer < clip->layer_count ? clip->layers[layer].track->channel_count : 0;
}

float NuAnimPCClipLayerWeight(const NUANIMPCCLIP_s *clip, uint32_t layer, uint32_t weight, float time)
{
    if (layer >= clip->layer_count) {
        return 0;
    }
    return NuAnimPCChannelValue(clip->layers[layer].track, weight, NuAnimPCClipTime(clip, time), 0);
}
