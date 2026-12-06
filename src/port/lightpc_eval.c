/* Mode pc (docs/lgt-spec.md, paragraph 7): the level's lights evaluated at an object's centre, chosen by what they
   give there, smoothed across frames per object, and handed to the PC render path (gfx/pclit.h) as one block:
   ambient, the sun and two zones, up to eight points or spots, all lit per pixel. Phase 4: each light's intensity
   times its live factor (lightpc_anim.c), and the level's shadowed spots and point lights listed for the renderer. Unless the level
   wrote points, the block also says the object takes the level's lights in the world (world_list, below) where
   their grid reaches, every one per pixel: then the block's choice lights it only farther off. */
#include "port/lightpc.h"

#include <SDL3/SDL.h>
#include <math.h>

#include "game/gametypes.h"
#include "gfx/pclit.h"
#include "port/game.h"

/* STATES: far more objects than a frame lights. CROWDED: from there on, a new object first has the table give back
   the states of objects not lit for STALE frames (two seconds), so that a long level does not fill it for good. */
enum { CANDIDATES = 16, STATES = 1024, CROWDED = STATES * 3 / 4, STALE = 120, TELEPORT = 5 };

/* What the lights give at one point, before smoothing. */
typedef struct Eval {
    float ambient[3];
    float global[3]; /* the global ambient's part of ambient: an irradiance volume takes its place */
    float share;     /* that part's share */
    float dir[3][3], col[3][3]; /* the sun, then the two strongest zones */
    float shade;
    int candidates;
    struct { int light; float score; } candidate[CANDIDATES]; /* points, strongest first */
} Eval;

/* An object's smoothed lighting, keyed by its Nearest_Light_s. */
typedef struct State {
    const void *key;
    int frame;
    struct nuvec_s pos;
    float ambient[3], dir[3][3], col[3][3], shade;
    float global[3], share;
    int tracks;
    struct { int light; float weight; } track[CANDIDATES];
} State;

static State states[STATES];
static int states_used;
static int states_pruned = -1; /* the frame of the last prune: once a frame is enough */
static State overflow; /* the last object past STATES in one frame: lit without smoothing */

void nw_lightpc_eval_reset(void)
{
    SDL_zeroa(states);
    SDL_zero(overflow);
    states_used = 0;
    states_pruned = -1;
}

static float luminance(const float c[3])
{
    return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2];
}

static float falloff(const NwLightPC *l, float d)
{
    float x = d / l->radius;
    if (!(x < 1.0f)) {
        return 0.0f;
    }
    x = SDL_max(x, 0.0f);
    return l->falloff == NW_LIGHTPC_LINEAR ? 1.0f - x : (1.0f - x * x) * (1.0f - x * x);
}

static float distance(const struct nuvec_s *a, const struct nuvec_s *b)
{
    float x = a->x - b->x, y = a->y - b->y, z = a->z - b->z;
    return SDL_sqrtf(x * x + y * y + z * z);
}

static void radiance(const NwLightPC *l, float out[3])
{
    for (int k = 0; k < 3; k++) {
        out[k] = l->colour[k] * l->intensity * l->live;
    }
}

static float cosd(float degrees)
{
    return SDL_cosf(degrees * (SDL_PI_F / 180.0f));
}

/* How much of a spot's cone reaches pos, its outer edge widened by margin units at that distance (a hand or a foot
   may be in the light); 1 for any other light. As the shader's, before its smoothing. */
static float cone_at(const NwLightPC *l, const struct nuvec_s *pos, float margin)
{
    if (l->type != NW_LIGHTPC_SPOT) {
        return 1.0f;
    }
    struct nuvec_s v = { pos->x - l->pos.x, pos->y - l->pos.y, pos->z - l->pos.z };
    float d = SDL_sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
    if (d <= margin) {
        return 1.0f;
    }
    float c = (v.x * l->aim.x + v.y * l->aim.y + v.z * l->aim.z) / d;
    float widen = SDL_atanf(margin / d) * (180.0f / SDL_PI_F);
    float outer = cosd(SDL_min(l->cone[1] + widen, 179.0f)), inner = cosd(l->cone[0]);
    return SDL_clamp((c - outer) / SDL_max(inner - outer, 1e-3f), 0.0f, 1.0f);
}

