/* What a scene does with its data (docs/gsp-spec.md, section 4): nodes in the world, clips, players, UV offsets,
   visibility. Each rule is the game's of today, written for the PC's data: the same float steps where the game's
   behaviour depends on them (a player's frame, which nodes a point of a spline shows). */
#include <math.h>

#include "port/gsp/nugscnpc.h"

#define TWO_PI 6.28318530717958647692f

static const float identity_rotation[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };

/* out = local under parent (rows: a point p goes to p x M). A parent that only moves adds its position: the same
   float sums the game makes (NuMtxTranslate), so -0 + t is t bit for bit. */
static void compose(const float local[12], const float parent[12], float out[12])
{
    float result[12];
    if (memcmp(parent, identity_rotation, sizeof(identity_rotation)) == 0) {
        memcpy(result, local, 9 * sizeof(float));
        for (int c = 0; c < 3; c++) {
            result[9 + c] = local[9 + c] + parent[9 + c];
        }
    } else {
        for (int row = 0; row < 4; row++) {
            for (int c = 0; c < 3; c++) {
                float v = local[3 * row] * parent[c] + local[3 * row + 1] * parent[3 + c] +
                          local[3 * row + 2] * parent[6 + c];
                result[3 * row + c] = row == 3 ? v + parent[9 + c] : v;
            }
        }
    }
    memcpy(out, result, sizeof(result));
}

void NuGScnPCNodeWorld(const NUGSCNPC_s *scene, uint32_t node, const float *local, float out[12])
{
    const NUGSCNPCNODE_s *n = &scene->nodes[node];
    memcpy(out, local ? local : n->matrix, 12 * sizeof(float));
    for (uint32_t at = n->parent; at != NUGSCNPC_NONE; at = scene->nodes[at].parent) {
        compose(out, scene->nodes[at].matrix, out);
    }
}

void NuGScnPCClipMatrix(const NUGSCNPCCLIP_s *clip, float frame, float out[12])
{
    NUANIMPCMTX_s m;
    NuAnimPCTransformMatrix(&clip->transform, frame, &m);
    for (int row = 0; row < 4; row++) {
        for (int c = 0; c < 3; c++) {
            out[3 * row + c] = m.m[4 * row + c];
        }
    }
}

/* --- Players ------------------------------------------------------------------------------------------------------ */

void NuGScnPCPlayerStart(const NUGSCNPCPLAYER_s *player, NUGSCNPCPLAYSTATE_s *state)
{
    state->time = player->start;
    state->flags = player->flags;
}

/* NuGScnUpdate's steps: ltime moves by dt x speed; a waiting clip starts once ltime passes the wait (and counts its
   frames from 1 again); at the end it stops, or repeats after the pause, turning round when it oscillates. While it
   still waits it shows its first frame (the game reads a value it never set there). */
float NuGScnPCPlayerStep(const NUGSCNPCPLAYER_s *player, const NUGSCNPCCLIP_s *clip, NUGSCNPCPLAYSTATE_s *state,
                         float dt)
{
    if (!(state->flags & NUGSCNPC_PLAY)) {
        return state->time;
    }
    float length = clip->length, end = length + player->pause;
    state->time += dt * player->speed;
    if (state->flags & NUGSCNPC_WAITING) {
        if (player->wait <= state->time) {
            state->flags &= ~(uint32_t)NUGSCNPC_WAITING;
            state->time -= player->wait - 1.0f;
        } else {
            return NUANIMPC_FIRST_FRAME;
        }
    }
    float time;
    if (end <= state->time) {
        if (state->flags & NUGSCNPC_REPEATING) {
            while (end <= state->time) {
                if (state->flags & NUGSCNPC_OSCILLATE) {
                    state->flags ^= NUGSCNPC_BACKWARDS;
                }
                state->time = state->time + 1.0f - end;
            }
            time = state->time;
        } else {
            state->flags &= ~(uint32_t)NUGSCNPC_PLAY;
            time = state->time = length;
        }
    } else {
        time = length < state->time ? length : state->time;
    }
    if (state->flags & NUGSCNPC_BACKWARDS) {
        time = length + 1.0f - time;
    }
    return time;
}

/* --- Materials ---------------------------------------------------------------------------------------------------- */

static float uv_offset(uint8_t mode, float d, float s, float t)
{
    switch (mode) {
    case NUGSCNPC_UV_FIXED:
        return d;
    case NUGSCNPC_UV_SCROLL: {
        float x = d + s * t;
        return x - floorf(x);
    }
    case NUGSCNPC_UV_SINE:
        return d * sinf(TWO_PI * s * t);
    case NUGSCNPC_UV_COSINE:
        return d * cosf(TWO_PI * s * t);
    default:
        return 0.0f;
    }
}

void NuGScnPCUvOffset(const NUGSCNPCMATERIAL_s *m, float t, float out[2])
{
    for (int c = 0; c < 2; c++) {
        out[c] = uv_offset(m->uv_mode[c], m->uv_d[c], m->uv_s[c], t);
    }
}

/* --- Visibility --------------------------------------------------------------------------------------------------- */

/* visiSetSplineKnot: the game keeps, for each point of a spline, the nodes its associated zones hold, and goes back
   from the camera's point to the last one where that changed; before the first change nothing happens. */
bool NuGScnPCVisibility(const NUGSCNPC_s *scene, uint32_t spline, uint32_t knot, bool *visible)
{
    if (!scene->has_vis || spline >= scene->spline_count || knot >= scene->splines[spline].count) {
        return false;
    }
    bool seen = false;
    for (uint32_t k = 0; k < scene->assoc_count && !seen; k++) {
        const NUGSCNPCASSOC_s *a = &scene->assocs[k];
        seen = a->spline == spline && a->start <= knot && scene->zones[a->zone].nodes;
    }
    if (!seen) {
        return false;
    }
    for (uint32_t n = 0; n < scene->node_count; n++) {
        if (scene->nodes[n].object != NUGSCNPC_NONE) {
            visible[n] = false;
        }
    }
    for (uint32_t k = 0; k < scene->assoc_count; k++) {
        const NUGSCNPCASSOC_s *a = &scene->assocs[k];
        if (a->spline != spline || knot < a->start || knot > a->end) {
            continue;
        }
        const NUGSCNPCZONE_s *z = &scene->zones[a->zone];
        for (uint32_t i = 0; i < z->nodes; i++) {
            visible[scene->zone_nodes[z->first_node + i]] = true;
        }
    }
    return true;
}

uint32_t NuGScnPCSpline(const NUGSCNPC_s *scene, const char *name)
{
    for (uint32_t k = 0; k < scene->spline_count; k++) {
        if (scene->splines[k].name && strcmp(scene->splines[k].name, name) == 0) {
            return k;
        }
    }
    return NUGSCNPC_NONE;
}

uint32_t NuGScnPCSpecial(const NUGSCNPC_s *scene, const char *name)
{
    for (uint32_t k = 0; k < scene->special_count; k++) {
        if (strcmp(scene->specials[k].name, name) == 0) {
            return k;
        }
    }
    return NUGSCNPC_NONE;
}
