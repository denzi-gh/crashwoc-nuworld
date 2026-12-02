/* Phase 5 (docs/lgt-spec.md, paragraph 7): linear light, exposure and the tone curve for what NuWorld lights per
   pixel. With it on, a shader (through pctone.glsl) takes colours, textures and lights into linear light, lights
   there, multiplies by the exposure, bends what passes the curve's start towards white (on the brightest channel,
   so hues stay) and encodes for the display. Off, everything stays in the game's units and only clamps at 1, as
   before. The frame stays 8-bit: the curve is applied in each shader, so the legacy draws around are untouched. */
#ifndef NUWORLD_GFX_PCTONE_H
#define NUWORLD_GFX_PCTONE_H

struct NwPacket;

/* Render thread, before the frame's commands: the frame's tone (NwPcWorld.tone; off when the frame has none). */
void nw_pctone_frame(const struct NwPacket *p);

typedef struct NwPcToneLocations {
    int tone;
} NwPcToneLocations;
void nw_pctone_locate(unsigned program, NwPcToneLocations *loc);
void nw_pctone_bind(const NwPcToneLocations *loc);

#endif
