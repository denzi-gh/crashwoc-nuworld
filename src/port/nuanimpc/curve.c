/* Curves (docs/formats/cut-nxg.md, CURV): the table of curves, the keys of each kind, and a curve's value at a time. Outside
   its keys a curve holds the nearest one; two keys at one time are a jump. */
#include <math.h>
#include <string.h>

#include "port/nuanimpc/nuanimpc.h"

#define BEZIER_STEPS 30 /* bisection steps for a Bézier segment's parameter: past a float's precision */

typedef struct CurveRecord {
    uint8_t kind;
    float constant;
    uint32_t first, count;
} CurveRecord;

static const NUCOREPCFIELD_s curve_fields[] = {
    NUCOREPC_FIELD(CurveRecord, kind, NUCOREPC_U8, 1, 0),
    NUCOREPC_FIELD(CurveRecord, constant, NUCOREPC_F32, 1, 0),
    NUCOREPC_FIELD(CurveRecord, first, NUCOREPC_U32, 1, 0),
    NUCOREPC_FIELD(CurveRecord, count, NUCOREPC_U32, 1, 0),
};

/* Every kind of key is read into NUANIMPCKEY_s; each table has the fields of its kind, the others stay 0. */
#define KEY_FIELD(member) NUCOREPC_FIELD(NUANIMPCKEY_s, member, NUCOREPC_F32, 1, 0)
static const NUCOREPCFIELD_s step_fields[] = { KEY_FIELD(t), KEY_FIELD(v) };
static const NUCOREPCFIELD_s hermite_fields[] = { KEY_FIELD(t), KEY_FIELD(v), KEY_FIELD(slope) };
static const NUCOREPCFIELD_s bezier_fields[] = {
    KEY_FIELD(t), KEY_FIELD(v), KEY_FIELD(in_dt), KEY_FIELD(in_dv), KEY_FIELD(out_dt), KEY_FIELD(out_dv),
};

static const NUCOREPCRECORD_s curve_record = NUCOREPC_RECORD("curve", CurveRecord, curve_fields);

typedef struct VectorRecord {
    uint8_t kind, size;
    float constant[NUANIMPC_VECTOR_MAX];
    uint32_t first, count;
} VectorRecord;

static const NUCOREPCFIELD_s vector_fields[] = {
    NUCOREPC_FIELD(VectorRecord, kind, NUCOREPC_U8, 1, 0),
    NUCOREPC_FIELD(VectorRecord, size, NUCOREPC_U8, 1, 0),
    NUCOREPC_FIELD(VectorRecord, constant, NUCOREPC_F32, NUANIMPC_VECTOR_MAX, 0),
    NUCOREPC_FIELD(VectorRecord, first, NUCOREPC_U32, 1, 0),
    NUCOREPC_FIELD(VectorRecord, count, NUCOREPC_U32, 1, 0),
};
static const NUCOREPCFIELD_s vector_key_fields[] = {
    NUCOREPC_FIELD(NUANIMPCVKEY_s, t, NUCOREPC_F32, 1, 0),
    NUCOREPC_FIELD(NUANIMPCVKEY_s, v, NUCOREPC_F32, NUANIMPC_VECTOR_MAX, 0),
    NUCOREPC_FIELD(NUANIMPCVKEY_s, in, NUCOREPC_F32, NUANIMPC_VECTOR_MAX, 0),
    NUCOREPC_FIELD(NUANIMPCVKEY_s, out, NUCOREPC_F32, NUANIMPC_VECTOR_MAX, 0),
};
static const NUCOREPCRECORD_s vector_record = NUCOREPC_RECORD("vector_curve", VectorRecord, vector_fields);
static const NUCOREPCRECORD_s vector_key_record = NUCOREPC_RECORD("key_vector", NUANIMPCVKEY_s, vector_key_fields);
static const NUCOREPCRECORD_s key_records[NUANIMPC_CURVE_KINDS] = {
    [NUANIMPC_STEP] = NUCOREPC_RECORD("key_step", NUANIMPCKEY_s, step_fields),
    [NUANIMPC_LINEAR] = NUCOREPC_RECORD("key_linear", NUANIMPCKEY_s, step_fields),
    [NUANIMPC_HERMITE] = NUCOREPC_RECORD("key_hermite", NUANIMPCKEY_s, hermite_fields),
    [NUANIMPC_BEZIER] = NUCOREPC_RECORD("key_bezier", NUANIMPCKEY_s, bezier_fields),
};

