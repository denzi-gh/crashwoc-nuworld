#ifndef NUWORLD_PLATFORM_GPU_LINUX_H
#define NUWORLD_PLATFORM_GPU_LINUX_H

#include <stdbool.h>

#include "platform/gpu.h"

typedef struct NwGpuCard {
    char name[NW_GPU_NAME];
    char slot[32];
    unsigned vendor, device;
    unsigned long long vram; /* bytes */
    bool boot;
    bool nvidia; /* not nouveau */
} NwGpuCard;

typedef struct NwGpuEnv {
    const char *offload;
    const char *glx;
    char prime[40];
} NwGpuEnv;

int nw_gpu_scan(const char *root, NwGpuCard *cards, int max);
const NwGpuCard *nw_gpu_pick(const NwGpuCard *cards, int n, const char *name, bool set);
void nw_gpu_env(const NwGpuCard *card, NwGpuEnv *env);
bool nw_gpu_forget(void);

#endif
