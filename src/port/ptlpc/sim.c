/* Mode pc (docs/formats/ptl.md): NuWorld's own particle runtime. Nothing of the game's runtime survives here:
   no 60 Hz frame clock, no pools of 32, no key shared by every emitter of a type, no game random numbers. Particles are
   born at their exact time within a step, from where the emitter was at that time; they live in the world or in the
   emitter's space; pools grow with what an effect asks. Their motion is the render path's closed form
   (p0 + v t + g t^2 / 2), so a particle is a birth and never needs a step of its own. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "port/ptlpc/ptlpc.h"

#define TAU 6.28318530717958647692

static float rnd(uint32_t *s)
{
    uint32_t x = *s ? *s : 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return (float)(x >> 8) * (1.0f / 16777216.0f);
}

static float within(uint32_t *s, double lo, double hi)
{
    return (float)(lo + (hi - lo) * rnd(s));
}

/* The game's vector rotations (NuVecRotateZ, NuVecRotateY), in radians. */
static void rot_z(float v[3], double a)
{
    float c = (float)cos(a), s = (float)sin(a), x = v[0];
    v[0] = x * c - v[1] * s;
    v[1] = x * s + v[1] * c;
}

static void rot_y(float v[3], double a)
{
    float c = (float)cos(a), s = (float)sin(a), x = v[0];
    v[0] = x * c + v[2] * s;
    v[2] = v[2] * c - x * s;
}

/* v times a 3x3 matrix of row vectors (the game's convention). */
static void mul3(const float v[3], const float m[9], float out[3])
{
    float x = v[0], y = v[1], z = v[2];
    for (int j = 0; j < 3; j++) {
        out[j] = x * m[j] + y * m[3 + j] + z * m[6 + j];
    }
}

static const float identity[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };

static bool has(const NwPtlPCEffect *fx, int word)
{
    return (fx->given >> word) & 1;
}

/* A new particle's start and velocity in the emitter's space, as the effect's shape makes them. */
static void shape(NwPtlPCRun *r, float start[3], float vel[3])
{
    const NwPtlPCEffect *fx = r->fx;
    uint32_t *s = &r->rng;
    switch (fx->shape) {
    case NW_PTLPC_RADIAL:
    case NW_PTLPC_ROTOR: {
        double tilt = fx->tilt, turn = fx->turn;
        if (fx->shape == NW_PTLPC_RADIAL) {
            tilt += within(s, fx->tilt_spread[0], fx->tilt_spread[1]);
            turn += within(s, fx->turn_spread[0], fx->turn_spread[1]);
        } else {
            tilt += r->tilt_rotor;
            turn += r->turn_rotor;
            r->tilt_rotor = fmod(r->tilt_rotor + fx->tilt_step, TAU);
            r->turn_rotor = fmod(r->turn_rotor + fx->turn_step, TAU);
        }
        float dir[3] = { 0.0f, 1.0f, 0.0f };
        rot_z(dir, tilt);
        rot_y(dir, turn);
        float speed = fx->push + within(s, fx->speed[0], fx->speed[1]);
        for (int k = 0; k < 3; k++) {
            start[k] = dir[k] * fx->radius;
            vel[k] = dir[k] * speed;
        }
        break;
    }
    case NW_PTLPC_ELLIPSOID: {
        float v[3] = { 0.0f, rnd(s), 0.0f };
        rot_z(v, rnd(s) * TAU);
        rot_y(v, rnd(s) * (TAU / 2.0));
        for (int k = 0; k < 3; k++) {
            start[k] = v[k] * fx->axes[k];
            vel[k] = within(s, fx->velocity[k], fx->velocity[3 + k]);
        }
        vel[1] += fx->push;
        break;
    }
    default:
        for (int k = 0; k < 3; k++) {
            start[k] = within(s, fx->start[k], fx->start[3 + k]);
            vel[k] = within(s, fx->velocity[k], fx->velocity[3 + k]);
        }
        vel[1] += fx->push;
        break;
    }
}

static bool room(NwPtlPCRun *r)
{
    if (has(r->fx, NW_PTLPC_W_MAX) && r->count >= (uint32_t)r->fx->max) {
        /* full: the oldest gives its place, as in the game */
        memmove(r->parts, r->parts + 1, (r->count - 1) * sizeof(*r->parts));
        r->count--;
    }
    if (r->count < r->cap) {
        return true;
    }
    uint32_t cap = r->cap ? r->cap * 2 : 32;
    NwPtlPCParticle *parts = realloc(r->parts, cap * sizeof(*parts));
    if (!parts) {
        return false;
    }
    r->parts = parts;
    r->cap = cap;
    return true;
}

