/* NuSkyPC (nuskypc.h): NAME_PC.SKY read and checked (docs/formats/sky.md, "Vocabulary and defaults", "Signals and
   animation"). The line reader refuses unknown words, words given twice, values left over and unclosed blocks; what
   is checked here is what the words mean together. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>

#include "port/nucorepc/nucorepc_txt.h"
#include "port/skypc/nuskypc.h"

#define COUNT(a) (sizeof(a) / sizeof(*(a)))

/* The words of each block, as bits of its `given`. */
enum { BG_MODEL = 1, BG_ZENITH = 2, BG_HORIZON = 4, BG_GROUND = 8, BG_POWER = 16 };
enum { SUN_LIGHT = 1, SUN_AZIMUTH = 2, SUN_ELEVATION = 4, SUN_DIAMETER = 8, SUN_GLOW = 16, SUN_STRENGTH = 32,
       SUN_TINT = 64 };
enum { FOG_SOURCE = 1, FOG_MODEL = 2, FOG_NEAR = 4, FOG_FAR = 8, FOG_COLOUR = 16, FOG_OPACITY = 32, FOG_DENSITY = 64,
       FOG_AFFECT_SKY = 128 };
enum { BAKE_SCALE = 1 };
enum { DRIVE_TARGET = 1, DRIVE_SIGNAL = 2, DRIVE_INTERPOLATION = 4 };

static const char *const target_names[NUSKYPC_TARGETS] = {
    "background.zenith", "background.horizon", "background.ground", "background.power",
    "sun.azimuth",       "sun.elevation",      "sun.strength",      "sun.tint",
    "fog.near",          "fog.far",            "fog.colour",        "fog.opacity",
    "fog.density",
};

const char *NuSkyPCTargetName(int32_t target)
{
    return target >= 0 && target < NUSKYPC_TARGETS ? target_names[target] : "?";
}

static bool read_rgb(NUCOREPCTXT_s *txt, float *c)
{
    return NuCorePCTxtFloat(txt, &c[0]) && NuCorePCTxtFloat(txt, &c[1]) && NuCorePCTxtFloat(txt, &c[2]);
}

static bool read_switch(NUCOREPCTXT_s *txt, int32_t *out)
{
    static const char *const states[] = { "off", "on" };
    return NuCorePCTxtChoice(txt, states, COUNT(states), out);
}

/* -- The words ---------------------------------------------------------------------------------------------------- */

static bool file_sky(NUCOREPCTXT_s *txt, void *target)
{
    return NuCorePCTxtInt(txt, &((NUSKYPC_s *)target)->version);
}

#define FLOAT_WORD(block, word, bit)                                                                                   \
    static bool block##_##word(NUCOREPCTXT_s *txt, void *target)                                                       \
    {                                                                                                                  \
        NUSKYPC_s *s = target;                                                                                         \
        s->block.given |= bit;                                                                                         \
        return NuCorePCTxtFloat(txt, &s->block.word);                                                                  \
    }
#define RGB_WORD(block, word, bit)                                                                                     \
    static bool block##_##word(NUCOREPCTXT_s *txt, void *target)                                                       \
    {                                                                                                                  \
        NUSKYPC_s *s = target;                                                                                         \
        s->block.given |= bit;                                                                                         \
        return read_rgb(txt, s->block.word);                                                                           \
    }

static bool background_model(NUCOREPCTXT_s *txt, void *target)
{
    static const char *const models[] = { "scene", "gradient" };
    NUSKYPC_s *s = target;
    s->background.given |= BG_MODEL;
    return NuCorePCTxtChoice(txt, models, COUNT(models), &s->background.model);
}
RGB_WORD(background, zenith, BG_ZENITH)
RGB_WORD(background, horizon, BG_HORIZON)
RGB_WORD(background, ground, BG_GROUND)
FLOAT_WORD(background, power, BG_POWER)

static bool sun_light(NUCOREPCTXT_s *txt, void *target)
{
    NUSKYPC_s *s = target;
    s->sun.given |= SUN_LIGHT;
    return NuCorePCTxtString(txt, &s->sun.light);
}
FLOAT_WORD(sun, azimuth, SUN_AZIMUTH)
FLOAT_WORD(sun, elevation, SUN_ELEVATION)
FLOAT_WORD(sun, diameter, SUN_DIAMETER)
FLOAT_WORD(sun, glow, SUN_GLOW)
FLOAT_WORD(sun, strength, SUN_STRENGTH)
RGB_WORD(sun, tint, SUN_TINT)

