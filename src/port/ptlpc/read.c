/* PTL 22 text (docs/formats/ptl.md): the vocabulary, and the checks that do not depend on the mode. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "port/nucorepc/nucorepc_txt.h"
#include "port/ptlpc/ptlpc.h"

#define GIVEN(w) (1ull << (w))

/* The words of an emitter block. */
enum { E_NAME, E_EFFECT, E_POS, E_AIM, E_ORIENT, E_DELAY, E_SWITCH, E_BOUNCE, E_GROUP };

static const char *const space_names[] = { "world", "local" };
static const char *const flip_start_names[] = { "first", "random" };
static const char *const shape_names[] = { "box", "radial", "rotor", "ellipsoid", "bounce_floor", "bounce_wall" };
static const char *const blend_names[] = { "add", "alpha", "subtract", "opaque" };
static const char *const onoff_names[] = { "off", "on" };
static const char *const write_names[] = { "off", "on", "cutout" };
static const char *const filter_names[] = { "linear", "nearest" };
static const char *const sound_names[] = { "start", "stop", "particle", "repeat" };
static const char *const curve_names[] = { "colour", "alpha", "width", "height", "angle", "sphere_radius",
                                           "colour_var" };

typedef struct Reader {
    NwPtlPCFile *file;
    const char *where;
} Reader;

static bool floats(NUCOREPCTXT_s *txt, float *out, int n)
{
    for (int i = 0; i < n; i++) {
        if (!NuCorePCTxtFloat(txt, &out[i])) {
            return false;
        }
    }
    return true;
}

static bool doubles(NUCOREPCTXT_s *txt, double *out, int n)
{
    for (int i = 0; i < n; i++) {
        if (!NuCorePCTxtDouble(txt, &out[i])) {
            return false;
        }
    }
    return true;
}

/* An effect's words: each marks itself given and reads its values. */
#define EFFECT_WORD(word, bit, body) \
    static bool effect_##word(NUCOREPCTXT_s *txt, void *target) \
    { \
        NwPtlPCEffect *e = target; \
        e->given |= GIVEN(bit); \
        body \
    }
EFFECT_WORD(name, NW_PTLPC_W_NAME, return NuCorePCTxtString(txt, &e->name);)
EFFECT_WORD(life, NW_PTLPC_W_LIFE, return NuCorePCTxtFloat(txt, &e->life);)
EFFECT_WORD(rate, NW_PTLPC_W_RATE, return NuCorePCTxtFloat(txt, &e->rate);)
EFFECT_WORD(cycle, NW_PTLPC_W_CYCLE,
            if (!floats(txt, e->cycle, 2)) return false;
            e->cycle_values = 2;
            if (NuCorePCTxtMore(txt)) {
                e->cycle_values = 4;
                return floats(txt, e->cycle + 2, 2);
            }
            return true;)
EFFECT_WORD(max, NW_PTLPC_W_MAX, return NuCorePCTxtInt(txt, &e->max);)
EFFECT_WORD(emit_range, NW_PTLPC_W_EMIT_RANGE, return floats(txt, e->emit_range, 2);)
EFFECT_WORD(draw_range, NW_PTLPC_W_DRAW_RANGE, return NuCorePCTxtFloat(txt, &e->draw_range);)
EFFECT_WORD(shape, NW_PTLPC_W_SHAPE, return NuCorePCTxtChoice(txt, shape_names, 6, &e->shape);)
EFFECT_WORD(start, NW_PTLPC_W_START, return doubles(txt, e->start, 6);)
EFFECT_WORD(velocity, NW_PTLPC_W_VELOCITY, return doubles(txt, e->velocity, 6);)
EFFECT_WORD(push, NW_PTLPC_W_PUSH, return NuCorePCTxtFloat(txt, &e->push);)
EFFECT_WORD(gravity, NW_PTLPC_W_GRAVITY, return NuCorePCTxtFloat(txt, &e->gravity);)
EFFECT_WORD(radius, NW_PTLPC_W_RADIUS, return NuCorePCTxtFloat(txt, &e->radius);)
EFFECT_WORD(tilt, NW_PTLPC_W_TILT, return NuCorePCTxtDouble(txt, &e->tilt);)
EFFECT_WORD(turn, NW_PTLPC_W_TURN, return NuCorePCTxtDouble(txt, &e->turn);)
EFFECT_WORD(tilt_spread, NW_PTLPC_W_TILT_SPREAD, return doubles(txt, e->tilt_spread, 2);)
EFFECT_WORD(turn_spread, NW_PTLPC_W_TURN_SPREAD, return doubles(txt, e->turn_spread, 2);)
EFFECT_WORD(tilt_step, NW_PTLPC_W_TILT_STEP, return NuCorePCTxtDouble(txt, &e->tilt_step);)
EFFECT_WORD(turn_step, NW_PTLPC_W_TURN_STEP, return NuCorePCTxtDouble(txt, &e->turn_step);)
EFFECT_WORD(speed, NW_PTLPC_W_SPEED, return doubles(txt, e->speed, 2);)
EFFECT_WORD(axes, NW_PTLPC_W_AXES, return floats(txt, e->axes, 3);)
/* texture particle: the game's particle page; texture "fire.png" (mode pc): an image of the effect's own */
EFFECT_WORD(texture, NW_PTLPC_W_TEXTURE,
            const char *word;
            if (!NuCorePCTxtString(txt, &word)) return false;
            e->texture = strcmp(word, "particle") != 0;
            e->texture_path = e->texture ? word : NULL;
            return true;)
