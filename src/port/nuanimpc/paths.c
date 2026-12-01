#include "port/nuanimpc/paths.h"

#include <math.h>

typedef struct MetaRecord {
    float sample_hz;
    const char *source_sha256;
} MetaRecord;

static const NUCOREPCFIELD_s path_fields[] = {
    NUCOREPC_FIELD(NuAnimPCPath, id, NUCOREPC_STR, 1, 0),
    NUCOREPC_FIELD(NuAnimPCPath, transform, NUCOREPC_REF, 1, 0),
    NUCOREPC_FIELD(NuAnimPCPath, origin, NUCOREPC_F32, 3, 0),
};
static const NUCOREPCFIELD_s meta_fields[] = {
    NUCOREPC_FIELD(MetaRecord, sample_hz, NUCOREPC_F32, 1, 0),
    NUCOREPC_FIELD(MetaRecord, source_sha256, NUCOREPC_STR, 1, 0),
};
static const NUCOREPCRECORD_s path_record = NUCOREPC_RECORD("path", NuAnimPCPath, path_fields);
static const NUCOREPCRECORD_s meta_record = NUCOREPC_RECORD("meta", MetaRecord, meta_fields);

void NuAnimPCPathsFree(NuAnimPCPaths *paths)
{
    NuCorePCArenaDestroy(paths->arena);
    *paths = (NuAnimPCPaths){0};
}

bool NuAnimPCPathsRead(NuAnimPCPaths *out, const void *bytes, size_t size, NUCOREPCERROR_s *error)
{
    static const NUCOREPCFORMAT_s format = { "OBJP", "OBP", 1 };
    NUCOREPCFILE_s file;
    NuAnimPCPaths parsed = {0};
    void *meta, *paths;
    uint32_t meta_count;
    parsed.arena = NuCorePCArenaCreate();
    if (!parsed.arena) {
        return NuCorePCFail(error, "could not allocate OBP arena");
    }
    if (!NuCorePCFileOpen(&file, &format, bytes, size, parsed.arena, error) ||
        !NuCorePCSchemaRead(&file, NuCorePCFileSection(&file, "SCHM")) ||
        !NuAnimPCCurvesLoad(&file, &parsed.set) || !NuAnimPCTransformsLoad(&file, &parsed.set) ||
        !NuCorePCTableRead(&file, "META", &meta_record, &meta, &meta_count) ||
        !NuCorePCTableRead(&file, "PATH", &path_record, &paths, &parsed.count)) {
        NuAnimPCPathsFree(&parsed);
        return false;
    }
    const MetaRecord *settings = meta;
    if (meta_count != 1 || !isfinite(settings->sample_hz) || settings->sample_hz <= 0) {
        NuAnimPCPathsFree(&parsed);
        return NuCorePCFail(error, "invalid OBP sample rate");
    }
    parsed.sample_hz = settings->sample_hz;
    parsed.relative = NuCorePCRead16(file.data + 6) >= 1;
    parsed.source_sha256 = settings->source_sha256;
    parsed.paths = paths;
    for (uint32_t i = 0; i < parsed.count; i++) {
        const NuAnimPCPath *path = &parsed.paths[i];
        const NUANIMPCTRANSFORM_s *transform;
        if (!path->id || !path->id[0] || !NuAnimPCTransformRef(&file, &parsed.set, path->transform,
                                                              NUANIMPC_RIGID, path->id, &transform)) {
            NuAnimPCPathsFree(&parsed);
            return NuCorePCFail(error, "invalid OBP path %u", i);
        }
        if (!isfinite(transform->length) || transform->length < 1 ||
            !isfinite(path->origin[0]) || !isfinite(path->origin[1]) || !isfinite(path->origin[2])) {
            NuAnimPCPathsFree(&parsed);
            return NuCorePCFail(error, "invalid OBP path length or origin at %u", i);
        }
    }
    *out = parsed;
    return true;
}
