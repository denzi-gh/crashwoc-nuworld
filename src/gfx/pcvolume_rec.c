/* The irradiance volume on the game's side (gfx/pcvolume.h): the hand-over to the render thread, and the lookup the
   shader makes, in C for the tests. */
#include "gfx/pcvolume.h"

#include <string.h>

#include <SDL3/SDL.h>

#include "gfx/packet.h"
#include "gfx/pcvolume_internal.h"

static void *handoff; /* NwPcVolumeData, by SDL_SetAtomicPointer: the newest volume the render thread has not taken yet */
static uint32_t last_serial;

static bool valid(const NwPcVolume *v)
{
    uint64_t count = (uint64_t)v->n[0] * v->n[1] * v->n[2];
    return v->probe && count > 0 && count <= NW_PCVOLUME_MAX_PROBES && v->cell > 0.0f && v->serial != 0;
}

void nw_rndr_pc_volume(const NwPcVolume *v)
{
    NwPacket *p = nw_packet_building();
    if (!v || !valid(v)) {
        p->pcvolume.serial = 0;
        return;
    }
    if (v->serial != last_serial) {
        uint32_t count = v->n[0] * v->n[1] * v->n[2];
        NwPcVolumeData *d = SDL_malloc(sizeof(*d) + (size_t)count * (v->response ? 32 : 16) * sizeof(float));
        if (!d) {
            p->pcvolume.serial = 0;
            return;
        }
        d->volume = *v;
        d->volume.probe = NULL;
        /* Planar for the upload: the probes' first vec4s, then their second ones... */
        for (int k = 0; k < 4; k++) {
            float *plane = d->planes + (size_t)k * count * 4;
            for (uint32_t i = 0; i < count; i++) {
                memcpy(plane + (size_t)i * 4, &v->probe[i][4 * k], 4 * sizeof(float));
            }
        }
        for (int k = 0; v->response && k < 4; k++) {
            float *plane = d->planes + (size_t)(4 + k) * count * 4;
            for (uint32_t i = 0; i < count; i++) {
                memcpy(plane + (size_t)i * 4, &v->response[i][4 * k], 4 * sizeof(float));
            }
        }
        SDL_free(SDL_SetAtomicPointer(&handoff, d));
        last_serial = v->serial;
    }
    p->pcvolume.serial = v->serial;
    p->pcvolume.flags = v->flags;
}

void nw_rndr_pc_volume_sky(const float colour[NW_PCVOLUME_COLOURS][3])
{
    static uint32_t step; /* the game's thread only */
    NwPacket *p = nw_packet_building();
    p->pcvolume.sky = true;
    p->pcvolume.step = ++step;
    memcpy(p->pcvolume.colour, colour, sizeof(p->pcvolume.colour));
}

void nw_pcvolume_weigh(const float probe[16], const float response[16], const float moment[NW_PCVOLUME_COLOURS][3],
                       const float colour[NW_PCVOLUME_COLOURS][3], float out[16])
{
    memcpy(out, probe, 16 * sizeof(float));
    for (int t = 0; t < NW_PCVOLUME_COLOURS; t++) {
        for (int c = 0; c < 3; c++) {
            const float change = colour[t][c] - moment[t][c];
            for (int j = 0; j < 4; j++) {
                out[4 * j + c] += change * response[4 * t + j];
            }
        }
    }
}

NwPcVolumeData *nw_pcvolume_take(void)
{
    return SDL_SetAtomicPointer(&handoff, NULL);
}

bool nw_pcvolume_sample(const NwPcVolume *v, const float p[3], const float n[3], float out[3])
{
    float g[3];
    int i0[3], i1[3];
    float t[3];
    for (int a = 0; a < 3; a++) {
        float top = (float)(v->n[a] - 1);
        g[a] = SDL_clamp((p[a] - v->origin[a]) / v->cell, 0.0f, top);
        i0[a] = (int)SDL_floorf(g[a]);
        i1[a] = SDL_min(i0[a] + 1, (int)v->n[a] - 1);
        t[a] = g[a] - (float)i0[a];
    }
    float sum[16] = { 0 };
    for (int c = 0; c < 8; c++) {
        int x = c & 1 ? i1[0] : i0[0], y = c & 2 ? i1[1] : i0[1], z = c & 4 ? i1[2] : i0[2];
        float w = (c & 1 ? t[0] : 1.0f - t[0]) * (c & 2 ? t[1] : 1.0f - t[1]) * (c & 4 ? t[2] : 1.0f - t[2]);
        const float *probe = v->probe[(size_t)x + (size_t)v->n[0] * ((size_t)y + (size_t)v->n[1] * (size_t)z)];
        for (int k = 0; k < 16; k++) {
            sum[k] += w * probe[k];
        }
    }
    if (sum[3] < 1e-4f) {
        return false;
    }
    for (int k = 0; k < 3; k++) {
        float e = sum[k] + n[0] * sum[4 + k] + n[1] * sum[8 + k] + n[2] * sum[12 + k];
        out[k] = SDL_max(e / sum[3], 0.0f);
    }
    return true;
}