static bool fog_source(NUCOREPCTXT_s *txt, void *target)
{
    static const char *const sources[] = { "game", "file" };
    NUSKYPC_s *s = target;
    s->fog.given |= FOG_SOURCE;
    return NuCorePCTxtChoice(txt, sources, COUNT(sources), &s->fog.source);
}

static bool fog_model(NUCOREPCTXT_s *txt, void *target)
{
    static const char *const models[] = { "off", "cosine", "exponential" };
    NUSKYPC_s *s = target;
    s->fog.given |= FOG_MODEL;
    return NuCorePCTxtChoice(txt, models, COUNT(models), &s->fog.model);
}
FLOAT_WORD(fog, near, FOG_NEAR)
FLOAT_WORD(fog, far, FOG_FAR)
RGB_WORD(fog, colour, FOG_COLOUR)
FLOAT_WORD(fog, opacity, FOG_OPACITY)
FLOAT_WORD(fog, density, FOG_DENSITY)

static bool fog_affect_sky(NUCOREPCTXT_s *txt, void *target)
{
    NUSKYPC_s *s = target;
    s->fog.given |= FOG_AFFECT_SKY;
    return read_switch(txt, &s->fog.affect_sky);
}

static bool bake_scale(NUCOREPCTXT_s *txt, void *target)
{
    NUSKYPC_s *s = target;
    s->bake.given |= BAKE_SCALE;
    return NuCorePCTxtFloat(txt, &s->bake.scale);
}

static bool bake_sun(NUCOREPCTXT_s *txt, void *target)
{
    return read_switch(txt, &((NUSKYPC_s *)target)->bake.sun);
}

static bool drive_target(NUCOREPCTXT_s *txt, void *target)
{
    NUSKYPCDRIVE_s *d = target;
    const char *name;
    d->given |= DRIVE_TARGET;
    if (!NuCorePCTxtString(txt, &name)) {
        return false;
    }
    for (int32_t i = 0; i < NUSKYPC_TARGETS; i++) {
        if (!strcmp(name, target_names[i])) {
            d->target = i;
            return true;
        }
    }
    return NuCorePCTxtFail(txt, "target: '%s' is not a value a drive can move", name);
}

static bool drive_signal(NUCOREPCTXT_s *txt, void *target)
{
    NUSKYPCDRIVE_s *d = target;
    d->given |= DRIVE_SIGNAL;
    return NuCorePCTxtString(txt, &d->signal);
}

static bool drive_interpolation(NUCOREPCTXT_s *txt, void *target)
{
    static const char *const names[] = { "linear", "smooth", "step" };
    NUSKYPCDRIVE_s *d = target;
    d->given |= DRIVE_INTERPOLATION;
    return NuCorePCTxtChoice(txt, names, COUNT(names), &d->interpolation);
}

static bool drive_key(NUCOREPCTXT_s *txt, void *target)
{
    NUSKYPCDRIVE_s *d = target;
    NUSKYPCKEY_s *k = NUCOREPC_PUSH(txt, d->keys, d->key_count);
    if (!k || !NuCorePCTxtFloat(txt, &k->input)) {
        return false;
    }
    k->line = txt->line;
    while (NuCorePCTxtMore(txt) && k->values < 3) {
        if (!NuCorePCTxtFloat(txt, &k->value[k->values++])) {
            return false;
        }
    }
    return true;
}

/* -- The blocks --------------------------------------------------------------------------------------------------- */

static void *background_open(NUCOREPCTXT_s *txt, void *target)
{
    NUSKYPC_s *s = target;
    s->background.present = true;
    s->background.line = txt->line;
    return s;
}

static void *sun_open(NUCOREPCTXT_s *txt, void *target)
{
    NUSKYPC_s *s = target;
    s->sun.present = true;
    s->sun.line = txt->line;
    return s;
}

static void *fog_open(NUCOREPCTXT_s *txt, void *target)
{
    NUSKYPC_s *s = target;
    s->fog.present = true;
    s->fog.line = txt->line;
    return s;
}