EFFECT_WORD(rect, NW_PTLPC_W_RECT, return floats(txt, e->rect, 4);)
EFFECT_WORD(blend, NW_PTLPC_W_BLEND, return NuCorePCTxtChoice(txt, blend_names, 4, &e->blend);)
EFFECT_WORD(depth_test, NW_PTLPC_W_DEPTH_TEST, return NuCorePCTxtChoice(txt, onoff_names, 2, &e->depth_test);)
EFFECT_WORD(depth_write, NW_PTLPC_W_DEPTH_WRITE, return NuCorePCTxtChoice(txt, write_names, 3, &e->depth_write);)
EFFECT_WORD(filter, NW_PTLPC_W_FILTER, return NuCorePCTxtChoice(txt, filter_names, 2, &e->filter);)
EFFECT_WORD(wobble_x, NW_PTLPC_W_WOBBLE_X, return NuCorePCTxtFloat(txt, &e->wobble_freq[0]) &&
                                         NuCorePCTxtDouble(txt, &e->wobble_amp[0]);)
EFFECT_WORD(wobble_y, NW_PTLPC_W_WOBBLE_Y, return NuCorePCTxtFloat(txt, &e->wobble_freq[1]) &&
                                         NuCorePCTxtDouble(txt, &e->wobble_amp[1]);)
EFFECT_WORD(spheres, NW_PTLPC_W_SPHERES, return NuCorePCTxtInt(txt, &e->spheres);)
EFFECT_WORD(space, NW_PTLPC_W_SPACE, return NuCorePCTxtChoice(txt, space_names, 2, &e->space);)
EFFECT_WORD(curve_samples, NW_PTLPC_W_CURVE_SAMPLES, return NuCorePCTxtInt(txt, &e->curve_samples);)
EFFECT_WORD(flipbook, NW_PTLPC_W_FLIPBOOK,
            if (!NuCorePCTxtInt(txt, &e->flipbook[0]) || !NuCorePCTxtInt(txt, &e->flipbook[1])) return false;
            e->flipbook[2] = e->flipbook[0] * e->flipbook[1];
            return !NuCorePCTxtMore(txt) || NuCorePCTxtInt(txt, &e->flipbook[2]);)
EFFECT_WORD(flipbook_rate, NW_PTLPC_W_FLIPBOOK_RATE, return NuCorePCTxtFloat(txt, &e->flipbook_rate);)
EFFECT_WORD(flipbook_start, NW_PTLPC_W_FLIPBOOK_START,
            return NuCorePCTxtChoice(txt, flip_start_names, 2, &e->flipbook_start);)
EFFECT_WORD(life_var, NW_PTLPC_W_LIFE_VAR, return floats(txt, e->life_var, 2);)
EFFECT_WORD(order, NW_PTLPC_W_ORDER, return NuCorePCTxtInt(txt, &e->order);)
EFFECT_WORD(soft, NW_PTLPC_W_SOFT, return NuCorePCTxtFloat(txt, &e->soft);)
EFFECT_WORD(lit, NW_PTLPC_W_LIT, return NuCorePCTxtFloat(txt, &e->lit);)
EFFECT_WORD(trail, NW_PTLPC_W_TRAIL,
            return NuCorePCTxtInt(txt, &e->trail_count) && NuCorePCTxtFloat(txt, &e->trail_time);)
EFFECT_WORD(repeat, NW_PTLPC_W_REPEAT, return floats(txt, e->repeat, 3);)
/* on_death NAME [count] */
EFFECT_WORD(on_death, NW_PTLPC_W_ON_DEATH,
            e->on_death_count = 1;
            return NuCorePCTxtString(txt, &e->on_death) &&
                   (!NuCorePCTxtMore(txt) || NuCorePCTxtInt(txt, &e->on_death_count));)
EFFECT_WORD(size_var, NW_PTLPC_W_SIZE_VAR, return floats(txt, e->size_var, 2);)
EFFECT_WORD(rotation_start, NW_PTLPC_W_ROTATION_START, return doubles(txt, e->rotation_start, 2);)
/* spin from to [both] */
EFFECT_WORD(spin, NW_PTLPC_W_SPIN,
            if (!doubles(txt, e->spin, 2)) return false;
            e->spin_both = NuCorePCTxtMore(txt);
            return !e->spin_both || NuCorePCTxtOption(txt, "both") ||
                   NuCorePCTxtFail(txt, "spin: from, to and, if it turns either way, both");)
#undef EFFECT_WORD

static bool effect_sound(NUCOREPCTXT_s *txt, void *target)
{
    NwPtlPCEffect *e = target;
    NwPtlPCSound *s = NUCOREPC_PUSH(txt, e->sounds, e->sound_count);
    if (!s || !NuCorePCTxtInt(txt, &s->id) || !NuCorePCTxtChoice(txt, sound_names, 4, &s->event)) {
        return false;
    }
    s->has_interval = NuCorePCTxtMore(txt);
    return !s->has_interval || NuCorePCTxtFloat(txt, &s->interval);
}

