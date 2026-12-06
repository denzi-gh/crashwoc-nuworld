/* The one bridge between a PC scene (.GSP, src/port/gsp) and the game (docs/gsp-spec.md, section 5).

   The game keeps reading a struct nugscn_s: instances, specials, splines, the state of the objects' animations,
   objects with their bounds. The bridge makes them of the PC scene, in the order the .GSC gave them, so that the
   game's code finds what it found before. Geometry, textures and materials never go through the PS2 records: the
   objects it makes have no geoms, and the PC renderer draws the scene. */
#ifndef NUWORLD_PORT_GSCNPC_BRIDGE_H
#define NUWORLD_PORT_GSCNPC_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "port/gsp/nugscnpc.h"

struct visidata_s;

struct nugscn_s;
struct nugobj_s;
struct numtx_s;
struct numtl_s;
struct NwGpuScenePC;

typedef enum NwGspMode {
    NW_GSP_OFF,   /* the .GSC only */
    NW_GSP_ON,    /* the default: a scene's .GSP when there is one made of its .GSC, else the .GSC */
    NW_GSP_CHECK, /* the .GSC, and the .GSP's game records compared with it, the differences logged */
} NwGspMode;

/* NUWORLD_SCENEPC: off, on (also when unset), check; as NUWORLD_PTLPC and NUWORLD_GRASSPC, the PC file is used
   wherever it is there. */
NwGspMode nw_gsp_mode(void);

/* Where the bridge takes the game's records from: the scene loader's (records beside the scene's heap range), or a
   check's own memory. record: a zeroed host record standing for ps2size bytes of the game's heap; bytes: game memory
   the game's own code reads (a spline's points). */
typedef struct NwGspAlloc {
    void *(*record)(void *user, size_t ps2size, size_t size, size_t align);
    void *(*bytes)(void *user, size_t size, size_t align);
    void *user;
} NwGspAlloc;

/* The .GSP beside a level's scene file (filename as the game names it, "levels\\a\\castle\\castle.gsc"); NULL when
   there is none (or it is refused: logged). Levels and the shared scenes of STUFF alike. */
NUGSCNPC_s *nw_gsp_read(const char *filename);
/* The scene the game reads, made of pc through alloc; NULL out of memory. */
struct nugscn_s *nw_gsp_build(const NUGSCNPC_s *pc, const NwGspAlloc *alloc);

/* pc stands behind scene until nw_gsp_unregister(pc) (the scene's records' cleanup), which frees it; gpu is the
   renderer's copy (gfx/scenepc.h), freed by its own job. */
void nw_gsp_register(struct nugscn_s *scene, NUGSCNPC_s *pc, struct NwGpuScenePC *gpu);
void nw_gsp_unregister(void *pc);
/* The PC scenes alive now. */
uint32_t nw_gsp_scene_count(void);
const NUGSCNPC_s *nw_gsp_of(const struct nugscn_s *scene);
/* The instance of the scene's node called name (exact case); *named: some node is so called. A PC scene's NODE
   names; a .GSC has none but those a conversion gives (node N, "node%04d", is instance N). NULL: no such node, the
   name twice, or its node without an object. What an OBT "obj 2" binds to (docs/gsp-spec.md, section 5.6). */
struct nuinstance_s *nw_gsp_node_instance(const struct nugscn_s *scene, const char *name, bool *named);
/* visiLoadData for a PC scene: the game's visibility table made of its zones and associations (the .VIS folded in),
   the bridge's until the scene goes; NULL: none, and the game builds its own as for a level without a .VIS. */
struct visidata_s *nw_gsp_visibility(struct nugscn_s *scene);
/* NUWORLD_SCENEPC=check: the table the .VIS gave (vd) against the one the .GSP beside filename (the scene's .gsc) gives. */
void nw_gsp_check_visibility(struct nugscn_s *legacy, const struct visidata_s *vd, const char *filename);

/* The PC scene and object behind a game object; false: a .GSC's object. */
bool nw_gsp_object(const struct nugobj_s *gobj, const NUGSCNPC_s **pc, uint32_t *object);

/* Whether an object of a PC scene draws with a game material test takes (a mesh's or a sprite set's): what the
   game's code finds walking a .GSC object's geoms (nuwater's isWaterGobj). false: none, or a .GSC's object. */
bool nw_gsp_object_has_mtl(const struct nugobj_s *gobj, bool (*test)(const struct numtl_s *mtl));

/* NuRndrGScnObj for an object of a PC scene: its meshes recorded for the PC renderer; false: a .GSC's object. */
bool nw_gsp_draw_object(struct nugobj_s *gobj, struct numtx_s *wm, int *clip);
bool nw_gsp_portal_open(struct nugscn_s *scene, const char *name, bool open);

/* NuGScnUpdate for a PC scene: the players' steps on the state the game changes, the clips' matrices. */
void nw_gsp_update(struct nugscn_s *scene, const NUGSCNPC_s *pc, float dt);

/* NUWORLD_SCENEPC=check: the records the .GSP gives against legacy, the scene the .GSC gave, then the scene animations
   over time against the game's own step (legacy_update, run on legacy and undone after); logged. */
void nw_gsp_check(struct nugscn_s *legacy, const char *filename, void (*legacy_update)(struct nugscn_s *scene, float dt));

#endif
