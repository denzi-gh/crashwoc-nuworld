/* The PC scene's renderer (docs/gsp-spec.md, section 6): a .GSP scene's meshes drawn with native shaders
   (assets/shaders/scenepc.*.glsl), its own vertex and index buffers and RGBA textures, the hardware's filtering and GL
   blending. Nothing of the VIF, the VU programs or the GS's arithmetic.

   The game thread records a draw for each mesh of an object the game draws (scenepc_rec.c, from NuRndrGScnObj) in
   the stream of the mesh's material, as the legacy path records a geom: the materials keep their order, their passes
   and the game's own changes to them. The render thread draws it (scenepc.c), in the same space as the legacy draws
   around it (the local x view matrix of the backend), so that both paths meet in one depth buffer. */
#ifndef NUWORLD_GFX_SCENEPC_H
#define NUWORLD_GFX_SCENEPC_H

#include <stdbool.h>
#include <stdint.h>

#include "port/gsp/nugscnpc.h"

struct NwPacket;
struct NwCmd;
struct NwVuMaterial;
struct NwVuObject;
struct numtx_s;
struct numtl_s;

#define NW_SCENEPC_OWN_NONE UINT32_MAX /* NwCmd.count of a pass that is not of the mesh's own material */
#define NW_SCENEPC_CHAIN 0x80000000u   /* NwCmd.count: a later pass of the mesh's own material (row in the rest) */

typedef struct NwGpuScenePC NwGpuScenePC;

/* Game thread. The renderer's copy of a PC scene: its tables and the bytes to upload, owned by the object (the PC
   scene may go first); queue NW_GPU_UPLOAD_SCENEPC, then NW_GPU_FREE_SCENEPC with the scene's records. NULL out of
   memory. tids: the game's texture numbers of the scene's textures (NuGScn's scene->tids), NULL none; a texture
   animation puts one of them on a material, and the draw takes that texture. */
NwGpuScenePC *nw_scenepc_create(const NUGSCNPC_s *pc, const int *tids);
/* Records the meshes of a PC scene's object at wm; mtls: the scene's game materials (the bridge's), by material
   row; key: the game's object, which keys the draws for interpolation as a legacy object's do. Returns the clip state
   as NuRndrGScnObj does: 0 out of view, 1 in view, 2 partly. */
int nw_scenepc_object(const NwGpuScenePC *scene, uint32_t object, struct numtl_s *const *mtls, const float box[6],
                      const void *key, struct numtx_s *wm);

/* The tables the game thread reads (set when the scene is made, never changed). An object's parts: first mesh,
   meshes, first sprite set, sets. A part is a mesh, or mesh count + a sprite set: its material row and triangles. */
bool nw_scenepc_object_parts(const NwGpuScenePC *scene, uint32_t object, uint32_t parts[4]);
uint32_t nw_scenepc_mesh_count(const NwGpuScenePC *scene);
void nw_scenepc_part_info(const NwGpuScenePC *scene, uint32_t part, uint32_t *material, uint32_t *triangles);
/* The scene's texture a material row's game material shows with the game's texture number tid: 0 its own (or one the
   scene does not have), else 1 + the texture (a texture animation's frame). */
uint32_t nw_scenepc_texture_of(const NwGpuScenePC *scene, uint32_t material, int tid);

/* Render thread. */
/* Whether the backend's material for c takes the geom's UV row (a baked mesh that follows its material's UV
   animation), as for a legacy geom unpacked under STMOD 1. */
bool nw_scenepc_uvrow(const struct NwCmd *c);
/* 0 a mesh, 1 a face-on sprite set, 2 a face-Y one: the backend sets the object's sprite row for these as for the
   legacy sprites. */
int nw_scenepc_sprite_mode(const struct NwCmd *c);
void nw_scenepc_upload(NwGpuScenePC *scene);
void nw_scenepc_free(NwGpuScenePC *scene);
/* Draws c (NW_CMD_SCENEPC): o and m are the backend's object and material for it, as for a legacy draw. */
void nw_scenepc_draw(const struct NwPacket *p, const struct NwCmd *c, const struct NwVuObject *o,
                     const struct NwVuMaterial *m);
/* As the legacy and PC-light paths: whether a pass may write alpha (the target keeps it). */
void nw_scenepc_alpha_writes(bool on);
/* A run of a packet begins: the frame copy the water takes is made again at its first water pass. */
void nw_scenepc_run_begin(void);
/* The wave table of the water materials' draws that follow (the game's NW_CMD_WAVES). */
void nw_scenepc_waves(const float waves[32][4]);
void nw_scenepc_shutdown(void);

#endif
