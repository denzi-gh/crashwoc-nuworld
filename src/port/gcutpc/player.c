/* A movie played (nugcutpc_player.h): the current shot on the old engine's clock, the shots beside it on theirs,
   and what the host is told as they go. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "port/gcutpc/nugcutpc_player.h"

#define FIRST_FRAME 1.0f
#define FRAMES_PER_SECOND 30.0f /* the host's speed is in frames at this rate */

/* A shot's clock, as instNuGCutSceneUpdate keeps it. */
typedef struct Clock {
    const NUGCUTPCSHOT_s *shot;
    float time;
    bool started, running, looping;
} Clock;

typedef enum { REACHED_NONE, REACHED_END } Reached;

struct instNUGCUTPCMOVIE_s {
    const NUGCUTPCMOVIEDEF_s *def;
    const NUGCUTPCPLAYHOST_s *host;
    uint32_t index;
    Clock main;
    Clock beside[8];
    uint32_t beside_count;
    bool held, finished;
    uint32_t *fired;   /* a bit per event and frame sound of the current shot: due once each time it starts */
    uint32_t fired_words;
};

static float duration_of(const NUGCUTPCSHOT_s *shot)
{
    return NuGCutPCSceneDuration(shot->scene);
}

static float rate_of(const NUGCUTPCSHOT_s *shot)
{
    return shot->config->fpsec / FRAMES_PER_SECOND;
}

static void clock_start(Clock *c, const NUGCUTPCSHOT_s *shot, bool looping)
{
    *c = (Clock){.shot = shot, .time = FIRST_FRAME, .started = false, .running = true, .looping = looping};
}

/* One update: the first after a start only starts it; then time on by speed; at the end the overrun (at most a whole
   shot) left to the caller to carry, or the shot looped by it, or stopped. */
static Reached clock_update(Clock *c, float speed, float *overrun)
{
    if (!c->running) return REACHED_NONE;
    if (!c->started) {
        c->started = true;
        return REACHED_NONE;
    }
    float duration = duration_of(c->shot);
    c->time += speed * rate_of(c->shot);
    if (c->time < FIRST_FRAME) {
        c->time = FIRST_FRAME;
        return REACHED_NONE;
    }
    if (c->time < duration) return REACHED_NONE;
    float over = c->time - duration;
    if (duration < over) over = 0;
    *overrun = over;
    return REACHED_END;
}

static void fire_reset(instNUGCUTPCMOVIE_s *inst)
{
    const NUGCUTPCCONFIG_s *cfg = inst->main.shot->config;
    uint32_t bits = cfg->event_count + cfg->sfx_count;
    uint32_t words = (bits + 31) / 32;
    if (words > inst->fired_words) {
        uint32_t *more = realloc(inst->fired, words * sizeof(*more));
        if (!more) return; /* without the bits every event can only be due again: none is lost */
        inst->fired = more;
        inst->fired_words = words;
    }
    if (inst->fired) memset(inst->fired, 0, inst->fired_words * sizeof(*inst->fired));
}

static bool fire_once(instNUGCUTPCMOVIE_s *inst, uint32_t bit)
{
    if (!inst->fired || bit / 32 >= inst->fired_words) return true;
    uint32_t mask = 1u << (bit % 32);
    if (inst->fired[bit / 32] & mask) return false;
    inst->fired[bit / 32] |= mask;
    return true;
}

/* The current shot's events and frame sounds whose frame the time has reached, each once a start. */
static void due(instNUGCUTPCMOVIE_s *inst)
{
    const NUGCUTPCPLAYHOST_s *h = inst->host;
    const NUGCUTPCCONFIG_s *cfg = inst->main.shot->config;
    float now = inst->main.time;
    for (uint32_t i = 0; i < cfg->sfx_count; i++) {
        const NUGCUTPCSFX_s *s = &cfg->sfx[i];
        if (isnan(s->frame) || s->frame > now || !fire_once(inst, cfg->event_count + i)) continue;
        if (h->sound) h->sound(h->context, inst->index, s);
    }
    for (uint32_t i = 0; i < cfg->event_count; i++) {
        if (cfg->events[i].frame > now || !fire_once(inst, i)) continue;
        if (h->event) h->event(h->context, inst->index, cfg->events[i].name);
    }
}

