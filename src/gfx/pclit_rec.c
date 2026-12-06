/* Game thread: the PC path's lights a draw is recorded with (gfx/pclit.h). One block for the object being drawn, or
   a callback that gives each scene draw the lights at its own position; any NuRndrSetDirectionalLights ends both. */
#include "gfx/pclit.h"

#include <stddef.h>
#include <string.h>

#include "gfx/rndr.h"

static struct {
    bool on;
    NwPcLights block;
    NwPcWorldFn world;
    NwPcSnap *snap; /* this frame's copy of the block, or the last draw's in world mode */
} rec;

void nw_rndr_pc_lights(const NwPcLights *l)
{
    rec.on = true;
    rec.block = *l;
    rec.world = NULL;
    rec.snap = NULL;
}

void nw_rndr_pc_world(NwPcWorldFn fn)
{
    rec.on = fn != NULL;
    rec.world = fn;
    rec.snap = NULL;
}

void nw_pclit_clear(void)
{
    rec.on = false;
    rec.world = NULL;
    rec.snap = NULL;
}

void nw_pclit_frame(void)
{
    rec.snap = NULL;
}

void nw_rndr_pc_shadow(const NwPcShadow *s)
{
    nw_packet_building()->pcshadow = *s;
}

void nw_rndr_pc_world_lights(const NwPcWorld *w)
{
    NwPcWorld *to = &nw_packet_building()->pcworld;
    size_t used = offsetof(NwPcWorld, light) + (size_t)w->count * sizeof(w->light[0]);
    memcpy(to, w, used);
}

NwPcSnap *nw_pclit_snap(int misc, const float local[16])
{
    if (!rec.on || misc != 1) {
        return NULL;
    }
    if (rec.world) {
        const float *pos = &local[12];
        if (!rec.snap || !rec.snap->world || memcmp(rec.snap->pos, pos, sizeof(rec.snap->pos)) != 0) {
            NwPcSnap *s = nw_rndr_alloc(sizeof(*s));
            memset(s, 0, sizeof(*s));
            rec.world(pos, &s->lights);
            memcpy(s->pos, pos, sizeof(s->pos));
            s->world = true;
            rec.snap = s;
        }
        return rec.snap;
    }
    if (!rec.snap) {
        rec.snap = nw_rndr_alloc(sizeof(*rec.snap));
        memset(rec.snap, 0, sizeof(*rec.snap));
        rec.snap->lights = rec.block;
    }
    return rec.snap;
}
