/* Uka Uka's aura. On the disc it is a flat card behind his mask (ten quads under a red gradient), which shows as a
   card as soon as the mask turns. A skin marked NwGpuAura (src/port/ukauka.c) is drawn here instead: a glow of magic
   round the mask, placed in the mask's own space, so it is the same aura from the front, the side and the back; it
   stays behind the mask and fades softly into what stands close behind it. One program of its own
   (assets/shaders/ukaaura.vert.glsl, ukaaura.frag.glsl), fed the same way by a disc model (.GHG) and a PC one (.HGP):
   it needs the frame's skin matrices and nothing of the card's vertices. Render thread, GL context current. */
#ifndef NUWORLD_GFX_UKAAURA_H
#define NUWORLD_GFX_UKAAURA_H

#include <stdbool.h>
#include <stdint.h>

#include "gfx/packet.h"

/* The aura of the skin marked `aura`, in place of its card. joints: the draw's palette (count matrices, row-major,
   row vectors: bind space to the object's); lv: the object's space to GL clip space, as the card's draw has it;
   opacity: the card's material's, 0 to 1; seconds: the game's clock.
   False when it cannot be drawn (no program, no copy of the frame's depth, a matrix with no inverse): draw the card. */
bool nw_ukaaura_draw(const NwGpuAura *aura, const float (*joints)[16], uint32_t count, const float lv[16],
                     float opacity, float seconds);
void nw_ukaaura_shutdown(void);

#endif