/* Shot index from overrun frames on: its clock, the shots beside it, its sounds without a frame and its music. */
static void shot_start(instNUGCUTPCMOVIE_s *inst, uint32_t index, float overrun, bool started)
{
    const NUGCUTPCPLAYHOST_s *h = inst->host;
    const NUGCUTPCSHOT_s *shot = NuGCutPCMovieShot(inst->def, index);
    inst->index = index;
    clock_start(&inst->main, shot, shot->config->looping);
    inst->main.time += overrun;
    inst->main.started = started;
    Clock before[sizeof(inst->beside) / sizeof(*inst->beside)];
    uint32_t before_count = inst->beside_count;
    memcpy(before, inst->beside, sizeof(before));
    inst->beside_count = 0;
    for (uint32_t i = 0; i < shot->beside_count && i < sizeof(inst->beside) / sizeof(*inst->beside); i++) {
        clock_start(&inst->beside[i], shot->beside[i], shot->config->beside[i].looping);
        for (uint32_t j = 0; j < before_count; j++) /* already playing: it goes on */
            if (!strcmp(before[j].shot->base, shot->beside[i]->base)) inst->beside[i] = before[j];
        inst->beside_count++;
    }
    fire_reset(inst);
    if (h->shot_start) h->shot_start(h->context, index);
    bool sound = false;
    for (uint32_t i = 0; i < shot->config->sfx_count; i++) {
        const NUGCUTPCSFX_s *s = &shot->config->sfx[i];
        if (!isnan(s->frame)) continue;
        sound = true;
        if (h->sound) h->sound(h->context, index, s);
    }
    if (shot->config->music != NUGCUTPC_NOT_GIVEN && h->music) h->music(h->context, shot->config->music);
    inst->held = shot->config->holdaudio && sound;
    due(inst);
}

instNUGCUTPCMOVIE_s *instNuGCutPCMovieCreate(const NUGCUTPCMOVIEDEF_s *movie, const NUGCUTPCPLAYHOST_s *host)
{
    if (!movie || !host || !NuGCutPCMovieShotCount(movie)) return NULL;
    instNUGCUTPCMOVIE_s *inst = calloc(1, sizeof(*inst));
    if (!inst) return NULL;
    inst->def = movie;
    inst->host = host;
    inst->main.shot = NuGCutPCMovieShot(movie, 0);
    inst->main.time = FIRST_FRAME;
    return inst;
}

void instNuGCutPCMovieDestroy(instNUGCUTPCMOVIE_s *inst)
{
    if (!inst) return;
    free(inst->fired);
    free(inst);
}

void instNuGCutPCMovieStart(instNUGCUTPCMOVIE_s *inst)
{
    inst->finished = false;
    shot_start(inst, 0, 0, false);
}

void instNuGCutPCMovieUpdateBeside(instNUGCUTPCMOVIE_s *inst, float speed)
{
    if (!inst || inst->finished) return;
    const NUGCUTPCPLAYHOST_s *h = inst->host;
    for (uint32_t i = 0; i < inst->beside_count; i++) {
        Clock *c = &inst->beside[i];
        float over;
        if (clock_update(c, speed, &over) != REACHED_END) continue;
        if (c->looping) {
            c->time = FIRST_FRAME + over;
            if (h->beside_loop) h->beside_loop(h->context, i);
        } else {
            c->time = duration_of(c->shot);
            c->running = false;
        }
    }
}

void instNuGCutPCMovieUpdate(instNUGCUTPCMOVIE_s *inst, float speed)
{
    instNuGCutPCMovieUpdateBeside(inst, speed);
    instNuGCutPCMovieUpdateShot(inst, speed);
}

void instNuGCutPCMovieSeek(instNUGCUTPCMOVIE_s *inst, float time)
{
    if (!inst || inst->finished) return;
    inst->main.time = time;
    const NUGCUTPCCONFIG_s *cfg = inst->main.shot->config;
    for (uint32_t i = 0; i < cfg->sfx_count; i++)
        if (!isnan(cfg->sfx[i].frame) && cfg->sfx[i].frame <= time) fire_once(inst, cfg->event_count + i);
    for (uint32_t i = 0; i < cfg->event_count; i++)
        if (cfg->events[i].frame <= time) fire_once(inst, i);
}