typedef struct KeyTables {
    const NUANIMPCKEY_s *keys[NUANIMPC_CURVE_KINDS];
    uint32_t count[NUANIMPC_CURVE_KINDS];
} KeyTables;

static bool read_keys(NUCOREPCFILE_s *file, KeyTables *tables)
{
    for (int kind = NUANIMPC_STEP; kind < NUANIMPC_CURVE_KINDS; kind++) {
        void *keys;
        if (!NuCorePCTableRead(file, "CURV", &key_records[kind], &keys, &tables->count[kind])) {
            return false;
        }
        tables->keys[kind] = keys;
    }
    return true;
}

static bool check_keys(NUCOREPCFILE_s *file, uint32_t index, const NUANIMPCKEY_s *keys, uint32_t count)
{
    for (uint32_t k = 0; k < count; k++) {
        if (!isfinite(keys[k].t)) {
            return NuCorePCFail(file->error, "curve %u: key %u has no finite time", index, k);
        }
        if (k > 0 && keys[k].t < keys[k - 1].t) {
            return NuCorePCFail(file->error, "curve %u: key %u comes before the key ahead of it", index, k);
        }
    }
    return true;
}

static bool load_curve(NUCOREPCFILE_s *file, const KeyTables *tables, uint32_t index, const CurveRecord *rec,
                       NUANIMPCCURVE_s *out)
{
    if (rec->kind >= NUANIMPC_CURVE_KINDS) {
        return NuCorePCFail(file->error, "curve %u: kind %u unknown", index, rec->kind);
    }
    *out = (NUANIMPCCURVE_s){ .kind = (NuAnimPCCurveKind)rec->kind, .constant = rec->constant };
    if (out->kind == NUANIMPC_CONSTANT) {
        return true;
    }
    uint32_t available = tables->count[out->kind];
    if (rec->count == 0 || rec->first > available || rec->count > available - rec->first) {
        return NuCorePCFail(file->error, "curve %u: keys %u..%u not in its table of %u", index, rec->first,
                            rec->first + rec->count, available);
    }
    out->keys = tables->keys[out->kind] + rec->first;
    out->key_count = rec->count;
    return check_keys(file, index, out->keys, out->key_count);
}

static bool finite_values(const float *v, uint32_t size)
{
    for (uint32_t i = 0; i < size; i++) {
        if (!isfinite(v[i])) {
            return false;
        }
    }
    return true;
}

static float length_of(const float *v, uint32_t size)
{
    float sum = 0;
    for (uint32_t i = 0; i < size; i++) {
        sum += v[i] * v[i];
    }
    return sqrtf(sum);
}

static bool load_vector(NUCOREPCFILE_s *file, const NUANIMPCVKEY_s *keys, uint32_t available, uint32_t index,
                        const VectorRecord *rec, NUANIMPCVCURVE_s *out)
{
    if (rec->kind >= NUANIMPC_VECTOR_KINDS) {
        return NuCorePCFail(file->error, "vector curve %u: kind %u unknown", index, rec->kind);
    }
    if (rec->size != 3 && rec->size != 4) {
        return NuCorePCFail(file->error, "vector curve %u: %u values, not 3 or 4", index, rec->size);
    }
    *out = (NUANIMPCVCURVE_s){ .kind = (NuAnimPCVectorKind)rec->kind, .size = rec->size };
    memcpy(out->constant, rec->constant, sizeof(out->constant));
    if (out->kind == NUANIMPC_VECTOR_CONSTANT) {
        if (!finite_values(out->constant, out->size) || (out->size == 4 && !(length_of(out->constant, 4) > 0))) {
            return NuCorePCFail(file->error, "vector curve %u: its value is not finite or not a rotation", index);
        }
        return true;
    }
    if (rec->count == 0 || rec->first > available || rec->count > available - rec->first) {
        return NuCorePCFail(file->error, "vector curve %u: keys %u..%u not in their table of %u", index, rec->first,
                            rec->first + rec->count, available);
    }
    out->keys = keys + rec->first;
    out->key_count = rec->count;
    for (uint32_t k = 0; k < out->key_count; k++) {
        const NUANIMPCVKEY_s *key = &out->keys[k];
        if (!isfinite(key->t) || !finite_values(key->v, out->size) || !finite_values(key->in, out->size) ||
            !finite_values(key->out, out->size)) {
            return NuCorePCFail(file->error, "vector curve %u: key %u is not finite", index, k);
        }
        if (k > 0 && key->t < out->keys[k - 1].t) {
            return NuCorePCFail(file->error, "vector curve %u: key %u comes before the key ahead of it", index, k);
        }
        if (out->size == 4 && !(length_of(key->v, 4) > 0)) {
            return NuCorePCFail(file->error, "vector curve %u: key %u is not a rotation", index, k);
        }
    }
    return true;
}

