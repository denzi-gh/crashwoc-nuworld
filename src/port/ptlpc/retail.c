/* PTL 22 in mode retail (docs/formats/ptl.md): the values of the game's particle tables, and the limits
   of mode retail. Every scaled value is computed in double precision and rounded once, to the nearest float, so that
   a file written by tools/ptl_convert.py gives back the disc's floats bit for bit. */
#include <fenv.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "port/ptlpc/ptlpc.h"

#define TURN (65536.0 / (2.0 * 3.14159265358979323846)) /* binary angle units per radian */
#define RAND_SPAN 2147483647.0                             /* the PS2 rand()'s largest value */
#define UV_BIAS 524288.0

enum { RETAIL_TYPES = 127, RETAIL_EMITTERS = 256, RETAIL_PARTICLES = 8192, RETAIL_SOUNDS = 4 };

typedef struct Out {
    const char *where;
    const NwPtlPCEffect *effect;
    NUCOREPCERROR_s *error;
} Out;

static bool fail(const Out *o, const char *format, ...)
{
    char reason[NUCOREPC_ERROR_SIZE];
    va_list args;
    va_start(args, format);
    vsnprintf(reason, sizeof(reason), format, args);
    va_end(args);
    if (o->effect) {
        return NuCorePCFail(o->error, "effect %s (line %d): %s in mode retail", o->effect->name, o->effect->line,
                            reason);
    }
    return NuCorePCFail(o->error, "%s in mode retail", reason);
}

/* Seconds as whole frames of 1/60 s, to 10^-4 s. */
static bool frames(const Out *o, float seconds, const char *what, int32_t lo, int32_t hi, int32_t *out)
{
    double f = (double)seconds * 60.0;
    double n = nearbyint(f);
    if (!(fabs(f - n) <= 0.006) || n < lo || n > hi) {
        return fail(o, "%s %g s is not a whole number of 1/60 s frames", what, (double)seconds);
    }
    *out = (int32_t)n;
    return true;
}

static void interval(const double minmax[2], double scale, float *variable, float *ranscale)
{
    double lo = minmax[0] * scale, hi = minmax[1] * scale;
    *variable = (float)-lo;
    *ranscale = (float)((hi - lo) / RAND_SPAN);
}

static int16_t binary_angle(double rad)
{
    long n = lround(rad * TURN);
    return (int16_t)(uint16_t)((unsigned long)n & 0xFFFFu);
}

/* The material of the four words: retail's DebMat index (docs/formats/ptl.md). */
static int material(const NwPtlPCEffect *e)
{
    static const int8_t table[][5] = {
        /* blend, depth_test, depth_write, filter, mat */
        { NW_PTLPC_ADD, 1, NW_PTLPC_WRITE_CUTOUT, 0, 0 },
        { NW_PTLPC_OPAQUE, 0, NW_PTLPC_WRITE_OFF, 1, 1 },
        { NW_PTLPC_ALPHA, 1, NW_PTLPC_WRITE_OFF, 0, 2 },
        { NW_PTLPC_SUBTRACT, 1, NW_PTLPC_WRITE_OFF, 0, 3 },
        { NW_PTLPC_ADD, 1, NW_PTLPC_WRITE_OFF, 0, 5 },
        { NW_PTLPC_OPAQUE, 1, NW_PTLPC_WRITE_CUTOUT, 0, 6 },
    };
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if (table[i][0] == e->blend && table[i][1] == e->depth_test && table[i][2] == e->depth_write &&
            (table[i][3] == e->filter || e->texture)) { /* an image of its own: its filter is the PC path's */
            return table[i][4];
        }
    }
    return -1;
}

