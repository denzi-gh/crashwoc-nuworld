/* A cutscene: its definition, loaded section by section, and an instance playing it. The order of the sections and
   of the systems' updates is written here and nowhere else. */
#include <math.h>
#include <stdlib.h>

#include "port/gcutpc/internal.h"

typedef struct MetaRecord {
    const char *name;
    float duration;
    float units;
} MetaRecord;

static const NUCOREPCFIELD_s meta_fields[] = {
    NUCOREPC_FIELD(MetaRecord, name, NUCOREPC_STR, 1, 0),
    NUCOREPC_FIELD(MetaRecord, duration, NUCOREPC_F32, 1, 0),
    NUCOREPC_FIELD(MetaRecord, units, NUCOREPC_F32, 1, 1),
};
static const NUCOREPCRECORD_s meta_record = NUCOREPC_RECORD("meta", MetaRecord, meta_fields);

static bool load_meta(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene)
{
    void *records;
    uint32_t count;
    if (!NuCorePCTableRead(file, "META", &meta_record, &records, &count)) {
        return false;
    }
    if (count != 1) {
        return NuCorePCFail(file->error, "META: %u meta records, one expected", count);
    }
    const MetaRecord *meta = records;
    if (!(meta->duration >= NUANIMPC_FIRST_FRAME) || !isfinite(meta->duration)) {
        return NuCorePCFail(file->error, "META: a duration of %g frames", meta->duration);
    }
    scene->name = meta->name;
    scene->duration = meta->duration;
    scene->units = meta->units;
    return true;
}

static const NUCOREPCFORMAT_s csp_format = { "CUTP", "CSP", 1 };

static bool load_curves(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene)
{
    return NuAnimPCCurvesLoad(file, &scene->anim);
}

static bool load_transforms(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene)
{
    return NuAnimPCTransformsLoad(file, &scene->anim);
}

/* Each loader may use what those before it loaded: curves, then the transforms made of them, then the parts. */
typedef bool (*SectionLoader)(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene);
static const SectionLoader loaders[] = {
    load_meta,
    load_curves,
    load_transforms,
    NuGCutPCCamSysLoad,
    NuGCutPCRigidSysLoad,
    NuGCutPCCharacterSysLoad,
    NuGCutPCLocatorSysLoad,
};

NUGCUTPCSCENE_s *NuGCutPCSceneLoad(const void *data, size_t size, NUGCUTPCERROR_s *error)
{
    NUGCUTPCERROR_s ignored;
    error = error ? error : &ignored;
    error->text[0] = '\0';
    NUCOREPCARENA_s *arena = NuCorePCArenaCreate();
    NUGCUTPCSCENE_s *scene = arena ? NuCorePCArenaAlloc(arena, 1, sizeof(*scene)) : NULL;
    if (!scene) {
        NuCorePCArenaDestroy(arena);
        NuCorePCFail(error, "out of memory");
        return NULL;
    }
    scene->arena = arena;
    NUCOREPCFILE_s file;
    bool ok = NuCorePCFileOpen(&file, &csp_format, data, size, arena, error);
    for (size_t i = 0; ok && i < sizeof(loaders) / sizeof(*loaders); i++) {
        ok = loaders[i](&file, scene);
    }
    if (!ok) {
        NuCorePCArenaDestroy(arena);
        return NULL;
    }
    return scene;
}

void NuGCutPCSceneFree(NUGCUTPCSCENE_s *scene)
{
    if (scene) {
        NuCorePCArenaDestroy(scene->arena); /* the scene lives in its own arena */
    }
}

const char *NuGCutPCSceneName(const NUGCUTPCSCENE_s *scene)
{
    return scene->name;
}

float NuGCutPCSceneDuration(const NUGCUTPCSCENE_s *scene)
{
    return scene->duration;
}

/* Instances. */

static void update_systems(instNUGCUTPCSCENE_s *inst)
{
    instNuGCutPCCamSysUpdate(inst);
    instNuGCutPCRigidSysUpdate(inst);
}

instNUGCUTPCSCENE_s *instNuGCutPCSceneCreate(const NUGCUTPCSCENE_s *scene)
{
    instNUGCUTPCSCENE_s *inst = calloc(1, sizeof(*inst));
    if (!inst) {
        return NULL;
    }
    inst->def = scene;
    inst->time = NUANIMPC_FIRST_FRAME;
    inst->cameras.shown = NUGCUTPC_NO_CAMERA;
    if (!instNuGCutPCRigidSysCreate(inst)) {
        instNuGCutPCSceneDestroy(inst);
        return NULL;
    }
    return inst;
}

void instNuGCutPCSceneDestroy(instNUGCUTPCSCENE_s *inst)
{
    if (inst) {
        instNuGCutPCRigidSysDestroy(inst);
        free(inst);
    }
}

void instNuGCutPCSceneSetLooping(instNUGCUTPCSCENE_s *inst, bool looping)
{
    inst->looping = looping;
}

void instNuGCutPCSceneStart(instNUGCUTPCSCENE_s *inst)
{
    inst->time = NUANIMPC_FIRST_FRAME;
    inst->running = true;
    inst->finished = false;
    update_systems(inst);
}

/* On by some frames; at the end a looping cutscene starts again from frame 1, another one stops on its last. */
void instNuGCutPCSceneUpdate(instNUGCUTPCSCENE_s *inst, float frames)
{
    if (!inst->running) {
        return;
    }
    float duration = inst->def->duration, span = duration - NUANIMPC_FIRST_FRAME;
    inst->time += frames;
    if (inst->time > duration) {
        if (inst->looping && span > 0) {
            inst->time = NUANIMPC_FIRST_FRAME + fmodf(inst->time - NUANIMPC_FIRST_FRAME, span);
        } else {
            inst->time = duration;
            inst->running = false;
            inst->finished = true;
        }
    }
    update_systems(inst);
}

void instNuGCutPCSceneEnd(instNUGCUTPCSCENE_s *inst)
{
    inst->running = false;
    inst->finished = true;
}

float instNuGCutPCSceneTime(const instNUGCUTPCSCENE_s *inst)
{
    return inst->time;
}

bool instNuGCutPCSceneIsFinished(const instNUGCUTPCSCENE_s *inst)
{
    return inst->finished;
}

int instNuGCutPCSceneCamera(const instNUGCUTPCSCENE_s *inst, NUGCUTPCMTX_s *matrix)
{
    if (matrix && inst->cameras.shown != NUGCUTPC_NO_CAMERA) {
        *matrix = inst->cameras.matrix;
    }
    return inst->cameras.shown;
}

bool instNuGCutPCSceneRigid(const instNUGCUTPCSCENE_s *inst, uint32_t rigid, NUGCUTPCMTX_s *matrix)
{
    if (matrix) {
        *matrix = inst->rigids.matrices[rigid];
    }
    return inst->rigids.visible[rigid];
}