/* The vector curves: tables a file without them does not have. */
static bool load_vectors(NUCOREPCFILE_s *file, NUANIMPCSET_s *set)
{
    void *records, *keys;
    uint32_t count, key_count;
    if (!NuCorePCTableRead(file, "CURV", &vector_record, &records, &count) ||
        !NuCorePCTableRead(file, "CURV", &vector_key_record, &keys, &key_count)) {
        return false;
    }
    NUANIMPCVCURVE_s *curves = NuCorePCArenaAlloc(file->arena, count, sizeof(*curves));
    if (!curves && count) {
        return NuCorePCFail(file->error, "out of memory");
    }
    for (uint32_t i = 0; i < count; i++) {
        if (!load_vector(file, keys, key_count, i, (const VectorRecord *)records + i, &curves[i])) {
            return false;
        }
    }
    set->vector_curves = curves;
    set->vector_curve_count = count;
    return true;
}

bool NuAnimPCCurvesLoad(NUCOREPCFILE_s *file, NUANIMPCSET_s *set)
{
    void *records;
    uint32_t count;
    KeyTables tables = { 0 };
    if (!NuCorePCTableRead(file, "CURV", &curve_record, &records, &count) || !read_keys(file, &tables)) {
        return false;
    }
    NUANIMPCCURVE_s *curves = NuCorePCArenaAlloc(file->arena, count, sizeof(*curves));
    if (!curves && count) {
        return NuCorePCFail(file->error, "out of memory");
    }
    for (uint32_t i = 0; i < count; i++) {
        if (!load_curve(file, &tables, i, (const CurveRecord *)records + i, &curves[i])) {
            return false;
        }
    }
    set->curves = curves;
    set->curve_count = count;
    return load_vectors(file, set);
}

bool NuAnimPCCurveRef(NUCOREPCFILE_s *file, const NUANIMPCSET_s *set, uint32_t ref, bool optional,
                      const char *what, const NUANIMPCCURVE_s **out)
{
    *out = NULL;
    if (ref == NUCOREPC_NONE && optional) {
        return true;
    }
    if (ref >= set->curve_count) {
        return NuCorePCFail(file->error, "%s: curve %u of %u", what, ref, set->curve_count);
    }
    *out = &set->curves[ref];
    return true;
}

/* Values. */

static float segment_linear(const NUANIMPCKEY_s *k0, const NUANIMPCKEY_s *k1, float time)
{
    return k0->v + (k1->v - k0->v) * (time - k0->t) / (k1->t - k0->t);
}

/* The cubic hermite with tangents slope * d, NuAnimCurve2CalcVal's formula. */
static float segment_hermite(const NUANIMPCKEY_s *k0, const NUANIMPCKEY_s *k1, float time)
{
    float d = k1->t - k0->t;
    float u = (time - k0->t) / d;
    float a = k0->v - k1->v, b = k0->slope * d, c = k1->slope * d;
    return ((u * (2 * a + b + c) - 3 * a - 2 * b - c) * u + b) * u + k0->v;
}

static double cubic(const double p[4], double s)
{
    double r = 1 - s;
    return r * r * r * p[0] + 3 * r * r * s * p[1] + 3 * r * s * s * p[2] + s * s * s * p[3];
}