static bool envelope(const Out *o, NUCOREPCARENA_s *arena, const NwPtlPCCurve *c, int curve, NwPtlPCRetailType *t)
{
    static const NwPtlPCRetailKey still = { 0.0f, { 0.0f, 0.0f, 0.0f } };
    if (!c->given) {
        t->envelope[curve] = &still; /* angle: 0 all life */
        t->envelope_count[curve] = 1;
        t->envelope_smooth[curve] = false;
        return true;
    }
    NwPtlPCRetailKey *k = NuCorePCArenaAlloc(arena, c->count, sizeof(*k));
    if (!k) {
        return fail(o, "out of memory");
    }
    for (uint32_t i = 0; i < c->count; i++) {
        k[i].t = c->keys[i].t;
        for (int v = 0; v < c->values; v++) {
            double x = c->keys[i].v[v];
            switch (curve) {
            case NW_PTLPC_COLOUR:
            case NW_PTLPC_ALPHA_CURVE:
                x *= 128.0;
                break;
            case NW_PTLPC_WIDTH:
                x *= NW_PTLPC_K_X;
                break;
            case NW_PTLPC_HEIGHT:
                x *= NW_PTLPC_K_Y;
                break;
            default:
                x *= TURN;
                break;
            }
            k[i].v[v] = (float)x;
        }
    }
    t->envelope[curve] = k;
    t->envelope_count[curve] = c->count;
    t->envelope_smooth[curve] = c->smooth;
    return true;
}

static bool generate_of(const Out *o, float rate, int16_t *out)
{
    if (rate == 0.0f) {
        *out = 0; /* no particle: an effect for its sounds */
        return true;
    }
    if (rate >= 60.0f) {
        double n = nearbyint(rate / 60.0);
        if (!(fabs(rate - n * 60.0) <= 1e-3) || n > 32767) {
            return fail(o, "rate %g is not a whole number of particles a frame", (double)rate);
        }
        *out = (int16_t)n;
        return true;
    }
    double n = nearbyint(60.0 / rate);
    if (!(fabs(60.0 / rate - n) <= 1e-3) || n > 32767) {
        return fail(o, "rate %g is not one particle every whole number of frames", (double)rate);
    }
    *out = (int16_t)-n;
    return true;
}

/* pc: an effect of mode pc. NuWorld's runtime runs it (sim.c); the game's tables only need its name, for the game's
   own code to find it, and what the render path draws it with. None of mode retail's limits apply. */