/* A particle born at birth, from at (the emitter's place then), with the aim emit and the frame orient. */
static void born(NwPtlPCRun *r, double birth, const float at[3], const float emit[9], const float orient[9])
{
    if (!room(r)) {
        return;
    }
    float start[3], vel[3], s[3], v[3];
    shape(r, start, vel);
    mul3(start, emit, s);
    mul3(vel, emit, v);
    NwPtlPCParticle *p = &r->parts[r->count++];
    if (r->fx->space == NW_PTLPC_LOCAL && !r->burst) {
        memcpy(p->pos, s, sizeof(s));
        memcpy(p->mom, v, sizeof(v));
    } else {
        mul3(s, orient, p->pos);
        mul3(v, orient, p->mom);
        for (int k = 0; k < 3; k++) {
            p->pos[k] += at[k];
        }
    }
    p->birth = (float)birth;
    /* life_var changes the duration. The particle's lifetime clock uses 64 units regardless of curve resolution. */
    float life = has(r->fx, NW_PTLPC_W_LIFE_VAR) ? r->fx->life * within(&r->rng, r->fx->life_var[0], r->fx->life_var[1])
                                                 : r->fx->life;
    p->rate = 64.0f / life;
}

static void sounds(NwPtlPCSim *sim, NwPtlPCRun *r, int event, double now)
{
    for (uint32_t i = 0; i < r->fx->sound_count && i < 4; i++) {
        const NwPtlPCSound *s = &r->fx->sounds[i];
        if (s->event != event || !sim->sound) {
            continue;
        }
        bool timed = event == NW_PTLPC_SOUND_PARTICLE || event == NW_PTLPC_SOUND_REPEAT;
        if (timed && now < r->sound_next[i]) {
            continue;
        }
        sim->sound(sim->user, r->pos, s->id);
        if (timed) {
            r->sound_next[i] = (float)(now + (s->has_interval ? s->interval : 0.0f));
        }
    }
}

static void phase_start(NwPtlPCSim *sim, NwPtlPCRun *r, bool on, double now)
{
    const NwPtlPCEffect *fx = r->fx;
    r->on = on;
    if (!has(fx, NW_PTLPC_W_CYCLE) && r->instances <= 0) {
        /* no cycle: on for good, but a finite shot's cycles are the default one (on a frame) */
        r->phase = INFINITY;
    } else {
        int k = on ? 0 : 1;
        r->phase = fx->cycle[k] + (fx->cycle_values == 4 ? rnd(&r->rng) * fx->cycle[2 + k] : 0.0f);
        if (r->phase <= 0.0f) {
            r->phase = on ? NW_PTLPC_MIN_ON : 0.0f;
        }
    }
    sounds(sim, r, on ? NW_PTLPC_SOUND_START : NW_PTLPC_SOUND_STOP, now);
}

NwPtlPCRun *NwPtlPCSimAdd(NwPtlPCSim *sim, const NwPtlPCEffect *fx, int32_t key, uint32_t seed)
{
    NwPtlPCRun *r = NULL;
    for (uint32_t i = 0; i < sim->nruns && !r; i++) {
        r = sim->runs[i].used ? NULL : &sim->runs[i];
    }
    if (!r) {
        if (sim->nruns == sim->cap) {
            uint32_t cap = sim->cap ? sim->cap * 2 : 64;
            NwPtlPCRun *runs = realloc(sim->runs, cap * sizeof(*runs));
            if (!runs) {
                return NULL;
            }
            /* the bridge keeps keys, not pointers: moving the array is safe */
            sim->runs = runs;
            sim->cap = cap;
        }
        r = &sim->runs[sim->nruns++];
        memset(r, 0, sizeof(*r));
    }
    NwPtlPCParticle *parts = r->parts;
    uint32_t cap = r->cap;
    memset(r, 0, sizeof(*r));
    r->parts = parts;
    r->cap = cap;
    r->fx = fx;
    r->key = key;
    r->used = true;
    r->rng = seed * 2654435761u + 0x6D2B79F5u;
    memcpy(r->emit, identity, sizeof(identity));
    memcpy(r->orient, identity, sizeof(identity));
    r->phase = -1.0f; /* the first cycle starts after the delay */
    for (int i = 0; i < 8; i++) {
        r->spheres[i].born = -1e30f;
    }
    return r;
}

void NwPtlPCSimFree(NwPtlPCSim *sim, NwPtlPCRun *r)
{
    (void)sim;
    r->used = false;
    r->count = 0;
    r->key = -1;
}

void NwPtlPCSimReset(NwPtlPCSim *sim)
{
    for (uint32_t i = 0; i < sim->nruns; i++) {
        free(sim->runs[i].parts);
    }
    free(sim->runs);
    sim->runs = NULL;
    sim->nruns = sim->cap = 0;
    sim->clock = 0.0;
    free(sim->deaths);
    sim->deaths = NULL;
    sim->ndeaths = sim->deathcap = 0;
}

