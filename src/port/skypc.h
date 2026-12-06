/* A level's sky and atmosphere in the game (docs/formats/sky.md): the one bridge between NAME_PC.SKY, read and
   evaluated by port/skypc (pure C), and the game. It finds the level's profile, binds its sun to the level's PC
   lights, reads its drives' signals each frame, and hands the result over: the sun to the lights (port/lightpc.h),
   the background and the fog to the renderer (gfx/pcsky.h). It publishes the fog the game submits as signals.

   A profile applies whole or not at all: with none, with NUWORLD_SKYPC=off or with an invalid one the level keeps
   the sky, fog and haze it has. */
#ifndef NW_PORT_SKYPC_H
#define NW_PORT_SKYPC_H

#include <stdbool.h>
#include <stdint.h>

struct NwPcSky;
struct NwPcFog;

/* [video] pc_sky: a level's profile applies when it has one (the default); NUWORLD_SKYPC=on or =off overrides it.
   Any thread. */
void nw_skypc_set_option(bool on);

/* Game thread. */

/* The frame's drawing begins its effects (NuLightFogDraw's place): the fog and the haze as the game's NuLightFog
   left them, colours 0xAABBGGRR. Publishes them (game.fog.near, .far, .r, .g, .b, .opacity; game.haze.r, .g, .b,
   .opacity), and follows the level: a new level's profile is read here, the old one's dropped. */
void nw_skypc_submitted(float near, float far, uint32_t fog, uint32_t haze);
/* The profile at this game time, once a frame (again in the same frame does nothing): its drives read, its sun
   handed to the lights. The lights ask before they evaluate. */
void nw_skypc_frame(void);
/* A profile is loaded and applies this frame. */
bool nw_skypc_active(void);
/* The profile's fog for the frame, before the player's fog strength: true when the profile has a fog block, and
   the native pass takes the legacy one's place (out->on false: no fog at all). zscale and zoffset are the caller's. */
bool nw_skypc_fog(struct NwPcFog *out);
/* The fog the game last submitted, as `source game` draws it over everything: what the PC effects draw for a level
   with no profile, or none that speaks of fog. */
void nw_skypc_game_fog(struct NwPcFog *out);
/* The profile's gradient for the frame; false: the scene's own sky draws. */
bool nw_skypc_background(struct NwPcSky *out);
/* The sky's colours for the frame as an irradiance bake sees them (tools/irrv_bake.c): the gradient's zenith,
   horizon and ground and, when the profile's bake block has the sun on, the lights' sun, all linear and times
   bake.scale. What a scene's volume with responses is weighed again with (gfx/pcvolume.h); false: no gradient
   shows, and the volume stays the moment of its bake. */
bool nw_skypc_volume(float colour[4][3]);

#endif