static bool effect_retail(const Out *o, NUCOREPCARENA_s *arena, const NwPtlPCEffect *e, NwPtlPCRetailType *t, bool pc)
{
    size_t n = strlen(e->name);
    if (n > 16 && !pc) {
        return fail(o, "the name is longer than 16 bytes");
    }
    if (n <= 16) {
        memcpy(t->id, e->name, n); /* a longer name of mode pc: the game's code never asks for it */
    }
    t->curve_samples = pc ? e->curve_samples : NW_PTLPC_DEFAULT_SAMPLES;
    if (pc) {
        t->generate = 1;
        t->ival_on = 1;
        t->debnum = 1;
    } else if (!generate_of(o, e->rate, &t->generate)) {
        return false;
    }
    int32_t cycle[4] = { 1, 0, 0, 0 };
    static const char *const names[] = { "cycle on", "cycle off", "cycle random on", "cycle random off" };
    for (int i = 0; i < 4 && !pc; i++) {
        float s = i < 2 || e->cycle_values == 4 ? e->cycle[i] : 0.0f;
        if (!frames(o, s, names[i], 0, 32767, &cycle[i])) {
            return false;
        }
    }
    if (cycle[0] < 1) {
        return fail(o, "the cycle is on for at least one frame");
    }
    t->ival_on = (int16_t)cycle[0];
    t->ival_off = (int16_t)cycle[1];
    t->ival_on_ran = (int16_t)cycle[2];
    t->ival_off_ran = (int16_t)cycle[3];
    if (e->max > RETAIL_PARTICLES && !pc) {
        return fail(o, "max %d is above %d", e->max, RETAIL_PARTICLES);
    }
    t->debnum = e->max > 0 ? (int16_t)e->max : -1;
    t->etime = e->life;
    t->cuton = e->emit_range[0];
    t->cutoff = e->emit_range[1];
    t->drawcutoff = e->draw_range;
    t->emitmag = e->push;
    t->grav = e->gravity * 0.5f;
    static const int8_t gensort[] = { 0, 6, 7, 8, 9, 10 };
    t->gensort = gensort[e->shape];
    switch (e->shape) {
    case NW_PTLPC_RADIAL:
    case NW_PTLPC_ROTOR:
        t->variable_start[0] = e->radius;
        t->variable_start[2] = (float)(e->tilt * TURN);
        t->variable_start[1] = (float)(e->turn * TURN);
        if (e->shape == NW_PTLPC_RADIAL) {
            if (e->given & 1ull << NW_PTLPC_W_TILT_SPREAD) {
                interval(e->tilt_spread, TURN, &t->variable_emit[2], &t->variable_emit_ranscale[2]);
            }
            if (e->given & 1ull << NW_PTLPC_W_TURN_SPREAD) {
                interval(e->turn_spread, TURN, &t->variable_emit[1], &t->variable_emit_ranscale[1]);
            }
        } else {
            t->variable_emit[2] = (float)(e->tilt_step * TURN);
            t->variable_emit[1] = (float)(e->turn_step * TURN);
        }
        if (e->given & 1ull << NW_PTLPC_W_SPEED) {
            interval(e->speed, 1.0, &t->variable_emit[0], &t->variable_emit_ranscale[0]);
        }
        break;
    case NW_PTLPC_ELLIPSOID:
        memcpy(t->variable_start, e->axes, sizeof(e->axes));
        break;
    default:
        if (e->given & 1ull << NW_PTLPC_W_START) {
            for (int a = 0; a < 3; a++) {
                double mm[2] = { e->start[a], e->start[3 + a] };
                interval(mm, 1.0, &t->variable_start[a], &t->variable_start_ranscale[a]);
            }
        }
        break;
    }
    if (e->shape != NW_PTLPC_RADIAL && e->shape != NW_PTLPC_ROTOR && (e->given & 1ull << NW_PTLPC_W_VELOCITY)) {
        for (int a = 0; a < 3; a++) {
            double mm[2] = { e->velocity[a], e->velocity[3 + a] };
            interval(mm, 1.0, &t->variable_emit[a], &t->variable_emit_ranscale[a]);
        }
    }
    float uv[4];
    for (int i = 0; i < 4; i++) {
        double sixteenths = (double)e->rect[i] * 16.0;
        if (sixteenths != nearbyint(sixteenths) && !pc) {
            return fail(o, "rect values are multiples of 1/16");
        }
        uv[i] = (float)((double)e->rect[i] + UV_BIAS);
    }
    t->u1 = uv[0];
    t->v1 = uv[1];
    t->u2 = uv[2];
    t->v2 = uv[3];
    int mat = material(e);
    if (mat < 0) {
        return fail(o, "blend, depth_test, depth_write and filter are not one of the game's 7 materials");
    }
    t->mat = (int8_t)mat;
    t->jibxfreq = e->wobble_freq[0];
    t->jibxamp = (float)(e->wobble_amp[0] * NW_PTLPC_K_X);
    t->jibyfreq = e->wobble_freq[1];
    t->jibyamp = (float)(e->wobble_amp[1] * NW_PTLPC_K_Y);
    for (int c = 0; c < NW_PTLPC_ENVELOPES; c++) {
        if (!envelope(o, arena, &e->curves[c], c, t)) {
            return false;
        }
    }
    if (e->spheres && !pc) {
        const NwPtlPCCurve *c = &e->curves[NW_PTLPC_SPHERE];
        if (c->count > 8 || c->keys[0].t > 0.0f || c->keys[c->count - 1].t < 1.0f) {
            return fail(o, "sphere_radius has at most 8 keys and covers the life from 0 to 1");
        }
        for (uint32_t i = 0; i < 8; i++) {
            const NwPtlPCKey *k = &c->keys[i < c->count ? i : c->count - 1];
            t->sphereslot[i][0] = k->t;
            t->sphereslot[i][1] = (float)k->v[0];
        }
        t->numspheres = (int8_t)e->spheres;
    }
    if (pc) {
        return true; /* sounds and spheres: the runtime's */
    }
    if (e->sound_count > RETAIL_SOUNDS) {
        return fail(o, "more than %d sounds", RETAIL_SOUNDS);
    }
    for (uint32_t i = 0; i < RETAIL_SOUNDS; i++) {
        t->sounds[i][0] = -1;
        if (i >= e->sound_count) {
            continue;
        }
        const NwPtlPCSound *s = &e->sounds[i];
        int32_t delay = 0;
        if (s->has_interval && !frames(o, s->interval, "sound interval", 0, 0x7FFFFFFF, &delay)) {
            return false;
        }
        t->sounds[i][0] = s->id;
        t->sounds[i][1] = s->event + 1; /* start 1, stop 2, particle 3, repeat 4 */
        t->sounds[i][2] = delay;
    }
    return true;
}

