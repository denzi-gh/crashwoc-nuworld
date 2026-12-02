/* How an effect looks at the game's 64 ages, for the PC render path (src/gfx/pcptl.c): the curves of the file
   (docs/formats/ptl.md) sampled with the PC's arithmetic, the sprite's corners placed as the game's
   particle program places them. Nothing here repeats the game's float rules: the values agree with the legacy table to
   the last bits, and the picture is measured against the legacy path (tools/image_parity.py). */
#include <fenv.h>
#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>

#include "port/ptlpc/ptlpc.h"

#define TAU 6.28318530717958647692

/* pchip's tangent at an end key (h0, d0 the end segment's length and slope, h1, d1 the next one's), kept from going
   the wrong way or overshooting */
static double pchip_end(double h0, double h1, double d0, double d1)
{
    double m = ((2.0 * h0 + h1) * d0 - h0 * d1) / (h0 + h1);
    if (m * d0 <= 0.0) {
        return 0.0;
    }
    if (d0 * d1 <= 0.0 && fabs(m) > fabs(3.0 * d0)) {
        return 3.0 * d0;
    }
    return m;
}

/* at a key between two segments: 0 at a peak or a flat, otherwise the weighted harmonic mean of the slopes */
static double pchip_inner(double h0, double h1, double d0, double d1)
{
    if (d0 * d1 <= 0.0) {
        return 0.0;
    }
    double w1 = 2.0 * h1 + h0, w2 = h1 + 2.0 * h0;
    return (w1 + w2) / (w1 / d0 + w2 / d1);
}

double NwPtlPCPchip(const double t[4], const double v[4], double x)
{
    double h = t[2] - t[1];
    if (!(h > 0.0)) {
        return v[1];
    }
    double d = (v[2] - v[1]) / h;
    bool prev = isfinite(t[0]) && t[1] - t[0] > 0.0, next = isfinite(t[3]) && t[3] - t[2] > 0.0;
    double hp = prev ? t[1] - t[0] : 0.0, hn = next ? t[3] - t[2] : 0.0;
    double dp = prev ? (v[1] - v[0]) / hp : 0.0, dn = next ? (v[3] - v[2]) / hn : 0.0;
    double m1 = prev ? pchip_inner(hp, h, dp, d) : next ? pchip_end(h, hn, d, dn) : d;
    double m2 = next ? pchip_inner(h, hn, d, dn) : prev ? pchip_end(h, hp, d, dp) : d;
    double s = (x - t[1]) / h, s2 = s * s, s3 = s2 * s;
    return (2.0 * s3 - 3.0 * s2 + 1.0) * v[1] + (s3 - 2.0 * s2 + s) * h * m1 + (-2.0 * s3 + 3.0 * s2) * v[2] +
           (s3 - s2) * h * m2;
}

/* Keys a - 1 to a + 2 around the segment a, a + 1, for NwPtlPCPchip: NAN times past the ends. */
#define PCHIP_GATHER(keys, count, a, c, t4, v4) \
    for (int n = 0; n < 4; n++) { \
        int64_t i = (int64_t)(a) - 1 + n; \
        bool in = i >= 0 && i < (int64_t)(count); \
        (t4)[n] = in ? (double)(keys)[i].t : NAN; \
        (v4)[n] = in ? (double)(keys)[i].v[c] : 0.0; \
    }

double NwPtlPCCurveAt(const NwPtlPCCurve *c, int v, float t)
{
    if (!c->count) {
        return 0.0;
    }
    for (uint32_t i = 0; i < c->count; i++) {
        if (c->keys[i].t == t) {
            return c->keys[i].v[v];
        }
    }
    if (t <= c->keys[0].t) {
        return c->keys[0].v[v];
    }
    if (t >= c->keys[c->count - 1].t) {
        return c->keys[c->count - 1].v[v];
    }
    uint32_t a = 0;
    while (a + 1 < c->count && c->keys[a + 1].t < t) {
        a++;
    }
    if (c->smooth) {
        double t4[4], v4[4];
        PCHIP_GATHER(c->keys, c->count, a, v, t4, v4)
        return NwPtlPCPchip(t4, v4, t);
    }
    const NwPtlPCKey *k0 = &c->keys[a], *k1 = &c->keys[a + 1];
    return k0->v[v] + (t - k0->t) / (k1->t - k0->t) * (k1->v[v] - k0->v[v]);
}

