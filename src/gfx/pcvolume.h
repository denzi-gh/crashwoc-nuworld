/* Phase 5 (docs/lgt-spec.md, paragraph 7): a scene's irradiance volume, the indirect light of the GSP's IRRV and IRRP
   blocks (docs/gsp-spec.md, section 4). Probes on the corners of a grid in the game's space, each the irradiance
   E(n) = a + n.x bx + n.y by + n.z bz in linear light (1 = a colour as it is), stored premultiplied by its validity w.
   The GSP bridge hands it over each frame on the game thread; the render thread uploads it once (four RGBA16F 3D
   textures, one per vec4 of a probe) and the shaders read it through pcvolume.glsl: trilinear over the 8 probes
   around the point, sum(t coefficient) / sum(t w), nothing where that weight is under 1e-4. Where it lights, it
   takes the place of the level's global ambient; local ambients, shades and the direct lights stay as they are. */
#ifndef NUWORLD_GFX_PCVOLUME_H
#define NUWORLD_GFX_PCVOLUME_H

#include <stdbool.h>
#include <stdint.h>

#define NW_PCVOLUME_MAX_PROBES (1u << 24)
#define NW_PCVOLUME_CONVERTED 1u /* flags: baked from a converted scene's own baked colours */

typedef struct NwPcVolume {
    float origin[3], cell;
    uint32_t n[3], flags;     /* IRRV as it is */
    const float (*probe)[16]; /* IRRP's rows, n[0] x n[1] x n[2], x fastest, then y, then z */
    uint32_t serial;          /* a new value for each volume loaded; the data behind it never changes */
} NwPcVolume;

struct NwPacket;

/* Game thread, each frame: the scene's volume, or NULL when it has none. The data is copied when the serial changes,
   so the pointer need only live until the next call. Whether the volume lights is NwPcWorld.indirect's choice. */
void nw_rndr_pc_volume(const NwPcVolume *v);

/* Pure: the irradiance at world position p for the unit normal n, as the shader computes it; false where the
   volume says nothing (the caller keeps the global ambient). */
bool nw_pcvolume_sample(const NwPcVolume *v, const float p[3], const float n[3], float out[3]);

/* Render thread, before the frame's commands: takes a new volume over, and decides whether it lights this frame. */
void nw_pcvolume_frame(const struct NwPacket *p);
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