/* The light's place among the level's shadowed lights, -1 none: a spot's in NwPcShadow.spot, a point light's in
   NwPcShadow.point after NW_PCSHADOW_SPOTS (NwPcLights.shadow). */
static int32_t shadow_slot(const NwLightPC *lights, uint32_t index)
{
    int32_t type = lights[index].type;
    if ((type != NW_LIGHTPC_SPOT && type != NW_LIGHTPC_POINT) || !lights[index].shadow) {
        return -1;
    }
    int32_t slot = 0;
    for (uint32_t i = 0; i < index; i++) {
        slot += lights[i].type == type && lights[i].shadow;
    }
    if (type == NW_LIGHTPC_SPOT) {
        return slot < NW_PCSHADOW_SPOTS ? slot : -1;
    }
    return slot < NW_PCSHADOW_POINTS ? NW_PCSHADOW_SPOTS + slot : -1;
}

static void eval(const struct nuvec_s *pos, Eval *e)
{
    uint32_t count;
    const NwLightPC *lights = nw_lightpc_lights(&count);
    float global_ambient[3] = { 0.0f, 0.0f, 0.0f }, local_ambient[3] = { 0.0f, 0.0f, 0.0f }, ambient_weight = 0.0f;
    NwLightPCSun sun;
    nw_lightpc_sun(&sun);
    struct { int light; float weight, score; } zone[2] = { { -1, 0.0f, 0.0f }, { -1, 0.0f, 0.0f } };
    SDL_zerop(e);
    e->shade = 1.0f;
    for (uint32_t i = 0; i < count; i++) {
        const NwLightPC *l = &lights[i];
        float c[3];
        radiance(l, c);
        if (l->global) {
            if (l->type == NW_LIGHTPC_AMBIENT) {
                SDL_memcpy(global_ambient, c, sizeof(c));
            }
            continue; /* the sun: nw_lightpc_sun, below */
        }
        float d = distance(pos, &l->pos);
        switch (l->type) {
        case NW_LIGHTPC_AMBIENT: {
            float w = falloff(l, d);
            if (w > ambient_weight) {
                ambient_weight = w;
                SDL_memcpy(local_ambient, c, sizeof(c));
            }
            break;
        }
        case NW_LIGHTPC_DIRECTIONAL: {
            float w = falloff(l, d), score = w * luminance(c);
            if (score > zone[1].score) {
                int at = score > zone[0].score ? 0 : 1;
                if (at == 0) {
                    zone[1] = zone[0];
                }
                zone[at].light = (int)i;
                zone[at].weight = w;
                zone[at].score = score;
            }
            break;
        }
        case NW_LIGHTPC_POINT:
        case NW_LIGHTPC_SPOT: {
            /* Reached within a metre of the centre: a hand or a foot may be in the light. */
            float score = luminance(c) * falloff(l, SDL_max(d - 1.0f, 0.0f)) * cone_at(l, pos, 1.0f);
            if (score <= 0.0f) {
                break;
            }
            int at = e->candidates < CANDIDATES ? e->candidates++ : CANDIDATES - 1;
            if (at == CANDIDATES - 1 && e->candidate[at].score >= score) {
                break;
            }
            while (at > 0 && e->candidate[at - 1].score < score) {
                e->candidate[at] = e->candidate[at - 1];
                at--;
            }
            e->candidate[at].light = (int)i;
            e->candidate[at].score = score;
            break;
        }
        case NW_LIGHTPC_SHADE:
            e->shade = SDL_min(e->shade, 1.0f - falloff(l, d) * l->live);
            break;
        }
    }
    for (int k = 0; k < 3; k++) {
        e->global[k] = global_ambient[k] * (1.0f - ambient_weight);
        e->ambient[k] = e->global[k] + local_ambient[k] * ambient_weight;
    }
    e->share = 1.0f - ambient_weight;
    float sun_share = 1.0f - (zone[0].light >= 0 ? zone[0].weight : 0.0f);
    e->dir[0][0] = sun.dir.x;
    e->dir[0][1] = sun.dir.y;
    e->dir[0][2] = sun.dir.z;
    for (int k = 0; k < 3; k++) {
        e->col[0][k] = sun.colour[k] * sun_share;
    }
    for (int z = 0; z < 2; z++) {
        if (zone[z].light < 0) {
            e->dir[1 + z][1] = 1.0f;
            continue;
        }
        const NwLightPC *l = &lights[zone[z].light];
        float c[3];
        radiance(l, c);
        e->dir[1 + z][0] = l->dir.x;
        e->dir[1 + z][1] = l->dir.y;
        e->dir[1 + z][2] = l->dir.z;
        for (int k = 0; k < 3; k++) {
            e->col[1 + z][k] = c[k] * zone[z].weight;
        }
    }
}

