#include <stdio.h>
#include <stdlib.h>

#include <SDL3/SDL.h>

#include "platform/gpu.h"
#ifdef SDL_PLATFORM_LINUX
#include "platform/gpu_linux.h"
#endif

static int failures;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

static bool flags_are(const char *flags, int preference, const char *want)
{
    char out[96];
    return nw_gpu_flags(flags, preference, out, sizeof(out)) && SDL_strcmp(out, want) == 0;
}

#ifdef SDL_PLATFORM_LINUX
static void put(const char *root, const char *path, const char *text)
{
    char full[512];
    SDL_snprintf(full, sizeof(full), "%s%s", root, path);
    char *slash = SDL_strrchr(full, '/');
    *slash = '\0';
    CHECK(SDL_CreateDirectory(full));
    *slash = '/';
    CHECK(SDL_SaveFile(full, text, SDL_strlen(text)));
}

static void put_card(const char *root, int node, const char *driver, const char *id, const char *slot, const char *boot)
{
    char path[128], text[256];
    SDL_snprintf(path, sizeof(path), "/sys/class/drm/renderD%d/device/uevent", node);
    SDL_snprintf(text, sizeof(text), "DRIVER=%s\nPCI_CLASS=30000\nPCI_ID=%s\nPCI_SLOT_NAME=%s\n", driver, id, slot);
    put(root, path, text);
    if (boot) {
        SDL_snprintf(path, sizeof(path), "/sys/class/drm/renderD%d/device/boot_vga", node);
        put(root, path, boot);
    }
}

static bool asks(const NwGpuCard *card, const char *offload, const char *glx, const char *prime)
{
    NwGpuEnv env;
    if (!card) {
        return false;
    }
    nw_gpu_env(card, &env);
    return (offload ? env.offload && SDL_strcmp(env.offload, offload) == 0 : !env.offload) &&
           (glx ? env.glx && SDL_strcmp(env.glx, glx) == 0 : !env.glx) && SDL_strcmp(env.prime, prime) == 0;
}

static void linux_nvidia(const char *dir)
{
    char root[256];
    NwGpuCard c[4];
    SDL_snprintf(root, sizeof(root), "%s/nvidia", dir);
    put_card(root, 128, "i915", "8086:9BC4", "0000:00:02.0", "1\n");
    put_card(root, 129, "nvidia", "10DE:1F95", "0000:01:00.0", "0\n");
    put(root, "/usr/share/hwdata/pci.ids",
        "# ids\n1002  AMD\n\t9bc4  Wrong vendor\n8086  Intel Corporation\n"
        "\t9bc4  CometLake-H GT2 [UHD Graphics]\n\t\t1028 0962  Subsystem\n");
    put(root, "/proc/driver/nvidia/gpus/0000:01:00.0/information",
        "Model: \t\t NVIDIA GeForce GTX 1650 Ti\nIRQ:   \t\t 150\n");
    CHECK(nw_gpu_scan(root, c, 4) == 2);
    CHECK(SDL_strcmp(c[0].name, "NVIDIA GeForce GTX 1650 Ti") == 0 && c[0].nvidia && !c[0].boot);
    CHECK(SDL_strcmp(c[1].name, "Intel UHD Graphics") == 0 && !c[1].nvidia && c[1].boot);
    CHECK(nw_gpu_pick(c, 2, "auto", false) == &c[0]);
    CHECK(nw_gpu_pick(c, 2, "auto", true) == NULL);
    CHECK(nw_gpu_pick(c, 2, "Intel UHD Graphics", false) == &c[1]);
    CHECK(nw_gpu_pick(c, 2, "Intel UHD Graphics", true) == &c[1]);
    CHECK(nw_gpu_pick(c, 2, "Old Card", false) == &c[0]);
    CHECK(nw_gpu_pick(c + 1, 1, "auto", false) == NULL);
    CHECK(nw_gpu_pick(c, 0, "auto", false) == NULL);
    CHECK(asks(&c[0], "1", "nvidia", ""));
    CHECK(asks(&c[1], NULL, NULL, "pci-0000_00_02_0"));
    CHECK(nw_gpu_scan(root, c, 1) == 1);
}

