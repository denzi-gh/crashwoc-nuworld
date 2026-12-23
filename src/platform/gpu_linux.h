#ifndef NUWORLD_PLATFORM_GPU_LINUX_H
#define NUWORLD_PLATFORM_GPU_LINUX_H

#include <stdbool.h>

#include "platform/gpu.h"

typedef struct NwGpuCard {
    char name[NW_GPU_NAME];
    char slot[32]; /* 0000:01:00.0 */
    unsigned vendor, device;
    unsigned long long vram; /* bytes, only amdgpu tells */
    bool boot;               /* the firmware's display, which the desktop runs on */
    bool nvidia;             /* NVIDIA's own driver, not nouveau */
} NwGpuCard;

/* NULL unsets the variable. */
typedef struct NwGpuEnv {
    const char *offload; /* __NV_PRIME_RENDER_OFFLOAD */
    const char *glx;     /* __GLX_VENDOR_LIBRARY_NAME */
    char prime[40];      /* DRI_PRIME, "" unsets it */
} NwGpuEnv;

/* The cards that can render, the faster first. root is "" outside the tests. */
int nw_gpu_scan(const char *root, NwGpuCard *cards, int max);
/* The card to ask for, NULL to leave the choice to the system. set: the player's environment already picks one. */
const NwGpuCard *nw_gpu_pick(const NwGpuCard *cards, int n, const char *name, bool set);
void nw_gpu_env(const NwGpuCard *card, NwGpuEnv *env);

#endif
