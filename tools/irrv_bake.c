/* nuworld_irrv_bake: a scene's irradiance volume, from its .GSP to an .irrv file that gsp_tool embeds as the GSP's
   IRRV and IRRP blocks (docs/gsp-spec.md, section 4; docs/lgt-spec.md, paragraph 7). The bake itself is
   src/port/irrvbake; this spreads its probes over the processor's threads and writes the file.

   nuworld_irrv_bake <scene.GSP> -o <scene.irrv> [--sky r g b] [--cell c] [--rays n] [--max-probes n]
                     [--converted | --authored] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "port/gsp/nugscnpc.h"
#include "port/irrvbake/nuirrvbake.h"

enum { CHUNK = 256 };

typedef struct Work {
    const NUIRRVBAKE_s *bake;
    float (*probes)[16];
    SDL_AtomicInt next;
    SDL_AtomicInt done;
} Work;

static int worker(void *data)
{
    Work *w = data;
    uint32_t total = NuIrrvBakeInfo(w->bake)->probes;
    for (;;) {
        uint32_t first = (uint32_t)SDL_AddAtomicInt(&w->next, CHUNK);
        if (first >= total) {
            return 0;
        }
        uint32_t count = SDL_min(CHUNK, total - first);
        NuIrrvBakeProbes(w->bake, first, count, w->probes + first);
        SDL_AddAtomicInt(&w->done, (int)count);
    }
}

static int usage(void)
{
    fprintf(stderr, "usage: nuworld_irrv_bake <scene.GSP> -o <scene.irrv> [--sky r g b] [--cell c] [--rays n]\n"
                    "                         [--max-probes n] [--converted | --authored]\n"
                    "  --sky: what a ray that hits nothing sees, in the game's units: the level's global ambient\n"
                    "         (its NAME_PC.LGT ambient light with scope global); 0.5 0.5 0.5 when not given\n");
    return 2;
}

int main(int argc, char **argv)
{
    const char *in = NULL, *out = NULL;
    NUIRRVBAKEOPTIONS_s o = { .sky = { 0.5f, 0.5f, 0.5f }, .converted = -1 };
    bool sky = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) {
            out = argv[++i];
        } else if (!strcmp(argv[i], "--sky") && i + 3 < argc) {
            for (int k = 0; k < 3; k++) {
                o.sky[k] = strtof(argv[++i], NULL);
            }
            sky = true;
        } else if (!strcmp(argv[i], "--cell") && i + 1 < argc) {
            o.cell = strtof(argv[++i], NULL);
        } else if (!strcmp(argv[i], "--rays") && i + 1 < argc) {
            o.rays = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--max-probes") && i + 1 < argc) {
            o.max_probes = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--converted")) {
            o.converted = 1;
        } else if (!strcmp(argv[i], "--authored")) {
            o.converted = 0;
        } else if (argv[i][0] != '-' && !in) {
            in = argv[i];
        } else {
            return usage();
        }
    }
    if (!in || !out) {
        return usage();
    }
    size_t size = 0;
    void *bytes = SDL_LoadFile(in, &size);
    if (!bytes) {
        fprintf(stderr, "%s: %s\n", in, SDL_GetError());
        return 1;
    }
    NUCOREPCERROR_s error = { { 0 } };
    NUGSCNPC_s *scene = NuGScnPCLoad(bytes, size, in, &error);
    SDL_free(bytes);
    if (!scene) {
        fprintf(stderr, "%s\n", error.text);
        return 1;
    }
    char message[256];
    NUIRRVBAKE_s *bake = NuIrrvBakeBegin(scene, &o, message, sizeof(message));
    NuGScnPCFree(scene);
    if (!bake) {
        fprintf(stderr, "%s: %s\n", in, message);
        return 1;
    }
    const NUIRRVBAKEINFO_s *info = NuIrrvBakeInfo(bake);
    printf("%s: %u triangles, %u x %u x %u probes every %g (origin %g %g %g), %s%s\n", in, info->triangles,
           info->n[0], info->n[1], info->n[2], info->cell, info->origin[0], info->origin[1], info->origin[2],
           info->flags & 1 ? "converted" : "authored", sky ? "" : ", sky 0.5 (no --sky)");
    if (info->skipped_textures) {
        printf("  %u meshes on textures the bake does not read (mid grey taken)\n", info->skipped_textures);
    }
    Work w = { .bake = bake, .probes = malloc((size_t)info->probes * sizeof(*w.probes)) };
    if (!w.probes) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }
    int threads = SDL_clamp(SDL_GetNumLogicalCPUCores(), 1, 64);
    SDL_Thread *t[64];
    Uint64 start = SDL_GetTicks();
    for (int i = 0; i < threads; i++) {
        t[i] = SDL_CreateThread(worker, "irrv", &w);
    }
    for (int i = 0; i < threads; i++) {
        if (t[i]) {
            SDL_WaitThread(t[i], NULL);
        } else {
            worker(&w); /* a thread that did not start: its share is done here */
        }
    }
    size_t need = NuIrrvBakeWrite(info, (const float (*)[16])w.probes, NULL, 0);
    uint8_t *file = malloc(need);
    bool ok = file && NuIrrvBakeWrite(info, (const float (*)[16])w.probes, file, need) == need &&
              SDL_SaveFile(out, file, need);
    if (ok) {
        uint32_t valid = 0;
        for (uint32_t i = 0; i < info->probes; i++) {
            valid += w.probes[i][3] > 0.0f;
        }
        printf("  %u of %u probes outside geometry, %.1f s on %d threads; %s, %zu bytes\n", valid, info->probes,
               (double)(SDL_GetTicks() - start) / 1000.0, threads, out, need);
    } else {
        fprintf(stderr, "%s: %s\n", out, file ? SDL_GetError() : "out of memory");
    }
    free(file);
    free(w.probes);
    NuIrrvBakeEnd(bake);
    return ok ? 0 : 1;
}
