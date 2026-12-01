#ifndef NUWORLD_NUANIMPC_PATHS_H
#define NUWORLD_NUANIMPC_PATHS_H

#include "port/nuanimpc/nuanimpc.h"

typedef struct NuAnimPCPath {
    const char *id;
    uint32_t transform;
    float origin[3];
} NuAnimPCPath;

typedef struct NuAnimPCPaths {
    NUCOREPCARENA_s *arena;
    NUANIMPCSET_s set;
    const NuAnimPCPath *paths;
    uint32_t count;
    float sample_hz;
    bool relative;
    const char *source_sha256;
} NuAnimPCPaths;

/* The decoded paths own their storage; the input buffer may be freed after reading. */
bool NuAnimPCPathsRead(NuAnimPCPaths *out, const void *bytes, size_t size, NUCOREPCERROR_s *error);
void NuAnimPCPathsFree(NuAnimPCPaths *paths);

#endif
