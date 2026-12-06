/* NuSkyPC (nuskypc.h): what a profile means at a moment (docs/formats/sky.md). The drives replace the file's
   values for the frame, never add to the frame before; then the background, the sun and the fog are plain formulas
   of the state, the same in the game's shaders, in the tests and in the irradiance bake. */
#include <math.h>

#include "port/skypc/nuskypc.h"

static const float GAMMA = 2.2f;
static const float PI = 3.14159265358979323846f;
static const float DEGREES = 3.14159265358979323846f / 180.0f;

float NuSkyPCDecode(float c)
{
    return powf(fmaxf(c, 0.0f), GAMMA);
}

float NuSkyPCEncode(float c)
{
    return powf(fmaxf(c, 0.0f), 1.0f / GAMMA);
}

static void decode3(const float in[3], float out[3])
{
    for (int k = 0; k < 3; k++) {
        out[k] = NuSkyPCDecode(in[k]);
    }
}

static bool rgb_target(int32_t target)
{
    return target == NUSKYPC_BACKGROUND_ZENITH || target == NUSKYPC_BACKGROUND_HORIZON ||
           target == NUSKYPC_BACKGROUND_GROUND || target == NUSKYPC_SUN_TINT || target == NUSKYPC_FOG_COLOUR;
}

void NuSkyPCDriveValue(const NUSKYPCDRIVE_s *d, float input, float out[3])
{
    const bool rgb = rgb_target(d->target);
    const NUSKYPCKEY_s *a = &d->keys[0], *b = a;
    float u = 0.0f;
    if (input >= d->keys[d->key_count - 1].input) {
        a = b = &d->keys[d->key_count - 1]; /* the ends hold */
    } else if (input > d->keys[0].input) {
        uint32_t i = 1;
        while (d->keys[i].input <= input) {
            i++;
        }
        a = &d->keys[i - 1];
        b = &d->keys[i];
        u = (input - a->input) / (b->input - a->input);
        if (d->interpolation == NUSKYPC_SMOOTH) {
            u = u * u * (3.0f - 2.0f * u);
        } else if (d->interpolation == NUSKYPC_STEP) {
            u = 0.0f; /* the left key until the next input */
        }
    }
    for (int k = 0; k < (rgb ? 3 : 1); k++) {
        /* Colours are decoded key by key and interpolated linear; the result is not decoded again. */
        float va = rgb ? NuSkyPCDecode(a->value[k]) : a->value[k];
        float vb = rgb ? NuSkyPCDecode(b->value[k]) : b->value[k];
        out[k] = va + (vb - va) * u;
    }
}

static void put(NUSKYPCSTATE_s *s, int32_t target, const float v[3])
{
    float *rgb = NULL;
    switch (target) {
    case NUSKYPC_BACKGROUND_ZENITH: rgb = s->zenith; break;
    case NUSKYPC_BACKGROUND_HORIZON: rgb = s->horizon; break;
    case NUSKYPC_BACKGROUND_GROUND: rgb = s->ground; break;
    case NUSKYPC_SUN_TINT: rgb = s->tint; break;
    case NUSKYPC_FOG_COLOUR: rgb = s->fog_colour; break;
    case NUSKYPC_BACKGROUND_POWER: s->power = v[0]; break;
    case NUSKYPC_SUN_AZIMUTH:
        s->azimuth = v[0];
        s->sun_azimuth = true;
        break;
    case NUSKYPC_SUN_ELEVATION:
        s->elevation = v[0];
        s->sun_elevation = true;
        break;
    case NUSKYPC_SUN_STRENGTH: s->strength = v[0]; break;
    case NUSKYPC_FOG_NEAR: s->fog_near = v[0]; break;
    case NUSKYPC_FOG_FAR: s->fog_far = v[0]; break;
    case NUSKYPC_FOG_OPACITY: s->fog_opacity = v[0]; break;
    case NUSKYPC_FOG_DENSITY: s->fog_density = v[0]; break;
    default: break;
    }
    if (rgb) {
        rgb[0] = v[0], rgb[1] = v[1], rgb[2] = v[2];
        if (target == NUSKYPC_FOG_COLOUR) {
            for (int k = 0; k < 3; k++) {
                s->fog_colour_display[k] = NuSkyPCEncode(v[k]);
            }
        }
    }
}

