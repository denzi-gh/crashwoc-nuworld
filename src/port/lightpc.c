/* NAME_PC.LGT (docs/lgt-spec.md): the level's lights read into their own model, or built from the disc's .lgt. In mode
   retail they are written into retail's Lights[] in file order, so that GetLights gives what it gives with the disc's
   .lgt; mode pc evaluates the model itself (lightpc_eval.c). */
#include "port/lightpc.h"

#include <SDL3/SDL.h>
#include <fenv.h>
#include <math.h>
#include <stdarg.h>

#include "game/gametypes.h"
#include "platform/log.h"
#include "port/animpc_internal.h"
#include "port/game.h"
#include "port/nucorepc/nucorepc_txt.h"
#include "port/signals.h"
#include "port/skypc.h"
#include "vfs/vfs.h"

enum { RETAIL_LIGHTS = 256, RETAIL_GLOBAL = 4, RETAIL_LOCAL = 5, RETAIL_X2 = 6, RETAIL_X1 = 7 };
enum { MODE_RETAIL, MODE_PC };

/* The words of a light block, as bits of NwLightPC.given. */
enum { GIVEN_NAME = 1, GIVEN_TYPE = 2, GIVEN_POS = 4, GIVEN_RADIUS = 8, GIVEN_DIR = 16, GIVEN_COLOUR = 32,
       GIVEN_INTENSITY = 64, GIVEN_FALLOFF = 128, GIVEN_AIM = 256, GIVEN_CONE = 512, GIVEN_SHADOW = 1024,
       GIVEN_ANIMATE = 2048, GIVEN_SPEED = 4096, GIVEN_AMOUNT = 8192, GIVEN_KEY = 16384, GIVEN_SIGNAL = 32768 };
/* The words of phase 4 a light of any type may have in mode pc. */
#define GIVEN_LIVE (GIVEN_ANIMATE | GIVEN_SPEED | GIVEN_AMOUNT | GIVEN_KEY | GIVEN_SIGNAL)
/* The words of the level block. */
enum {
    LEVEL_SUN_SCALE = 1,
    LEVEL_WRAP = 2,
    LEVEL_RIM = 4,
    LEVEL_SPECULAR = 8,
    LEVEL_SMOOTHING = 16,
    LEVEL_POINTS = 32,
    LEVEL_SHADOWS = 64,
    LEVEL_SHADOW_DIR = 128,
    LEVEL_SHADOW_COLOUR = 256,
    LEVEL_SHADOW_SIZE = 512,
    LEVEL_SHADOW_RANGE = 1024,
    LEVEL_HDR = 2048,
    LEVEL_EXPOSURE = 4096,
    LEVEL_INDIRECT = 8192,
    LEVEL_BLOOM = 1u << 14,
    LEVEL_BLOOM_STRENGTH = 1u << 15,
    LEVEL_BLOOM_THRESHOLD = 1u << 16,
    LEVEL_BLOOM_KNEE = 1u << 17,
    LEVEL_AUTO_EXPOSURE = 1u << 18,
    LEVEL_EXPOSURE_KEY = 1u << 19,
    LEVEL_EXPOSURE_MIN = 1u << 20,
    LEVEL_EXPOSURE_MAX = 1u << 21,
    LEVEL_EXPOSURE_SPEED = 1u << 22
};

static struct {
    NUCOREPCARENA_s *arena;
    NwLightPC *lights;
    uint32_t count;
    int32_t version, mode;
    NwLightPCLevel level;
    uint32_t level_given, levels;
    int32_t level_line;
    bool loaded, file;
    const char *where; /* the file being read, for messages */
} lgt;

/* 0 follow the option, 1 force pc, -1 force retail: NUWORLD_LIGHTPC, read once. */
static SDL_AtomicInt option_pc;

static const char *const type_names[] = { "ambient", "directional", "point", "shade", "spot" };

static bool read_vec(NUCOREPCTXT_s *txt, struct nuvec_s *v)
{
    return NuCorePCTxtFloat(txt, &v->x) && NuCorePCTxtFloat(txt, &v->y) && NuCorePCTxtFloat(txt, &v->z);
}

static bool light_name(NUCOREPCTXT_s *txt, void *target)
{
    NwLightPC *l = target;
    l->given |= GIVEN_NAME;
    return NuCorePCTxtString(txt, &l->name);
}

static bool light_type(NUCOREPCTXT_s *txt, void *target)
{
    NwLightPC *l = target;
    l->given |= GIVEN_TYPE;
    return NuCorePCTxtChoice(txt, type_names, SDL_arraysize(type_names), &l->type);
}

static bool light_scope(NUCOREPCTXT_s *txt, void *target)
{
    static const char *const scopes[] = { "local", "global" };
    return NuCorePCTxtChoice(txt, scopes, SDL_arraysize(scopes), &((NwLightPC *)target)->global);
}

static bool light_pos(NUCOREPCTXT_s *txt, void *target)
{
    NwLightPC *l = target;
    l->given |= GIVEN_POS;
    return read_vec(txt, &l->pos);
}

static bool light_radius(NUCOREPCTXT_s *txt, void *target)
{
    NwLightPC *l = target;
    l->given |= GIVEN_RADIUS;
    return NuCorePCTxtFloat(txt, &l->radius);
}

static bool light_dir(NUCOREPCTXT_s *txt, void *target)
{
    NwLightPC *l = target;
    l->given |= GIVEN_DIR;
    return read_vec(txt, &l->dir);
}

static bool light_colour(NUCOREPCTXT_s *txt, void *target)
{
    NwLightPC *l = target;
    l->given |= GIVEN_COLOUR;
    return NuCorePCTxtFloat(txt, &l->colour[0]) && NuCorePCTxtFloat(txt, &l->colour[1]) &&
           NuCorePCTxtFloat(txt, &l->colour[2]);
}

static bool light_intensity(NUCOREPCTXT_s *txt, void *target)
{
    NwLightPC *l = target;
    l->given |= GIVEN_INTENSITY;
    return NuCorePCTxtFloat(txt, &l->intensity);
}

