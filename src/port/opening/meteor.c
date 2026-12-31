/* [prototype] The title's meteor (src/port/opening/internal.h): now and then a burning rock crosses the sky fast, behind
   the station, the logo and the earth, and its trail hangs there a moment (drawn by gfx/meteor.c). Rare, at times that
   change with each visit to the title, and never while one of the ships crosses. */
#include "port/opening/internal.h"

/* 0 to 1, the same for the same visit to the title and the same n: a capture shows the same meteors each time. */
static float nw_meteor_chance(uint32_t n)
{
    uint32_t h = (uint32_t)nw_op.passers_from * 2654435761u + n * 40503u + 1u;
    h ^= h >> 15;
    h *= 0x2c1b3c6du;
    h ^= h >> 12;
    h *= 0x297a2d39u;
    h ^= h >> 15;
    return (float)(h & 0xffffffu) / (float)0x1000000;
}

/* A start moved on, if need be, to where no ship crosses while the rock is in the sky. */
static float nw_meteor_clear(float start)
{
    float pass = nw_opening.flyer_pass, round = pass + nw_opening.flyer_gap;
    if (nw_opening.flyers == 0 || nw_lists.models == 0 || nw_lists.ways == 0 || nw_opening.flyer_gap < nw_opening.meteor_secs) {
        return start;
    }
    float into = fmodf(start - nw_opening.flyer_first, round);
    if (start < nw_opening.flyer_first) {
        float left = nw_opening.flyer_first - start;
        return left >= nw_opening.meteor_secs ? start : nw_opening.flyer_first + pass;
    }
    return into < pass ? start + pass - into : into + nw_opening.meteor_secs > round ? start + round - into + pass : start;
}

/* The meteor in the sky now, if there is one: called with the earth pass (world.c). */
void nw_opening_meteor(NwMeteor *m)
{
    SDL_zerop(m);
    if (nw_opening.meteor == 0 || nw_lists.meteor_ways == 0 || !nw_opening_sky_open() || !nw_op.have_station_cam) {
        return;
    }
    const float secs = nw_opening.meteor_secs, life = nw_opening.meteor_trail;
    float now = (float)(nw_op.sky_frames - nw_op.passers_from) / 60.0f, start = nw_meteor_clear(nw_opening.meteor_first);
    uint32_t n = 0;
    while (now > start + secs + life) {
        float wait = nw_opening.meteor_every[0] +
                     (nw_opening.meteor_every[1] - nw_opening.meteor_every[0]) * nw_meteor_chance(n++);
        start = nw_meteor_clear(start + SDL_max(wait, secs + life));
    }
    float since = now - start;
    if (since < 0 || (nw_intro.on && since * 60.0f < (float)nw_intro.frames)) {
        return; /* none sets out in the intro's shot: it only sees the title's last one off */
    }
    int way = ((int)(nw_meteor_chance(~0u) * 64.0f) + (int)(n % 1024)) % nw_lists.meteor_ways;
    const NwMeteorWay *w = &nw_lists.meteor_way[way];
    float a[3], b[3], along = 0;
    nw_opening_view_point(&nw_op.station_cam, nw_opening_side(w->x0), w->y0, w->d0, a);
    nw_opening_view_point(&nw_op.station_cam, nw_opening_side(w->x1), w->y1, w->d1, b);
    for (int i = 0; i < 3; i++) {
        m->dir[i] = b[i] - a[i];
        along += m->dir[i] * m->dir[i];
    }
    along = SDL_sqrtf(along);
    if (along < 1e-3f) {
        return;
    }
    m->on = true;
    m->size = nw_opening.meteor_size;
    m->speed = along / secs;
    m->age = since;
    m->life = life;
    for (int i = 0; i < 3; i++) {
        m->at[i] = a[i] + m->dir[i] * since / secs;
        m->dir[i] /= along;
    }
    /* it tumbles about an axis of its own, across its way */
    float axis[3] = { 0.35f + m->dir[1], 0.80f - m->dir[0], 0.48f };
    float l = SDL_sqrtf(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    float angle = nw_opening.meteor_spin * 2 * (float)M_PI * since + 6.0f * nw_meteor_chance(n + 500);
    float c = cosf(angle), s = sinf(angle);
    for (int i = 0; i < 3; i++) {
        axis[i] /= l;
    }
    for (int i = 0; i < 3; i++) {
        int j = (i + 1) % 3, k = (i + 2) % 3;
        m->turn[i][i] = c + axis[i] * axis[i] * (1 - c);
        m->turn[i][j] = axis[i] * axis[j] * (1 - c) + axis[k] * s;
        m->turn[i][k] = axis[i] * axis[k] * (1 - c) - axis[j] * s;
    }
}