static void linux_mesa(const char *dir)
{
    char root[256];
    NwGpuCard c[4];
    SDL_snprintf(root, sizeof(root), "%s/mesa", dir);
    put_card(root, 128, "amdgpu", "1002:164E", "0000:0f:00.0", "0\n");
    put_card(root, 129, "amdgpu", "1002:73FF", "0000:03:00.0", "1\n");
    put(root, "/sys/class/drm/renderD128/device/mem_info_vram_total", "536870912\n");
    put(root, "/sys/class/drm/renderD129/device/mem_info_vram_total", "8573157376\n");
    put(root, "/sys/class/drm/renderD130/device/uevent", "DRIVER=vgem\n");
    CHECK(nw_gpu_scan(root, c, 4) == 2);
    CHECK(SDL_strcmp(c[0].name, "AMD 1002:73ff") == 0 && SDL_strcmp(c[1].name, "AMD 1002:164e") == 0);
    CHECK(nw_gpu_pick(c, 2, "auto", false) == NULL);
    CHECK(asks(&c[0], NULL, NULL, "pci-0000_03_00_0"));

    SDL_snprintf(root, sizeof(root), "%s/nouveau", dir);
    put_card(root, 128, "nouveau", "10DE:1F95", "0000:01:00.0", NULL);
    put_card(root, 129, "i915", "8086:9BC4", "0000:00:02.0", "1\n");
    CHECK(nw_gpu_scan(root, c, 4) == 2 && !c[0].nvidia);
    CHECK(nw_gpu_pick(c, 2, "auto", false) == &c[0]);
    CHECK(asks(&c[0], NULL, NULL, "pci-0000_01_00_0"));
}

static void linux_restart(void)
{
    unsetenv("DRI_PRIME");
    unsetenv("__GLX_VENDOR_LIBRARY_NAME");
    setenv("__NV_PRIME_RENDER_OFFLOAD", "1", 1);
    CHECK(nw_gpu_forget());
    CHECK(!getenv("__NV_PRIME_RENDER_OFFLOAD") && getenv("NUWORLD_SYSTEM_GPU"));
    nw_gpu_start("auto");
    CHECK(!getenv("NUWORLD_SYSTEM_GPU") && !SDL_getenv("NUWORLD_SYSTEM_GPU"));
    CHECK(!nw_gpu_forget() && !getenv("NUWORLD_SYSTEM_GPU"));
}
#endif

int main(int argc, char *argv[])
{
#ifdef SDL_PLATFORM_LINUX
    const char *dir = argc > 1 ? argv[1] : "test-gpu";
    linux_nvidia(dir);
    linux_mesa(dir);
    linux_restart();
#else
    (void)argc;
    (void)argv;
#endif
    CHECK(flags_are("", 0, ""));
    CHECK(flags_are("", 2, "GpuPreference=2;"));
    CHECK(flags_are("", 1, "GpuPreference=1;"));
    CHECK(flags_are("GpuPreference=1;", 2, "GpuPreference=2;"));
    CHECK(flags_are("GpuPreference=2;", 0, ""));
    CHECK(flags_are("GpuPreference=0;", 0, ""));
    CHECK(flags_are("SwapEffectUpgradeEnable=1;GpuPreference=1;AutoHDREnable=1;", 2,
                    "SwapEffectUpgradeEnable=1;AutoHDREnable=1;GpuPreference=2;"));
    CHECK(flags_are("AutoHDREnable=1;GpuPreference=2;", 0, "AutoHDREnable=1;"));
    CHECK(flags_are("VRROptimizeEnable=0", 1, "VRROptimizeEnable=0;GpuPreference=1;"));
    CHECK(flags_are(";;GpuPreference=2", 0, ""));

    char small[17];
    CHECK(nw_gpu_flags("", 2, small, sizeof(small)) &&
          SDL_strcmp(small, "GpuPreference=2;") == 0);
    CHECK(!nw_gpu_flags("", 2, small, sizeof(small) - 1));
    CHECK(!nw_gpu_flags("AutoHDREnable=1;", 2, small, sizeof(small)));
    CHECK(!nw_gpu_flags("", 0, small, 0));

    if (failures) {
        fprintf(stderr, "gpu: %d checks failed\n", failures);
        return 1;
    }
    printf("gpu: all checks passed\n");
    return 0;
}
