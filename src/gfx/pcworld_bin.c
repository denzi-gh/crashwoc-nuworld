/* The world light grid's binning (gfx/pcworld.h): pure, in the game's library so that the tests reach it. */
#include "gfx/pcworld.h"

#include <string.h>

#include <SDL3/SDL.h>

#include "gfx/packet.h"

enum { CELLS = NW_PCWORLD_GRID * NW_PCWORLD_GRID };

uint32_t nw_pcworld_view(const NwPacket *p)
{
    for (uint32_t i = 0; i < p->ncmds; i++) {
        if (p->cmds[i].pclight != NW_PCLIGHT_NONE) {
            return p->cmds[i].view;
        }
    }
    enum { VIEWS = 64 };
    uint32_t drawn[VIEWS] = { 0 }, most = 0, view = UINT32_MAX;
    for (uint32_t i = 0; i < p->ncmds; i++) {
        const NwCmd *c = &p->cmds[i];
        if (c->op == NW_CMD_SCENEPC && c->view < VIEWS && ++drawn[c->view] > most) {
            most = drawn[c->view];
            view = c->view;
        }
    }
    return view;
}

/* What a light gives at a point at distance d of it, before the surface's angle: to rank a cell's lights. */
static float strength(const NwPcWorldLight *l, float d)
{
    float x = d * l->pos[3];
    if (!(x < 1.0f)) {
        return 0.0f;
    }
    float f = l->col[3] > 0.5f ? 1.0f - x : (1.0f - x * x) * (1.0f - x * x);
    float lum = 0.3f * l->col[0] + 0.59f * l->col[1] + 0.11f * l->col[2];
    return (l->kind[0] == 3.0f ? 1.0f : lum) * f; /* a shade by how much it darkens */
}

void nw_pcworld_bin(const NwPcWorld *w, const float centre[3], float origin[2],
                    uint16_t cells[NW_PCWORLD_GRID * NW_PCWORLD_GRID * NW_PCWORLD_STRIDE])
{
    const float cell = NW_PCWORLD_CELL, half = NW_PCWORLD_GRID * cell * 0.5f;
    origin[0] = SDL_floorf((centre[0] - half) / cell) * cell;
    origin[1] = SDL_floorf((centre[2] - half) / cell) * cell;
    memset(cells, 0, sizeof(uint16_t) * CELLS * NW_PCWORLD_STRIDE);
    static float score[CELLS][NW_PCWORLD_PER_CELL];
    for (uint32_t i = 0; i < w->count && i < NW_PCWORLD_LIGHTS; i++) {
        const NwPcWorldLight *l = &w->light[i];
        if (!(l->pos[3] > 0.0f)) {
            continue;
        }
        float r = 1.0f / l->pos[3];
        int x0 = (int)SDL_floorf((l->pos[0] - r - origin[0]) / cell);
        int x1 = (int)SDL_floorf((l->pos[0] + r - origin[0]) / cell);
        int z0 = (int)SDL_floorf((l->pos[2] - r - origin[1]) / cell);
        int z1 = (int)SDL_floorf((l->pos[2] + r - origin[1]) / cell);
        x0 = SDL_max(x0, 0);
        z0 = SDL_max(z0, 0);
        x1 = SDL_min(x1, NW_PCWORLD_GRID - 1);
        z1 = SDL_min(z1, NW_PCWORLD_GRID - 1);
        for (int z = z0; z <= z1; z++) {
            for (int x = x0; x <= x1; x++) {
                /* The circle against the cell's square, in x and z: the nearest point of the square. */
                float cx = origin[0] + (float)x * cell, cz = origin[1] + (float)z * cell;
                float nx = SDL_clamp(l->pos[0], cx, cx + cell) - l->pos[0];
                float nz = SDL_clamp(l->pos[2], cz, cz + cell) - l->pos[2];
                if (nx * nx + nz * nz >= r * r) {
                    continue;
                }
                float mx = cx + cell * 0.5f - l->pos[0], mz = cz + cell * 0.5f - l->pos[2];
                float s = strength(l, SDL_min(SDL_sqrtf(mx * mx + mz * mz), r * 0.999f)) + 1e-6f;
                int c = z * NW_PCWORLD_GRID + x;
                uint16_t *list = &cells[c * NW_PCWORLD_STRIDE];
                int n = list[0], at = n < NW_PCWORLD_PER_CELL ? n : NW_PCWORLD_PER_CELL - 1;
                if (n == NW_PCWORLD_PER_CELL && score[c][at] >= s) {
                    continue; /* full of stronger lights */
                }
                while (at > 0 && score[c][at - 1] < s) {
                    score[c][at] = score[c][at - 1];
                    list[1 + at] = list[at];
                    at--;
                }
                score[c][at] = s;
                list[1 + at] = (uint16_t)i;
                list[0] = (uint16_t)SDL_min(n + 1, NW_PCWORLD_PER_CELL);
            }
        }
    }
}