static bool light_falloff(NUCOREPCTXT_s *txt, void *target)
{
    static const char *const falloffs[] = { "smooth", "linear" };
    NwLightPC *l = target;
    l->given |= GIVEN_FALLOFF;
    return NuCorePCTxtChoice(txt, falloffs, SDL_arraysize(falloffs), &l->falloff);
}

static bool light_aim(NUCOREPCTXT_s *txt, void *target)
{
    NwLightPC *l = target;
    l->given |= GIVEN_AIM;
    return read_vec(txt, &l->aim);
}

static bool light_cone(NUCOREPCTXT_s *txt, void *target)
{
    NwLightPC *l = target;
    l->given |= GIVEN_CONE;
    return NuCorePCTxtFloat(txt, &l->cone[0]) && NuCorePCTxtFloat(txt, &l->cone[1]);
}

static bool light_shadow(NUCOREPCTXT_s *txt, void *target)
{
    static const char *const states[] = { "off", "on" };
    NwLightPC *l = target;
    l->given |= GIVEN_SHADOW;
    return NuCorePCTxtChoice(txt, states, SDL_arraysize(states), &l->shadow);
}

static bool light_animate(NUCOREPCTXT_s *txt, void *target)
{
    static const char *const kinds[] = { "steady", "flicker", "pulse", "strobe", "curve" };
    NwLightPC *l = target;
    l->given |= GIVEN_ANIMATE;
    return NuCorePCTxtChoice(txt, kinds, SDL_arraysize(kinds), &l->animate);
}

static bool light_speed(NUCOREPCTXT_s *txt, void *target)
{
    NwLightPC *l = target;
    l->given |= GIVEN_SPEED;
    return NuCorePCTxtFloat(txt, &l->speed);
}

static bool light_amount(NUCOREPCTXT_s *txt, void *target)
{
    NwLightPC *l = target;
    l->given |= GIVEN_AMOUNT;
    return NuCorePCTxtFloat(txt, &l->amount);
}

static bool light_key(NUCOREPCTXT_s *txt, void *target)
{
    NwLightPC *l = target;
    l->given |= GIVEN_KEY;
    float(*k)[2] = NUCOREPC_PUSH(txt, l->keys, l->nkeys);
    return k && NuCorePCTxtFloat(txt, &(*k)[0]) && NuCorePCTxtFloat(txt, &(*k)[1]);
}

static bool light_signal(NUCOREPCTXT_s *txt, NwLightPC *l, int32_t unless)
{
    if (l->given & GIVEN_SIGNAL) {
        return NuCorePCTxtFail(txt, "while and unless: one signal a light");
    }
    l->given |= GIVEN_SIGNAL;
    l->unless = unless;
    return NuCorePCTxtString(txt, &l->signal);
}

static bool light_while(NUCOREPCTXT_s *txt, void *target)
{
    return light_signal(txt, target, 0);
}

static bool light_unless(NUCOREPCTXT_s *txt, void *target)
{
    return light_signal(txt, target, 1);
}

#define LEVEL_FLOAT(word, field, bit) \
    static bool level_##word(NUCOREPCTXT_s *txt, void *target) \
    { \
        (void)target; \
        lgt.level_given |= bit; \
        return NuCorePCTxtFloat(txt, &lgt.level.field); \
    }
LEVEL_FLOAT(sun_scale, sun_scale, LEVEL_SUN_SCALE)
LEVEL_FLOAT(wrap, wrap, LEVEL_WRAP)
LEVEL_FLOAT(rim, rim, LEVEL_RIM)
LEVEL_FLOAT(specular, specular, LEVEL_SPECULAR)
LEVEL_FLOAT(smoothing, smoothing, LEVEL_SMOOTHING)
LEVEL_FLOAT(shadow_range, shadow_range, LEVEL_SHADOW_RANGE)
LEVEL_FLOAT(exposure, exposure, LEVEL_EXPOSURE)
LEVEL_FLOAT(bloom_strength, bloom_strength, LEVEL_BLOOM_STRENGTH)
LEVEL_FLOAT(bloom_threshold, bloom_threshold, LEVEL_BLOOM_THRESHOLD)
LEVEL_FLOAT(bloom_knee, bloom_knee, LEVEL_BLOOM_KNEE)
LEVEL_FLOAT(exposure_key, exposure_key, LEVEL_EXPOSURE_KEY)
LEVEL_FLOAT(exposure_min, exposure_min, LEVEL_EXPOSURE_MIN)
LEVEL_FLOAT(exposure_max, exposure_max, LEVEL_EXPOSURE_MAX)
LEVEL_FLOAT(exposure_speed, exposure_speed, LEVEL_EXPOSURE_SPEED)
#undef LEVEL_FLOAT

static bool level_hdr(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    static const char *const states[] = { "off", "on" };
    lgt.level_given |= LEVEL_HDR;
    return NuCorePCTxtChoice(txt, states, SDL_arraysize(states), &lgt.level.hdr);
}

static bool level_bloom(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    static const char *const states[] = {"off", "on"};
    lgt.level_given |= LEVEL_BLOOM;
    return NuCorePCTxtChoice(txt, states, SDL_arraysize(states), &lgt.level.bloom);
}
static bool level_auto_exposure(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    static const char *const states[] = {"off", "on"};
    lgt.level_given |= LEVEL_AUTO_EXPOSURE;
    return NuCorePCTxtChoice(txt, states, SDL_arraysize(states), &lgt.level.auto_exposure);
}

static bool level_indirect(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    static const char *const states[] = { "off", "on" };
    lgt.level_given |= LEVEL_INDIRECT;
    return NuCorePCTxtChoice(txt, states, SDL_arraysize(states), &lgt.level.indirect);
}

static bool level_shadows(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    static const char *const states[] = { "off", "on" };
    lgt.level_given |= LEVEL_SHADOWS;
    return NuCorePCTxtChoice(txt, states, SDL_arraysize(states), &lgt.level.shadows);
}

