/* The port's effect materials on a PC model's parts (gfx/rndr.h nw_rndr_mtl_fx; docs/formats/hgp.md, section 7):
   the title logo's water, metal and paint and the glow round them, drawn from the .HGP's own vertices by shaders of
   their own (assets/shaders/modelpcfx.vert.glsl, modelpcfx.frag.glsl). The .GHG's old meshes keep the legacy
   path's effects (gfx/vu.c): the two share no code and no shader. */
#ifndef NUWORLD_GFX_MODELPCFX_H
#define NUWORLD_GFX_MODELPCFX_H

#include <stdbool.h>

struct NwPacket;
struct NwCmd;
struct NwVuMaterial;
struct NwVuObject;
struct NwPcLitModel;

/* Whether m is an effect this renderer paints (the vortex, the metal, the gloss). */
bool nw_modelpcfx_material(const struct NwVuMaterial *m);
/* Draws c (a DRAW or SKIN of the legacy program `program`) from the part bound (nw_modelpc_bind: part says how to
   draw it) under m's effect, or, after nw_modelpcfx_light(true), its light alone. o: the
   backend's object for the draw (its matrix and the game's lights in the object's space). false: not a draw this
   path takes, and nothing is drawn. */
bool nw_modelpcfx_draw(const struct NwPacket *p, const struct NwCmd *c, int program, const struct NwVuObject *o,
                       const struct NwVuMaterial *m, const struct NwPcLitModel *part);
/* The draws that follow give what their parts add to the glow (gfx/postfx.h), and no paint. */
void nw_modelpcfx_light(bool on);
void nw_modelpcfx_shutdown(void);

#endif
