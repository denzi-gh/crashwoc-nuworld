/* Rigids (docs/csp-spec.md, RIGS): the scenes' objects the cutscene moves and shows. An animated rigid is its
   transform's matrix moved by its base matrix's position. */
#include <math.h>
#include <stdlib.h>

#include "port/gcutpc/internal.h"
#include "port/nuanimpc/affine.h"

#define RIGID_VISIBLE 0x1

typedef struct RigidRecord {
    const char *name;
    const char *scene;
    uint8_t flags;
    float matrix[16];
    uint32_t transform;
    uint32_t visibility;
} RigidRecord;

static const NUCOREPCFIELD_s rigid_fields[] = {
    NUCOREPC_FIELD(RigidRecord, name, NUCOREPC_STR, 1, 0),
    NUCOREPC_FIELD(RigidRecord, scene, NUCOREPC_STR, 1, 0),
    NUCOREPC_FIELD(RigidRecord, flags, NUCOREPC_U8, 1, 0),
    NUCOREPC_FIELD(RigidRecord, matrix, NUCOREPC_F32, 16, 0),
    NUCOREPC_FIELD(RigidRecord, transform, NUCOREPC_REF, 1, 0),
    NUCOREPC_FIELD(RigidRecord, visibility, NUCOREPC_REF, 1, 0),
};
static const NUCOREPCRECORD_s rigid_record = NUCOREPC_RECORD("rigid", RigidRecord, rigid_fields);

static bool load_rigid(NUCOREPCFILE_s *file, const NUGCUTPCSCENE_s *scene, const RigidRecord *rec,
                       NUGCUTPCRIGID_s *out)
{
    *out = (NUGCUTPCRIGID_s){ .name = rec->name, .scene = rec->scene, .flags = rec->flags };
    memcpy(out->matrix.m, rec->matrix, sizeof(out->matrix.m));
    if (!NuAnimPCTransformRef(file, &scene->anim, rec->transform, NUANIMPC_RIGID, "a rigid", &out->transform) ||
        !NuAnimPCCurveRef(file, &scene->anim, rec->visibility, true, "a rigid's visibility", &out->visibility)) {
        return false;
    }
    if (out->visibility && out->visibility->kind != NUANIMPC_STEP) {
        return NuCorePCFail(file->error, "rigid %s: its visibility is not a step curve", rec->name ? rec->name : "");
    }
    return true;
}

/* rigid_sample: the object's whole matrix at a time, as camera_sample is the camera's (docs/csp-spec.md). */
static const NUCOREPCFIELD_s rigid_sample_fields[] = {
    NUCOREPC_FIELD(NUGCUTPCRIGIDSAMPLE_s, rigid, NUCOREPC_U32, 1, 0),
    NUCOREPC_FIELD(NUGCUTPCRIGIDSAMPLE_s, time, NUCOREPC_F32, 1, 0),
    NUCOREPC_FIELD(NUGCUTPCRIGIDSAMPLE_s, blend_next, NUCOREPC_U8, 1, 0),
    NUCOREPC_FIELD(NUGCUTPCRIGIDSAMPLE_s, matrix, NUCOREPC_F32, 16, 0),
};
static const NUCOREPCRECORD_s rigid_sample_record =
    NUCOREPC_RECORD("rigid_sample", NUGCUTPCRIGIDSAMPLE_s, rigid_sample_fields);

static bool load_samples(NUCOREPCFILE_s *file, float duration, NUGCUTPCRIGID_s *rigids, uint32_t count)
{
    void *records;
    uint32_t sample_count;
    if (!NuCorePCTableRead(file, "RIGS", &rigid_sample_record, &records, &sample_count)) return false;
    const NUGCUTPCRIGIDSAMPLE_s *samples = records;
    for (uint32_t i = 0; i < sample_count; i++) {
        const NUGCUTPCRIGIDSAMPLE_s *sample = &samples[i];
        if (sample->rigid >= count || !(sample->time >= 1 && sample->time <= duration)) {
            return NuCorePCFail(file->error, "rigid sample %u: invalid rigid index or time", i);
        }
        if (i && (sample->rigid < samples[i - 1].rigid ||
                  (sample->rigid == samples[i - 1].rigid && sample->time <= samples[i - 1].time))) {
            return NuCorePCFail(file->error, "rigid sample %u: expected increasing rigid indices and times", i);
        }
        if (sample->blend_next > 1 || (sample->blend_next &&
            (i + 1 == sample_count || samples[i + 1].rigid != sample->rigid))) {
            return NuCorePCFail(file->error, "rigid sample %u: invalid interpolation segment", i);
        }
        for (unsigned j = 0; j < 16; j++) {
            if (!isfinite(sample->matrix.m[j])) {
                return NuCorePCFail(file->error, "rigid sample %u: non-finite matrix", i);
            }
        }
        NUGCUTPCRIGID_s *rigid = &rigids[sample->rigid];
        if (!rigid->sample_count) rigid->samples = sample;
        rigid->sample_count++;
    }
    return true;
}

