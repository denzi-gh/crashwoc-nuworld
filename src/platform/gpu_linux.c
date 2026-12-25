#ifdef __linux__
#include "platform/gpu_linux.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "platform/log.h"

#define NW_GPU_SCAN 8

enum { NW_PCI_AMD = 0x1002, NW_PCI_NVIDIA = 0x10DE, NW_PCI_INTEL = 0x8086 };

static const char *const nw_gpu_vars[] = { "__NV_PRIME_RENDER_OFFLOAD", "__GLX_VENDOR_LIBRARY_NAME", "DRI_PRIME" };

static FILE *nw_gpu_open(const char *root, const char *path)
{
    char full[512];
    int w = SDL_snprintf(full, sizeof(full), "%s%s", root, path);
    return w > 0 && (size_t)w < sizeof(full) ? fopen(full, "r") : NULL;
}

/* The rest of the first line that starts with key, without the spaces around it. */
static bool nw_gpu_line(const char *root, const char *path, const char *key, char *out, size_t size)
{
    char line[256];
    size_t len = SDL_strlen(key);
    bool found = false;
    FILE *f = nw_gpu_open(root, path);
    while (f && !found && fgets(line, sizeof(line), f)) {
        if (SDL_strncmp(line, key, len) == 0) {
            char *s = line + len, *end = s + SDL_strlen(s);
            while (SDL_isspace((unsigned char)*s)) {
                s++;
            }
            while (end > s && SDL_isspace((unsigned char)end[-1])) {
                *--end = '\0';
            }
            SDL_strlcpy(out, s, size);
            found = *s != '\0';
        }
    }
    if (f) {
        fclose(f);
    }
    return found;
}

/* "8086  Intel Corporation", then "\t9bc4  CometLake-H GT2 [UHD Graphics]": what is in the brackets, if any are. */
static bool nw_gpu_pci_name(const char *root, const NwGpuCard *c, char *out, size_t size)
{
    static const char *const ids[] = { "/usr/share/hwdata/pci.ids", "/usr/share/misc/pci.ids" };
    char line[256], vendor[8], device[8];
    bool found = false;
    SDL_snprintf(vendor, sizeof(vendor), "%04x ", c->vendor);
    SDL_snprintf(device, sizeof(device), "\t%04x ", c->device);
    for (size_t i = 0; i < SDL_arraysize(ids) && !found; i++) {
        bool ours = false;
        FILE *f = nw_gpu_open(root, ids[i]);
        while (f && !found && fgets(line, sizeof(line), f)) {
            if (line[0] != '\t' && line[0] != '#' && line[0] != '\n') {
                if (ours) {
                    break;
                }
                ours = SDL_strncmp(line, vendor, 5) == 0;
            } else if (ours && SDL_strncmp(line, device, 6) == 0) {
                char *s = line + 6, *open = SDL_strrchr(line, '['), *close = SDL_strrchr(line, ']');
                if (open && close > open + 1) {
                    s = open + 1;
                    *close = '\0';
                }
                s += strspn(s, " ");
                s[strcspn(s, "\r\n")] = '\0';
                SDL_strlcpy(out, s, size);
                found = *s != '\0';
            }
        }
        if (f) {
            fclose(f);
        }
    }
    return found;
}

static void nw_gpu_name(const char *root, NwGpuCard *c)
{
    char path[96], model[96];
    const char *vendor = c->vendor == NW_PCI_AMD      ? "AMD"
                         : c->vendor == NW_PCI_NVIDIA ? "NVIDIA"
                         : c->vendor == NW_PCI_INTEL  ? "Intel"
                                                      : NULL;
    SDL_snprintf(path, sizeof(path), "/proc/driver/nvidia/gpus/%s/information", c->slot);
    if (c->nvidia && nw_gpu_line(root, path, "Model:", c->name, sizeof(c->name))) {
        return;
    }
    if (!nw_gpu_pci_name(root, c, model, sizeof(model))) {
        SDL_snprintf(model, sizeof(model), "%04x:%04x", c->vendor, c->device);
    }
    SDL_snprintf(c->name, sizeof(c->name), "%s%s%s", vendor ? vendor : "", vendor ? " " : "", model);
}

static int nw_gpu_class(const NwGpuCard *c)
{
    switch (c->vendor) {
    case NW_PCI_NVIDIA: return 3;
    case NW_PCI_INTEL: return SDL_strncmp(c->slot, "0000:00:", 8) == 0 ? 0 : 2; /* the CPU's own is on bus 0 */
    case NW_PCI_AMD: return 1;
    default: return 0;
    }
}

/* Laptops boot on the slower card. */
static bool nw_gpu_faster(const NwGpuCard *a, const NwGpuCard *b)
{
    int ca = nw_gpu_class(a), cb = nw_gpu_class(b);
    return ca != cb ? ca > cb : a->vram != b->vram ? a->vram > b->vram : !a->boot && b->boot;
}