static void *bake_open(NUCOREPCTXT_s *txt, void *target)
{
    NUSKYPC_s *s = target;
    s->bake.present = true;
    s->bake.line = txt->line;
    return s;
}

static void *drive_open(NUCOREPCTXT_s *txt, void *target)
{
    NUSKYPC_s *s = target;
    NUSKYPCDRIVE_s *d = NUCOREPC_PUSH(txt, s->drives, s->drive_count);
    if (d) {
        d->line = txt->line;
    }
    return d;
}

#define WORD(block, word) { .name = #word, .read = block##_##word }
static const NUCOREPCWORD_s background_words[] = {
    WORD(background, model), WORD(background, zenith), WORD(background, horizon), WORD(background, ground),
    WORD(background, power),
};
static const NUCOREPCWORD_s sun_words[] = {
    WORD(sun, light), WORD(sun, azimuth), WORD(sun, elevation), WORD(sun, diameter), WORD(sun, glow),
    WORD(sun, strength), WORD(sun, tint),
};
static const NUCOREPCWORD_s fog_words[] = {
    WORD(fog, source), WORD(fog, model), WORD(fog, near), WORD(fog, far), WORD(fog, colour), WORD(fog, opacity),
    WORD(fog, density), WORD(fog, affect_sky),
};
static const NUCOREPCWORD_s bake_words[] = { WORD(bake, scale), WORD(bake, sun) };
static const NUCOREPCWORD_s drive_words[] = {
    WORD(drive, target), WORD(drive, signal), WORD(drive, interpolation),
    { .name = "key", .read = drive_key, .repeat = true },
};
#undef WORD
static const NUCOREPCVOCABULARY_s background_vocabulary = { background_words, COUNT(background_words) };
static const NUCOREPCVOCABULARY_s sun_vocabulary = { sun_words, COUNT(sun_words) };
static const NUCOREPCVOCABULARY_s fog_vocabulary = { fog_words, COUNT(fog_words) };
static const NUCOREPCVOCABULARY_s bake_vocabulary = { bake_words, COUNT(bake_words) };
static const NUCOREPCVOCABULARY_s drive_vocabulary = { drive_words, COUNT(drive_words) };
static const NUCOREPCWORD_s file_words[] = {
    { .name = "sky", .read = file_sky },
    { .name = "background", .open = background_open, .block = &background_vocabulary },
    { .name = "sun", .open = sun_open, .block = &sun_vocabulary },
    { .name = "fog", .open = fog_open, .block = &fog_vocabulary },
    { .name = "bake", .open = bake_open, .block = &bake_vocabulary },
    { .name = "drive", .open = drive_open, .block = &drive_vocabulary, .repeat = true },
};
static const NUCOREPCVOCABULARY_s file_vocabulary = { file_words, COUNT(file_words) };

/* -- The checks --------------------------------------------------------------------------------------------------- */

typedef struct Check {
    const char *where;
    NUCOREPCERROR_s *error;
} Check;

static bool fail(const Check *c, int32_t line, const char *format, ...)
{
    char reason[NUCOREPC_ERROR_SIZE];
    va_list args;
    va_start(args, format);
    vsnprintf(reason, sizeof(reason), format, args);
    va_end(args);
    return NuCorePCFail(c->error, "%s:%d: %s", c->where, line, reason);
}

static bool in_range(float v, float lo, float hi)
{
    return isfinite(v) && v >= lo && v <= hi;
}

static bool rgb_ok(const float *c)
{
    return in_range(c[0], 0.0f, 1.0f) && in_range(c[1], 0.0f, 1.0f) && in_range(c[2], 0.0f, 1.0f);
}

