/* What the files of the PC cutscene system share, and nothing else: the definition and instance structures. The
   container, the schema and the .TXT reader are NuCorePC's, curves and transforms NuAnimPC's. The order of a
   definition's sections, and of an instance's updates, is written once, in scene.c. */
#ifndef NUGCUTPC_INTERNAL_H
#define NUGCUTPC_INTERNAL_H

#include <string.h>

#include "port/gcutpc/nugcutpc.h"
#include "port/nuanimpc/nuanimpc.h"
#include "port/nucorepc/nucorepc.h"

/* The definition. */
typedef struct NUGCUTPCCAMERASAMPLE_s {
    uint32_t camera; /* index in the camera table */
    float time;
    uint8_t blend_next;
    NUGCUTPCMTX_s matrix;
} NUGCUTPCCAMERASAMPLE_s;

typedef struct NUGCUTPCCAMERA_s {
    uint32_t id;
    const char *name;
    uint8_t flags;
    NUGCUTPCMTX_s matrix;
    const NUANIMPCTRANSFORM_s *transform; /* NULL: the matrix */
    const NUGCUTPCCAMERASAMPLE_s *samples;
    uint32_t sample_count;
    float fov, near_clip, far_clip, focus; /* 0: the game's */
} NUGCUTPCCAMERA_s;

typedef struct NUGCUTPCCAMSYS_s {
    const NUGCUTPCCAMERA_s *cameras;
    uint32_t count;
    int32_t initial;
    const NUANIMPCCURVE_s *switches; /* a step curve of camera indices, NULL: the initial one throughout */
} NUGCUTPCCAMSYS_s;

/* A fidelity sample of an object: its whole matrix at a time (the fields are the file's, by name). */
typedef struct NUGCUTPCRIGIDSAMPLE_s {
    uint32_t rigid; /* index in the rigid table */
    float time;
    uint8_t blend_next;
    NUGCUTPCMTX_s matrix;
} NUGCUTPCRIGIDSAMPLE_s;

typedef struct NUGCUTPCRIGID_s {
    const char *name;
    const char *scene; /* NULL: the main scene */
    uint8_t flags;
    NUGCUTPCMTX_s matrix;
    const NUANIMPCTRANSFORM_s *transform; /* NULL: the matrix */
    const NUANIMPCCURVE_s *visibility;    /* a step curve, NULL: the flag */
    const struct NUGCUTPCRIGIDSAMPLE_s *samples;
    uint32_t sample_count;
} NUGCUTPCRIGID_s;

typedef struct NUGCUTPCRIGIDSYS_s {
    const NUGCUTPCRIGID_s *rigids;
    uint32_t count;
} NUGCUTPCRIGIDSYS_s;

struct NUGCUTPCSCENE_s {
    NUCOREPCARENA_s *arena;
    const char *name;
    float duration, units;
    const float *angle_table; /* NuGCutPCSceneAngleTable: borrowed, NULL for sinf and cosf */
    NUANIMPCSET_s anim; /* the file's curves and transforms, cited by the parts below */
    NUGCUTPCCAMSYS_s cameras;
    NUGCUTPCRIGIDSYS_s rigids;
    struct CharacterRecord *characters;
    const NUGCUTPCMTX_s *palette_matrices;
    struct JointRecord *joints;
    struct FaceLayer *extra_faces;
    struct LocatorRecord *locators;
    struct LocatorTypeRecord *locator_types;
    const struct SignalRecord *signals;
    uint32_t character_count, locator_count, signal_count;
};

/* Section loaders, called by scene.c in the order of the file's dependencies. */
bool NuGCutPCCamSysLoad(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene);
bool NuGCutPCRigidSysLoad(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene);
bool NuGCutPCCharacterSysLoad(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene);
bool NuGCutPCLocatorSysLoad(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene);

/* The instance: each system's state, updated by scene.c in a fixed order. */
typedef struct instNUGCUTPCCAMSYS_s {
    int shown;
    NUGCUTPCMTX_s matrix;
} instNUGCUTPCCAMSYS_s;

typedef struct instNUGCUTPCRIGIDSYS_s {
    NUGCUTPCMTX_s *matrices;
    bool *visible;
} instNUGCUTPCRIGIDSYS_s;

struct instNUGCUTPCSCENE_s {
    const NUGCUTPCSCENE_s *def;
    float time;
    bool looping, running, finished;
    instNUGCUTPCCAMSYS_s cameras;
    instNUGCUTPCRIGIDSYS_s rigids;
};

void instNuGCutPCCamSysUpdate(instNUGCUTPCSCENE_s *inst);
bool instNuGCutPCRigidSysCreate(instNUGCUTPCSCENE_s *inst);
void instNuGCutPCRigidSysDestroy(instNUGCUTPCSCENE_s *inst);
void instNuGCutPCRigidSysUpdate(instNUGCUTPCSCENE_s *inst);

#endif /* NUGCUTPC_INTERNAL_H */
