/* The level's sky and fog on the game's side (gfx/pcsky.h): the frame's values into the packet being built, and a
   command where each draws. */
#include "gfx/pcsky.h"

#include <SDL3/SDL.h>

#include "gfx/packet.h"
#include "gfx/pcfx.h"
#include "gfx/rndr.h"
#include "nu3d/numtl.h"
#include "nu3d/nustream.h"

void nw_rndr_pc_sky(const NwPcSky *sky, struct numtl_s *mtl)
{
    if (!mtl || !sky->on) {
        return;
    }
    /* Each sky node of the scene asks; the renderer draws the first of a view. */
    nw_packet_building()->pcsky = *sky;
    nw_rndr_cmd(&mtl->rs, NW_CMD_PCSKY);
}

void nw_rndr_pc_fog(const NwPcFog *fog, struct rndrstream_s *stream)
{
    if (!fog->on) {
        return;
    }
    nw_packet_building()->pcfog = *fog;
    nw_rndr_cmd(stream, NW_CMD_PCFOG);
}

static SDL_AtomicInt layers = { 1 };

void nw_pcfog_set_layers(bool on)
{
    SDL_SetAtomicInt(&layers, on);
}

/* With the game's own passes (no native effects) the frame is the game's whole: its order too. */
bool nw_pcfog_layers(void)
{
    static int env = -1; /* NUWORLD_PCFOGLAYERS=0 or 1 over the option, read once */
    if (env < 0) {
        const char *v = SDL_getenv("NUWORLD_PCFOGLAYERS");
        env = !v || !*v ? 2 : *v != '0';
    }
    return (env == 2 ? SDL_GetAtomicInt(&layers) != 0 : env != 0) && nw_pcfx_enabled();
}

void nw_rndr_pc_fog_stage(struct rndrstream_s *stream)
{
    nw_rndr_cmd(stream, NW_CMD_PCFOG)->count = 1;
}