/* Whether a value fits its field: the same rule for the file's own value and for every key of a drive. */
static bool value_ok(int32_t target, const float *v)
{
    switch (target) {
    case NUSKYPC_BACKGROUND_ZENITH:
    case NUSKYPC_BACKGROUND_HORIZON:
    case NUSKYPC_BACKGROUND_GROUND:
    case NUSKYPC_SUN_TINT:
    case NUSKYPC_FOG_COLOUR: return rgb_ok(v);
    case NUSKYPC_BACKGROUND_POWER: return isfinite(v[0]) && v[0] > 0.0f && v[0] <= 8.0f;
    case NUSKYPC_SUN_AZIMUTH: return isfinite(v[0]);
    case NUSKYPC_SUN_ELEVATION: return in_range(v[0], -90.0f, 90.0f);
    case NUSKYPC_SUN_STRENGTH: return in_range(v[0], 0.0f, 64.0f);
    case NUSKYPC_FOG_NEAR:
    case NUSKYPC_FOG_FAR:
    case NUSKYPC_FOG_DENSITY: return isfinite(v[0]) && v[0] > 0.0f;
    case NUSKYPC_FOG_OPACITY: return in_range(v[0], 0.0f, 1.0f);
    default: return false;
    }
}

static const char *value_rule(int32_t target)
{
    switch (target) {
    case NUSKYPC_BACKGROUND_POWER: return "above 0, up to 8";
    case NUSKYPC_SUN_AZIMUTH: return "a finite angle in degrees";
    case NUSKYPC_SUN_ELEVATION: return "-90 to 90 degrees";
    case NUSKYPC_SUN_STRENGTH: return "0 to 64";
    case NUSKYPC_FOG_NEAR:
    case NUSKYPC_FOG_FAR:
    case NUSKYPC_FOG_DENSITY: return "above 0";
    case NUSKYPC_FOG_OPACITY: return "0 to 1";
    default: return "three values from 0 to 1";
    }
}

static bool rgb_target(int32_t target)
{
    return target == NUSKYPC_BACKGROUND_ZENITH || target == NUSKYPC_BACKGROUND_HORIZON ||
           target == NUSKYPC_BACKGROUND_GROUND || target == NUSKYPC_SUN_TINT || target == NUSKYPC_FOG_COLOUR;
}

static bool check_value(const Check *c, int32_t line, int32_t target, const float *v)
{
    return value_ok(target, v) ||
           fail(c, line, "%s is %s", NuSkyPCTargetName(target), value_rule(target));
}

static bool check_background(NUSKYPC_s *s, const Check *c)
{
    const int32_t line = s->background.line;
    const uint32_t gradient = BG_ZENITH | BG_HORIZON | BG_GROUND, given = s->background.given;
    if (!(given & BG_POWER)) {
        s->background.power = 1.0f;
    }
    if (s->background.model == NUSKYPC_BACKGROUND_SCENE) {
        return !(given & (gradient | BG_POWER)) ||
               fail(c, line, "background: zenith, horizon, ground and power go with model gradient");
    }
    if ((given & gradient) != gradient) {
        return fail(c, line, "background: model gradient needs zenith, horizon and ground");
    }
    return check_value(c, line, NUSKYPC_BACKGROUND_ZENITH, s->background.zenith) &&
           check_value(c, line, NUSKYPC_BACKGROUND_HORIZON, s->background.horizon) &&
           check_value(c, line, NUSKYPC_BACKGROUND_GROUND, s->background.ground) &&
           check_value(c, line, NUSKYPC_BACKGROUND_POWER, &s->background.power);
}

static bool check_sun(NUSKYPC_s *s, const Check *c)
{
    const int32_t line = s->sun.line;
    const uint32_t given = s->sun.given;
    if (!(given & SUN_LIGHT) || !s->sun.light[0]) {
        return fail(c, line, "sun: light is needed, the name of the LGT's global directional light");
    }
    if (!s->background.present || s->background.model != NUSKYPC_BACKGROUND_GRADIENT) {
        return fail(c, line, "sun: needs background model gradient (sky 1 draws no disc over a scene's own sky)");
    }
    s->sun.has_azimuth = given & SUN_AZIMUTH;
    s->sun.has_elevation = given & SUN_ELEVATION;
    if (!(given & SUN_DIAMETER)) {
        s->sun.diameter = 0.53f;
    }
    if (!(given & SUN_STRENGTH)) {
        s->sun.strength = 1.0f;
    }
    if (!(given & SUN_TINT)) {
        s->sun.tint[0] = s->sun.tint[1] = s->sun.tint[2] = 1.0f;
    }
    if (s->sun.has_azimuth && !check_value(c, line, NUSKYPC_SUN_AZIMUTH, &s->sun.azimuth)) {
        return false;
    }
    if (s->sun.has_elevation && !check_value(c, line, NUSKYPC_SUN_ELEVATION, &s->sun.elevation)) {
        return false;
    }
    if (!isfinite(s->sun.diameter) || s->sun.diameter <= 0.0f || s->sun.diameter > 20.0f) {
        return fail(c, line, "sun.diameter is above 0, up to 20 degrees");
    }
    if (!in_range(s->sun.glow, 0.0f, 1.0f)) {
        return fail(c, line, "sun.glow is 0 to 1");
    }
    return check_value(c, line, NUSKYPC_SUN_STRENGTH, &s->sun.strength) &&
           check_value(c, line, NUSKYPC_SUN_TINT, s->sun.tint);
}

