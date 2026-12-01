/* Transforms (docs/csp-spec.md, XFRM): channels of curves, and the matrix they make. Everything is in the game's
   space already: no mirroring, and angles are plain floats. */
#include <math.h>

#include "port/nuanimpc/nuanimpc.h"

typedef struct TransformRecord {
    uint8_t kind;
    uint8_t flags;
    float length;
    uint32_t first, count;
} TransformRecord;

typedef struct ChannelRecord {
    uint32_t curve;
} ChannelRecord;

static const NUCOREPCFIELD_s transform_fields[] = {
    NUCOREPC_FIELD(TransformRecord, kind, NUCOREPC_U8, 1, 0),
    NUCOREPC_FIELD(TransformRecord, flags, NUCOREPC_U8, 1, 0),
    NUCOREPC_FIELD(TransformRecord, length, NUCOREPC_F32, 1, 0),
    NUCOREPC_FIELD(TransformRecord, first, NUCOREPC_U32, 1, 0),
    NUCOREPC_FIELD(TransformRecord, count, NUCOREPC_U32, 1, 0),
};
static const NUCOREPCFIELD_s channel_fields[] = {
    NUCOREPC_FIELD(ChannelRecord, curve, NUCOREPC_REF, 1, 0),
};
static const NUCOREPCRECORD_s transform_record = NUCOREPC_RECORD("transform", TransformRecord, transform_fields);
static const NUCOREPCRECORD_s channel_record = NUCOREPC_RECORD("channel", ChannelRecord, channel_fields);

/* How many channels a transform of each kind can have (a face: one a blend shape layer, as many as it has). */
static const uint32_t max_channels[NUANIMPC_TRANSFORM_KINDS] = {
    [NUANIMPC_CAMERA] = 9, [NUANIMPC_RIGID] = 9, [NUANIMPC_CHARACTER] = 10,
    [NUANIMPC_LOCATOR] = 8, [NUANIMPC_JOINT] = 9, [NUANIMPC_FACE] = UINT32_MAX,
};

static const char *const kind_names[NUANIMPC_TRANSFORM_KINDS] = {
    "camera", "rigid", "character", "locator", "joint", "face",
};

static bool load_transform(NUCOREPCFILE_s *file, const NUANIMPCSET_s *set, uint32_t index,
                           const TransformRecord *rec, const ChannelRecord *channels, uint32_t channel_count,
                           NUANIMPCTRANSFORM_s *out)
{
    if (rec->kind >= NUANIMPC_TRANSFORM_KINDS) {
        return NuCorePCFail(file->error, "transform %u: kind %u unknown", index, rec->kind);
    }
    if (rec->first > channel_count || rec->count > channel_count - rec->first) {
        return NuCorePCFail(file->error, "transform %u: channels outside their table", index);
    }
    if (rec->count > max_channels[rec->kind]) {
        return NuCorePCFail(file->error, "transform %u: %u channels for a %s", index, rec->count,
                            kind_names[rec->kind]);
    }
    const NUANIMPCCURVE_s **curves = NuCorePCArenaAlloc(file->arena, rec->count, sizeof(*curves));
    if (!curves && rec->count) {
        return NuCorePCFail(file->error, "out of memory");
    }
    for (uint32_t c = 0; c < rec->count; c++) {
        if (!NuAnimPCCurveRef(file, set, channels[rec->first + c].curve, false, "a transform's channel",
                              &curves[c])) {
            return false;
        }
    }
    *out = (NUANIMPCTRANSFORM_s){ (NuAnimPCTransformKind)rec->kind, rec->flags, rec->length, curves, rec->count };
    return true;
}

bool NuAnimPCTransformsLoad(NUCOREPCFILE_s *file, NUANIMPCSET_s *set)
{
    void *records, *channels;
    uint32_t count, channel_count;
    if (!NuCorePCTableRead(file, "XFRM", &transform_record, &records, &count) ||
        !NuCorePCTableRead(file, "XFRM", &channel_record, &channels, &channel_count)) {
        return false;
    }
    NUANIMPCTRANSFORM_s *transforms = NuCorePCArenaAlloc(file->arena, count, sizeof(*transforms));
    if (!transforms && count) {
        return NuCorePCFail(file->error, "out of memory");
    }
    for (uint32_t i = 0; i < count; i++) {
        if (!load_transform(file, set, i, (const TransformRecord *)records + i, channels, channel_count,
                            &transforms[i])) {
            return false;
        }
    }
    set->transforms = transforms;
    set->transform_count = count;
    return true;
}