double NwPtlPCTrailTail(const NwPtlPCEffect *fx)
{
    return has(fx, NW_PTLPC_W_TRAIL) ? (double)fx->trail_count * fx->trail_time : 0.0;
}

/* particle p of run r ends its life at when: where it is then, in the world. */
static void died(NwPtlPCSim *sim, const NwPtlPCRun *r, const NwPtlPCParticle *p, double when)
{
    if (sim->ndeaths == sim->deathcap) {
        uint32_t cap = sim->deathcap ? sim->deathcap * 2 : 64;
        NwPtlPCDeath *deaths = realloc(sim->deaths, cap * sizeof(*deaths));
        if (!deaths) {
            return;
        }
        sim->deaths = deaths;
        sim->deathcap = cap;
    }
    const float t = (float)(when - p->birth);
    float at[3] = { p->pos[0] + p->mom[0] * t, p->pos[1] + p->mom[1] * t + r->fx->gravity * 0.5f * t * t,
                    p->pos[2] + p->mom[2] * t };
    NwPtlPCDeath *d = &sim->deaths[sim->ndeaths++];
    d->fx = r->fx;
    d->tag = r->tag;
    d->when = when;
    if (r->fx->space == NW_PTLPC_LOCAL && !r->burst) {
        mul3(at, r->orient, d->pos);
        for (int k = 0; k < 3; k++) {
            d->pos[k] += r->pos[k];
        }
    } else {
        memcpy(d->pos, at, sizeof(at));
    }
}

void NwPtlPCSimBurst(NwPtlPCSim *sim, NwPtlPCRun *r, const float pos[3], const float emit[9], const float orient[9],
                     int32_t count)
{
    /* a burst run's place is its last burst's: its distance from the camera (the order) and its sounds' */
    memcpy(r->pos, pos, sizeof(r->pos));
    memcpy(r->prev, pos, sizeof(r->prev));
    for (int32_t i = 0; i < count; i++) {
        born(r, sim->clock, pos, emit, orient);
    }
}

void NwPtlPCSimOffset(const NwPtlPCSim *sim, NwPtlPCRun *r, double offset)
{
    const NwPtlPCEffect *fx = r->fx;
    r->delay = 0.0f;
    r->phase = -1.0f;
    if (!has(fx, NW_PTLPC_W_CYCLE) || (fx->cycle_values == 4 && (fx->cycle[2] != 0.0f || fx->cycle[3] != 0.0f))) {
        return;
    }
    double period = (double)fx->cycle[0] + fx->cycle[1];
    if (period <= 0.0) {
        return;
    }
    double into = fmod(sim->clock - offset, period);
    if (into < 0.0) {
        into += period;
    }
    r->delay = into > 0.0 ? (float)(period - into) : 0.0f;
}

void NwPtlPCSimAim(float m[9], double tilt, double turn)
{
    for (int i = 0; i < 3; i++) {
        float v[3] = { 0.0f, 0.0f, 0.0f };
        v[i] = 1.0f;
        rot_z(v, tilt);
        rot_y(v, turn);
        memcpy(&m[i * 3], v, sizeof(v));
    }
}

static void emit_step(NwPtlPCSim *sim, NwPtlPCRun *r, float dt, bool allowed)
{
    const NwPtlPCEffect *fx = r->fx;
    double t0 = sim->clock;
    float at = 0.0f, left = dt;
    while (left > 0.0f) {
        if (r->delay > 0.0f) {
            float d = fminf(r->delay, left);
            r->delay -= d;
            at += d;
            left -= d;
            continue;
        }
        if (r->phase < 0.0f) {
            phase_start(sim, r, true, t0 + at);
        }
        float seg = fminf(r->phase, left);
        if (r->on && allowed && fx->rate > 0.0f) {
            double need = r->carry + (double)seg * fx->rate;
            double n = floor(need);
            for (double j = 1.0; j <= n; j++) {
                double off = at + (j - r->carry) / fx->rate; /* this birth's time within the step */
                float f = dt > 0.0f ? (float)(off / dt) : 1.0f, place[3];
                for (int k = 0; k < 3; k++) {
                    place[k] = r->prev[k] + (r->pos[k] - r->prev[k]) * f;
                }
                born(r, t0 + off, place, r->emit, r->orient);
                sounds(sim, r, NW_PTLPC_SOUND_PARTICLE, t0 + off);
            }
            r->carry = need - n;
        }
        if (r->on && allowed && fx->spheres > 0) {
            float due = fmaxf(r->sphere_next, 0.0f); /* when within the segment the next sphere is born */
            r->sphere_next -= seg;
            if (due <= seg) {
                NwPtlPCSphere *s = NULL;
                for (int i = 0; i < fx->spheres && !s; i++) {
                    s = t0 + at - r->spheres[i].born > fx->life ? &r->spheres[i] : NULL;
                }
                s = s ? s : &r->spheres[0];
                float up[3] = { 0.0f, fx->push, 0.0f }, d[3];
                mul3(up, r->emit, d);
                mul3(d, r->orient, s->dir);
                memcpy(s->origin, r->pos, sizeof(s->origin));
                s->born = (float)(t0 + at + due);
                r->sphere_next = fx->life / (float)fx->spheres - (seg - due);
            }
        }
        if (r->on) {
            sounds(sim, r, NW_PTLPC_SOUND_REPEAT, t0 + at);
        }
        r->phase -= seg;
        at += seg;
        left -= seg;
        if (r->phase <= 0.0f && isfinite(r->phase)) {
            if (r->on && r->instances > 0 && --r->instances == 0) {
                r->on = false;
                r->phase = INFINITY; /* done: no more cycles; freed once its particles are gone */
                r->instances = -1;
                sounds(sim, r, NW_PTLPC_SOUND_STOP, t0 + at);
                break;
            }
            phase_start(sim, r, !r->on, t0 + at);
        }
    }
}

