/* The one bridge between a PC model (.HGP, src/port/hgp) and the game (docs/formats/hgp.md, section 7).

   The game keeps reading a struct NUHGOBJ_s: joints with names and parents, the bind matrices, the numbered slots,
   the locators, the bounds, the layers and their pieces, the shadow shapes. The bridge makes them of the PC model,
   in the order the .GHG gave them. A piece's vertices never go through a display list: they are the model's
   parts, handed to the renderer as the meshes and skins it already draws. */
#ifndef NUWORLD_PORT_HGOBJPC_BRIDGE_H
#define NUWORLD_PORT_HGOBJPC_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gfx/packet.h"
#include "port/hgp/nuhgobjpc.h"

struct NUHGOBJ_s;

typedef enum NwHgpMode {
    NW_HGP_OFF,   /* the .GHG only */
    NW_HGP_ON,    /* a model's .HGP when there is one made of its .GHG, else the .GHG; the old meshes are made too,
                     for what the PC models' renderer leaves to the old path */
    NW_HGP_BRIDGE, /* as on, drawn by the old meshes alone: without the PC models' renderer (gfx/modelpc.h) */
    NW_HGP_PARTS, /* the default: as on, without the old meshes: a piece is its part alone, and what the PC models'
                     renderer does not draw of it is not drawn */
    NW_HGP_CHECK, /* the .GHG, and what the .HGP gives compared with it, the differences logged */
} NwHgpMode;

/* NUWORLD_MODELPC: off, on, bridge, parts (also when unset), alone, check; the PC file is used wherever it is
   there. alone is parts without reading the .GHG at all where its .HGP is there. */
NwHgpMode nw_hgp_mode(void);

/* NUWORLD_MODELPC=alone: a model's .HGP is read in place of its .GHG, which is not loaded. A model whose .GHG is not
   there is read from its .HGP alone in every mode but off and check. */
bool nw_hgp_alone(void);

/* Where the bridge takes the game's records from (the model loader's blocks, freed with the model) and how a mesh
   or skin it made reaches the renderer (queued for upload now, for freeing with the model). */
typedef struct NwHgpAlloc {
    void *(*bytes)(void *user, size_t size, size_t align); /* zeroed; never NULL (the loader stops on no memory) */
    void (*gpu)(void *user, void *obj, NwGpuOp upload, NwGpuOp free);
    void *user;
} NwHgpAlloc;

/* The .HGP beside a model file (filename as the game names it, "chars\\crash\\crash.ghg"), when it was made of
   ghg, the size bytes the game serves for that name; NULL when there is none or it is refused (logged). ghg NULL:
   the .GHG is not read (or not there), and a converted file is taken unchecked. */
NUHGOBJPC_s *nw_hgp_read(const char *filename, const void *ghg, size_t size);

/* The model the game reads, made of pc into hobj (zeroed but for its type): textures and materials registered
   with the game, joints, slots, locators, bounds, layers, shadow shapes, and the texture animations but for their
   running state (the loader's, as for a .GHG). pc must live as long as hobj: names point into it.
   false: the model is one the game's records cannot hold (logged); hobj is then to be made of the .GHG. Call
   nw_hgp_fits first: a build that fails half way has registered textures. */
bool nw_hgp_fits(const NUHGOBJPC_s *pc, const char *file);
void nw_hgp_build(struct NUHGOBJ_s *hobj, const NUHGOBJPC_s *pc, const NwHgpAlloc *alloc);

/* For game code that walks a piece's vertices (the portraits, a scene's counts): the piece's old mesh or skin when
   it has one, else the same made of its part into scratch, which the caller frees (nw_vif_free, nw_vif_skin_free)
   whatever comes back. NULL: neither (no memory). Game thread, while the model lives. */
const NwVifMesh *nw_hgp_piece_mesh(const NwGpuMesh *piece, NwVifMesh *scratch);
const NwVifSkin *nw_hgp_piece_skin(const NwGpuSkin *piece, NwVifSkin *scratch);

/* NUWORLD_MODELPC=check: what pc gives against legacy, the model the .GHG gave; logged. The differences. */
uint32_t nw_hgp_check(const struct NUHGOBJ_s *legacy, const NUHGOBJPC_s *pc, const char *file);

#endif