static State *state_for(const void *key)
{
    uint32_t h = (uint32_t)(((uintptr_t)key >> 4) * 2654435761u) % STATES;
    for (int n = 0; n < STATES; n++) {
        State *s = &states[(h + (uint32_t)n) % STATES];
        if (s->key == key || !s->key) {
            return s;
        }
    }
    return NULL;
}

/* The table without the objects nobody lit lately. The others keep their state, and so their smoothing; they move
   to the slots their keys ask for now, as an open-addressed table cannot just empty a slot in a chain. */
static void states_prune(int frame)
{
    static State kept[STATES];
    int count = 0;
    for (int i = 0; i < STATES; i++) {
        const State *s = &states[i];
        if (s->key && frame >= s->frame && frame - s->frame <= STALE) {
            kept[count++] = *s;
        }
    }
    SDL_zeroa(states);
    for (int i = 0; i < count; i++) {
        *state_for(kept[i].key) = kept[i];
    }
    states_used = count;
    states_pruned = frame;
}

/* The state as it is now, without smoothing: the points chosen, each whole. */
static void state_snap(State *s, const Eval *e, int points)
{
    SDL_memcpy(s->ambient, e->ambient, sizeof(s->ambient));
    SDL_memcpy(s->global, e->global, sizeof(s->global));
    s->share = e->share;
    SDL_memcpy(s->dir, e->dir, sizeof(s->dir));
    SDL_memcpy(s->col, e->col, sizeof(s->col));
    s->shade = e->shade;
    s->tracks = SDL_min(e->candidates, points);
    for (int i = 0; i < s->tracks; i++) {
        s->track[i].light = e->candidate[i].light;
        s->track[i].weight = 1.0f;
    }
}

/* k of the way to e: values, directions (renormalised), and the points fading in and out. */
static void state_step(State *s, const Eval *e, int points, float k)
{
    for (int c = 0; c < 3; c++) {
        s->ambient[c] += (e->ambient[c] - s->ambient[c]) * k;
        s->global[c] += (e->global[c] - s->global[c]) * k;
    }
    s->share += (e->share - s->share) * k;
    for (int slot = 0; slot < 3; slot++) {
        float len = 0.0f;
        for (int c = 0; c < 3; c++) {
            s->col[slot][c] += (e->col[slot][c] - s->col[slot][c]) * k;
            s->dir[slot][c] += (e->dir[slot][c] - s->dir[slot][c]) * k;
            len += s->dir[slot][c] * s->dir[slot][c];
        }
        len = SDL_sqrtf(len);
        for (int c = 0; c < 3 && len > 1e-6f; c++) {
            s->dir[slot][c] /= len;
        }
    }
    s->shade += (e->shade - s->shade) * k;
    int chosen = SDL_min(e->candidates, points);
    for (int i = 0; i < chosen; i++) {
        int t = 0;
        while (t < s->tracks && s->track[t].light != e->candidate[i].light) {
            t++;
        }
        if (t == s->tracks && s->tracks < CANDIDATES) {
            s->track[s->tracks].light = e->candidate[i].light;
            s->track[s->tracks].weight = 0.0f;
            s->tracks++;
        }
    }
    int kept = 0;
    for (int t = 0; t < s->tracks; t++) {
        bool wanted = false;
        for (int i = 0; i < chosen && !wanted; i++) {
            wanted = e->candidate[i].light == s->track[t].light;
        }
        float weight = s->track[t].weight + ((wanted ? 1.0f : 0.0f) - s->track[t].weight) * k;
        if (wanted || weight > 0.002f) {
            s->track[kept].light = s->track[t].light;
            s->track[kept].weight = weight;
            kept++;
        }
    }
    s->tracks = kept;
}