/* A key: its age, then the curve's values. Colour and alpha are floats in the text; the scaled ones, doubles. */
static bool curve_key(NUCOREPCTXT_s *txt, void *target)
{
    NwPtlPCCurve *c = target;
    NwPtlPCKey *k = NUCOREPC_PUSH(txt, c->keys, c->count);
    if (!k || !NuCorePCTxtFloat(txt, &k->t)) {
        return false;
    }
    for (int i = 0; i < c->values; i++) {
        if (c->values == 3 || c->line < 0) {
            float f;
            if (!NuCorePCTxtFloat(txt, &f)) {
                return false;
            }
            k->v[i] = f;
        } else if (!NuCorePCTxtDouble(txt, &k->v[i])) {
            return false;
        }
    }
    return true;
}

/* smooth (mode pc): the curve through its keys as a monotone cubic */
static bool curve_smooth(NUCOREPCTXT_s *txt, void *target)
{
    (void)txt;
    ((NwPtlPCCurve *)target)->smooth = true;
    return true;
}

static const NUCOREPCWORD_s curve_words[] = { { .name = "key", .read = curve_key, .repeat = true },
                                              { .name = "smooth", .read = curve_smooth } };
static const NUCOREPCVOCABULARY_s curve_vocabulary = { curve_words, 2 };

/* A curve block. Colour, alpha and the sphere radius read their values as floats: line -1 marks them until the
   block is read. */
static void *curve_open(NUCOREPCTXT_s *txt, NwPtlPCEffect *e, int curve)
{
    NwPtlPCCurve *c = &e->curves[curve];
    e->given |= GIVEN(NW_PTLPC_W_CURVE + curve);
    c->given = true;
    c->values = curve == NW_PTLPC_COLOUR || curve == NW_PTLPC_COLOUR_VAR ? 3 : 1;
    c->line = (curve == NW_PTLPC_ALPHA_CURVE || curve == NW_PTLPC_SPHERE) ? -txt->line : txt->line;
    return c;
}

#define CURVE_OPEN(word, curve) \
    static void *open_##word(NUCOREPCTXT_s *txt, void *target) \
    { \
        return curve_open(txt, target, curve); \
    }
CURVE_OPEN(colour, NW_PTLPC_COLOUR)
CURVE_OPEN(alpha, NW_PTLPC_ALPHA_CURVE)
CURVE_OPEN(width, NW_PTLPC_WIDTH)
CURVE_OPEN(height, NW_PTLPC_HEIGHT)
CURVE_OPEN(angle, NW_PTLPC_ANGLE)
CURVE_OPEN(sphere_radius, NW_PTLPC_SPHERE)
CURVE_OPEN(colour_var, NW_PTLPC_COLOUR_VAR)
#undef CURVE_OPEN

#define WORD(w) { .name = #w, .read = effect_##w }
#define CURVE(w) { .name = #w, .open = open_##w, .block = &curve_vocabulary }
static const NUCOREPCWORD_s effect_words[] = {
    WORD(name), WORD(life), WORD(rate), WORD(cycle), WORD(max), WORD(emit_range), WORD(draw_range), WORD(shape),
    WORD(start), WORD(velocity), WORD(push), WORD(gravity), WORD(radius), WORD(tilt), WORD(turn), WORD(tilt_spread),
    WORD(turn_spread), WORD(tilt_step), WORD(turn_step), WORD(speed), WORD(axes), WORD(texture), WORD(rect),
    WORD(blend), WORD(depth_test), WORD(depth_write), WORD(filter), WORD(wobble_x), WORD(wobble_y), WORD(spheres),
    WORD(space), WORD(curve_samples), WORD(flipbook), WORD(flipbook_rate), WORD(flipbook_start), WORD(life_var), WORD(size_var),
    WORD(rotation_start), WORD(spin), WORD(order), WORD(soft), WORD(lit), WORD(trail),
    WORD(repeat), WORD(on_death),
    { .name = "sound", .read = effect_sound, .repeat = true },
    CURVE(colour), CURVE(alpha), CURVE(width), CURVE(height), CURVE(angle), CURVE(sphere_radius), CURVE(colour_var),
};
#undef WORD
#undef CURVE
static const NUCOREPCVOCABULARY_s effect_vocabulary = { effect_words, sizeof(effect_words) / sizeof(effect_words[0]) };

#define EMITTER_WORD(word, bit, body) \
    static bool emitter_##word(NUCOREPCTXT_s *txt, void *target) \
    { \
        NwPtlPCEmitter *m = target; \
        m->given |= 1u << (bit); \
        body \
    }
EMITTER_WORD(name, E_NAME, return NuCorePCTxtString(txt, &m->name);)
EMITTER_WORD(effect, E_EFFECT, return NuCorePCTxtString(txt, &m->effect);)
EMITTER_WORD(pos, E_POS, return floats(txt, m->pos, 3);)
EMITTER_WORD(aim, E_AIM, return doubles(txt, m->aim, 2);)
EMITTER_WORD(orient, E_ORIENT, return doubles(txt, m->orient, 2);)
EMITTER_WORD(delay, E_DELAY, return NuCorePCTxtFloat(txt, &m->delay);)
EMITTER_WORD(switch, E_SWITCH, return NuCorePCTxtInt(txt, &m->switch_id);)
EMITTER_WORD(bounce, E_BOUNCE, return floats(txt, m->bounce, 2) && doubles(txt, m->bounce_rot, 2);)
EMITTER_WORD(group, E_GROUP, return NuCorePCTxtInt(txt, &m->group);)
#undef EMITTER_WORD