static bool level_shadow_dir(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    lgt.level_given |= LEVEL_SHADOW_DIR;
    return read_vec(txt, &lgt.level.shadow_dir);
}

static bool level_shadow_colour(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    lgt.level_given |= LEVEL_SHADOW_COLOUR;
    float *c = lgt.level.shadow_colour;
    return NuCorePCTxtFloat(txt, &c[0]) && NuCorePCTxtFloat(txt, &c[1]) && NuCorePCTxtFloat(txt, &c[2]);
}

static bool level_shadow_size(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    lgt.level_given |= LEVEL_SHADOW_SIZE;
    return NuCorePCTxtInt(txt, &lgt.level.shadow_size);
}

static bool level_points(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    lgt.level_given |= LEVEL_POINTS;
    return NuCorePCTxtInt(txt, &lgt.level.points);
}

static bool file_version(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    return NuCorePCTxtInt(txt, &lgt.version);
}

static bool file_mode(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    static const char *const modes[] = { "retail", "pc" };
    return NuCorePCTxtChoice(txt, modes, SDL_arraysize(modes), &lgt.mode);
}

static void *light_open(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    NwLightPC *l = NUCOREPC_PUSH(txt, lgt.lights, lgt.count);
    if (l) {
        l->intensity = 1.0f;
        l->line = txt->line;
        l->speed = 1.0f;
        l->amount = 0.5f;
        l->live = 1.0f;
    }
    return l;
}

static void *level_open(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    lgt.levels++;
    lgt.level_line = txt->line;
    return &lgt.level;
}

#define WORD(field) { .name = #field, .read = light_##field }
static const NUCOREPCWORD_s light_words[] = {
    WORD(name), WORD(type), WORD(scope), WORD(pos), WORD(radius), WORD(dir), WORD(colour), WORD(intensity),
    WORD(falloff), WORD(aim), WORD(cone), WORD(shadow), WORD(animate), WORD(speed), WORD(amount),
    { .name = "key", .read = light_key, .repeat = true }, WORD(while), WORD(unless),
};
#undef WORD
#define WORD(field) { .name = #field, .read = level_##field }
static const NUCOREPCWORD_s level_words[] = {
    WORD(sun_scale), WORD(wrap), WORD(rim), WORD(specular), WORD(smoothing), WORD(points),
    WORD(shadows), WORD(shadow_dir), WORD(shadow_colour), WORD(shadow_size), WORD(shadow_range),
    WORD(hdr), WORD(exposure), WORD(indirect), WORD(bloom), WORD(auto_exposure),
    WORD(bloom_strength), WORD(bloom_threshold), WORD(bloom_knee),
    WORD(exposure_key), WORD(exposure_min), WORD(exposure_max), WORD(exposure_speed),
};
#undef WORD
static const NUCOREPCVOCABULARY_s light_vocabulary = { light_words, SDL_arraysize(light_words) };
static const NUCOREPCVOCABULARY_s level_vocabulary = { level_words, SDL_arraysize(level_words) };
static const NUCOREPCWORD_s file_words[] = {
    { .name = "lgt", .read = file_version },
    { .name = "mode", .read = file_mode },
    { .name = "level", .open = level_open, .block = &level_vocabulary, .repeat = true },
    { .name = "light", .open = light_open, .block = &light_vocabulary, .repeat = true },
};
static const NUCOREPCVOCABULARY_s file_vocabulary = { file_words, SDL_arraysize(file_words) };

static bool finite_vec(const struct nuvec_s *v)
{
    return isfinite(v->x) && isfinite(v->y) && isfinite(v->z);
}

/* The words a light of this type and scope must have, and those it may have (docs/lgt-spec.md, paragraphs 3, 7). */
static void light_words_for(const NwLightPC *l, uint32_t *required, uint32_t *allowed)
{
    *required = GIVEN_NAME | GIVEN_TYPE;
    if (!l->global) {
        *required |= GIVEN_POS | GIVEN_RADIUS;
    }
    if (l->type == NW_LIGHTPC_DIRECTIONAL) {
        *required |= GIVEN_DIR;
    }
    if (l->type == NW_LIGHTPC_SPOT) {
        *required |= GIVEN_AIM | GIVEN_CONE;
    }
    if (l->type != NW_LIGHTPC_SHADE) {
        *required |= GIVEN_COLOUR;
    }
    *allowed = *required | (l->type != NW_LIGHTPC_SHADE ? GIVEN_INTENSITY : 0);
    if (lgt.version >= 2 && !l->global && l->type != NW_LIGHTPC_DIRECTIONAL) {
        *allowed |= GIVEN_FALLOFF;
    }
    if (l->type == NW_LIGHTPC_SPOT || (l->type == NW_LIGHTPC_POINT && !l->global)) {
        *allowed |= GIVEN_SHADOW;
    }
    if (lgt.mode == MODE_PC) {
        *allowed |= GIVEN_ANIMATE | GIVEN_SIGNAL;
        if (l->animate != NW_LIGHTPC_STEADY) {
            *allowed |= GIVEN_SPEED | GIVEN_AMOUNT;
        }
        if (l->animate == NW_LIGHTPC_CURVE) {
            *allowed = (*allowed & ~GIVEN_AMOUNT) | GIVEN_KEY;
            *required |= GIVEN_KEY;
        }
    }
}

/* The words in a mask of GIVEN_ bits, for messages: "pos, radius". */
static const char *given_words(uint32_t mask, char *out, size_t size)
{
    static const char *const names[] = { "name", "type", "pos", "radius", "dir", "colour", "intensity", "falloff",
                                         "aim", "cone", "shadow", "animate", "speed", "amount", "key",
                                         "while or unless" };
    out[0] = '\0';
    for (size_t i = 0; i < SDL_arraysize(names); i++) {
        if (mask & (1u << i)) {
            SDL_strlcat(out, out[0] ? ", " : "", size);
            SDL_strlcat(out, names[i], size);
        }
    }
    return out;
}