void nw_lightpc_get(const struct nuvec_s *pos, struct Nearest_Light_s *nl, int frame)
{
    const NwLightPCLevel *level = nw_lightpc_level();
    Eval e;
    nw_lightpc_animate();
    eval(pos, &e);
    State *s = state_for(nl);
    if ((!s || !s->key) && states_used >= CROWDED && states_pruned != frame) {
        states_prune(frame);
        s = state_for(nl);
    }
    if (!s) {
        s = &overflow;
        SDL_zerop(s);
    } else if (!s->key) {
        states_used++;
    }
    bool fresh = s->key != nl || distance(&s->pos, pos) > TELEPORT || frame < s->frame;
    if (fresh) {
        state_snap(s, &e, level->points);
    } else if (frame != s->frame) {
        float dt = (float)((double)(frame - s->frame) * nw_game_tick_seconds());
        float k = level->smoothing > 0.0f ? 1.0f - SDL_expf(-dt / level->smoothing) : 1.0f;
        state_step(s, &e, level->points, k);
    }
    s->key = nl;
    s->frame = frame;
    s->pos = *pos;
}

/* The renderer's block of a state (gfx/pclit.h): ambient, sun and zones, the points strongest first, times fade. */
static void state_block(const State *s, float fade, NwPcLights *out)
{
    uint32_t count;
    const NwLightPC *lights = nw_lightpc_lights(&count);
    const NwLightPCLevel *level = nw_lightpc_level();
    SDL_zerop(out);
    float scale = s->shade * fade;
    out->indirect[3] = s->share * scale;
    for (int k = 0; k < 3; k++) {
        out->ambient[k] = s->ambient[k] * scale;
        out->indirect[k] = s->global[k] * scale;
        for (int slot = 0; slot < 3; slot++) {
            out->dir[slot][k] = s->dir[slot][k];
            out->col[slot][k] = s->col[slot][k] * scale;
        }
    }
    out->shading[0] = 1.0f; /* per pixel */
    out->shading[1] = level->wrap;
    out->shading[2] = level->rim;
    out->shading[3] = level->specular;
    out->world[0] = level->chosen ? 0.0f : 1.0f;
    out->world[1] = fade;
    int order[CANDIDATES], n = 0;
    for (int t = 0; t < s->tracks; t++) {
        if (s->track[t].light < 0 || (uint32_t)s->track[t].light >= count) {
            continue;
        }
        int at = n++;
        while (at > 0 && s->track[order[at - 1]].weight < s->track[t].weight) {
            order[at] = order[at - 1];
            at--;
        }
        order[at] = t;
    }
    n = SDL_min(n, SDL_min(level->points, NW_PCLIT_POINTS));
    out->points = (uint32_t)n;
    for (int i = 0; i < n; i++) {
        const NwLightPC *l = &lights[s->track[order[i]].light];
        float weight = s->track[order[i]].weight * scale;
        out->point[i][0][0] = l->pos.x;
        out->point[i][0][1] = l->pos.y;
        out->point[i][0][2] = l->pos.z;
        out->point[i][0][3] = 1.0f / l->radius;
        for (int k = 0; k < 3; k++) {
            out->point[i][1][k] = l->colour[k] * l->intensity * weight;
        }
        out->point[i][1][3] = l->falloff == NW_LIGHTPC_LINEAR ? 1.0f : 0.0f;
        out->cone[i][3] = -1.0f;
        out->shadow[i] = shadow_slot(lights, (uint32_t)s->track[order[i]].light);
        if (l->type == NW_LIGHTPC_SPOT) {
            float outer = cosd(l->cone[1]), scale = 1.0f / SDL_max(cosd(l->cone[0]) - outer, 1e-3f);
            out->cone[i][0] = l->aim.x * scale;
            out->cone[i][1] = l->aim.y * scale;
            out->cone[i][2] = l->aim.z * scale;
            out->cone[i][3] = outer * scale;
        }
    }
}

bool nw_lightpc_block(const struct Nearest_Light_s *nl, float fade, NwPcLights *out)
{
    const State *s = state_for(nl);
    if (!s || s->key != nl) {
        s = overflow.key == nl ? &overflow : NULL;
    }
    if (!s) {
        return false;
    }
    state_block(s, fade, out);
    return true;
}

