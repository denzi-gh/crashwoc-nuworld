/* Offline OBJ conversion uses the same VFS and animation evaluator as the game. */
#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "port/nuanimpc/nuanimpc.h"
#include "vfs/canon.h"
#include "vfs/sha256.h"
#include "vfs/vfs.h"

static bool word(uint32_t value)
{
    value = SDL_Swap32LE(value);
    return fwrite(&value, sizeof(value), 1, stdout) == 1;
}

static bool is_obj(const char *path)
{
    size_t n = SDL_strlen(path);
    return n > 11 && SDL_strncmp(path, "LEVELS/", 7) == 0 && SDL_strcmp(path + n - 4, ".OBJ") == 0;
}

static bool emit_obj(const NwVfs *vfs, const char *path)
{
    NwVfsFile *file = nw_vfs_open(vfs, path, NW_VFS_READ);
    int64_t n = file ? nw_vfs_size(file) : -1;
    void *bytes = n >= 8 && n <= UINT32_MAX ? SDL_malloc((size_t)n) : NULL;
    bool ok = bytes && nw_vfs_read(file, bytes, (size_t)n) == n;
    nw_vfs_close(file);
    const NwCanonFile *canon = vfs->canon ? nw_canon_find(vfs->canon, vfs->manifest, path) : NULL;
    if (ok && canon) {
        uint8_t digest[NW_SHA256_SIZE];
        char hash[NW_SHA256_HEX];
        nw_sha256(bytes, (size_t)n, digest);
        nw_sha256_hex(digest, hash);
        ok = SDL_strcmp(hash, canon->result) == 0;
    }
    if (!ok) {
        fprintf(stderr, "%s: could not read the selected revision through the VFS\n", path);
    } else {
        size_t length = SDL_strlen(path);
        ok = word((uint32_t)length) && word((uint32_t)n) &&
             fwrite(path, 1, length, stdout) == length && fwrite(bytes, 1, (size_t)n, stdout) == (size_t)n;
    }
    SDL_free(bytes);
    return ok;
}

static bool source(const char *root, const char *revision)
{
    bool late = SDL_strcmp(revision, "late") == 0;
    if (!late && SDL_strcmp(revision, "1.03") != 0) {
        return false;
    }
    NwVfs vfs;
    if (!nw_vfs_init(&vfs, root)) {
        fprintf(stderr, "VFS: %s\n", SDL_GetError());
        return false;
    }
    if (!vfs.manifest || (!late && vfs.manifest != &nw_disc_manifest)) {
        fprintf(stderr, "selected revision requires a supported imported disc\n");
        nw_vfs_shutdown(&vfs);
        return false;
    }
    vfs.canon = late ? &nw_canon_table : NULL;
    bool ok = word(late ? 60 : 50);
    for (size_t i = 0; ok && i < vfs.manifest->count; i++) {
        const char *path = vfs.manifest->entries[i].path;
        if (is_obj(path)) {
            ok = emit_obj(&vfs, path);
        }
    }
    for (size_t i = 0; ok && vfs.canon && i < vfs.canon->count; i++) {
        const NwCanonFile *file = &vfs.canon->files[i];
        if (file->disc == vfs.manifest && !file->sha256 && is_obj(file->path) &&
            !nw_manifest_find(vfs.manifest, file->path)) {
            ok = emit_obj(&vfs, file->path);
        }
    }
    nw_vfs_shutdown(&vfs);
    return ok && word(0);
}

typedef struct PathRecord {
    const char *id;
    uint32_t transform;
} PathRecord;

typedef struct MetaRecord {
    float sample_hz;
} MetaRecord;

static const NUCOREPCFIELD_s path_fields[] = {
    NUCOREPC_FIELD(PathRecord, id, NUCOREPC_STR, 1, 0),
    NUCOREPC_FIELD(PathRecord, transform, NUCOREPC_REF, 1, 0),
};
static const NUCOREPCFIELD_s meta_fields[] = {
    NUCOREPC_FIELD(MetaRecord, sample_hz, NUCOREPC_F32, 1, 0),
};
static const NUCOREPCRECORD_s path_record = NUCOREPC_RECORD("path", PathRecord, path_fields);
static const NUCOREPCRECORD_s meta_record = NUCOREPC_RECORD("meta", MetaRecord, meta_fields);

static bool pose(const NUANIMPCTRANSFORM_s *transform, float t)
{
    NUANIMPCMTX_s matrix;
    NuAnimPCTransformMatrix(transform, t, &matrix);
    for (size_t i = 0; i < 16; i++) {
        uint32_t bits;
        SDL_memcpy(&bits, &matrix.m[i], sizeof(bits));
        if (!word(bits)) {
            return false;
        }
    }
    return true;
}

static bool probe(const char *path)
{
    static const NUCOREPCFORMAT_s format = { "OBJP", "OBP", 1 };
    NUCOREPCERROR_s error = { 0 };
    NUCOREPCFILE_s file;
    NUANIMPCSET_s set = { 0 };
    NUCOREPCARENA_s *arena = NuCorePCArenaCreate();
    size_t size;
    void *bytes = SDL_LoadFile(path, &size), *paths, *meta;
    uint32_t count, meta_count;
    bool ok = arena && bytes && NuCorePCFileOpen(&file, &format, bytes, size, arena, &error) &&
              NuCorePCSchemaRead(&file, NuCorePCFileSection(&file, "SCHM")) &&
              NuAnimPCCurvesLoad(&file, &set) && NuAnimPCTransformsLoad(&file, &set) &&
              NuCorePCTableRead(&file, "META", &meta_record, &meta, &meta_count) &&
              NuCorePCTableRead(&file, "PATH", &path_record, &paths, &count) &&
              meta_count == 1 && isfinite(((const MetaRecord *)meta)->sample_hz) &&
              ((const MetaRecord *)meta)->sample_hz > 0 && word(count);
    for (uint32_t i = 0; ok && i < count; i++) {
        const PathRecord *record = (const PathRecord *)paths + i;
        const NUANIMPCTRANSFORM_s *transform;
        ok = record->id && record->id[0] &&
             NuAnimPCTransformRef(&file, &set, record->transform, NUANIMPC_RIGID, record->id, &transform);
        if (!ok || !(transform->length >= 2.0f && transform->length <= 32.0f)) {
            ok = false;
            break;
        }
        uint32_t steps = (uint32_t)((transform->length - 1) * 2);
        ok = word(steps + 3);
        for (uint32_t step = 0; ok && step <= steps; step++) {
            ok = pose(transform, 1.0f + step * 0.5f);
        }
        ok = ok && pose(transform, transform->length - 0.01f) && pose(transform, transform->length - 0.005f);
    }
    if (!ok) {
        fprintf(stderr, "%s: invalid OBP or sample output failed: %s\n", path, error.text);
    }
    NuCorePCArenaDestroy(arena);
    SDL_free(bytes);
    return ok;
}

int main(int argc, char **argv)
{
#ifdef _WIN32
    if (_setmode(_fileno(stdout), _O_BINARY) < 0) {
        return 1;
    }
#endif
    if (argc == 4 && SDL_strcmp(argv[1], "source") == 0) {
        return source(argv[2], argv[3]) ? 0 : 1;
    }
    if (argc == 3 && SDL_strcmp(argv[1], "probe") == 0) {
        return probe(argv[2]) ? 0 : 1;
    }
    fprintf(stderr, "usage: nuworld_obj_io source DATA_DIR 1.03|late | probe FILE.OBP\n");
    return 2;
}