static void sample(const NwPtlPCRetailKey *keys, uint32_t count, bool smooth, int values, float t, float out[3])
{
    uint32_t a = 0;
    int32_t k = NwPtlPCCurveFind(keys, count, t, &a);
    for (int c = 0; c < values; c++) {
        if (k >= 0) {
            out[c] = keys[k].v[c];
        } else if (smooth) {
            double t4[4], v4[4];
            PCHIP_GATHER(keys, count, a, c, t4, v4)
            out[c] = (float)NwPtlPCPchip(t4, v4, t);
        } else {
            float dt = t - keys[a].t, range = keys[a + 1].t - keys[a].t;
            out[c] = keys[a].v[c] + dt / range * (keys[a + 1].v[c] - keys[a].v[c]);
        }
    }
}

static float clampf(float x)
{
    return x != x ? 0.0f : fmaxf(-FLT_MAX, fminf(FLT_MAX, x));
}

void NwPtlPCBakeLook(const NwPtlPCRetailType *type, int32_t mode, NwPtlPCLook *out)
{
    out->rules[0] = mode == NW_PTLPC_MODE_RETAIL ? 1.0f : 0.0f;
    out->rules[1] = out->rules[2] = out->rules[3] = 0.0f;
    memset(out->flip, 0, sizeof(out->flip)); /* mode pc's flipbook and image: the bridge's, from the effect */
    memset(out->own, 0, sizeof(out->own));
    memset(out->vary, 0, sizeof(out->vary)); /* mode pc's: the bridge's, from the effect */
    out->vary[0] = out->vary[1] = 1.0f;
    memset(out->wobble, 0, sizeof(out->wobble));
    memset(out->colour2, 0, sizeof(out->colour2));
    memset(out->soft, 0, sizeof(out->soft));
    memset(out->lit, 0, (size_t)((char *)(out + 1) - (char *)out->lit)); /* lit, trail and repeat: the bridge's */
    int rounding = fegetround();
    fesetround(FE_TONEAREST);
    for (int i = 0; i < NW_PTLPC_AGES; i++) {
        float t = (float)i / (float)NW_PTLPC_AGES;
        float w[3], h[3], angle[3], colour[3], alpha[3];
        sample(type->envelope[NW_PTLPC_WIDTH], type->envelope_count[NW_PTLPC_WIDTH], type->envelope_smooth[NW_PTLPC_WIDTH], 1, t, w);
        sample(type->envelope[NW_PTLPC_HEIGHT], type->envelope_count[NW_PTLPC_HEIGHT], type->envelope_smooth[NW_PTLPC_HEIGHT], 1, t, h);
        sample(type->envelope[NW_PTLPC_ANGLE], type->envelope_count[NW_PTLPC_ANGLE], type->envelope_smooth[NW_PTLPC_ANGLE], 1, t, angle);
        sample(type->envelope[NW_PTLPC_COLOUR], type->envelope_count[NW_PTLPC_COLOUR], type->envelope_smooth[NW_PTLPC_COLOUR], 3, t, colour);
        sample(type->envelope[NW_PTLPC_ALPHA_CURVE], type->envelope_count[NW_PTLPC_ALPHA_CURVE], type->envelope_smooth[NW_PTLPC_ALPHA_CURVE], 1, t, alpha);
        /* the angle in the game's binary units (65536 a turn); the wobble's frequency in turns over the life */
        double rad = (double)angle[0] * (TAU / 65536.0);
        float c = (float)cos(rad), s = (float)sin(rad);
        float wobx = type->jibxamp * (float)sin(TAU * (double)(type->jibxfreq * t));
        float woby = type->jibyamp * (float)sin(TAU * (double)(type->jibyfreq * t));
        float hw = w[0] * 0.5f, hh = h[0] * 0.5f, wide = 640.0f / 256.0f;
        float *k = out->corner[i];
        k[0] = clampf((-hw * c - hh * s + wobx) * wide);
        k[1] = clampf(hw * s - hh * c + woby);
        k[2] = clampf(h[0] * s * wide);
        k[3] = clampf(h[0] * c);
        k[4] = clampf((hw * c - hh * s + wobx) * wide);
        k[5] = clampf(-hw * s - hh * c + woby);
        for (int ch = 0; ch < 3; ch++) {
            out->colour[i][ch] = fmaxf(0.0f, fminf(255.0f, clampf(colour[ch]))) / 128.0f;
        }
        out->colour[i][3] = fmaxf(0.0f, fminf(255.0f, clampf(alpha[0]))) / 128.0f;
    }
    fesetround(rounding);
}