void nw_lightpc_apply(const struct Nearest_Light_s *nl, float fade)
{
    NwPcLights block;
    if (nw_lightpc_block(nl, fade, &block)) {
        nw_rndr_pc_lights(&block);
    }
}

/* A lit draw of the scene at pos: the lights there, unsmoothed. */
static void world_lights(const float pos[3], NwPcLights *out)
{
    const NwLightPCLevel *level = nw_lightpc_level();
    struct nuvec_s at = { pos[0], pos[1], pos[2] };
    Eval e;
    eval(&at, &e);
    State s;
    SDL_zero(s);
    state_snap(&s, &e, level->points);
    state_block(&s, 1.0f, out);
}

bool nw_lightpc_at(const float pos[3], NwPcLights *out)
{
    if (!nw_lightpc_loaded()) {
        return false;
    }
    nw_lightpc_animate();
    world_lights(pos, out);
    return true;
}

bool nw_lightpc_shadows(void)
{
    return nw_lightpc_pc() && nw_lightpc_level()->shadows && nw_lightpc_shadow_quality() > 0;
}

/* The level's shadowed spots and point lights as the renderer takes them, in shadow_slot's order; how many. */
static uint32_t shadow_lights(NwPcShadow *s)
{
    uint32_t count;
    const NwLightPC *lights = nw_lightpc_lights(&count);
    for (uint32_t i = 0; i < count; i++) {
        const NwLightPC *l = &lights[i];
        if (!l->shadow) {
            continue;
        }
        float lum = luminance(l->colour) * l->intensity * l->live;
        if (l->type == NW_LIGHTPC_POINT && s->points < NW_PCSHADOW_POINTS) {
            s->point[s->points].pos[0] = l->pos.x;
            s->point[s->points].pos[1] = l->pos.y;
            s->point[s->points].pos[2] = l->pos.z;
            s->point[s->points].radius = l->radius;
            s->point[s->points].live = lum > 0.0f ? lum : 0.0f;
            s->points++;
        }
        if (l->type != NW_LIGHTPC_SPOT || s->spots >= NW_PCSHADOW_SPOTS) {
            continue;
        }
        s->spot[s->spots].pos[0] = l->pos.x;
        s->spot[s->spots].pos[1] = l->pos.y;
        s->spot[s->spots].pos[2] = l->pos.z;
        s->spot[s->spots].aim[0] = l->aim.x;
        s->spot[s->spots].aim[1] = l->aim.y;
        s->spot[s->spots].aim[2] = l->aim.z;
        s->spot[s->spots].outer = l->cone[1];
        s->spot[s->spots].radius = l->radius;
        s->spot[s->spots].live = lum > 0.0f ? lum : 0.0f;
        s->spots++;
    }
    return s->spots + s->points;
}

/* Phase 5: every light of the level in the world (gfx/pclit.h, NwPcWorld), for the scenes' geometry lit per pixel as
   a whole and for the objects. The first NW_PCWORLD_LIGHTS local lights in file order; the rest are left out, said
   once in the log. */