void instNuGCutPCMovieUpdateShot(instNUGCUTPCMOVIE_s *inst, float speed)
{
    if (!inst || inst->finished || !inst->main.running) return;
    const NUGCUTPCPLAYHOST_s *h = inst->host;
    if (inst->held) {
        if (h->audio_started && !h->audio_started(h->context, inst->index)) return;
        inst->held = false;
    }
    float over = 0;
    Reached r = clock_update(&inst->main, speed, &over);
    due(inst);
    if (r != REACHED_END) return;
    const NUGCUTPCSHOT_s *shot = inst->main.shot;
    if (h->shot_end) h->shot_end(h->context, inst->index, shot->config->on_end);
    if (inst->index + 1 < NuGCutPCMovieShotCount(inst->def)) {
        shot_start(inst, inst->index + 1, over, true);
    } else if (inst->main.looping) {
        inst->main.time = FIRST_FRAME + over;
        fire_reset(inst); /* a loop plays its frame sounds and events again */
        if (h->shot_loop) h->shot_loop(h->context, inst->index);
        due(inst);
    } else {
        inst->main.time = duration_of(shot);
        inst->main.running = false;
        inst->finished = true;
    }
}

bool instNuGCutPCMovieSkip(instNUGCUTPCMOVIE_s *inst)
{
    if (!inst || inst->finished) return false;
    const NUGCUTPCCONFIG_s *cfg = inst->main.shot->config;
    if (!cfg->skip_given || !cfg->skip_on) return false;
    float duration = duration_of(inst->main.shot);
    float to = isnan(cfg->skip_to) ? duration : cfg->skip_to;
    if (to < FIRST_FRAME) to = FIRST_FRAME;
    if (to > duration) to = duration;
    if (to > inst->main.time) inst->main.time = to;
    inst->main.started = true;
    inst->held = false;
    due(inst);
    return true;
}

uint32_t instNuGCutPCMovieShotIndex(const instNUGCUTPCMOVIE_s *inst)
{
    return inst->index;
}

const NUGCUTPCSHOT_s *instNuGCutPCMovieShot(const instNUGCUTPCMOVIE_s *inst)
{
    return inst->main.shot;
}

float instNuGCutPCMovieTime(const instNUGCUTPCMOVIE_s *inst)
{
    return inst->main.time;
}

bool instNuGCutPCMovieHeld(const instNUGCUTPCMOVIE_s *inst)
{
    return inst->held;
}

bool instNuGCutPCMovieFinished(const instNUGCUTPCMOVIE_s *inst)
{
    return inst->finished;
}

uint32_t instNuGCutPCMovieBesideCount(const instNUGCUTPCMOVIE_s *inst)
{
    return inst->beside_count;
}

const NUGCUTPCSHOT_s *instNuGCutPCMovieBesideShot(const instNUGCUTPCMOVIE_s *inst, uint32_t beside)
{
    return beside < inst->beside_count ? inst->beside[beside].shot : NULL;
}

float instNuGCutPCMovieBesideTime(const instNUGCUTPCMOVIE_s *inst, uint32_t beside)
{
    return beside < inst->beside_count ? inst->beside[beside].time : NAN;
}

bool instNuGCutPCMovieSubtitle(const instNUGCUTPCMOVIE_s *inst, const NUGCUTPCSUBTITLE_s **block, float *since,
                               float *left)
{
    const NUGCUTPCCONFIG_s *cfg = inst->main.shot->config;
    float now = inst->main.time;
    for (uint32_t i = 0; i < cfg->subtitle_count; i++) {
        const NUGCUTPCSUBTITLE_s *s = &cfg->subtitles[i];
        if (now < s->start_time || now >= s->end_time) continue; /* NAN: no bound */
        if (!s->text && s->text_id == NUGCUTPC_NOT_GIVEN) continue;
        *block = s;
        *since = isnan(s->start_time) ? INFINITY : (now - s->start_time) / cfg->fpsec;
        *left = isnan(s->end_time) ? INFINITY : (s->end_time - now) / cfg->fpsec;
        return true;
    }
    return false;
}