/* "FILE:LINE: light NAME: reason", the line of the light's block, as the text reader words its own errors. */
static bool light_fail(NUCOREPCERROR_s *error, const NwLightPC *l, const char *format, ...)
{
    char reason[NUCOREPC_ERROR_SIZE];
    va_list args;
    va_start(args, format);
    SDL_vsnprintf(reason, sizeof(reason), format, args);
    va_end(args);
    return NuCorePCFail(error, "%s:%d: light %s: %s", lgt.where, l->line, l->name ? l->name : "(no name)", reason);
}

static bool light_check(const NwLightPC *l, NUCOREPCERROR_s *error)
{
    uint32_t required, allowed;
    char words[80];
    if (!(l->given & GIVEN_NAME) || !l->name[0] || !(l->given & GIVEN_TYPE)) {
        return light_fail(error, l, "needs a name and a type");
    }
    const char *kind = type_names[l->type], *scope = l->global ? "global " : "";
    if (lgt.mode != MODE_PC && (l->type == NW_LIGHTPC_SPOT || (l->given & (GIVEN_LIVE | GIVEN_SHADOW)))) {
        return light_fail(error, l, "spot lights, shadow, animate, while and unless need mode pc");
    }
    if (l->global && l->type != NW_LIGHTPC_AMBIENT && l->type != NW_LIGHTPC_DIRECTIONAL) {
        return light_fail(error, l, "only ambient and directional lights can be global");
    }
    light_words_for(l, &required, &allowed);
    if ((l->given & required) != required) {
        return light_fail(error, l, "a %s%s light needs %s", scope, kind,
                          given_words(required & ~l->given, words, sizeof(words)));
    }
    if (l->given & ~allowed) {
        return light_fail(error, l, "a %s%s light cannot have %s", scope, kind,
                          given_words(l->given & ~allowed, words, sizeof(words)));
    }
    if (!finite_vec(&l->pos) || !isfinite(l->radius) || (!l->global && l->radius <= 0)) {
        return light_fail(error, l, "needs a finite position and a radius above 0");
    }
    /* Bounds far past any level, so that 1 / radius, the grid's cells and the shadows' planes stay numbers. */
    if (!l->global && (!(l->radius >= 1e-3f && l->radius <= 1e6f) || !(SDL_fabsf(l->pos.x) <= 1e6f) ||
                       !(SDL_fabsf(l->pos.y) <= 1e6f) || !(SDL_fabsf(l->pos.z) <= 1e6f))) {
        return light_fail(error, l, "radius goes from 0.001 to 1000000, and pos no further than 1000000 from 0");
    }
    if (l->given & GIVEN_DIR) {
        float length = SDL_sqrtf(l->dir.x * l->dir.x + l->dir.y * l->dir.y + l->dir.z * l->dir.z);
        if (!finite_vec(&l->dir) || !(SDL_fabsf(length - 1.0f) <= 1e-3f)) {
            return light_fail(error, l, "dir must have length 1");
        }
    }
    if (l->given & GIVEN_AIM) {
        float length = SDL_sqrtf(l->aim.x * l->aim.x + l->aim.y * l->aim.y + l->aim.z * l->aim.z);
        if (!finite_vec(&l->aim) || !(SDL_fabsf(length - 1.0f) <= 1e-3f)) {
            return light_fail(error, l, "aim must have length 1");
        }
    }
    if ((l->given & GIVEN_CONE) && !(l->cone[0] >= 0.0f && l->cone[0] <= l->cone[1] && l->cone[1] > 0.0f &&
                                     l->cone[1] <= 80.0f)) {
        return light_fail(error, l, "cone is two half angles in degrees, 0 <= inner <= outer, outer above 0 and up "
                          "to 80");
    }
    /* speed up to 1000: past it the animation's time leaves what a float (and the noise's whole steps) can hold. */
    if (!(l->speed > 0.0f && l->speed <= 1000.0f) || !(l->amount >= 0.0f && l->amount <= 1.0f)) {
        return light_fail(error, l, "speed above 0 and up to 1000, amount 0-1");
    }
    if (l->animate == NW_LIGHTPC_CURVE) {
        if (l->nkeys < 2 || l->keys[0][0] != 0.0f) {
            return light_fail(error, l, "a curve needs 2 keys or more, the first at time 0");
        }
        for (uint32_t k = 0; k < l->nkeys; k++) {
            if (!(l->keys[k][1] >= 0.0f && isfinite(l->keys[k][1])) ||
                (k > 0 && !(l->keys[k][0] > l->keys[k - 1][0] && isfinite(l->keys[k][0])))) {
                return light_fail(error, l, "key %u: times rise, values are finite and 0 or more", k + 1);
            }
        }
    }
    if ((l->given & GIVEN_SIGNAL) && !l->signal[0]) {
        return light_fail(error, l, "while and unless need a signal's name");
    }
    if (lgt.mode == MODE_PC) {
        for (int k = 0; k < 3; k++) {
            if (!(l->colour[k] >= 0.0f && isfinite(l->colour[k]))) {
                return light_fail(error, l, "colour values are finite and 0 or more");
            }
        }
        if (!(l->intensity >= 0.0f && isfinite(l->intensity))) {
            return light_fail(error, l, "intensity is finite and 0 or more");
        }
        /* A ceiling far past any light, so that colour x intensity x a falloff stays a number. Not a test of the
           product: the game's floats round towards zero, and a product past a float is there the largest float. */
        if (l->colour[0] > 1e6f || l->colour[1] > 1e6f || l->colour[2] > 1e6f || l->intensity > 1e6f) {
            return light_fail(error, l, "colour values and intensity go up to 1000000");
        }
        return true;
    }
    for (int k = 0; k < 3; k++) {
        if (!(l->colour[k] >= 0.0f && l->colour[k] <= 1.0f)) {
            return light_fail(error, l, "colour values go from 0 to 1 in mode retail");
        }
    }
    if (l->intensity != 1.0f && l->intensity != 2.0f) {
        return light_fail(error, l, "intensity is 1 or 2 in mode retail");
    }
    return true;
}

