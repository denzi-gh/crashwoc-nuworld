/* The PC scene's renderer, game thread (gfx/scenepc.h): an object of a PC scene the game draws becomes a draw per mesh
   in the stream of the mesh's material, with the material's passes and the game's forced materials, as
   nw_rndr_scene_object records a legacy object's geoms (src/gfx/nurndr.c). */
#include "gfx/scenepc.h"

#include <math.h>

#include "gfx/interp.h"
#include "gfx/rndr.h"
#include "nu3d/nucamera.h"
#include "nu3d/numtl.h"
#include "nu3d/nustream.h"
#include "numath/numathtypes.h"

extern struct rndrstream_s *rndrstream_3d;
extern struct numtl_s *nurndr_forced_mtl;
extern struct numtl_s **nurndr_forced_mtl_table;
extern int nurndr_tritot_this_frame;

static float radius_of(const struct nuvec_s *min, const struct nuvec_s *max)
{
    float x = max->x - min->x, y = max->y - min->y, z = max->z - min->z;
    return 0.5f * sqrtf(x * x + y * y + z * z);
}

/* The row of mtl among the scene's own materials, or NW_SCENEPC_OWN_NONE: a material the game's forced table puts in
   place of the mesh's own may be another of the same scene (font3d.c colours its letters so), whose PC material
   the renderer then draws. */
static uint32_t row_in_scene(const NwGpuScenePC *scene, struct numtl_s *const *mtls, const struct numtl_s *mtl)
{
    uint32_t n = nw_scenepc_material_count(scene);
    for (uint32_t k = 0; k < n; k++) {
        if (mtls[k] == mtl) {
            return k;
        }
    }
    return NW_SCENEPC_OWN_NONE;
}

/* The material the game draws a mesh with: its own, unless a forced material or a forced table takes its place. */
static struct numtl_s *material_of(struct numtl_s *own)
{
    struct numtl_s *mtl = nurndr_forced_mtl ? nurndr_forced_mtl : own;
    if (mtl && nurndr_forced_mtl_table && mtl->special_id && nurndr_forced_mtl_table[mtl->special_id]) {
        mtl = nurndr_forced_mtl_table[mtl->special_id];
    }
    return mtl;
}

int nw_scenepc_object(const NwGpuScenePC *scene, uint32_t object, struct numtl_s *const *mtls, const float box[6],
                      const void *key, struct numtx_s *wm, bool portal_hidden)
{
    struct nuvec_s min = { box[0], box[1], box[2] }, max = { box[3], box[4], box[5] };
    uint32_t parts[4];
    if (!scene || !nw_scenepc_object_parts(scene, object, parts)) {
        return 0;
    }
    const uint32_t meshes = nw_scenepc_mesh_count(scene);
    NwInterpScope scope = nw_interp_begin(wm, key, wm, radius_of(&min, &max));
    int vis = NuCameraClipTestExtents(&min, &max, wm);
    if (vis) {
        NuRndrSetLocalMtx(wm, vis);
        /* The meshes, then the sprite sets (keyed apart for interpolation). */
        for (uint32_t g = 0; g < parts[1] + parts[3]; g++) {
            bool set = g >= parts[1];
            uint32_t part = set ? meshes + parts[2] + (g - parts[1]) : parts[0] + g, row = 0, triangles = 0;
            nw_scenepc_part_info(scene, part, &row, &triangles);
            nurndr_tritot_this_frame += (int)triangles;
            struct numtl_s *own = mtls[row];
            uint32_t pass = 0;
            for (struct numtl_s *mtl = material_of(own); mtl; mtl = mtl->next, pass++) {
                nw_interp_at(0, set ? 0x10000u + (g - parts[1]) : g, pass);
                rndrstream_3d = &mtl->rs;
                NwCmd *c = nw_rndr_cmd(rndrstream_3d, NW_CMD_SCENEPC);
                c->scenepc = scene;
                c->portal_hidden = portal_hidden;
                c->first = part;
                uint32_t stand_in = mtl != own && !pass ? row_in_scene(scene, mtls, mtl) : NW_SCENEPC_OWN_NONE;
                c->count = mtl == own                              ? row
                           : stand_in != NW_SCENEPC_OWN_NONE       ? stand_in
                           : (own && pass && !nurndr_forced_mtl) ? row | NW_SCENEPC_CHAIN
                                                                   : NW_SCENEPC_OWN_NONE;
                c->scenetex = mtl == own ? nw_scenepc_texture_of(scene, row, mtl->tid)
                              : stand_in != NW_SCENEPC_OWN_NONE ? nw_scenepc_texture_of(scene, stand_in, mtl->tid)
                                                                : 0;
            }
        }
    }
    nw_interp_end(scope);
    return vis;
}