void NwPtlPCSimStep(NwPtlPCSim *sim, float dt, bool (*switch_on)(void *user, int32_t id))
{
    double end = sim->clock + dt;
    sim->ndeaths = 0;
    for (uint32_t i = 0; i < sim->nruns; i++) {
        NwPtlPCRun *r = &sim->runs[i];
        if (!r->used) {
            continue;
        }
        /* the particles gone by the end of the step, the others kept in their order (oldest first); with life_var
           a younger one may go before an older one. Kept on for their trail's last copy; with on_death,
           each one ending its life in this step is listed. */
        const double tail = NwPtlPCTrailTail(r->fx);
        const bool deaths = has(r->fx, NW_PTLPC_W_ON_DEATH);
        uint32_t kept = 0;
        for (uint32_t j = 0; j < r->count; j++) {
            if (deaths) {
                const double when = r->parts[j].birth + NW_PTLPC_GONE / r->parts[j].rate;
                if (when > sim->clock && when <= end) {
                    died(sim, r, &r->parts[j], when);
                }
            }
            if ((end - tail - r->parts[j].birth) * r->parts[j].rate <= NW_PTLPC_GONE) {
                if (kept != j) {
                    r->parts[kept] = r->parts[j];
                }
                kept++;
            }
        }
        r->count = kept;
        if (r->burst) {
            continue;
        }
        if (r->instances < 0) {
            if (!r->count) {
                NwPtlPCSimFree(sim, r);
            }
            continue;
        }
        const NwPtlPCEffect *fx = r->fx;
        float dist = sim->distance ? sim->distance(sim->user, r->pos) : 0.0f;
        /* repeat: the particles are round the camera wherever the emitter is, so no emit_range */
        bool ranged = !has(fx, NW_PTLPC_W_REPEAT);
        bool allowed = (!ranged || (dist >= fx->emit_range[0] && dist <= fx->emit_range[1])) &&
                       (!sim->group || !r->group || r->group == sim->group) &&
                       (!r->switched || !switch_on || switch_on(sim->user, r->switch_id));
        emit_step(sim, r, dt, allowed);
        memcpy(r->prev, r->pos, sizeof(r->prev));
    }
    sim->clock = end;
}

int32_t NwPtlPCSimCollide(const NwPtlPCSim *sim, const float pos[3], float radius)
{
    for (uint32_t i = 0; i < sim->nruns; i++) {
        const NwPtlPCRun *r = &sim->runs[i];
        if (!r->used || r->fx->spheres <= 0) {
            continue;
        }
        for (int j = 0; j < r->fx->spheres && j < 8; j++) {
            const NwPtlPCSphere *s = &r->spheres[j];
            float age = (float)(sim->clock - s->born);
            if (age < 0.0f || age > r->fx->life) {
                continue;
            }
            float size = (float)NwPtlPCCurveAt(&r->fx->curves[NW_PTLPC_SPHERE], 0, age / r->fx->life), d2 = 0.0f;
            for (int k = 0; k < 3; k++) {
                float c = s->origin[k] + s->dir[k] * age + (k == 1 ? r->fx->gravity * 0.5f * age * age : 0.0f);
                d2 += (pos[k] - c) * (pos[k] - c);
            }
            if (d2 < (radius + size) * (radius + size)) {
                return r->key;
            }
        }
    }
    return -1;
}