/* The Bézier through k0, its out handle, k1's in handle and k1, at the parameter that gives this time. */
static float segment_bezier(const NUANIMPCKEY_s *k0, const NUANIMPCKEY_s *k1, float time)
{
    /* In double: where two long handles make time nearly stand still along the curve, a float's error in the
       parameter shows in the value (2.5e-3 on a curve from Blender, against 5e-6). */
    const double xs[4] = { k0->t, (double)k0->t + k0->out_dt, (double)k1->t + k1->in_dt, k1->t };
    const double ys[4] = { k0->v, (double)k0->v + k0->out_dv, (double)k1->v + k1->in_dv, k1->v };
    double lo = 0, hi = 1;
    for (int i = 0; i < BEZIER_STEPS; i++) {
        double mid = (lo + hi) / 2;
        if (cubic(xs, mid) < time) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return (float)cubic(ys, (lo + hi) / 2);
}

/* The last key at or before the time; the caller has checked that the first one is. */
static uint32_t key_at(const NUANIMPCCURVE_s *curve, float time)
{
    uint32_t lo = 0, hi = curve->key_count; /* the answer is in [lo, hi) */
    while (hi - lo > 1) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (curve->keys[mid].t <= time) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return lo;
}

float NuAnimPCCurveEval(const NUANIMPCCURVE_s *curve, float time)
{
    if (curve->kind == NUANIMPC_CONSTANT) {
        return curve->constant;
    }
    const NUANIMPCKEY_s *keys = curve->keys;
    if (time < keys[0].t) {
        return keys[0].v;
    }
    uint32_t i = key_at(curve, time);
    if (i + 1 >= curve->key_count) {
        return keys[curve->key_count - 1].v;
    }
    switch (curve->kind) {
    case NUANIMPC_LINEAR:
        return segment_linear(&keys[i], &keys[i + 1], time);
    case NUANIMPC_HERMITE:
        return segment_hermite(&keys[i], &keys[i + 1], time);
    case NUANIMPC_BEZIER:
        return segment_bezier(&keys[i], &keys[i + 1], time);
    default:
        return keys[i].v; /* step */
    }
}

/* Vector curves. */

static uint32_t vector_key_at(const NUANIMPCVCURVE_s *curve, float time)
{
    uint32_t lo = 0, hi = curve->key_count;
    while (hi - lo > 1) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (curve->keys[mid].t <= time) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return lo;
}

static void unit(float q[4])
{
    float length = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (length > 0) {
        for (int i = 0; i < 4; i++) {
            q[i] /= length;
        }
    } else {
        q[0] = q[1] = q[2] = 0;
        q[3] = 1;
    }
}

void NuAnimPCQuatSlerp(const float a[4], const float b[4], float blend, float out[4])
{
    double dot = (double)a[0] * b[0] + (double)a[1] * b[1] + (double)a[2] * b[2] + (double)a[3] * b[3];
    double sign = dot < 0 ? -1 : 1; /* the shorter way round */
    dot *= sign;
    double wa, wb;
    if (dot > 0.9995) { /* nearly the same: a straight line, made unit below */
        wa = 1 - blend;
        wb = blend;
    } else {
        double angle = acos(dot), s = sin(angle);
        wa = sin((1 - blend) * angle) / s;
        wb = sin(blend * angle) / s;
    }
    for (int i = 0; i < 4; i++) {
        out[i] = (float)(wa * a[i] + wb * sign * b[i]);
    }
    unit(out);
}

void NuAnimPCVectorEval(const NUANIMPCVCURVE_s *curve, float time, float out[NUANIMPC_VECTOR_MAX])
{
    uint32_t size = curve->size;
    memset(out, 0, NUANIMPC_VECTOR_MAX * sizeof(float));
    if (curve->kind == NUANIMPC_VECTOR_CONSTANT) {
        memcpy(out, curve->constant, size * sizeof(float));
    } else if (time <= curve->keys[0].t) {
        memcpy(out, curve->keys[0].v, size * sizeof(float));
    } else {
        uint32_t i = vector_key_at(curve, time);
        const NUANIMPCVKEY_s *k0 = &curve->keys[i];
        if (i + 1 >= curve->key_count || curve->kind == NUANIMPC_VECTOR_STEP) {
            memcpy(out, k0->v, size * sizeof(float));
        } else {
            const NUANIMPCVKEY_s *k1 = &curve->keys[i + 1];
            float d = k1->t - k0->t;
            float u = d > 0 ? (time - k0->t) / d : 1;
            if (curve->kind == NUANIMPC_VECTOR_LINEAR && size == 4) {
                NuAnimPCQuatSlerp(k0->v, k1->v, u, out);
                return;
            }
            for (uint32_t c = 0; c < size; c++) {
                if (curve->kind == NUANIMPC_VECTOR_LINEAR) {
                    out[c] = k0->v[c] + (k1->v[c] - k0->v[c]) * u;
                } else { /* glTF's cubic spline */
                    float u2 = u * u, u3 = u2 * u;
                    out[c] = (2 * u3 - 3 * u2 + 1) * k0->v[c] + (u3 - 2 * u2 + u) * d * k0->out[c] +
                             (-2 * u3 + 3 * u2) * k1->v[c] + (u3 - u2) * d * k1->in[c];
                }
            }
        }
    }
    if (size == 4) {
        unit(out);
    }
}
