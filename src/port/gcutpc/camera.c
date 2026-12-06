/* Cameras (docs/formats/cut-nxg.md, CAMS): which camera is shown, and where each one is. */
#include <math.h>

#include "port/gcutpc/internal.h"
#include "port/nuanimpc/affine.h"

typedef struct CamSysRecord {
    int32_t initial;
    uint32_t switches;
} CamSysRecord;

typedef struct CameraRecord {
    uint32_t id;
    const char *name;
    uint8_t flags;
    float matrix[16];
    uint32_t transform;
    float fov, near, far, focus;
} CameraRecord;

static const NUCOREPCFIELD_s camsys_fields[] = {
    NUCOREPC_FIELD(CamSysRecord, initial, NUCOREPC_I32, 1, -1),
    NUCOREPC_FIELD(CamSysRecord, switches, NUCOREPC_REF, 1, 0),
};
static const NUCOREPCFIELD_s camera_fields[] = {
    NUCOREPC_FIELD(CameraRecord, id, NUCOREPC_U32, 1, 0),
    NUCOREPC_FIELD(CameraRecord, name, NUCOREPC_STR, 1, 0),
    NUCOREPC_FIELD(CameraRecord, flags, NUCOREPC_U8, 1, 0),
    NUCOREPC_FIELD(CameraRecord, matrix, NUCOREPC_F32, 16, 0),
    NUCOREPC_FIELD(CameraRecord, transform, NUCOREPC_REF, 1, 0),
    NUCOREPC_FIELD(CameraRecord, fov, NUCOREPC_F32, 1, 0),
    NUCOREPC_FIELD(CameraRecord, near, NUCOREPC_F32, 1, 0),
    NUCOREPC_FIELD(CameraRecord, far, NUCOREPC_F32, 1, 0),
    NUCOREPC_FIELD(CameraRecord, focus, NUCOREPC_F32, 1, 0),
};
static const NUCOREPCRECORD_s camsys_record = NUCOREPC_RECORD("camera_system", CamSysRecord, camsys_fields);
static const NUCOREPCRECORD_s camera_record = NUCOREPC_RECORD("camera", CameraRecord, camera_fields);

static bool load_switches(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene)
{
    void *records;
    uint32_t count;
    if (!NuCorePCTableRead(file, "CAMS", &camsys_record, &records, &count)) {
        return false;
    }
    if (count == 0) {
        scene->cameras.initial = NUGCUTPC_NO_CAMERA;
        return true;
    }
    const CamSysRecord *sys = records;
    scene->cameras.initial = sys->initial;
    if (!NuAnimPCCurveRef(file, &scene->anim, sys->switches, true, "the camera switches", &scene->cameras.switches)) {
        return false;
    }
    if (scene->cameras.switches && scene->cameras.switches->kind != NUANIMPC_STEP) {
        return NuCorePCFail(file->error, "the camera switches are not a step curve");
    }
    return true;
}

static bool load_camera(NUCOREPCFILE_s *file, const NUGCUTPCSCENE_s *scene, const CameraRecord *rec,
                        NUGCUTPCCAMERA_s *out)
{
    *out = (NUGCUTPCCAMERA_s){ .id = rec->id, .name = rec->name, .flags = rec->flags, .fov = rec->fov,
                               .near_clip = rec->near, .far_clip = rec->far, .focus = rec->focus };
    memcpy(out->matrix.m, rec->matrix, sizeof(out->matrix.m));
    return NuAnimPCTransformRef(file, &scene->anim, rec->transform, NUANIMPC_CAMERA, "a camera", &out->transform);
}

bool NuGCutPCCamSysLoad(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene)
{
    void *records;
    uint32_t count;
    if (!load_switches(file, scene) || !NuCorePCTableRead(file, "CAMS", &camera_record, &records, &count)) {
        return false;
    }
    NUGCUTPCCAMERA_s *cameras = NuCorePCArenaAlloc(file->arena, count, sizeof(*cameras));
    if (!cameras && count) {
        return NuCorePCFail(file->error, "out of memory");
    }
    for (uint32_t i = 0; i < count; i++) {
        if (!load_camera(file, scene, (const CameraRecord *)records + i, &cameras[i])) {
            return false;
        }
    }
    scene->cameras.cameras = cameras;
    scene->cameras.count = count;
    return true;
}

/* The definition at a time. */

uint32_t NuGCutPCCameraCount(const NUGCUTPCSCENE_s *scene)
{
    return scene->cameras.count;
}

int NuGCutPCCameraShown(const NUGCUTPCSCENE_s *scene, float time)
{
    const NUGCUTPCCAMSYS_s *sys = &scene->cameras;
    float index = sys->switches ? NuAnimPCCurveEval(sys->switches, time) : (float)sys->initial;
    if (!(index >= 0 && index < (float)sys->count)) {
        return NUGCUTPC_NO_CAMERA;
    }
    return (int)index;
}

void NuGCutPCCameraMatrix(const NUGCUTPCSCENE_s *scene, uint32_t camera, float time, NUGCUTPCMTX_s *out)
{
    const NUGCUTPCCAMERA_s *cam = &scene->cameras.cameras[camera];
    if (cam->transform) {
        NuAnimPCTransformMatrix(cam->transform, time, out);
    } else {
        *out = cam->matrix;
    }
}

/* The instance. */

void instNuGCutPCCamSysUpdate(instNUGCUTPCSCENE_s *inst)
{
    instNUGCUTPCCAMSYS_s *cams = &inst->cameras;
    cams->shown = NuGCutPCCameraShown(inst->def, inst->time);
    if (cams->shown != NUGCUTPC_NO_CAMERA) {
        NuGCutPCCameraMatrix(inst->def, (uint32_t)cams->shown, inst->time, &cams->matrix);
    }
}

bool NuGCutPCCameraLens(const NUGCUTPCSCENE_s *scene, uint32_t camera, float *fov, float *near_clip, float *far_clip)
{
    if (!scene || camera >= scene->cameras.count) return false;
    const NUGCUTPCCAMERA_s *cam = &scene->cameras.cameras[camera];
    *fov = cam->fov;
    *near_clip = cam->near_clip;
    *far_clip = cam->far_clip;
    return true;
}