void NuSkyPCEvaluate(const NUSKYPC_s *sky, NuSkyPCSignal signal, void *user, NUSKYPCSTATE_s *s)
{
    memset(s, 0, sizeof(*s));
    s->gradient = sky->background.present && sky->background.model == NUSKYPC_BACKGROUND_GRADIENT;
    if (s->gradient) {
        decode3(sky->background.zenith, s->zenith);
        decode3(sky->background.horizon, s->horizon);
        decode3(sky->background.ground, s->ground);
    }
    s->power = sky->background.present ? sky->background.power : 1.0f;
    s->sun = sky->sun.present;
    if (s->sun) {
        s->sun_azimuth = sky->sun.has_azimuth;
        s->sun_elevation = sky->sun.has_elevation;
        s->azimuth = sky->sun.azimuth;
        s->elevation = sky->sun.elevation;
        s->diameter = sky->sun.diameter;
        s->glow = sky->sun.glow;
        s->strength = sky->sun.strength;
        decode3(sky->sun.tint, s->tint);
    }
    s->fog = sky->fog.present;
    if (s->fog) {
        s->fog_source = sky->fog.source;
        s->fog_model = sky->fog.model;
        s->fog_near = sky->fog.near;
        s->fog_far = sky->fog.far;
        s->fog_opacity = sky->fog.opacity;
        s->fog_density = sky->fog.density;
        s->fog_affect_sky = sky->fog.affect_sky;
        decode3(sky->fog.colour, s->fog_colour);
        memcpy(s->fog_colour_display, sky->fog.colour, sizeof(s->fog_colour_display));
    }
    for (uint32_t i = 0; i < sky->drive_count; i++) {
        const NUSKYPCDRIVE_s *d = &sky->drives[i];
        float input, v[3];
        if (!signal || !signal(user, d->signal, &input) || !isfinite(input)) {
            s->missing |= 1u << i;
            continue;
        }
        NuSkyPCDriveValue(d, input, v);
        put(s, d->target, v);
    }
    if (s->fog && s->fog_source == NUSKYPC_FOG_FILE && s->fog_model == NUSKYPC_FOG_COSINE &&
        !(s->fog_near < s->fog_far)) {
        /* Two driven ends that crossed: the file's own range for this frame, rather than a division by nothing. */
        s->fog_near = sky->fog.near;
        s->fog_far = sky->fog.far;
        s->crossed = true;
    }
}

void NuSkyPCBackground(const NUSKYPCSTATE_s *s, const float d[3], float out[3])
{
    const float u = powf(fminf(fabsf(d[1]), 1.0f), s->power);
    const float *to = d[1] >= 0.0f ? s->zenith : s->ground;
    for (int k = 0; k < 3; k++) {
        out[k] = s->horizon[k] + (to[k] - s->horizon[k]) * u;
    }
}

void NuSkyPCBackgroundWeights(const NUSKYPCSTATE_s *s, const float d[3], float out[3])
{
    const float u = powf(fminf(fabsf(d[1]), 1.0f), s->power);
    out[0] = d[1] >= 0.0f ? u : 0.0f;
    out[1] = 1.0f - u;
    out[2] = d[1] >= 0.0f ? 0.0f : u;
}

void NuSkyPCSunDirection(float azimuth, float elevation, float out[3])
{
    const float a = azimuth * DEGREES, e = elevation * DEGREES;
    out[0] = cosf(e) * sinf(a);
    out[1] = sinf(e);
    out[2] = cosf(e) * cosf(a);
}

void NuSkyPCSunAngles(const float d[3], float *azimuth, float *elevation)
{
    const float length = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const float y = length > 0.0f ? d[1] / length : 1.0f;
    *elevation = asinf(fminf(fmaxf(y, -1.0f), 1.0f)) / DEGREES;
    /* Straight up or down has no azimuth: 0. */
    *azimuth = fabsf(d[0]) > 1e-12f || fabsf(d[2]) > 1e-12f ? atan2f(d[0], d[2]) / DEGREES : 0.0f;
}