#define WORD(w) { .name = #w, .read = emitter_##w }
static const NUCOREPCWORD_s emitter_words[] = {
    WORD(name), WORD(effect), WORD(pos), WORD(aim), WORD(orient), WORD(delay), WORD(switch), WORD(bounce), WORD(group),
};
#undef WORD
static const NUCOREPCVOCABULARY_s emitter_vocabulary = { emitter_words, sizeof(emitter_words) / sizeof(emitter_words[0]) };

static bool file_version(NUCOREPCTXT_s *txt, void *target)
{
    return NuCorePCTxtInt(txt, &((Reader *)target)->file->version);
}

static bool file_mode(NUCOREPCTXT_s *txt, void *target)
{
    static const char *const modes[] = { "retail", "pc" };
    return NuCorePCTxtChoice(txt, modes, 2, &((Reader *)target)->file->mode);
}

static void *effect_open(NUCOREPCTXT_s *txt, void *target)
{
    NwPtlPCFile *f = ((Reader *)target)->file;
    NwPtlPCEffect *e = NUCOREPC_PUSH(txt, f->effects, f->effect_count);
    if (e) {
        e->line = txt->line;
        e->cycle[0] = 1.0f / 60.0f; /* the default cycle: on one frame, off none */
        e->emit_range[1] = 25.0f;
        e->axes[0] = e->axes[1] = e->axes[2] = 1.0f;
        e->depth_test = 1; /* on */
        e->curve_samples = NW_PTLPC_DEFAULT_SAMPLES;
    }
    return e;
}

static void *emitter_open(NUCOREPCTXT_s *txt, void *target)
{
    NwPtlPCFile *f = ((Reader *)target)->file;
    NwPtlPCEmitter *m = NUCOREPC_PUSH(txt, f->emitters, f->emitter_count);
    if (m) {
        m->line = txt->line;
        m->bounce[1] = 0.9f;
        m->switch_id = -1;
    }
    return m;
}

static const NUCOREPCWORD_s file_words[] = {
    { .name = "PTL", .read = file_version },
    { .name = "mode", .read = file_mode },
    { .name = "effect", .open = effect_open, .block = &effect_vocabulary, .repeat = true },
    { .name = "emitter", .open = emitter_open, .block = &emitter_vocabulary, .repeat = true },
};
static const NUCOREPCVOCABULARY_s file_vocabulary = { file_words, sizeof(file_words) / sizeof(file_words[0]) };

/* Checks. */
static bool effect_fail(const Reader *r, NUCOREPCERROR_s *error, const NwPtlPCEffect *e, const char *format, ...)
{
    char reason[NUCOREPC_ERROR_SIZE];
    va_list args;
    va_start(args, format);
    vsnprintf(reason, sizeof(reason), format, args);
    va_end(args);
    return NuCorePCFail(error, "%s:%d: effect %s: %s", r->where, e->line, e->name ? e->name : "(no name)", reason);
}

static bool finite_all(const double *v, int n)
{
    for (int i = 0; i < n; i++) {
        if (!isfinite(v[i])) {
            return false;
        }
    }
    return true;
}

/* The words each shape takes beyond the common ones (docs/formats/ptl.md). */
static uint64_t shape_words(int32_t shape)
{
    switch (shape) {
    case NW_PTLPC_RADIAL:
        return GIVEN(NW_PTLPC_W_RADIUS) | GIVEN(NW_PTLPC_W_TILT) | GIVEN(NW_PTLPC_W_TURN) | GIVEN(NW_PTLPC_W_TILT_SPREAD) | GIVEN(NW_PTLPC_W_TURN_SPREAD) |
               GIVEN(NW_PTLPC_W_SPEED);
    case NW_PTLPC_ROTOR:
        return GIVEN(NW_PTLPC_W_RADIUS) | GIVEN(NW_PTLPC_W_TILT) | GIVEN(NW_PTLPC_W_TURN) | GIVEN(NW_PTLPC_W_TILT_STEP) | GIVEN(NW_PTLPC_W_TURN_STEP) |
               GIVEN(NW_PTLPC_W_SPEED);
    case NW_PTLPC_ELLIPSOID:
        return GIVEN(NW_PTLPC_W_AXES) | GIVEN(NW_PTLPC_W_VELOCITY);
    default:
        return GIVEN(NW_PTLPC_W_START) | GIVEN(NW_PTLPC_W_VELOCITY);
    }
}

static bool curve_check(const Reader *r, NUCOREPCERROR_s *error, const NwPtlPCEffect *e, int curve)
{
    const NwPtlPCCurve *c = &e->curves[curve];
    if (!c->given) {
        return true;
    }
    if (c->count == 0) {
        return effect_fail(r, error, e, "%s has no key", curve_names[curve]);
    }
    for (uint32_t i = 0; i < c->count; i++) {
        const NwPtlPCKey *k = &c->keys[i];
        if (!isfinite(k->t) || !finite_all(k->v, c->values)) {
            return effect_fail(r, error, e, "%s: key %u is not finite", curve_names[curve], i + 1);
        }
        if (i && k->t < c->keys[i - 1].t) {
            return effect_fail(r, error, e, "%s: keys go back in time at key %u", curve_names[curve], i + 1);
        }
    }
    return true;
}