static bool check_fog(NUSKYPC_s *s, const Check *c)
{
    const int32_t line = s->fog.line;
    const uint32_t given = s->fog.given, values = FOG_NEAR | FOG_FAR | FOG_COLOUR | FOG_OPACITY | FOG_DENSITY;
    if (!(given & FOG_MODEL)) {
        s->fog.model = NUSKYPC_FOG_COSINE;
    }
    if (!(given & FOG_OPACITY)) {
        s->fog.opacity = 1.0f;
    }
    if (s->fog.source == NUSKYPC_FOG_GAME) {
        if (s->fog.model == NUSKYPC_FOG_EXPONENTIAL) {
            return fail(c, line, "fog: source game is off or cosine; exponential needs source file");
        }
        return !(given & values) ||
               fail(c, line, "fog: near, far, colour, opacity and density go with source file");
    }
    if (s->fog.model == NUSKYPC_FOG_OFF) {
        return !(given & values) || fail(c, line, "fog: model off takes no near, far, colour, opacity or density");
    }
    if (!(given & FOG_COLOUR)) {
        return fail(c, line, "fog: source file needs colour");
    }
    if (!check_value(c, line, NUSKYPC_FOG_COLOUR, s->fog.colour) ||
        !check_value(c, line, NUSKYPC_FOG_OPACITY, &s->fog.opacity)) {
        return false;
    }
    if (s->fog.model == NUSKYPC_FOG_COSINE) {
        if (given & FOG_DENSITY) {
            return fail(c, line, "fog: density goes with model exponential");
        }
        if ((given & (FOG_NEAR | FOG_FAR)) != (FOG_NEAR | FOG_FAR)) {
            return fail(c, line, "fog: model cosine needs near and far");
        }
        if (!check_value(c, line, NUSKYPC_FOG_NEAR, &s->fog.near) ||
            !check_value(c, line, NUSKYPC_FOG_FAR, &s->fog.far)) {
            return false;
        }
        return s->fog.near < s->fog.far || fail(c, line, "fog: near is below far");
    }
    if (given & (FOG_NEAR | FOG_FAR)) {
        return fail(c, line, "fog: near and far go with model cosine");
    }
    if (!(given & FOG_DENSITY)) {
        return fail(c, line, "fog: model exponential needs density");
    }
    return check_value(c, line, NUSKYPC_FOG_DENSITY, &s->fog.density);
}

static bool check_bake(NUSKYPC_s *s, const Check *c)
{
    const int32_t line = s->bake.line;
    if (!(s->bake.given & BAKE_SCALE)) {
        s->bake.scale = 1.0f;
    }
    if (!s->background.present || s->background.model != NUSKYPC_BACKGROUND_GRADIENT) {
        return fail(c, line, "bake: needs background model gradient");
    }
    if (!in_range(s->bake.scale, 0.0f, 64.0f)) {
        return fail(c, line, "bake.scale is 0 to 64");
    }
    return !s->bake.sun || s->sun.present || fail(c, line, "bake: sun on needs a sun block");
}