/* The level block: its ranges, and the defaults of the words it leaves out (docs/lgt-spec.md, paragraph 7). */
static bool level_check(NUCOREPCERROR_s *error)
{
    NwLightPCLevel *v = &lgt.level;
    if (lgt.levels > 1) {
        return NuCorePCFail(error, "%s:%d: a second level block", lgt.where, lgt.level_line);
    }
    if (lgt.levels && lgt.version < 2) {
        return NuCorePCFail(error, "%s:%d: the level block needs lgt 2", lgt.where, lgt.level_line);
    }
    if (((lgt.level_given & LEVEL_SUN_SCALE) && !(v->sun_scale >= 0.0f && isfinite(v->sun_scale))) ||
        ((lgt.level_given & LEVEL_WRAP) && !(v->wrap >= 0.0f && v->wrap <= 1.0f)) ||
        ((lgt.level_given & LEVEL_RIM) && !(v->rim >= 0.0f && v->rim <= 2.0f)) ||
        ((lgt.level_given & LEVEL_SPECULAR) && !(v->specular >= 0.0f && v->specular <= 1.0f)) ||
        ((lgt.level_given & LEVEL_SMOOTHING) && !(v->smoothing >= 0.0f && isfinite(v->smoothing))) ||
        ((lgt.level_given & LEVEL_POINTS) && !(v->points >= 0 && v->points <= 8))) {
        return NuCorePCFail(error, "%s:%d: level: sun_scale 0 or more, wrap 0-1, rim 0-2, specular 0-1, smoothing 0 "
                            "or more, points 0-8", lgt.where, lgt.level_line);
    }
    const float *sc = v->shadow_colour;
    float len = SDL_sqrtf(v->shadow_dir.x * v->shadow_dir.x + v->shadow_dir.y * v->shadow_dir.y +
                          v->shadow_dir.z * v->shadow_dir.z);
    if (((lgt.level_given & LEVEL_SHADOW_DIR) && !(SDL_fabsf(len - 1.0f) <= 1e-3f)) ||
        ((lgt.level_given & LEVEL_SHADOW_COLOUR) &&
         !(sc[0] >= 0.0f && sc[0] <= 1.0f && sc[1] >= 0.0f && sc[1] <= 1.0f && sc[2] >= 0.0f && sc[2] <= 1.0f)) ||
        ((lgt.level_given & LEVEL_SHADOW_SIZE) &&
         v->shadow_size != 1024 && v->shadow_size != 2048 && v->shadow_size != 4096) ||
        ((lgt.level_given & LEVEL_SHADOW_RANGE) && !(v->shadow_range > 0.0f && isfinite(v->shadow_range)))) {
        return NuCorePCFail(error, "%s:%d: level: shadow_dir of length 1, shadow_colour 0-1, shadow_size 1024, 2048 or "
                            "4096, shadow_range above 0", lgt.where, lgt.level_line);
    }
    if ((lgt.level_given & LEVEL_EXPOSURE) && !(v->exposure >= -8.0f && v->exposure <= 8.0f)) {
        return NuCorePCFail(error, "%s:%d: level: exposure is in stops, -8 to 8", lgt.where, lgt.level_line);
    }
    if (((lgt.level_given & LEVEL_BLOOM_STRENGTH) && !(v->bloom_strength >= 0 && v->bloom_strength <= 1)) ||
        ((lgt.level_given & LEVEL_BLOOM_THRESHOLD) &&
         !(v->bloom_threshold >= 0.01f && v->bloom_threshold <= 64)) ||
        ((lgt.level_given & LEVEL_BLOOM_KNEE) && !(v->bloom_knee >= 0 && v->bloom_knee <= 1)) ||
        ((lgt.level_given & LEVEL_EXPOSURE_KEY) && !(v->exposure_key >= 0.01f && v->exposure_key <= 1)) ||
        ((lgt.level_given & LEVEL_EXPOSURE_MIN) && !(v->exposure_min >= -8 && v->exposure_min <= 8)) ||
        ((lgt.level_given & LEVEL_EXPOSURE_MAX) && !(v->exposure_max >= -8 && v->exposure_max <= 8)) ||
        ((lgt.level_given & LEVEL_EXPOSURE_SPEED) &&
         !(v->exposure_speed >= 0.01f && v->exposure_speed <= 20))) {
        return NuCorePCFail(error, "%s:%d: level: invalid bloom/exposure range", lgt.where, lgt.level_line);
    }
    float minimum =
        lgt.level_given & LEVEL_EXPOSURE_MIN ? v->exposure_min : (lgt.mode == MODE_PC ? -4.0f : -1.0f);
    float maximum =
        lgt.level_given & LEVEL_EXPOSURE_MAX ? v->exposure_max : (lgt.mode == MODE_PC ? 4.0f : 1.0f);
    if (minimum > maximum)
        return NuCorePCFail(error, "%s:%d: exposure_min exceeds exposure_max", lgt.where, lgt.level_line);
    return true;
}

/* The defaults of the level block's words the file left out. sun_scale: 1 in a mode pc file; elsewhere retail's sum
   of the global light over its three slots, whole for each slot a local light holds, 0.33 for an empty one. */
