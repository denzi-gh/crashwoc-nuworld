/* NuGCutPC: the PC cutscene system, reading CSP files (docs/csp-spec.md).

   It stands apart from the PS2 cutscenes (gamelib/gcutscn, src/port/gcutscn.c): nothing here includes or calls the
   legacy code, and nothing of the PS2 engine's behaviour is carried over. Pure C: no files, no SDL, no game state.
   A definition is loaded from the bytes of a .CSP; an instance plays it.

   Definitions can be sampled at any fractional frame, including an instance's current time. */
#ifndef NUGCUTPC_H
#define NUGCUTPC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "port/nuanimpc/nuanimpc.h"

#define NUGCUTPC_ERROR_SIZE NUCOREPC_ERROR_SIZE
#define NUGCUTPC_NO_CAMERA (-1)

/* The matrix and the error are the shared ones (NuAnimPC, NuCorePC) under the cutscenes' names. */
typedef NUANIMPCMTX_s NUGCUTPCMTX_s;
typedef NUCOREPCERROR_s NUGCUTPCERROR_s;

typedef struct NUGCUTPCSCENE_s NUGCUTPCSCENE_s;         /* a loaded .CSP: read only */
typedef struct instNUGCUTPCSCENE_s instNUGCUTPCSCENE_s; /* a definition being played */

/* Definitions. */

/* The CSP in data (size bytes, which the definition does not keep), or NULL with the reason in error. */
NUGCUTPCSCENE_s *NuGCutPCSceneLoad(const void *data, size_t size, NUGCUTPCERROR_s *error);
void NuGCutPCSceneFree(NUGCUTPCSCENE_s *scene);
/* The scene's rotations through a sine table of 65536 steps a turn (NuAnimPCAngleTable), or, with NULL, through
   sinf and cosf as a scene is loaded. A scene made from a cutscene of the old engine shows that engine's own
   matrices when given its table; the table is borrowed and must outlive the scene. */
void NuGCutPCSceneAngleTable(NUGCUTPCSCENE_s *scene, const float *table);

const char *NuGCutPCSceneName(const NUGCUTPCSCENE_s *scene); /* NULL when the file has none */
float NuGCutPCSceneDuration(const NUGCUTPCSCENE_s *scene);   /* its last frame; the first is 1 */

uint32_t NuGCutPCSignalCount(const NUGCUTPCSCENE_s *scene);
const char *NuGCutPCSignalName(const NUGCUTPCSCENE_s *scene, uint32_t index);
bool NuGCutPCSignalAt(const NUGCUTPCSCENE_s *scene, uint32_t index, float time, float *out);
/* Sample a named SIGS curve by its case-sensitive name. False leaves out untouched. */
bool NuGCutPCSignalSample(const NUGCUTPCSCENE_s *scene, const char *name, float time, float *out);

uint32_t NuGCutPCCameraCount(const NUGCUTPCSCENE_s *scene);
int NuGCutPCCameraShown(const NUGCUTPCSCENE_s *scene, float time); /* an index, or NUGCUTPC_NO_CAMERA */
void NuGCutPCCameraMatrix(const NUGCUTPCSCENE_s *scene, uint32_t camera, float time, NUGCUTPCMTX_s *out);
/* The camera's own lens: the vertical field of view in radians and the clip planes; 0 for each the file leaves to
   the game. False, with nothing written, for a camera the scene does not have. */
bool NuGCutPCCameraLens(const NUGCUTPCSCENE_s *scene, uint32_t camera, float *fov, float *near_clip, float *far_clip);

uint32_t NuGCutPCRigidCount(const NUGCUTPCSCENE_s *scene);
const char *NuGCutPCRigidName(const NUGCUTPCSCENE_s *scene, uint32_t rigid);
bool NuGCutPCRigidVisible(const NUGCUTPCSCENE_s *scene, uint32_t rigid, float time);
void NuGCutPCRigidMatrix(const NUGCUTPCSCENE_s *scene, uint32_t rigid, float time, NUGCUTPCMTX_s *out);

typedef struct NUGCUTPCCHARPOSE_s {
    NUGCUTPCMTX_s matrix;
    const char *name;
    uint32_t joint_count, weight_count; /* weight_count is the first facial layer's width */
    uint8_t type;
    bool visible;
    float animix, blendframes, animrate; /* authored channels before the game's clip selection */
    uint32_t face_layer_count;
} NUGCUTPCCHARPOSE_s;

typedef struct NUGCUTPCJOINTPOSE_s {
    const char *name;
    bool animated;
    uint8_t flags; /* XFRM joint flags, including orientation and inherited scale controls */
    NUGCUTPCMTX_s local; /* animation-space transform; animated=false selects the model's bind pose */
} NUGCUTPCJOINTPOSE_s;