/* Whether the profile has the value a drive wants to move. */
static const char *target_missing(const NUSKYPC_s *s, int32_t target)
{
    switch (target) {
    case NUSKYPC_BACKGROUND_ZENITH:
    case NUSKYPC_BACKGROUND_HORIZON:
    case NUSKYPC_BACKGROUND_GROUND:
    case NUSKYPC_BACKGROUND_POWER:
        return s->background.present && s->background.model == NUSKYPC_BACKGROUND_GRADIENT
                   ? NULL
                   : "needs background model gradient";
    case NUSKYPC_SUN_AZIMUTH:
    case NUSKYPC_SUN_ELEVATION:
    case NUSKYPC_SUN_STRENGTH:
    case NUSKYPC_SUN_TINT: return s->sun.present ? NULL : "needs a sun block";
    default: break;
    }
    if (!s->fog.present || s->fog.source != NUSKYPC_FOG_FILE || s->fog.model == NUSKYPC_FOG_OFF) {
        return "needs fog with source file and a model";
    }
    if ((target == NUSKYPC_FOG_NEAR || target == NUSKYPC_FOG_FAR) && s->fog.model != NUSKYPC_FOG_COSINE) {
        return "needs fog model cosine";
    }
    if (target == NUSKYPC_FOG_DENSITY && s->fog.model != NUSKYPC_FOG_EXPONENTIAL) {
        return "needs fog model exponential";
    }
    return NULL;
}

static bool check_drives(const NUSKYPC_s *s, const Check *c)
{
    if (s->drive_count > 32) {
        return fail(c, s->drives[32].line, "more than 32 drives");
    }
    for (uint32_t i = 0; i < s->drive_count; i++) {
        const NUSKYPCDRIVE_s *d = &s->drives[i];
        if ((d->given & (DRIVE_TARGET | DRIVE_SIGNAL)) != (DRIVE_TARGET | DRIVE_SIGNAL) || !d->signal[0]) {
            return fail(c, d->line, "drive: needs a target and a signal");
        }
        const char *name = NuSkyPCTargetName(d->target), *missing = target_missing(s, d->target);
        if (missing) {
            return fail(c, d->line, "drive %s: %s", name, missing);
        }
        for (uint32_t j = 0; j < i; j++) {
            if (s->drives[j].target == d->target) {
                return fail(c, d->line, "drive %s: already driven at line %d", name, s->drives[j].line);
            }
        }
        if (d->key_count < 2) {
            return fail(c, d->line, "drive %s: needs at least two keys", name);
        }
        const int32_t values = rgb_target(d->target) ? 3 : 1;
        for (uint32_t k = 0; k < d->key_count; k++) {
            const NUSKYPCKEY_s *key = &d->keys[k];
            if (key->values != values) {
                return fail(c, key->line, "drive %s: a key is the input and %s", name,
                            values == 3 ? "three values, r g b" : "one value");
            }
            if (!isfinite(key->input) || (k && key->input <= d->keys[k - 1].input)) {
                return fail(c, key->line, "drive %s: the keys' inputs are finite and rising", name);
            }
            if (!check_value(c, key->line, d->target, key->value)) {
                return false;
            }
        }
    }
    return true;
}

/* -- Loading ------------------------------------------------------------------------------------------------------ */

NUSKYPC_s *NuSkyPCLoad(const char *text, size_t size, const char *where, NUCOREPCERROR_s *error)
{
    NUCOREPCARENA_s *arena = NuCorePCArenaCreate();
    NUSKYPC_s *s = arena ? NuCorePCArenaAlloc(arena, 1, sizeof(*s)) : NULL;
    if (!s) {
        NuCorePCArenaDestroy(arena);
        NuCorePCFail(error, "%s: out of memory", where);
        return NULL;
    }
    s->arena = arena;
    NUCOREPCTXT_s txt = { .text = text, .size = size, .where = where, .arena = arena, .error = error };
    const Check c = { where, error };
    bool ok = NuCorePCTxtRead(&txt, &file_vocabulary, s);
    if (ok && s->version != 1) {
        ok = NuCorePCFail(error, "%s: expected sky 1", where);
    }
    ok = ok && (!s->background.present || check_background(s, &c)) && (!s->sun.present || check_sun(s, &c)) &&
         (!s->fog.present || check_fog(s, &c)) && (!s->bake.present || check_bake(s, &c)) &&
         check_drives(s, &c);
    if (!ok) {
        NuCorePCArenaDestroy(arena);
        return NULL;
    }
    return s;
}

void NuSkyPCFree(NUSKYPC_s *sky)
{
    if (sky) {
        NuCorePCArenaDestroy(sky->arena);
    }
}