static void level_defaults(void)
{
    NwLightPCLevel *v = &lgt.level;
    if (!(lgt.level_given & LEVEL_SUN_SCALE)) {
        int local = 0;
        for (uint32_t i = 0; i < lgt.count; i++) {
            const NwLightPC *l = &lgt.lights[i];
            local += !l->global && (l->type == NW_LIGHTPC_DIRECTIONAL || l->type == NW_LIGHTPC_POINT);
        }
        int held = SDL_min(local, 3);
        v->sun_scale = lgt.mode == MODE_PC ? 1.0f : (float)held + 0.33f * (float)(3 - held);
    }
    if (!(lgt.level_given & LEVEL_WRAP)) {
        v->wrap = 0.35f;
    }
    if (!(lgt.level_given & LEVEL_RIM)) {
        v->rim = 0.25f;
    }
    if (!(lgt.level_given & LEVEL_SPECULAR)) {
        v->specular = 0.0f;
    }
    if (!(lgt.level_given & LEVEL_SMOOTHING)) {
        v->smoothing = 0.15f;
    }
    if (!(lgt.level_given & LEVEL_POINTS)) {
        v->points = 8;
    }
    v->chosen = (lgt.level_given & LEVEL_POINTS) != 0;
    /* Shadows follow the sun; a level without one has none unless the file gives their direction. */
    const NwLightPC *sun = NULL;
    for (uint32_t i = 0; i < lgt.count && !sun; i++) {
        sun = lgt.lights[i].global && lgt.lights[i].type == NW_LIGHTPC_DIRECTIONAL ? &lgt.lights[i] : NULL;
    }
    if (!(lgt.level_given & LEVEL_SHADOW_DIR)) {
        v->shadow_dir = sun ? sun->dir : (struct nuvec_s){ 0.0f, 1.0f, 0.0f };
    }
    if (!(lgt.level_given & LEVEL_SHADOWS)) {
        v->shadows = sun || (lgt.level_given & LEVEL_SHADOW_DIR) ? 1 : 0;
    }
    if (!(lgt.level_given & LEVEL_SHADOW_COLOUR)) {
        v->shadow_colour[0] = v->shadow_colour[1] = 0.6f;
        v->shadow_colour[2] = 0.68f;
    }
    if (!(lgt.level_given & LEVEL_SHADOW_SIZE)) {
        v->shadow_size = 2048;
    }
    if (!(lgt.level_given & LEVEL_SHADOW_RANGE)) {
        v->shadow_range = 30.0f;
    }
    /* Phase 5: a mode pc file is new content, with linear light and its volume; a converted level has them only with
       the player's options (nw_lightpc_hdr, nw_lightpc_indirect). */
    if (!(lgt.level_given & LEVEL_HDR)) {
        v->hdr = lgt.mode == MODE_PC;
    }
    if (!(lgt.level_given & LEVEL_EXPOSURE)) {
        v->exposure = 0.0f;
    }
    if (!(lgt.level_given & LEVEL_INDIRECT)) {
        v->indirect = 1;
    }
    if (!(lgt.level_given & LEVEL_BLOOM_STRENGTH)) v->bloom_strength=0.08f;
    if (!(lgt.level_given & LEVEL_BLOOM_THRESHOLD)) v->bloom_threshold=1.0f;
    if (!(lgt.level_given & LEVEL_BLOOM_KNEE)) v->bloom_knee=0.5f;
    if (!(lgt.level_given & LEVEL_EXPOSURE_KEY)) v->exposure_key=0.18f;
    if (!(lgt.level_given & LEVEL_EXPOSURE_MIN)) v->exposure_min=lgt.mode==MODE_PC ? -4.0f : -1.0f;
    if (!(lgt.level_given & LEVEL_EXPOSURE_MAX)) v->exposure_max=lgt.mode==MODE_PC ? 4.0f : 1.0f;
    if (!(lgt.level_given & LEVEL_EXPOSURE_SPEED)) v->exposure_speed=1.5f;

}

static bool lights_check(NUCOREPCERROR_s *error)
{
    if (lgt.version != 1 && lgt.version != 2) {
        return NuCorePCFail(error, "%s: expected lgt 1 or lgt 2", lgt.where);
    }
    if (lgt.mode == MODE_PC && lgt.version < 2) {
        return NuCorePCFail(error, "%s: mode pc needs lgt 2", lgt.where);
    }
    if (lgt.mode == MODE_RETAIL && lgt.count > RETAIL_LIGHTS) {
        return NuCorePCFail(error, "%s: %u lights, mode retail holds %d", lgt.where, lgt.count, RETAIL_LIGHTS);
    }
    if (!level_check(error)) {
        return false;
    }
    int globals[2] = { 0, 0 };
    for (uint32_t i = 0; i < lgt.count; i++) {
        const NwLightPC *l = &lgt.lights[i];
        if (!light_check(l, error)) {
            return false;
        }
        for (uint32_t j = 0; j < i; j++) {
            if (!SDL_strcmp(l->name, lgt.lights[j].name)) {
                return light_fail(error, l, "the name is taken by the light at line %d", lgt.lights[j].line);
            }
        }
        if (l->global && ++globals[l->type] > 1) {
            return light_fail(error, l, "a second global %s light", type_names[l->type]);
        }
    }
    level_defaults();
    return true;
}

static uint32_t generation;
uint32_t nw_lightpc_generation(void) { return generation; }

static NwLightPCSunHold sun_hold;
static bool sun_held;
static char stem[NW_VFS_PATH_MAX];

void nw_lightpc_reset(void)
{
    generation++;
    NuCorePCArenaDestroy(lgt.arena);
    SDL_zero(lgt);
    sun_held = false;
    nw_lightpc_eval_reset();
}

const char *nw_lightpc_stem(void)
{
    return stem;
}

void nw_lightpc_sun_hold(const NwLightPCSunHold *hold)
{
    sun_held = hold != NULL;
    if (hold) {
        sun_hold = *hold;
    }
}

static const NwLightPC *global_sun(void)
{
    for (uint32_t i = 0; i < lgt.count; i++) {
        if (lgt.lights[i].global && lgt.lights[i].type == NW_LIGHTPC_DIRECTIONAL) {
            return &lgt.lights[i];
        }
    }
    return NULL;
}

const NwLightPC *nw_lightpc_global_sun(const char *name)
{
    const NwLightPC *l = global_sun();
    return l && l->name && name && !SDL_strcmp(l->name, name) ? l : NULL;
}

