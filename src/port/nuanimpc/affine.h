#ifndef NUANIMPC_AFFINE_H
#define NUANIMPC_AFFINE_H

#include <stdbool.h>
#include <math.h>

/* An affine matrix as rotation, axis lengths and position. */
typedef struct NwPose {
    float q[4]; /* x, y, z, w */
    float s[3]; /* the axes' lengths, the first negative for a mirror */
    float p[3];
} NwPose;

static inline bool nw_pose(NwPose *o, const float m[16])
{
    if (m[3] != 0.0f || m[7] != 0.0f || m[11] != 0.0f || m[15] != 1.0f) {
        return false;
    }
    float r[3][3];
    for (int i = 0; i < 3; i++) {
        float len = sqrtf(m[i * 4] * m[i * 4] + m[i * 4 + 1] * m[i * 4 + 1] + m[i * 4 + 2] * m[i * 4 + 2]);
        if (!(len > 1e-12f) || !isfinite(len)) {
            return false;
        }
        o->s[i] = len;
        for (int j = 0; j < 3; j++) {
            r[i][j] = m[i * 4 + j] / len;
        }
        o->p[i] = m[12 + i];
    }
    float det = r[0][0] * (r[1][1] * r[2][2] - r[1][2] * r[2][1]) - r[0][1] * (r[1][0] * r[2][2] - r[1][2] * r[2][0]) +
                r[0][2] * (r[1][0] * r[2][1] - r[1][1] * r[2][0]);
    if (det < 0.0f) {
        o->s[0] = -o->s[0];
        for (int j = 0; j < 3; j++) {
            r[0][j] = -r[0][j];
        }
    }
    for (int i = 0; i < 3; i++) {
        for (int k = i + 1; k < 3; k++) {
            if (fabsf(r[i][0] * r[k][0] + r[i][1] * r[k][1] + r[i][2] * r[k][2]) > 1e-3f) {
                return false; /* sheared */
            }
        }
    }
    /* Row i is where axis i goes: the rotation's column i. */
    float trace = r[0][0] + r[1][1] + r[2][2];
    float *q = o->q;
    if (trace > 0.0f) {
        float s = sqrtf(trace + 1.0f) * 2.0f;
        q[3] = 0.25f * s;
        q[0] = (r[1][2] - r[2][1]) / s;
        q[1] = (r[2][0] - r[0][2]) / s;
        q[2] = (r[0][1] - r[1][0]) / s;
    } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
        float s = sqrtf(1.0f + r[0][0] - r[1][1] - r[2][2]) * 2.0f;
        q[3] = (r[1][2] - r[2][1]) / s;
        q[0] = 0.25f * s;
        q[1] = (r[1][0] + r[0][1]) / s;
        q[2] = (r[2][0] + r[0][2]) / s;
    } else if (r[1][1] > r[2][2]) {
        float s = sqrtf(1.0f + r[1][1] - r[0][0] - r[2][2]) * 2.0f;
        q[3] = (r[2][0] - r[0][2]) / s;
        q[0] = (r[1][0] + r[0][1]) / s;
        q[1] = 0.25f * s;
        q[2] = (r[2][1] + r[1][2]) / s;
    } else {
        float s = sqrtf(1.0f + r[2][2] - r[0][0] - r[1][1]) * 2.0f;
        q[3] = (r[0][1] - r[1][0]) / s;
        q[0] = (r[2][0] + r[0][2]) / s;
        q[1] = (r[2][1] + r[1][2]) / s;
        q[2] = 0.25f * s;
    }
    return true;
}

static inline void nw_pose_mtx(float m[16], const NwPose *o)
{
    float x = o->q[0], y = o->q[1], z = o->q[2], w = o->q[3];
    float r[3][3] = {
        { 1.0f - 2.0f * (y * y + z * z), 2.0f * (x * y + z * w), 2.0f * (x * z - y * w) },
        { 2.0f * (x * y - z * w), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z + x * w) },
        { 2.0f * (x * z + y * w), 2.0f * (y * z - x * w), 1.0f - 2.0f * (x * x + y * y) },
    };
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            m[i * 4 + j] = r[i][j] * o->s[i];
        }
        m[i * 4 + 3] = 0.0f;
        m[12 + i] = o->p[i];
    }
    m[15] = 1.0f;
}

static inline void nw_slerp(float out[4], const float a[4], const float b[4], float t)
{
    float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    float sign = d < 0.0f ? -1.0f : 1.0f;
    d *= sign;
    float wa = 1.0f - t, wb = t * sign;
    if (d < 0.9995f) {
        float theta = acosf(d), sn = sinf(theta);
        wa = sinf((1.0f - t) * theta) / sn;
        wb = sinf(t * theta) / sn * sign;
    }
    float len = 0.0f;
    for (int i = 0; i < 4; i++) {
        out[i] = a[i] * wa + b[i] * wb;
        len += out[i] * out[i];
    }
    len = sqrtf(len);
    for (int i = 0; i < 4; i++) {
        out[i] /= len;
    }
}

/* False for shear, degenerate axes or a change of handedness. */
static inline bool nw_pose_blend(float out[16], const float a[16], const float b[16], float t)
{
    NwPose pa, pb, o;
    if (nw_pose(&pa, a) && nw_pose(&pb, b) && (pa.s[0] < 0.0f) == (pb.s[0] < 0.0f)) {
        nw_slerp(o.q, pa.q, pb.q, t);
        for (int i = 0; i < 3; i++) {
            o.s[i] = pa.s[i] + (pb.s[i] - pa.s[i]) * t;
            o.p[i] = pa.p[i] + (pb.p[i] - pa.p[i]) * t;
        }
        nw_pose_mtx(out, &o);
        return true;
    }
    return false;
}

#endif