static bool effect_check(const Reader *r, NUCOREPCERROR_s *error, const NwPtlPCEffect *e)
{
    const uint64_t required = GIVEN(NW_PTLPC_W_NAME) | GIVEN(NW_PTLPC_W_LIFE) | GIVEN(NW_PTLPC_W_RATE) | GIVEN(NW_PTLPC_W_SHAPE) | GIVEN(NW_PTLPC_W_RECT) |
                              GIVEN(NW_PTLPC_W_BLEND) | GIVEN(NW_PTLPC_W_CURVE + NW_PTLPC_COLOUR) |
                              GIVEN(NW_PTLPC_W_CURVE + NW_PTLPC_ALPHA_CURVE) | GIVEN(NW_PTLPC_W_CURVE + NW_PTLPC_WIDTH) |
                              GIVEN(NW_PTLPC_W_CURVE + NW_PTLPC_HEIGHT);
    if ((e->given & required) != required) {
        return effect_fail(r, error, e, "needs name, life, rate, shape, rect, blend and the colour, alpha, width and "
                           "height curves");
    }
    if (!e->name[0]) {
        return effect_fail(r, error, e, "the name is empty");
    }
    uint64_t all_shapes = shape_words(NW_PTLPC_BOX) | shape_words(NW_PTLPC_RADIAL) | shape_words(NW_PTLPC_ROTOR) |
                          shape_words(NW_PTLPC_ELLIPSOID);
    uint64_t stray = e->given & all_shapes & ~shape_words(e->shape);
    if (stray) {
        for (int w = 0; w < 64; w++) {
            if (stray & GIVEN(w)) {
                return effect_fail(r, error, e, "shape %s has no word %s", shape_names[e->shape],
                                   effect_words[w].name);
            }
        }
    }
    if (!(e->life > 0.0f) || !isfinite(e->life) || !(e->rate >= 0.0f) || !isfinite(e->rate)) {
        return effect_fail(r, error, e, "life is finite and above 0, rate finite and 0 or more");
    }
    for (int i = 0; i < e->cycle_values; i++) {
        if (!(e->cycle[i] >= 0.0f) || !isfinite(e->cycle[i])) {
            return effect_fail(r, error, e, "cycle values are finite and 0 or more");
        }
    }
    if ((e->given & GIVEN(NW_PTLPC_W_MAX)) && e->max < 1) {
        return effect_fail(r, error, e, "max is 1 or more");
    }
    if (!isfinite(e->emit_range[0]) || !isfinite(e->emit_range[1]) || !(e->draw_range >= 0.0f) ||
        !isfinite(e->draw_range)) {
        return effect_fail(r, error, e, "emit_range is finite, draw_range finite and 0 or more");
    }
    if (!finite_all(e->start, 6) || !finite_all(e->velocity, 6) || !finite_all(e->speed, 2) ||
        !finite_all(e->tilt_spread, 2) || !finite_all(e->turn_spread, 2) || !isfinite(e->tilt) ||
        !isfinite(e->turn) || !isfinite(e->tilt_step) || !isfinite(e->turn_step) || !isfinite(e->radius) ||
        !isfinite(e->push) || !isfinite(e->gravity) || !finite_all(e->wobble_amp, 2) ||
        !isfinite(e->wobble_freq[0]) || !isfinite(e->wobble_freq[1])) {
        return effect_fail(r, error, e, "the values of the shape and of the motion are finite");
    }
    for (int i = 0; i < 4; i++) {
        if (!isfinite(e->rect[i]) || (i < 3 && !isfinite(e->axes[i]))) {
            return effect_fail(r, error, e, "rect and axes are finite");
        }
    }
    for (int curve = 0; curve < NW_PTLPC_CURVES; curve++) {
        if (!curve_check(r, error, e, curve)) {
            return false;
        }
    }
    bool spheres = (e->given & GIVEN(NW_PTLPC_W_SPHERES)) != 0;
    if (spheres != e->curves[NW_PTLPC_SPHERE].given) {
        return effect_fail(r, error, e, "spheres and sphere_radius go together");
    }
    if (spheres && (e->spheres < 1 || e->spheres > 8)) {
        return effect_fail(r, error, e, "spheres goes from 1 to 8");
    }
    for (uint32_t i = 0; i < e->sound_count; i++) {
        const NwPtlPCSound *s = &e->sounds[i];
        bool timed = s->event == NW_PTLPC_SOUND_PARTICLE || s->event == NW_PTLPC_SOUND_REPEAT;
        if (s->id < 0 || (s->has_interval && (!timed || !(s->interval >= 0.0f) || !isfinite(s->interval)))) {
            return effect_fail(r, error, e, "sound %u: an id of 0 or more; an interval only for particle and repeat",
                               i + 1);
        }
    }
    return true;
}