void nw_lightpc_sun(NwLightPCSun *out)
{
    const NwLightPC *l = global_sun();
    SDL_zerop(out);
    out->dir = (struct nuvec_s){ 0.0f, 1.0f, 0.0f };
    out->shadow_dir = lgt.level.shadow_dir;
    if (!l) {
        return;
    }
    out->present = out->lit = true;
    out->dir = l->dir;
    for (int k = 0; k < 3; k++) {
        out->colour[k] = l->colour[k] * l->intensity * l->live;
    }
    if (sun_held) {
        out->lit = sun_hold.lit;
        if (sun_hold.has_dir) {
            out->dir = sun_hold.dir;
        }
        for (int k = 0; k < 3; k++) {
            out->colour[k] = out->lit ? out->colour[k] * sun_hold.strength * sun_hold.tint[k] : 0.0f;
        }
        if (!(lgt.level_given & LEVEL_SHADOW_DIR)) {
            out->shadow_dir = out->dir; /* the file's own shadow_dir stays its author's word */
        }
    }
    for (int k = 0; k < 3; k++) {
        out->colour[k] *= lgt.level.sun_scale;
    }
}

bool nw_lightpc_loaded(void)
{
    return lgt.loaded;
}

bool nw_lightpc_from_file(void)
{
    return lgt.loaded && lgt.file;
}

bool nw_lightpc_file_pc(void)
{
    return lgt.loaded && lgt.mode == MODE_PC;
}

const NwLightPC *nw_lightpc_lights(uint32_t *count)
{
    *count = lgt.count;
    return lgt.lights;
}

const NwLightPCLevel *nw_lightpc_level(void)
{
    return &lgt.level;
}

void nw_lightpc_animate(void)
{
    static uint64_t done = UINT64_MAX;
    uint64_t edges = nw_game_step_edges(); /* one moment for the whole frame */
    if (edges == done) {
        return;
    }
    done = edges;
    nw_skypc_frame(); /* the level's sky profile may hold the sun this frame (docs/formats/sky.md) */
    /* In floats, as game code takes no doubles to the host's maths: the edges wrap every 2^20, under five hours at
       60 Hz, where a float still tells milliseconds apart. */
    float seconds = (float)(int32_t)(edges & 0xfffffu) * (float)nw_game_tick_seconds();
    for (uint32_t i = 0; i < lgt.count; i++) {
        NwLightPC *l = &lgt.lights[i];
        if (l->signal && !l->signal_value) {
            l->signal_value = nw_signal_find(l->signal); /* never made here: its owner binds it */
        }
        l->live = nw_lightpc_live(l, (int)i, seconds);
    }
}

/* NUWORLD_LIGHTPC: off ignores NAME_PC.LGT; pc and retail force the mode over the player's option. */
static const char *lightpc_setting(void)
{
    return SDL_getenv("NUWORLD_LIGHTPC");
}

void nw_lightpc_set_option(bool pc)
{
    SDL_SetAtomicInt(&option_pc, pc);
}

static SDL_AtomicInt option_shadows = { 2 };

void nw_lightpc_set_shadows(int quality)
{
    SDL_SetAtomicInt(&option_shadows, SDL_clamp(quality, 0, 2));
}

int nw_lightpc_shadow_quality(void)
{
    const char *env = SDL_getenv("NUWORLD_PCSHADOW");
    return env && !SDL_strcmp(env, "off") ? 0 : SDL_GetAtomicInt(&option_shadows);
}

static SDL_AtomicInt option_hdr, option_indirect, option_bloom, option_auto_exposure;
void nw_lightpc_set_bloom(bool on) { SDL_SetAtomicInt(&option_bloom, on); }
void nw_lightpc_set_auto_exposure(bool on) { SDL_SetAtomicInt(&option_auto_exposure, on); }

void nw_lightpc_set_hdr(bool on) { SDL_SetAtomicInt(&option_hdr, on); }

void nw_lightpc_set_indirect(bool on)
{
    SDL_SetAtomicInt(&option_indirect, on);
}

/* An environment switch: 1 on, 0 off, -1 not set. */
static int env_switch(const char *name)
{
    const char *env = SDL_getenv(name);
    return !env ? -1 : !SDL_strcmp(env, "on") ? 1 : !SDL_strcmp(env, "off") ? 0 : -1;
}

bool nw_lightpc_hdr(void)
{
    if (!nw_lightpc_pc()) {
        return false;
    }
    int env = env_switch("NUWORLD_PCHDR");
    if (env >= 0) {
        return env;
    }
    if (lgt.level_given & LEVEL_HDR) {
        return lgt.level.hdr;
    }
    return lgt.level.hdr || SDL_GetAtomicInt(&option_hdr);
}

bool nw_lightpc_bloom(void)
{
    if (!nw_lightpc_hdr())
        return false;
    int env = env_switch("NUWORLD_PCBLOOM");
    if (env >= 0)
        return env;
    return lgt.level_given & LEVEL_BLOOM ? lgt.level.bloom : SDL_GetAtomicInt(&option_bloom) != 0;
}
bool nw_lightpc_auto_exposure(void)
{
    if (!nw_lightpc_hdr())
        return false;
    int env = env_switch("NUWORLD_PCAUTOEXPOSURE");
    if (env >= 0)
        return env;
    return lgt.level_given & LEVEL_AUTO_EXPOSURE ? lgt.level.auto_exposure
                                                 : SDL_GetAtomicInt(&option_auto_exposure) != 0;
}

int nw_lightpc_indirect(void)
{
    if (!nw_lightpc_pc()) {
        return 0;
    }
    int env = env_switch("NUWORLD_PCINDIRECT");
    if (env >= 0) {
        return env ? 2 : 0;
    }
    if (!lgt.level.indirect) {
        return 0;
    }
    return SDL_GetAtomicInt(&option_indirect) ? 2 : 1;
}

bool nw_lightpc_pc(void)
{
    if (!lgt.loaded) {
        return false;
    }
    if (lgt.mode == MODE_PC) {
        return true;
    }
    const char *setting = lightpc_setting();
    if (setting && !SDL_strcmp(setting, "pc")) {
        return true;
    }
    if (setting && (!SDL_strcmp(setting, "retail") || !SDL_strcmp(setting, "off"))) {
        return false;
    }
    return SDL_GetAtomicInt(&option_pc) != 0;
}