bool NuGCutPCRigidSysLoad(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene)
{
    void *records;
    uint32_t count;
    if (!NuCorePCTableRead(file, "RIGS", &rigid_record, &records, &count)) {
        return false;
    }
    NUGCUTPCRIGID_s *rigids = NuCorePCArenaAlloc(file->arena, count, sizeof(*rigids));
    if (!rigids && count) {
        return NuCorePCFail(file->error, "out of memory");
    }
    for (uint32_t i = 0; i < count; i++) {
        if (!load_rigid(file, scene, (const RigidRecord *)records + i, &rigids[i])) {
            return false;
        }
    }
    if (!load_samples(file, scene->duration, rigids, count)) {
        return false;
    }
    scene->rigids.rigids = rigids;
    scene->rigids.count = count;
    return true;
}

/* The definition at a time. */

uint32_t NuGCutPCRigidCount(const NUGCUTPCSCENE_s *scene)
{
    return scene->rigids.count;
}

const char *NuGCutPCRigidName(const NUGCUTPCSCENE_s *scene, uint32_t rigid)
{
    return scene->rigids.rigids[rigid].name;
}

bool NuGCutPCRigidVisible(const NUGCUTPCSCENE_s *scene, uint32_t rigid, float time)
{
    const NUGCUTPCRIGID_s *r = &scene->rigids.rigids[rigid];
    if (!r->visibility) {
        return (r->flags & RIGID_VISIBLE) != 0;
    }
    return NuAnimPCCurveEval(r->visibility, time) != 0;
}

void NuGCutPCRigidMatrix(const NUGCUTPCSCENE_s *scene, uint32_t rigid, float time, NUGCUTPCMTX_s *out)
{
    NuAnimPCAngleTable(scene->angle_table);
    const NUGCUTPCRIGID_s *r = &scene->rigids.rigids[rigid];
    /* A sample at this very time is the matrix; between two of a continuous segment, their blend. */
    uint32_t first = 0, end = r->sample_count;
    while (first < end) {
        uint32_t mid = first + (end - first) / 2;
        if (time == r->samples[mid].time) {
            *out = r->samples[mid].matrix;
            return;
        }
        if (time > r->samples[mid].time) first = mid + 1;
        else end = mid;
    }
    if (first && first < r->sample_count && r->samples[first - 1].blend_next) {
        const NUGCUTPCRIGIDSAMPLE_s *a = &r->samples[first - 1], *b = &r->samples[first];
        if (nw_pose_blend(out->m, a->matrix.m, b->matrix.m, (time - a->time) / (b->time - a->time))) return;
    }
    if (!r->transform) {
        *out = r->matrix;
        return;
    }
    NuAnimPCTransformMatrix(r->transform, time, out);
    for (int i = 12; i < 15; i++) {
        out->m[i] += r->matrix.m[i];
    }
}

/* The instance. */

bool instNuGCutPCRigidSysCreate(instNUGCUTPCSCENE_s *inst)
{
    uint32_t count = inst->def->rigids.count;
    instNUGCUTPCRIGIDSYS_s *sys = &inst->rigids;
    sys->matrices = calloc(count ? count : 1, sizeof(*sys->matrices));
    sys->visible = calloc(count ? count : 1, sizeof(*sys->visible));
    return sys->matrices && sys->visible;
}

void instNuGCutPCRigidSysDestroy(instNUGCUTPCSCENE_s *inst)
{
    free(inst->rigids.matrices);
    free(inst->rigids.visible);
    inst->rigids = (instNUGCUTPCRIGIDSYS_s){ 0 };
}

void instNuGCutPCRigidSysUpdate(instNUGCUTPCSCENE_s *inst)
{
    instNUGCUTPCRIGIDSYS_s *sys = &inst->rigids;
    for (uint32_t i = 0; i < inst->def->rigids.count; i++) {
        sys->visible[i] = NuGCutPCRigidVisible(inst->def, i, inst->time);
        NuGCutPCRigidMatrix(inst->def, i, inst->time, &sys->matrices[i]);
    }
}