static bool emitter_retail(const Out *o, const NwPtlPCEmitter *m, NwPtlPCRetailEmitter *r)
{
    size_t n = strlen(m->effect);
    if (n > 16) {
        return fail(o, "emitter at line %d: the effect name is longer than 16 bytes", m->line);
    }
    memcpy(r->name, m->effect, n);
    memcpy(r->pos, m->pos, sizeof(r->pos));
    r->emitrotz = binary_angle(m->aim[0]);
    r->emitroty = binary_angle(m->aim[1]);
    r->rotz = binary_angle(m->orient[0]);
    r->roty = binary_angle(m->orient[1]);
    if (!frames(o, m->delay, "emitter delay", -0x7FFFFFFF, 0x7FFFFFFF, &r->offset)) {
        return false;
    }
    r->switchtype = m->switch_id >= 0 ? 1 : 0;
    r->switchid = m->switch_id;
    r->switchvar = 0.0f;
    r->bounceoffset = m->bounce[0];
    r->bouncefactor = m->bounce[1];
    r->refrotz = binary_angle(m->bounce_rot[0]);
    r->refroty = binary_angle(m->bounce_rot[1]);
    if (m->group < -32768 || m->group > 32767) {
        return fail(o, "emitter at line %d: group out of range", m->line);
    }
    r->group = (int16_t)m->group;
    return true;
}

bool NwPtlPCRetail(const NwPtlPCFile *file, NwPtlPCRetailType **types, NwPtlPCRetailEmitter **emitters,
                   NUCOREPCERROR_s *error)
{
    Out o = { NULL, NULL, error };
    bool pc = file->mode == NW_PTLPC_MODE_PC;
    if (file->effect_count > RETAIL_TYPES || (file->emitter_count > RETAIL_EMITTERS && !pc)) {
        return fail(&o, "%u effects and %u emitters: at most %d and %d", file->effect_count, file->emitter_count,
                    RETAIL_TYPES, RETAIL_EMITTERS);
    }
    *types = file->effect_count ? NuCorePCArenaAlloc(file->arena, file->effect_count, sizeof(**types)) : NULL;
    *emitters = file->emitter_count ? NuCorePCArenaAlloc(file->arena, file->emitter_count, sizeof(**emitters)) : NULL;
    if ((file->effect_count && !*types) || (file->emitter_count && !*emitters)) {
        return fail(&o, "out of memory");
    }
    /* The game's thread rounds towards zero; the scaled values round to nearest, as tools/ptl_convert.py does. */
    int rounding = fegetround();
    fesetround(FE_TONEAREST);
    bool ok = true;
    for (uint32_t i = 0; ok && i < file->effect_count; i++) {
        o.effect = &file->effects[i];
        ok = effect_retail(&o, file->arena, &file->effects[i], &(*types)[i], pc);
    }
    o.effect = NULL;
    for (uint32_t i = 0; ok && !pc && i < file->emitter_count; i++) {
        ok = emitter_retail(&o, &file->emitters[i], &(*emitters)[i]); /* mode pc: the runtime places its own */
    }
    fesetround(rounding);
    return ok;
}
