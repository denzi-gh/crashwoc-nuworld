/* The PC models' renderer (docs/formats/hgp.md, section 7): a .HGP model's parts drawn from the file's own vertex
   and index buffers, in the file's formats, with a native vertex shader (assets/shaders/modelpc.vert.glsl) and the
   PC path's lighting (gfx/pclit.h). Nothing of the VIF's vertex, the VU programs or the GS's arithmetic.

   The game records a model's pieces as it always did (a DRAW or a SKIN of the piece's old mesh, src/gfx/nurndr.c):
   the old mesh of a PC model's piece names the model and its part, and the backend offers the draw here first. The
   port's effect materials go to their own renderer (gfx/modelpcfx.h), the rest to the PC lighting (gfx/pclit.h);
   the few draws neither takes of a part stay with the old mesh and the legacy path, as for a .GHG. The shadow maps
   take their casters' depth from the parts too (nw_modelpc_bind). */
#ifndef NUWORLD_GFX_MODELPC_H
#define NUWORLD_GFX_MODELPC_H

#include <stdbool.h>
#include <stdint.h>

#include "port/hgp/nuhgobjpc.h"

struct NwPacket;
struct NwCmd;
struct NwVuMaterial;
struct NwVuObject;
struct NwPcLitModel;
struct NwVuGem;

typedef struct NwGpuModelPC NwGpuModelPC;

/* Game thread. The renderer's copy of a PC model's parts: their formats and the bytes to upload, owned by the
   object (the PC model may go first); queue NW_GPU_UPLOAD_MODELPC, then NW_GPU_FREE_MODELPC with the model's
   records. A part here is a row of the model's parts. NULL out of memory. */
NwGpuModelPC *nw_modelpc_create(const NUHGOBJPC_s *pc);
/* Game thread, while the game's object lives: the model the copy was made of, for code that reads a part's
   vertices (the bridge's nw_hgp_piece_mesh). */
const NUHGOBJPC_s *nw_modelpc_source(const NwGpuModelPC *model);

/* Render thread. */
void nw_modelpc_upload(NwGpuModelPC *model);
void nw_modelpc_free(NwGpuModelPC *model);
/* Draws c (a DRAW or SKIN of the legacy program `program`) from the model's part: o and m are the backend's object
   and material for it, as for a legacy draw. false: not a draw this path takes; nothing is drawn, and the vertex
   array bound is no longer the caller's. */
bool nw_modelpc_draw(const struct NwPacket *p, const struct NwCmd *c, const NwGpuModelPC *model, uint32_t part,
                     int program, const struct NwVuObject *o, const struct NwVuMaterial *m);
/* Draws c's part as a gem (the video option: assets/shaders/gem.frag.glsl), in the legacy gem draw's place: lv the
   object's local x view matrix, g the gem and its view as the backend makes them, backdrop the frame's copy the
   stone looks through. false: nothing drawn. */
bool nw_modelpc_gem(const struct NwCmd *c, const NwGpuModelPC *model, uint32_t part, const float lv[16],
                    const struct NwVuGem *g, unsigned int backdrop);
/* Draws c's part as a flat shape for the heroes' silhouette mask (the backend's, in the old meshes' silhouettes'
   place): lv the part's matrix into the mask. false: nothing drawn. */
bool nw_modelpc_silhouette(const struct NwCmd *c, const NwGpuModelPC *model, uint32_t part, const float lv[16]);
void nw_modelpc_shutdown(void);
/* Binds the part's vertex array for a draw of another's (a shadow map's depth, the shadow received) and says in
   out how to draw it: its indices, its delta texture, what its vertices have. skinned: the draw is a SKIN. false:
   no such part uploaded, and nothing is bound. */
bool nw_modelpc_bind(const NwGpuModelPC *model, uint32_t part, bool skinned, struct NwPcLitModel *out);

#endif