int nw_gpu_scan(const char *root, NwGpuCard *cards, int max)
{
    int n = 0;
    for (int node = 128; node < 192 && n < max; node++) {
        char path[96], text[64];
        NwGpuCard c = { 0 };
        SDL_snprintf(path, sizeof(path), "/sys/class/drm/renderD%d/device/uevent", node);
        if (!nw_gpu_line(root, path, "PCI_SLOT_NAME=", c.slot, sizeof(c.slot)) ||
            !nw_gpu_line(root, path, "PCI_ID=", text, sizeof(text)) ||
            SDL_sscanf(text, "%x:%x", &c.vendor, &c.device) != 2) {
            continue;
        }
        c.nvidia = nw_gpu_line(root, path, "DRIVER=", text, sizeof(text)) && SDL_strcmp(text, "nvidia") == 0;
        SDL_snprintf(path, sizeof(path), "/sys/class/drm/renderD%d/device/boot_vga", node);
        c.boot = nw_gpu_line(root, path, "", text, sizeof(text)) && SDL_strcmp(text, "1") == 0;
        SDL_snprintf(path, sizeof(path), "/sys/class/drm/renderD%d/device/mem_info_vram_total", node);
        c.vram = nw_gpu_line(root, path, "", text, sizeof(text)) ? SDL_strtoull(text, NULL, 10) : 0;
        nw_gpu_name(root, &c);
        int at = n++;
        for (; at > 0 && nw_gpu_faster(&c, &cards[at - 1]); at--) {
            cards[at] = cards[at - 1];
        }
        cards[at] = c;
    }
    return n;
}

const NwGpuCard *nw_gpu_pick(const NwGpuCard *cards, int n, const char *name, bool set)
{
    for (int i = 0; i < n; i++) {
        if (SDL_strcmp(name, cards[i].name) == 0) {
            return &cards[i];
        }
    }
    return n > 1 && !set && !cards[0].boot ? &cards[0] : NULL;
}

void nw_gpu_env(const NwGpuCard *card, NwGpuEnv *env)
{
    SDL_zerop(env);
    if (card->nvidia) {
        env->offload = "1";
        env->glx = "nvidia";
        return;
    }
    SDL_snprintf(env->prime, sizeof(env->prime), "pci-%s", card->slot);
    for (char *p = env->prime + 4; *p; p++) {
        *p = *p == ':' || *p == '.' ? '_' : *p;
    }
}

int nw_gpu_list(char names[NW_GPU_CARDS][NW_GPU_NAME])
{
    NwGpuCard cards[NW_GPU_SCAN];
    int n = nw_gpu_scan("", cards, NW_GPU_SCAN);
    if (n > 0) {
        SDL_strlcpy(names[0], cards[0].name, NW_GPU_NAME);
    }
    if (n > 1) {
        SDL_strlcpy(names[1], cards[n - 1].name, NW_GPU_NAME);
    }
    return SDL_min(n, NW_GPU_CARDS);
}

static void nw_gpu_setenv(const char *name, const char *value)
{
    if (value && *value) {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
}

/* A driver without its GL library would leave the game without a window. */
static bool nw_gpu_loads(const char *library)
{
    SDL_SharedObject *so = SDL_LoadObject(library);
    if (so) {
        SDL_UnloadObject(so);
    }
    return so != NULL;
}

void nw_gpu_start(const char *name)
{
    NwGpuCard cards[NW_GPU_SCAN];
    NwGpuEnv env;
    int n = nw_gpu_scan("", cards, NW_GPU_SCAN);
    bool set = false;
    for (size_t i = 0; i < SDL_arraysize(nw_gpu_vars); i++) {
        const char *value = getenv(nw_gpu_vars[i]);
        set |= value && *value;
    }
    const NwGpuCard *card = nw_gpu_pick(cards, n, name, set);
    if (SDL_strcmp(name, "auto") != 0 && (!card || SDL_strcmp(name, card->name) != 0)) {
        nw_log_warn(NW_LOG_GL, "graphics card \"%s\" is not in this PC, Auto chooses", name);
    }
    if (!card) {
        return;
    }
    /* SDL starts processes with its own copy of the environment, made here: the updater's restart must not inherit
       the choice, it would look like the player's. The drivers read the C library's. */
    SDL_GetEnvironment();
    nw_gpu_env(card, &env);
    nw_gpu_setenv(nw_gpu_vars[0], env.offload);
    nw_gpu_setenv(nw_gpu_vars[1], env.glx);
    nw_gpu_setenv(nw_gpu_vars[2], env.prime);
    if (card->nvidia && !(nw_gpu_loads("libGLX_nvidia.so.0") && nw_gpu_loads("libEGL_nvidia.so.0"))) {
        nw_gpu_setenv(nw_gpu_vars[0], NULL);
        nw_gpu_setenv(nw_gpu_vars[1], NULL);
        nw_log_warn(NW_LOG_GL, "graphics card: %s has no OpenGL driver, the system chooses", card->name);
        return;
    }
    nw_log_info(NW_LOG_GL, "graphics card: asking for %s", card->name);
}
#endif
