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

static const NUCOREPCFORMAT_s nxg_format = { "CUT2", "NXG CUT", 1 };

static bool load_curves(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene)
{
    return NuAnimPCCurvesLoad(file, &scene->anim);
}

static bool load_transforms(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene)
{
    return NuAnimPCTransformsLoad(file, &scene->anim);
}

typedef struct SignalRecord {
    const char *name;
    uint32_t curve;
    const NUANIMPCCURVE_s *track;
} SignalRecord;

static const NUCOREPCFIELD_s signal_fields[] = {
    NUCOREPC_FIELD(SignalRecord, name, NUCOREPC_STR, 1, 0),
    NUCOREPC_FIELD(SignalRecord, curve, NUCOREPC_REF, 1, 0),
};
static const NUCOREPCRECORD_s signal_record = NUCOREPC_RECORD("signal", SignalRecord, signal_fields);

static int compare_signals(const void *a, const void *b)
{
    const SignalRecord *lhs = a, *rhs = b;
    return strcmp(lhs->name, rhs->name);
}

static bool load_signals(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene)
{
    void *records;
    if (!NuCorePCTableRead(file, "SIGS", &signal_record, &records, &scene->signal_count)) return false;
    SignalRecord *signals = records;
    for (uint32_t i = 0; i < scene->signal_count; i++) {
        SignalRecord *s = &signals[i];
        if (!s->name || !s->name[0]) return NuCorePCFail(file->error, "signal %u: empty name", i);
        if (!NuAnimPCCurveRef(file, &scene->anim, s->curve, false, s->name, &s->track)) return false;
    }
    if (scene->signal_count > 1) qsort(signals, scene->signal_count, sizeof(*signals), compare_signals);
    for (uint32_t i = 1; i < scene->signal_count; i++) {
        if (!strcmp(signals[i - 1].name, signals[i].name))
            return NuCorePCFail(file->error, "duplicate signal %s", signals[i].name);
    }
    scene->signals = signals;
    return true;
}

uint32_t NuGCutPCSignalCount(const NUGCUTPCSCENE_s *scene)
{
    return scene ? scene->signal_count : 0;
}

const char *NuGCutPCSignalName(const NUGCUTPCSCENE_s *scene, uint32_t index)
{
    return index < NuGCutPCSignalCount(scene) ? scene->signals[index].name : NULL;
}

bool NuGCutPCSignalAt(const NUGCUTPCSCENE_s *scene, uint32_t index, float time, float *out)
{
    if (index >= NuGCutPCSignalCount(scene) || !out || !isfinite(time)) return false;
    *out = NuAnimPCCurveEval(scene->signals[index].track, time);
    return true;
}

bool NuGCutPCSignalSample(const NUGCUTPCSCENE_s *scene, const char *name, float time, float *out)
{
    if (!scene || !name || !out || !isfinite(time) || !scene->signal_count) return false;
    SignalRecord key = {.name = name};
    const SignalRecord *signal = bsearch(&key, scene->signals, scene->signal_count, sizeof(key), compare_signals);
    if (!signal) return false;
    *out = NuAnimPCCurveEval(signal->track, time);
    return true;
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
    load_signals,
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
    bool ok = NuCorePCFileOpen(&file, &nxg_format, data, size, arena, error);
    if (ok) {
        uint16_t major = NuCorePCRead16(file.data + 4), minor = NuCorePCRead16(file.data + 6);
        if (major != 1 || minor != 0)
            ok = NuCorePCFail(error, "NXG CUT version %u.%u: expected 1.0", major, minor);
    }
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
