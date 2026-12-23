#include <math.h>
#include <stdint.h>
#include <string.h>

#include "hle/fpmode.h"

#pragma STDC FENV_ACCESS ON

#define NW_FPU_NEAREST(expr, numbers) \
    unsigned mode = nw_fp_get(); \
    nw_fp_set(nw_fp_nearest(mode)); \
    float r = (expr); \
    nw_fp_set(mode); \
    return NW_FP_NAN(r, numbers)

static void nw_fpu_guard(float *d, float *t)
{
    uint32_t a, b;
    memcpy(&a, d, sizeof(a));
    memcpy(&b, t, sizeof(b));
    int diff = (int)(a >> 23 & 0xFF) - (int)(b >> 23 & 0xFF);
    if (diff >= 25) {
        b &= 0x80000000u;
    } else if (diff > 0) {
        b &= 0xFFFFFFFFu << (diff - 1);
    } else if (diff <= -25) {
        a &= 0x80000000u;
    } else if (diff < 0) {
        a &= 0xFFFFFFFFu << (-diff - 1);
    }
    memcpy(d, &a, sizeof(a));
    memcpy(t, &b, sizeof(b));
}

float nw_fpu_add(float a, float b)
{
    nw_fpu_guard(&a, &b);
    float r = a + b;
    return NW_FP_NAN(r, a == a && b == b);
}

float nw_fpu_sub(float a, float b)
{
    nw_fpu_guard(&a, &b);
    float r = a - b;
    return NW_FP_NAN(r, a == a && b == b);
}

float nw_fpu_div(float a, float b)
{
    NW_FPU_NEAREST(a / b, a == a && b == b);
}

float nw_fpu_sqrt(float x)
{
    uint32_t bits;
    memcpy(&bits, &x, sizeof(bits));
    if ((bits & 0x7F800000u) == 0) {
        bits &= 0x80000000u;
        memcpy(&x, &bits, sizeof(bits));
        return x;
    }
    NW_FPU_NEAREST(sqrtf(fabsf(x)), 0);
}