bool NuAnimPCTransformRef(NUCOREPCFILE_s *file, const NUANIMPCSET_s *set, uint32_t ref,
                          NuAnimPCTransformKind kind, const char *what, const NUANIMPCTRANSFORM_s **out)
{
    *out = NULL;
    if (ref == NUCOREPC_NONE) {
        return true;
    }
    if (ref >= set->transform_count) {
        return NuCorePCFail(file->error, "%s: transform %u of %u", what, ref, set->transform_count);
    }
    if (set->transforms[ref].kind != kind) {
        return NuCorePCFail(file->error, "%s: transform %u is a %s, not a %s", what, ref,
                            kind_names[set->transforms[ref].kind], kind_names[kind]);
    }
    *out = &set->transforms[ref];
    return true;
}

/* The matrix. */

static float channel(const NUANIMPCTRANSFORM_s *t, NuAnimPCChannel c, float time, float fallback)
{
    return (uint32_t)c < t->channel_count ? NuAnimPCCurveEval(t->channels[c], time) : fallback;
}

float NuAnimPCChannelValue(const NUANIMPCTRANSFORM_s *t, uint32_t index, float time, float fallback)
{
    if (!t || index >= t->channel_count) {
        return fallback;
    }
    return NuAnimPCCurveEval(t->channels[index], fminf(time, t->length));
}

static const float *angle_table;

void NuAnimPCAngleTable(const float *table)
{
    angle_table = table;
}

void NuAnimPCSinCos(float angle, float *sine, float *cosine)
{
    if (angle_table) {
        int step = (int)(angle * 10430.378f); /* 65536 steps a turn, towards zero */
        *sine = angle_table[step & 0xFFFF];
        *cosine = angle_table[(step + 0x4000) & 0xFFFF];
    } else {
        *sine = sinf(angle);
        *cosine = cosf(angle);
    }
}

/* The rows of the rotation for rx ry rz (radians), as docs/csp-spec.md writes them. */
static void rotation(float rx, float ry, float rz, float r[3][3])
{
    float sx, cx, sy, cy, sz, cz;
    NuAnimPCSinCos(rx, &sx, &cx);
    NuAnimPCSinCos(ry, &sy, &cy);
    NuAnimPCSinCos(rz, &sz, &cz);
    r[0][0] = cy * cz;                r[0][1] = cy * sz;                r[0][2] = -sy;
    r[1][0] = sx * sy * cz - cx * sz; r[1][1] = sx * sy * sz + cx * cz; r[1][2] = sx * cy;
    r[2][0] = cx * sy * cz + sx * sz; r[2][1] = cx * sy * sz - sx * cz; r[2][2] = cx * cy;
}

void NuAnimPCTransformMatrix(const NUANIMPCTRANSFORM_s *t, float time, NUANIMPCMTX_s *out)
{
    if (time > t->length) {
        time = t->length; /* after its last frame, an animation stays where it ended */
    }
    float r[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
    if (t->flags & NUANIMPC_ROTATES) {
        rotation(channel(t, NUANIMPC_RX, time, 0), channel(t, NUANIMPC_RY, time, 0), channel(t, NUANIMPC_RZ, time, 0),
                 r);
    }
    float scale[3] = { 1, 1, 1 };
    if ((t->flags & NUANIMPC_SCALES) && t->kind != NUANIMPC_CHARACTER && t->kind != NUANIMPC_LOCATOR) {
        for (int i = 0; i < 3; i++) {
            scale[i] = channel(t, (NuAnimPCChannel)(NUANIMPC_SX + i), time, 1);
        }
    }
    float *m = out->m;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            m[4 * i + j] = r[i][j] * scale[i];
        }
        m[4 * i + 3] = 0;
    }
    m[12] = channel(t, NUANIMPC_TX, time, 0);
    m[13] = channel(t, NUANIMPC_TY, time, 0);
    m[14] = channel(t, NUANIMPC_TZ, time, 0);
    m[15] = 1;
}

NUANIMPCMTX_s NuAnimPCCompose(const NUANIMPCMTX_s *local, const NUANIMPCMTX_s *parent)
{
    NUANIMPCMTX_s result = {0};
    for (int row = 0; row < 4; row++) {
        for (int col = 0; col < 4; col++) {
            for (int k = 0; k < 4; k++) {
                result.m[row * 4 + col] += local->m[row * 4 + k] * parent->m[k * 4 + col];
            }
        }
    }
    return result;
}
