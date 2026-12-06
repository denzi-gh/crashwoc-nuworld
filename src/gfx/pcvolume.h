/* Phase 5 (docs/lgt-spec.md, paragraph 7): a scene's irradiance volume, the indirect light of the GSP's IRRV and IRRP
   blocks (docs/gsp-spec.md, section 4). Probes on the corners of a grid in the game's space, each the irradiance
   E(n) = a + n.x bx + n.y by + n.z bz in linear light (1 = a colour as it is), stored premultiplied by its validity w.
   The GSP bridge hands it over each frame on the game thread; the render thread uploads it once (four RGBA16F 3D
   textures, one per vec4 of a probe) and the shaders read it through pcvolume.glsl: trilinear over the 8 probes
   around the point, sum(t coefficient) / sum(t w), nothing where that weight is under 1e-4. Where it lights, it
   takes the place of the level's global ambient; local ambients, shades and the direct lights stay as they are.

   A volume is one moment of the sky. One that also has its responses (IRRM and IRRR: the sky's colours at the bake,
   and what each of them gave every probe) follows the sky: when the level's sky profile shows other colours, the
   render thread weighs the probes again, each colour's change times its response on top of the bake, into a second
   set of textures the shaders read in the first's place. One draw for the whole grid, and only when the colours
   have moved enough to show or have come to rest; a volume without responses is as it always was. */
#ifndef NUWORLD_GFX_PCVOLUME_H
#define NUWORLD_GFX_PCVOLUME_H

#include <stdbool.h>
#include <stdint.h>

#define NW_PCVOLUME_MAX_PROBES (1u << 24)
#define NW_PCVOLUME_CONVERTED 1u /* flags: baked from a converted scene's own baked colours */

enum { NW_PCVOLUME_ZENITH, NW_PCVOLUME_HORIZON, NW_PCVOLUME_GROUND, NW_PCVOLUME_SUN, NW_PCVOLUME_COLOURS };

typedef struct NwPcVolume {
    float origin[3], cell;
    uint32_t n[3], flags;     /* IRRV as it is */
    const float (*probe)[16]; /* IRRP's rows, n[0] x n[1] x n[2], x fastest, then y, then z */
    uint32_t serial;          /* a new value for each volume loaded; the data behind it never changes */
    const float (*response)[16]; /* IRRR's rows, a probe each: colour t's (a, bx, by, bz) at 4 t. NULL: one moment */
    float moment[NW_PCVOLUME_COLOURS][3]; /* IRRM: the sky's colours the probes were baked with, linear */
} NwPcVolume;

struct NwPacket;

/* Game thread, each frame: the scene's volume, or NULL when it has none. The data is copied when the serial changes,
   so the pointer need only live until the next call. Whether the volume lights is NwPcWorld.indirect's choice. */
void nw_rndr_pc_volume(const NwPcVolume *v);
/* Game thread, each frame the level's sky profile shows its gradient: the sky's colours now, linear and in the
   bake's scale, in the moment's order. A volume with responses is weighed again with them; in a frame without the
   call it is its moment. */
void nw_rndr_pc_volume_sky(const float colour[NW_PCVOLUME_COLOURS][3]);

/* Pure: the irradiance at world position p for the unit normal n, as the shader computes it; false where the
   volume says nothing (the caller keeps the global ambient). */
bool nw_pcvolume_sample(const NwPcVolume *v, const float p[3], const float n[3], float out[3]);
/* Pure: a probe weighed again for the sky's colours, as the render thread's pass computes it. */
void nw_pcvolume_weigh(const float probe[16], const float response[16], const float moment[NW_PCVOLUME_COLOURS][3],
                       const float colour[NW_PCVOLUME_COLOURS][3], float out[16]);

/* Render thread, before the frame's commands: takes a new volume over, decides whether it lights this frame and
   weighs it again when the sky asks. true when it drew: the caller binds its target again. */
bool nw_pcvolume_frame(const struct NwPacket *p);
bool nw_pcvolume_active(void);

/* The uniforms of a program that includes pcvolume.glsl. */
typedef struct NwPcVolumeLocations {
    int probe[4], grid, size;
} NwPcVolumeLocations;
void nw_pcvolume_locate(unsigned program, NwPcVolumeLocations *loc);
/* Binds the volume to the bound program (units 7 to 10), or tells it there is none. */
void nw_pcvolume_bind(const NwPcVolumeLocations *loc);
void nw_pcvolume_shutdown(void);

#endif