static bool emitter_check(const Reader *r, NUCOREPCERROR_s *error, const NwPtlPCEmitter *m, uint32_t index)
{
    const uint32_t required = 1u << E_EFFECT | 1u << E_POS;
    if ((m->given & required) != required) {
        return NuCorePCFail(error, "%s:%d: emitter %u: needs effect and pos", r->where, m->line, index + 1);
    }
    if (!isfinite(m->pos[0]) || !isfinite(m->pos[1]) || !isfinite(m->pos[2]) || !finite_all(m->aim, 2) ||
        !finite_all(m->orient, 2) || !isfinite(m->delay) || !isfinite(m->bounce[0]) || !isfinite(m->bounce[1]) ||
        !finite_all(m->bounce_rot, 2)) {
        return NuCorePCFail(error, "%s:%d: emitter %u: values are finite", r->where, m->line, index + 1);
    }
    if ((m->given & 1u << E_SWITCH) && (m->switch_id < 0 || m->switch_id > 127)) {
        return NuCorePCFail(error, "%s:%d: emitter %u: switch goes from 0 to 127", r->where, m->line, index + 1);
    }
    return true;
}

/* The words of an effect's own image and its flipbook, in mode pc only. */
static bool pc18_check(const Reader *r, NUCOREPCERROR_s *error, const NwPtlPCEffect *e)
{
    const NwPtlPCFile *f = r->file;
    const uint64_t flip_words = GIVEN(NW_PTLPC_W_FLIPBOOK) | GIVEN(NW_PTLPC_W_FLIPBOOK_RATE) |
                                GIVEN(NW_PTLPC_W_FLIPBOOK_START);
    if ((e->texture || (e->given & flip_words)) && f->mode != NW_PTLPC_MODE_PC) {
        return effect_fail(r, error, e, "an image of its own and the flipbook are words of mode pc");
    }
    if (e->texture) {
        const char *p = e->texture_path;
        size_t n = strlen(p);
        bool png = n >= 5 && p[n - 4] == '.' && (p[n - 3] | 0x20) == 'p' && (p[n - 2] | 0x20) == 'n' &&
                   (p[n - 1] | 0x20) == 'g';
        if (!png || p[0] == '/' || p[0] == '\\' || strchr(p, ':')) {
            return effect_fail(r, error, e, "texture: a .png file, its path from the PTL file's folder");
        }
        for (int i = 0; i < 4; i++) {
            if (!(e->rect[i] >= 0.0f && e->rect[i] < 4096.0f)) {
                return effect_fail(r, error, e, "on an image of its own the rect is from 0 to 4096");
            }
        }
    }
    if ((e->given & flip_words) && !(e->given & GIVEN(NW_PTLPC_W_FLIPBOOK))) {
        return effect_fail(r, error, e, "flipbook_rate and flipbook_start need flipbook");
    }
    if (e->given & GIVEN(NW_PTLPC_W_FLIPBOOK)) {
        if (e->flipbook[0] < 1 || e->flipbook[1] < 1 || e->flipbook[0] > 64 || e->flipbook[1] > 64) {
            return effect_fail(r, error, e, "flipbook: from 1 to 64 columns and rows");
        }
        if (e->flipbook[2] < 1 || e->flipbook[2] > e->flipbook[0] * e->flipbook[1]) {
            return effect_fail(r, error, e, "flipbook: from 1 frame to columns x rows");
        }
        if (!(e->flipbook_rate >= 0.0f) || !isfinite(e->flipbook_rate)) {
            return effect_fail(r, error, e, "flipbook_rate is finite and 0 or more");
        }
    }
    return true;
}

/* The words of smooth curves and each particle's own life, size, angle, spin and colour, in mode pc only. */
static bool pc19_check(const Reader *r, NUCOREPCERROR_s *error, const NwPtlPCEffect *e)
{
    const NwPtlPCFile *f = r->file;
    const uint64_t words = GIVEN(NW_PTLPC_W_LIFE_VAR) | GIVEN(NW_PTLPC_W_SIZE_VAR) |
                           GIVEN(NW_PTLPC_W_ROTATION_START) | GIVEN(NW_PTLPC_W_SPIN) |
                           GIVEN(NW_PTLPC_W_CURVE + NW_PTLPC_COLOUR_VAR);
    bool smooth = false;
    for (int c = 0; c < NW_PTLPC_CURVES; c++) {
        smooth |= e->curves[c].smooth;
    }
    if ((smooth || (e->given & words)) && f->mode != NW_PTLPC_MODE_PC) {
        return effect_fail(r, error, e, "smooth curves and the words of each particle's own values are words of "
                           "mode pc");
    }
    if ((e->given & GIVEN(NW_PTLPC_W_LIFE_VAR)) &&
        !(e->life_var[0] > 0.0f && e->life_var[0] <= e->life_var[1] && isfinite(e->life_var[1]))) {
        return effect_fail(r, error, e, "life_var: from above 0 to a finite value as large or larger");
    }
    if ((e->given & GIVEN(NW_PTLPC_W_SIZE_VAR)) &&
        !(e->size_var[0] >= 0.0f && e->size_var[0] <= e->size_var[1] && isfinite(e->size_var[1]))) {
        return effect_fail(r, error, e, "size_var: from 0 or more to a finite value as large or larger");
    }
    if (!(e->rotation_start[0] <= e->rotation_start[1]) || !finite_all(e->rotation_start, 2) ||
        !(e->spin[0] <= e->spin[1]) || !finite_all(e->spin, 2)) {
        return effect_fail(r, error, e, "rotation_start and spin: finite, from a value to one as large or larger");
    }
    return true;
}