bool nw_lightpc_load(const char *level)
{
    nw_lightpc_reset();
    SDL_strlcpy(stem, level ? level : "", sizeof(stem));
    const char *setting = lightpc_setting();
    char file[NW_VFS_PATH_MAX];
    if (!level || (setting && !SDL_strcmp(setting, "off")) ||
        SDL_snprintf(file, sizeof(file), "%s_pc.lgt", level) >= (int)sizeof(file)) {
        return false;
    }
    size_t size;
    char *bytes = nw_animpc_read(file, &size);
    if (!bytes) {
        return false;
    }
    NUCOREPCERROR_s error = {0};
    lgt.arena = NuCorePCArenaCreate();
    lgt.where = file;
    NUCOREPCTXT_s txt = { .text = bytes, .size = size, .where = file, .arena = lgt.arena, .error = &error };
    bool ok = lgt.arena && NuCorePCTxtRead(&txt, &file_vocabulary, NULL) && lights_check(&error);
    SDL_free(bytes);
    if (!ok) {
        nw_log_warn(NW_LOG_LOAD, "lightpc: %s; the disc's .lgt applies", error.text[0] ? error.text : "out of memory");
        nw_lightpc_reset();
        return false;
    }
    lgt.where = NULL;
    lgt.loaded = lgt.file = true;
    nw_log_info(NW_LOG_LOAD, "lightpc: %s loaded %u lights (lgt %d, mode %s)", file, lgt.count, lgt.version,
                lgt.mode == MODE_PC ? "pc" : "retail");
    return true;
}

bool nw_lightpc_from_retail(const struct lights_s *lights, int count)
{
    nw_lightpc_reset();
    lgt.arena = NuCorePCArenaCreate();
    lgt.lights = lgt.arena && count > 0 ? NuCorePCArenaAlloc(lgt.arena, (size_t)count, sizeof(*lgt.lights)) : NULL;
    if (!lgt.arena || (count > 0 && !lgt.lights)) {
        nw_lightpc_reset();
        return false;
    }
    lgt.version = 1;
    lgt.mode = MODE_RETAIL;
    /* The colours as the converter writes them and the text reader reads them back: to the nearest float. The game
       thread rounds towards zero, as the PS2 does, where r / 255 can land a step lower. */
    int rounding = fegetround();
    fesetround(FE_TONEAREST);
    for (int i = 0; i < count; i++) {
        const struct lights_s *r = &lights[i];
        NwLightPC *l = &lgt.lights[lgt.count];
        if (r->type < 0 || r->type > 3) {
            continue;
        }
        l->type = r->type;
        l->global = r->globalflag == RETAIL_GLOBAL;
        l->falloff = NW_LIGHTPC_SMOOTH;
        l->pos = r->pos;
        l->radius = r->radius;
        l->dir = r->direction;
        l->colour[0] = r->r / 255.0f;
        l->colour[1] = r->g / 255.0f;
        l->colour[2] = r->b / 255.0f;
        l->intensity = r->brightness == RETAIL_X2 ? 2.0f : 1.0f;
        l->given = GIVEN_NAME | GIVEN_TYPE | (l->type == NW_LIGHTPC_DIRECTIONAL ? GIVEN_DIR : 0) |
                   (l->global ? 0 : GIVEN_POS | GIVEN_RADIUS) |
                   (l->type != NW_LIGHTPC_SHADE ? GIVEN_COLOUR | GIVEN_INTENSITY : 0);
        /* Retail's global point lights (none on the disc) light like its global directional ones. */
        if (l->global && l->type == NW_LIGHTPC_POINT) {
            l->type = NW_LIGHTPC_DIRECTIONAL;
            l->given |= GIVEN_DIR;
        }
        l->name = "";
        l->speed = 1.0f;
        l->live = 1.0f;
        lgt.count++;
    }
    fesetround(rounding);
    level_defaults();
    lgt.loaded = true;
    return true;
}

/* A byte of retail's colour: the file's 0-1 times 255, to the nearest (the game thread rounds towards zero, and
   k/255 times 255 can land a hair under k). */
static u8 retail_byte(float c)
{
    return (u8)(int)(SDL_clamp(c, 0.0f, 1.0f) * 255.0f + 0.5f);
}

int nw_lightpc_fill_retail(struct lights_s *lights, int32_t counts[3])
{
    static const struct nuvec_s zero = { 0.0f, 0.0f, 0.0f };
    counts[0] = counts[1] = counts[2] = 0;
    uint32_t count = SDL_min(lgt.count, (uint32_t)RETAIL_LIGHTS);
    for (uint32_t i = 0; i < count; i++) {
        const NwLightPC *l = &lgt.lights[i];
        struct lights_s *r = &lights[i];
        r->type = l->type == NW_LIGHTPC_SPOT ? NW_LIGHTPC_POINT : l->type; /* retail has no cones */
        r->pos = l->global ? zero : l->pos;
        r->radius = l->global ? 0.0f : l->radius;
        r->direction = (l->given & GIVEN_DIR) ? l->dir : zero;
        r->globalflag = l->global ? RETAIL_GLOBAL : RETAIL_LOCAL;
        bool lit = l->type != NW_LIGHTPC_SHADE;
        r->r = lit ? retail_byte(l->colour[0]) : 0;
        r->g = lit ? retail_byte(l->colour[1]) : 0;
        r->b = lit ? retail_byte(l->colour[2]) : 0;
        r->brightness = lit && l->intensity == 2.0f ? RETAIL_X2 : RETAIL_X1;
        /* The editor's own copies (edlight.c): the colour as floats and the handle the radius is dragged by. */
        r->colour.r = r->r / 255.0f;
        r->colour.g = r->g / 255.0f;
        r->colour.b = r->b / 255.0f;
        r->radius_pos = r->pos;
        if (l->given & GIVEN_DIR) {
            r->radius_pos.x -= l->dir.x * r->radius;
            r->radius_pos.y -= l->dir.y * r->radius;
            r->radius_pos.z -= l->dir.z * r->radius;
        } else {
            r->radius_pos.z += r->radius;
        }
        if (r->type <= NW_LIGHTPC_POINT) {
            counts[r->type]++;
        }
    }
    return (int)count;
}