typedef enum NuGCutPCParentKind {
    NUGCUTPC_PARENT_NONE, NUGCUTPC_PARENT_RIGID, NUGCUTPC_PARENT_CHARACTER
} NuGCutPCParentKind;
#define NUGCUTPC_NO_JOINT NUANIMPC_NO_JOINT

typedef struct NUGCUTPCLOCATORPOSE_s {
    NUGCUTPCMTX_s local; /* before applying the effect pivot or attaching to a parent */
    const char *type_name;
    NuGCutPCParentKind parent_kind;
    uint32_t parent, joint; /* joint is meaningful only on a character */
    uint8_t flags, type_flags;
    int32_t direction;
    float value, param1, param2, pivot[3];
    bool visible;
} NUGCUTPCLOCATORPOSE_s;

uint32_t NuGCutPCCharacterCount(const NUGCUTPCSCENE_s *scene);
/* Bind matrix before the body animation. Returns whether the character has a body track. */
bool NuGCutPCCharacterBase(const NUGCUTPCSCENE_s *scene, uint32_t character, NUGCUTPCMTX_s *out);
bool NuGCutPCCharacterSample(const NUGCUTPCSCENE_s *scene, uint32_t character, float time, NUGCUTPCCHARPOSE_s *out);
bool NuGCutPCJointSample(const NUGCUTPCSCENE_s *scene, uint32_t character, uint32_t joint, float time,
                         NUGCUTPCJOINTPOSE_s *out);
bool NuGCutPCFaceWeight(const NUGCUTPCSCENE_s *scene, uint32_t character, uint32_t weight, float time, float *out);
uint32_t NuGCutPCFaceWeightCount(const NUGCUTPCSCENE_s *scene, uint32_t character, uint32_t layer);
bool NuGCutPCFaceLayerWeight(const NUGCUTPCSCENE_s *scene, uint32_t character, uint32_t layer, uint32_t weight,
                             float time, float *out);

/* Model data in game space; parents precede children. Only the orientation's 3x3 is used. */
typedef NUANIMPCBONE_s NUGCUTPCBONE_s; /* parent: NUGCUTPC_NO_JOINT for a root */
/* Hash the name and model data in exactly the order passed to the palette evaluator. */
uint64_t NuGCutPCRigSignature(const NUGCUTPCBONE_s *bones, const char *const *names, uint32_t count);
/* A zero or mismatched rig signature selects the curve evaluation.
   Caller-owned arrays of count entries. palette is model space and can be passed to NuGCutPCLocatorMatrix.
   scale_scratch holds inherited scale during this evaluation. */
bool NuGCutPCCharacterPalette(const NUGCUTPCSCENE_s *scene, uint32_t character, float time,
                              const NUGCUTPCBONE_s *bones, uint32_t count, uint64_t rig, NUGCUTPCMTX_s *palette,
                              float (*scale_scratch)[3]);
uint32_t NuGCutPCLocatorCount(const NUGCUTPCSCENE_s *scene);
bool NuGCutPCLocatorSample(const NUGCUTPCSCENE_s *scene, uint32_t locator, float time, NUGCUTPCLOCATORPOSE_s *out);
/* In scene space. For a joint attachment supply the parent's evaluated model-space joint palette at time.
   apply_pivot selects the effect origin; false selects the locator's frame. */
bool NuGCutPCLocatorMatrix(const NUGCUTPCSCENE_s *scene, uint32_t locator, float time, const NUGCUTPCMTX_s *joints,
                           uint32_t joint_count, bool apply_pivot, NUGCUTPCMTX_s *out);

/* Instances. */

instNUGCUTPCSCENE_s *instNuGCutPCSceneCreate(const NUGCUTPCSCENE_s *scene);
void instNuGCutPCSceneDestroy(instNUGCUTPCSCENE_s *inst);
void instNuGCutPCSceneSetLooping(instNUGCUTPCSCENE_s *inst, bool looping);
void instNuGCutPCSceneStart(instNUGCUTPCSCENE_s *inst); /* at frame 1 */
void instNuGCutPCSceneUpdate(instNUGCUTPCSCENE_s *inst, float frames); /* on by that many of its frames */
void instNuGCutPCSceneEnd(instNUGCUTPCSCENE_s *inst);

float instNuGCutPCSceneTime(const instNUGCUTPCSCENE_s *inst);
bool instNuGCutPCSceneIsFinished(const instNUGCUTPCSCENE_s *inst);
int instNuGCutPCSceneCamera(const instNUGCUTPCSCENE_s *inst, NUGCUTPCMTX_s *matrix); /* the camera shown, or none */
bool instNuGCutPCSceneRigid(const instNUGCUTPCSCENE_s *inst, uint32_t rigid, NUGCUTPCMTX_s *matrix); /* visible? */

#endif /* NUGCUTPC_H */
