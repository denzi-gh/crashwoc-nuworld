/* The screen effects on the game's side (gfx/pcfx.h): the frame's values into the packet being built, and a command
   where each draws. */
#include "gfx/pcfx.h"

#include <SDL3/SDL.h>

#include "gfx/packet.h"
#include "gfx/rndr.h"
#include "nu3d/nustream.h"

static SDL_AtomicInt option = { 1 };

void nw_pcfx_set_option(bool on)
{
    SDL_SetAtomicInt(&option, on);
}

bool nw_pcfx_enabled(void)
{
    static int env = -1; /* NUWORLD_PCFX=0 or 1 over the option, read once */
    if (env < 0) {
        const char *v = SDL_getenv("NUWORLD_PCFX");
        env = !v || !*v ? 2 : *v != '0';
    }
    return env == 2 ? SDL_GetAtomicInt(&option) != 0 : env != 0;
}

void nw_rndr_pc_blur(const NwPcBlur *blur, struct rndrstream_s *stream)
{
    if (!blur->on) {
        return;
    }
    nw_packet_building()->pcblur = *blur;
    nw_rndr_cmd(stream, NW_CMD_PCBLUR);
}

void nw_rndr_pc_haze(const NwPcHaze *haze, struct rndrstream_s *stream)
{
    if (!haze->on) {
        return;
    }
    nw_packet_building()->pchaze = *haze;
    nw_rndr_cmd(stream, NW_CMD_PCHAZE);
}

void nw_rndr_pc_candles(const NwPcCandles *candles, struct rndrstream_s *stream, bool lay)
{
    if (!lay) {
        nw_packet_building()->pccandles = *candles;
    }
    nw_rndr_cmd(stream, NW_CMD_PCCANDLES)->count = lay;
}

void nw_rndr_pc_spot(const NwPcSpot *spot, struct rndrstream_s *stream)
{
    NwPacket *p = nw_packet_building();
    if (p->npcspots >= NW_PCFX_SPOTS) {
        return;
    }
    p->pcspots[p->npcspots] = *spot;
    nw_rndr_cmd(stream, NW_CMD_PCSPOT)->count = p->npcspots++;
}
