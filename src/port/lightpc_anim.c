/* Mode pc's live lights (docs/lgt-spec.md, paragraph 7, phase 4): a light's intensity moved by its animation and
   gated by a signal, as a factor of the intensity the file gives. Pure functions of the light and the game's time, so
   a capture replays them exactly. */
#include "port/lightpc.h"

#include <SDL3/SDL.h>

/* Value noise in 0-1, smooth across whole steps of t; seed decorrelates lights. */
static uint32_t hash(uint32_t x)
{
    x ^= x >> 15;
    x *= 2246822519u;
    x ^= x >> 13;
    x *= 3266489917u;
    x ^= x >> 16;
    return x;
}

/* Value noise in 0-1, smooth across whole steps of t; seed decorrelates lights. Floats and 32-bit integers only:
   game code takes no doubles to the host's maths. */
static float noise(float t, uint32_t seed)
{
    float whole = SDL_floorf(t);
    float f = t - whole;
    uint32_t i = (uint32_t)(int32_t)whole;
    uint32_t a = hash(i * 2654435761u ^ seed * 2246822519u), b = hash((i + 1u) * 2654435761u ^ seed * 2246822519u);
    float u = f * f * (3.0f - 2.0f * f);
    return ((float)(int32_t)(a >> 8) * (1.0f - u) + (float)(int32_t)(b >> 8) * u) / 16777215.0f;
}

static float curve(const NwLightPC *l, float t)
{
    float x = SDL_fmodf(t, l->keys[l->nkeys - 1][0]);
    for (uint32_t k = 1; k < l->nkeys; k++) {
        if (x <= l->keys[k][0]) {
            float span = l->keys[k][0] - l->keys[k - 1][0];
            float u = (x - l->keys[k - 1][0]) / span;
            return l->keys[k - 1][1] + (l->keys[k][1] - l->keys[k - 1][1]) * u;
        }
    }
    return l->keys[l->nkeys - 1][1];
}

float nw_lightpc_live(const NwLightPC *l, int index, float seconds)
{
    float t = seconds * l->speed;
    float f = 1.0f;
    switch (l->animate) {
    case NW_LIGHTPC_FLICKER:
        /* Two octaves: a slow sway and a quick shiver, so it never repeats visibly. */
        f = 1.0f - l->amount * (0.65f * noise(t * 4.0f, (uint32_t)index) + 0.35f * noise(t * 11.0f, (uint32_t)index + 77u));
        break;
    case NW_LIGHTPC_PULSE:
        f = 1.0f - l->amount * (0.5f - 0.5f * SDL_cosf(2.0f * SDL_PI_F * (t - SDL_floorf(t))));
        break;
    case NW_LIGHTPC_STROBE:
        f = t - SDL_floorf(t) < 0.5f ? 1.0f : 1.0f - l->amount;
        break;
    case NW_LIGHTPC_CURVE:
        f = curve(l, t);
        break;
    default:
        break;
    }
    if (l->signal) {
        float s = l->signal_value ? *l->signal_value : 0.0f;
        s = s < 0.0f ? 0.0f : s > 1.0f ? 1.0f : s;
        f *= l->unless ? 1.0f - s : s;
    }
    return f;
}