static void world_list(NwPcWorld *w)
{
    uint32_t count;
    const NwLightPC *lights = nw_lightpc_lights(&count);
    const NwLightPCLevel *level = nw_lightpc_level();
    static uint32_t warned;
    SDL_zerop(w);
    w->on = true;
    NwLightPCSun sun;
    nw_lightpc_sun(&sun);
    w->sun_dir[0] = sun.dir.x;
    w->sun_dir[1] = sun.dir.y;
    w->sun_dir[2] = sun.dir.z;
    SDL_memcpy(w->sun_col, sun.colour, sizeof(sun.colour));
    w->shading[0] = 1.0f;
    w->shading[1] = level->wrap;
    w->shading[2] = level->rim;
    w->shading[3] = level->specular;
    w->tone[0] = nw_lightpc_hdr() ? 1.0f : 0.0f;
    w->tone[1] = SDL_powf(2.0f, level->exposure);
    w->tone[2] = 0.6f; /* the curve is straight up to here, then bends towards white (gfx/backend.c) */
    w->effects = (NwHdrEffects){.bloom_strength = nw_lightpc_bloom() ? level->bloom_strength : 0,
                                .bloom_threshold = level->bloom_threshold,
                                .bloom_knee = level->bloom_knee,
                                .auto_exposure = nw_lightpc_auto_exposure(),
                                .exposure_key = level->exposure_key,
                                .exposure_min = level->exposure_min,
                                .exposure_max = level->exposure_max,
                                .exposure_speed = level->exposure_speed};
    w->effects_generation = nw_lightpc_generation();
    w->indirect = nw_lightpc_indirect();
    uint32_t local = 0;
    for (uint32_t i = 0; i < count; i++) {
        const NwLightPC *l = &lights[i];
        float c[3];
        radiance(l, c);
        if (l->global) {
            if (l->type == NW_LIGHTPC_AMBIENT) {
                SDL_memcpy(w->ambient, c, sizeof(c));
            }
            continue; /* the sun: nw_lightpc_sun, above */
        }
        if (++local > NW_PCWORLD_LIGHTS) {
            continue;
        }
        NwPcWorldLight *o = &w->light[w->count++];
        o->pos[0] = l->pos.x;
        o->pos[1] = l->pos.y;
        o->pos[2] = l->pos.z;
        o->pos[3] = 1.0f / l->radius;
        SDL_memcpy(o->col, c, sizeof(c));
        o->col[3] = l->falloff == NW_LIGHTPC_LINEAR ? 1.0f : 0.0f;
        o->cone[3] = -1.0f;
        o->kind[1] = (float)shadow_slot(lights, i);
        switch (l->type) {
        case NW_LIGHTPC_DIRECTIONAL:
            o->kind[0] = 1.0f;
            o->cone[0] = l->dir.x;
            o->cone[1] = l->dir.y;
            o->cone[2] = l->dir.z;
            break;
        case NW_LIGHTPC_AMBIENT:
            o->kind[0] = 2.0f;
            break;
        case NW_LIGHTPC_SHADE:
            o->kind[0] = 3.0f;
            o->col[0] = o->col[1] = o->col[2] = l->live; /* how much of it */
            break;
        case NW_LIGHTPC_SPOT: {
            float outer = cosd(l->cone[1]), scale = 1.0f / SDL_max(cosd(l->cone[0]) - outer, 1e-3f);
            o->cone[0] = l->aim.x * scale;
            o->cone[1] = l->aim.y * scale;
            o->cone[2] = l->aim.z * scale;
            o->cone[3] = outer * scale;
            break;
        }
        default:
            break;
        }
    }
    if (local > NW_PCWORLD_LIGHTS && warned != count) {
        warned = count;
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "lightpc: %u local lights, the world's grid takes the first %d",
                    local, NW_PCWORLD_LIGHTS);
    }
}

void nw_lightpc_world(void)
{
    nw_lightpc_animate();
    nw_rndr_pc_world(world_lights);
    if (!nw_lightpc_pc()) {
        return;
    }
    static NwPcWorld world; /* game thread; copied into the packet */
    world_list(&world);
    nw_rndr_pc_world_lights(&world);
    int quality = nw_lightpc_shadow_quality();
    if (quality == 0) {
        return;
    }
    const NwLightPCLevel *level = nw_lightpc_level();
    NwLightPCSun sun;
    nw_lightpc_sun(&sun);
    /* A sun a sky profile holds under the horizon casts nothing; a level's shadows without a sun stay. */
    NwPcShadow s = { .on = nw_lightpc_shadows() && (sun.lit || !sun.present), .range = level->shadow_range,
                     .size = quality == 1 ? SDL_min(level->shadow_size, 1024) : level->shadow_size };
    s.dir[0] = sun.shadow_dir.x;
    s.dir[1] = sun.shadow_dir.y;
    s.dir[2] = sun.shadow_dir.z;
    SDL_memcpy(s.colour, level->shadow_colour, sizeof(s.colour));
    s.point_maps = quality == 1 ? 1 : NW_PCSHADOW_POINT_MAPS;
    /* The spots and the point lights are listed whether the sun casts or not. */
    if (shadow_lights(&s) || s.on) {
        nw_rndr_pc_shadow(&s);
    }
}