/* The words of the drawing order and the soft edge, in mode pc only. */
static bool pc20_check(const Reader *r, NUCOREPCERROR_s *error, const NwPtlPCEffect *e)
{
    const NwPtlPCFile *f = r->file;
    if ((e->given & (GIVEN(NW_PTLPC_W_ORDER) | GIVEN(NW_PTLPC_W_SOFT))) && f->mode != NW_PTLPC_MODE_PC) {
        return effect_fail(r, error, e, "order and soft are words of mode pc");
    }
    if ((e->given & GIVEN(NW_PTLPC_W_ORDER)) && (e->order < -1000 || e->order > 1000)) {
        return effect_fail(r, error, e, "order goes from -1000 to 1000");
    }
    if (e->given & GIVEN(NW_PTLPC_W_SOFT)) {
        if (!(e->soft > 0.0f) || !isfinite(e->soft)) {
            return effect_fail(r, error, e, "soft is a finite depth above 0");
        }
        if (e->blend == NW_PTLPC_OPAQUE) {
            return effect_fail(r, error, e, "soft fades the alpha: not with blend opaque");
        }
    }
    return true;
}

/* The word of the level's lights, in mode pc only. */
static bool pc21_check(const Reader *r, NUCOREPCERROR_s *error, const NwPtlPCEffect *e)
{
    const NwPtlPCFile *f = r->file;
    if (!(e->given & GIVEN(NW_PTLPC_W_LIT))) {
        return true;
    }
    if (f->mode != NW_PTLPC_MODE_PC) {
        return effect_fail(r, error, e, "lit is a word of mode pc");
    }
    if (!(e->lit >= 0.0f && e->lit <= 1.0f)) {
        return effect_fail(r, error, e, "lit goes from 0 to 1");
    }
    return true;
}

/* The words of trails, the repeating box and the effect a particle's death starts, in mode pc only. */
static bool pc22_check(const Reader *r, NUCOREPCERROR_s *error, const NwPtlPCEffect *e)
{
    const NwPtlPCFile *f = r->file;
    const uint64_t words = GIVEN(NW_PTLPC_W_TRAIL) | GIVEN(NW_PTLPC_W_REPEAT) | GIVEN(NW_PTLPC_W_ON_DEATH);
    if (!(e->given & words)) {
        return true;
    }
    if (f->mode != NW_PTLPC_MODE_PC) {
        return effect_fail(r, error, e, "trail, repeat and on_death are words of mode pc");
    }
    if ((e->given & GIVEN(NW_PTLPC_W_TRAIL)) &&
        (e->trail_count < 1 || e->trail_count > 16 || !(e->trail_time > 0.0f) || !isfinite(e->trail_time))) {
        return effect_fail(r, error, e, "trail: 1 to 16 copies, then the seconds between two, above 0");
    }
    for (int k = 0; (e->given & GIVEN(NW_PTLPC_W_REPEAT)) && k < 3; k++) {
        if (!(e->repeat[k] > 0.0f) || !isfinite(e->repeat[k])) {
            return effect_fail(r, error, e, "repeat: the box's three sides, each above 0");
        }
    }
    if ((e->given & GIVEN(NW_PTLPC_W_REPEAT)) && (e->given & (GIVEN(NW_PTLPC_W_EMIT_RANGE) | GIVEN(NW_PTLPC_W_DRAW_RANGE)))) {
        return effect_fail(r, error, e, "repeat: the particles are round the camera, so no emit_range or draw_range");
    }
    if (e->given & GIVEN(NW_PTLPC_W_ON_DEATH)) {
        if (!e->on_death[0] || e->on_death_count < 1 || e->on_death_count > 64) {
            return effect_fail(r, error, e, "on_death: an effect's name, then 1 to 64 particles");
        }
    }
    return true;
}

/* no chain of on_death in the file comes back to where it started. A chain through an effect of another
   file is the bridge's to see, when the effects of the level are all there. */
static bool death_check(const Reader *r, NUCOREPCERROR_s *error)
{
    const NwPtlPCFile *f = r->file;
    for (uint32_t i = 0; i < f->effect_count; i++) {
        const NwPtlPCEffect *e = &f->effects[i];
        for (uint32_t steps = 0; e && e->on_death && steps <= f->effect_count; steps++) {
            const NwPtlPCEffect *next = NULL;
            for (uint32_t j = 0; j < f->effect_count && !next; j++) {
                next = !strcmp(f->effects[j].name, e->on_death) ? &f->effects[j] : NULL;
            }
            if (next == &f->effects[i]) {
                return effect_fail(r, error, &f->effects[i], "on_death: a chain of effects that comes back to this one");
            }
            e = next;
        }
    }
    return true;
}