static float smoothstep(float lo, float hi, float x)
{
    float t = fminf(fmaxf((x - lo) / (hi - lo), 0.0f), 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float NuSkyPCSunDisc(const NUSKYPCSTATE_s *s, const float sun[3], const float d[3], float edge)
{
    const float radius = 0.5f * s->diameter * DEGREES;
    const float cosine = fminf(fmaxf(sun[0] * d[0] + sun[1] * d[1] + sun[2] * d[2], -1.0f), 1.0f);
    const float angle = acosf(cosine);
    const float disc = edge > 0.0f ? 1.0f - smoothstep(radius - 0.5f * edge, radius + 0.5f * edge, angle)
                                   : (angle <= radius ? 1.0f : 0.0f);
    const float halo = s->glow * (1.0f - smoothstep(radius, 4.0f * radius, angle));
    return fmaxf(disc, halo);
}

void NuSkyPCLight(const float light[3], float out[3])
{
    const float m = fmaxf(fmaxf(light[0], light[1]), fmaxf(light[2], 1.0f));
    for (int k = 0; k < 3; k++) {
        out[k] = powf(fmaxf(light[k] / m, 0.0f), GAMMA) * m;
    }
}

/* The angle between two unit directions, for the bake's rays. Close to each other the cosine says too little: a
   float's step near 1 is the whole disc of a sun 0.04 degrees wide, and a ray aimed inside the disc would count as
   outside. There the chord between the two gives the angle to the float's own precision. */
static float between(const float a[3], const float b[3])
{
    const float cosine = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    if (cosine < 0.99f) {
        return acosf(fmaxf(cosine, -1.0f));
    }
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return 2.0f * asinf(fminf(0.5f * sqrtf(x * x + y * y + z * z), 1.0f));
}

void NuSkyPCSunAdds(const NUSKYPCSTATE_s *s, const float towards_sun[3], const float sun[3], const float d[3],
                    const float background[3], float out[3])
{
    const float radius = 0.5f * s->diameter * DEGREES;
    const float angle = between(towards_sun, d);
    const float halo = s->glow * (1.0f - smoothstep(radius, 4.0f * radius, angle));
    for (int k = 0; k < 3; k++) {
        /* The sky's shader: mix(background + sun * halo, sun, disc), less the background. */
        out[k] = angle <= radius ? sun[k] - background[k] : sun[k] * halo;
    }
}

void NuSkyPCSunWeights(const NUSKYPCSTATE_s *s, const float towards_sun[3], const float d[3], float out[4])
{
    const float radius = 0.5f * s->diameter * DEGREES;
    const float angle = between(towards_sun, d);
    if (angle <= radius) {
        NuSkyPCBackgroundWeights(s, d, out);
        for (int k = 0; k < 3; k++) {
            out[k] = -out[k];
        }
        out[3] = 1.0f;
    } else {
        out[0] = out[1] = out[2] = 0.0f;
        out[3] = s->glow * (1.0f - smoothstep(radius, 4.0f * radius, angle));
    }
}

float NuSkyPCFogAlpha(int32_t model, float near, float far, float opacity, float density, float depth,
                      float distance)
{
    if (model == NUSKYPC_FOG_COSINE) {
        if (!(far > near)) {
            return 0.0f; /* the game's way of saying no fog */
        }
        const float q = fminf(fmaxf((depth - near) / (far - near), 0.0f), 1.0f);
        return opacity * 0.5f * (1.0f - cosf(PI * q));
    }
    if (model == NUSKYPC_FOG_EXPONENTIAL) {
        return opacity * (1.0f - expf(-density * fmaxf(distance, 0.0f)));
    }
    return 0.0f;
}

float NuSkyPCGameFogAlpha(float near, float far, float opacity, float depth, bool steps)
{
    if (!(far > near)) {
        return 0.0f;
    }
    const float q = fminf(fmaxf((depth - near) / (far - near), 0.0f), 1.0f);
    float a = q >= 1.0f ? 1.0f : 0.5f * (1.0f - cosf(PI * q));
    if (!steps) {
        return opacity * a;
    }
    a = floorf(floorf(a * 128.0f + 1.0f / 65536.0f) * 510.0f / 256.0f) / 255.0f;
    const float o = floorf(opacity * 16384.0f / 255.0f + 1.0f / 64.0f);
    return fminf(floorf(o * floorf(a * 255.0f + 0.5f) / 128.0f + 1.0f / 1024.0f), 255.0f) / 128.0f;
}