static bool file_check(const Reader *r, NUCOREPCERROR_s *error)
{
    const NwPtlPCFile *f = r->file;
    if (f->version != NW_PTLPC_VERSION) {
        return NuCorePCFail(error, "%s: expected PTL 22 on the first line", r->where);
    }
    for (uint32_t i = 0; i < f->effect_count; i++) {
        const NwPtlPCEffect *e = &f->effects[i];
        if ((e->given & GIVEN(NW_PTLPC_W_SPACE)) && f->mode != NW_PTLPC_MODE_PC) {
            return effect_fail(r, error, e, "space is a word of mode pc");
        }
        if (e->given & GIVEN(NW_PTLPC_W_CURVE_SAMPLES)) {
            if (f->mode != NW_PTLPC_MODE_PC) {
                return effect_fail(r, error, e, "curve_samples is a word of mode pc");
            }
            if (e->curve_samples != NW_PTLPC_DEFAULT_SAMPLES && e->curve_samples != NW_PTLPC_MAX_SAMPLES) {
                return effect_fail(r, error, e, "curve_samples must be 64 or 128");
            }
        }
        if (f->mode == NW_PTLPC_MODE_PC && (e->shape == NW_PTLPC_BOUNCE_FLOOR || e->shape == NW_PTLPC_BOUNCE_WALL)) {
            return effect_fail(r, error, e, "the bounce shapes are not in mode pc yet");
        }
        if (f->mode == NW_PTLPC_MODE_PC && (e->given & GIVEN(NW_PTLPC_W_CYCLE)) && !(e->cycle[0] >= NW_PTLPC_MIN_ON)) {
            return effect_fail(r, error, e, "in mode pc the cycle is on for 0.001 s at least");
        }
        if (f->mode == NW_PTLPC_MODE_PC && e->rate > NW_PTLPC_MAX_RATE) {
            return effect_fail(r, error, e, "in mode pc the rate is 100000 a second at most");
        }
        if (f->mode == NW_PTLPC_MODE_PC && e->sound_count > 4) {
            return effect_fail(r, error, e, "4 sounds at most");
        }
        if (!pc18_check(r, error, e) || !pc19_check(r, error, e) || !pc20_check(r, error, e) ||
            !pc21_check(r, error, e) || !pc22_check(r, error, e)) {
            return false;
        }
    }
    for (uint32_t i = 0; i < f->effect_count; i++) {
        const NwPtlPCEffect *e = &f->effects[i];
        if (!effect_check(r, error, e)) {
            return false;
        }
        for (uint32_t j = 0; j < i; j++) {
            if (!strcmp(e->name, f->effects[j].name)) {
                return effect_fail(r, error, e, "the name is taken by the effect at line %d", f->effects[j].line);
            }
        }
    }
    if (!death_check(r, error)) {
        return false;
    }
    for (uint32_t i = 0; i < f->emitter_count; i++) {
        const NwPtlPCEmitter *m = &f->emitters[i];
        if (!emitter_check(r, error, m, i)) {
            return false;
        }
        for (uint32_t j = 0; m->name && j < i; j++) {
            if (f->emitters[j].name && !strcmp(m->name, f->emitters[j].name)) {
                return NuCorePCFail(error, "%s:%d: emitter %s: the name is taken by the emitter at line %d",
                                    r->where, m->line, m->name, f->emitters[j].line);
            }
        }
    }
    return true;
}

/* The first line is "PTL 22": the reader takes it as any other word, then the version must be there. */
bool NwPtlPCRead(NwPtlPCFile *file, const char *text, size_t size, const char *where, NUCOREPCERROR_s *error)
{
    memset(file, 0, sizeof(*file));
    if (size >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3)) {
        text += 3; /* a UTF-8 mark, as some editors save one */
        size -= 3;
    }
    file->version = -1;
    file->arena = NuCorePCArenaCreate();
    if (!file->arena) {
        return NuCorePCFail(error, "%s: out of memory", where);
    }
    size_t start = 0;
    while (start < size && (text[start] == ' ' || text[start] == '\t' || text[start] == '\r' || text[start] == '\n')) {
        start++;
    }
    if (size - start < 6 || memcmp(text + start, "PTL 22", 6) != 0) {
        return NuCorePCFail(error, "%s: the first line must be PTL 22", where);
    }
    Reader r = { file, where };
    NUCOREPCTXT_s txt = { .text = text, .size = size, .where = where, .arena = file->arena, .error = error };
    if (!NuCorePCTxtRead(&txt, &file_vocabulary, &r)) {
        return false;
    }
    for (uint32_t i = 0; i < file->effect_count; i++) {
        for (int c = 0; c < NW_PTLPC_CURVES; c++) {
            NwPtlPCCurve *curve = &file->effects[i].curves[c];
            curve->line = curve->line < 0 ? -curve->line : curve->line;
        }
    }
    return file_check(&r, error);
}

void NwPtlPCFree(NwPtlPCFile *file)
{
    if (file) {
        NuCorePCArenaDestroy(file->arena);
        memset(file, 0, sizeof(*file));
    }
}

int32_t NwPtlPCCurveFind(const NwPtlPCRetailKey *keys, uint32_t count, float t, uint32_t *a)
{
    for (uint32_t i = 0; i < count; i++) {
        if (keys[i].t == t) {
            return (int32_t)i; /* at a time shared by several keys, the first */
        }
    }
    if (t < keys[0].t) {
        return 0;
    }
    if (t > keys[count - 1].t) {
        return (int32_t)count - 1;
    }
    uint32_t i = 0;
    while (i + 1 < count && keys[i + 1].t < t) {
        i++;
    }
    *a = i;
    return -1;
}
