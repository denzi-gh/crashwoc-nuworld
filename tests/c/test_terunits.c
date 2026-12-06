/* NOME_PC.TER against the disc's .TER, on the game's own code (docs/ter-pc-spec.md, paragraph 8): every level's
   scene loaded, terraininit run once on the .TER and once on the NOME_PC.TER of an overlay, and everything it built
   compared: the pieces and their records as the game reads them, the walls, the groups and the grid, the platforms.

   NUWORLD_TEST_DATA: the extracted disc (as for the edunits tests). NUWORLD_TERPC_TEST_OVERLAY: a folder with the
   converted files at their disc places (LEVELS/A/JUNGLE_R/JUNGLE_PC.TER ...), made with the editor's
   `ter_tool.py convert`. The files are read as the game reads them: through the canon table. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "data/image.h"
#include "gfx/packet.h"
#include "gfx/vif.h"
#include "gamelib/terrain.h"
#include "nu3d/nugscn.h"
#include "nu3d/numtl.h"
#include "nu3d/nutex.h"
#include "nucore/nufile.h"
#include "port/game.h"
#include "port/nugscn.h"
#include "port/terrain.h"
#include "port/terrainpc_bridge.h"
#include "shim/shim.h"
#include "vfs/canon.h"
#include "vfs/manifest.h"
#include "vfs/vfs.h"

void NuRndrInitWorld(void);
void buildBitCountTable(void);
void NuFileInitEx(int a, int b);
extern s32 situtotal;

#define SCENE_BUFFER 0x2400000 /* the scene viewer's buffer */
#define TERRAIN_BUFFER 0x800000

static int failures;
static NwVfs retail_vfs;
static unsigned levels, same, pieces, missing;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

static void drain_gpu(void)
{
    NwGpuJob *jobs = NULL;
    uint32_t cap = 0, n = nw_gpu_take(UINT64_MAX, &jobs, &cap);
    for (uint32_t i = 0; i < n; i++) {
        if (jobs[i].op == NW_GPU_FREE_MESH) {
            nw_vif_free(&((NwGpuMesh *)jobs[i].obj)->mesh);
        } else if (jobs[i].op == NW_GPU_FREE_SPRITES) {
            nw_vif_sprites_free(&((NwGpuSprites *)jobs[i].obj)->sprites);
        }
        if (jobs[i].op >= NW_GPU_FREE_MESH && jobs[i].op != NW_GPU_FREE_TEX) {
            SDL_free(jobs[i].obj);
        }
    }
    SDL_free(jobs);
}

/* The game's name of a disc file: backslashes, ext in place of the extension ("" drops it). */
static void game_path(char *out, size_t size, const char *path, const char *ext)
{
    SDL_strlcpy(out, path, size);
    char *dot = strrchr(out, '.');
    SDL_strlcpy(dot, ext, size - (size_t)(dot - out));
    for (char *c = out; *c; c++) {
        *c = *c == '/' ? '\\' : *c;
    }
}

/* What terraininit built beyond the pieces: grid, groups, list, platforms. Pointers into the two buffers differ by
   nature, so the platforms compare by instance and piece, their matrices by the scene's address. */
static bool same_group(const TerrainGroupType *a, const TerrainGroupType *b, bool bounds)
{
    return a->start == b->start && a->count == b->count && (!bounds || !memcmp(a->bounds, b->bounds, sizeof(a->bounds)));
}

static bool same_built(const TerrainSetType *a, const TerrainSetType *b, char *why, size_t size)
{
    /* terraininit writes the used cells, the platforms' cell (257th, no bounds) and the list up to its end; the
       rest of each array is whatever the buffer held. */
    bool ok = a->miny == b->miny && a->terrgroupcnt == b->terrgroupcnt &&
              same_group(&a->terrgroup[256], &b->terrgroup[256], false);
    for (int k = 0; ok && k < a->terrgroupcnt; k++) {
        ok = same_group(&a->terrgroup[k], &b->terrgroup[k], true);
    }
    int listed = a->terrgroup[256].start + a->terrgroup[256].count;
    if (!ok || listed < 0 || listed > 4096 || memcmp(a->terrlist, b->terrlist, (size_t)listed * sizeof(short))) {
        SDL_snprintf(why, size, "the grid, its cells or its list");
        return false;
    }
    for (int k = 0; k < 128; k++) {
        const TerrainPlatformType *p = &a->platdata[k], *q = &b->platdata[k];
        if (p->curmtx != q->curmtx || p->terrno != q->terrno || p->instance != q->instance ||
            p->status.all != q->status.all) {
            SDL_snprintf(why, size, "platform %d", k);
            return false;
        }
    }
    for (int k = 0; k < NW_TER_SITUS; k++) {
        const TerrainSituType *s = &a->terr[k], *t = &b->terr[k];
        if (s->type != t->type || memcmp(&s->min, &t->min, sizeof(s->min)) ||
            memcmp(&s->max, &t->max, sizeof(s->max)) || memcmp(&s->radius, &t->radius, sizeof(s->radius))) {
            SDL_snprintf(why, size, "piece %d: its box or radius", k);
            return false;
        }
    }
    return true;
}

static bool overlay_has(const char *ter)
{
    char key[NW_VFS_PATH_MAX];
    SDL_snprintf(key, sizeof(key), "%s_PC.TER", ter);
    for (char *c = key; *c; c++) {
        *c = *c == '\\' ? '/' : (char)SDL_toupper((unsigned char)*c);
    }
    char *path = nw_vfs_resolve(&retail_vfs, key);
    SDL_free(path);
    return path != NULL;
}

static bool trace; /* NUWORLD_TERPC_TEST_TRACE: each step on stderr, to find where a level stops */

static void step(const char *what, const char *level)
{
    if (trace) {
        fprintf(stderr, "  %s %s\n", what, level);
    }
}

static void check_level(const char *disc_path, char *buffer, char *pc_buffer)
{
    char gsc[NW_VFS_PATH_MAX], ter[NW_VFS_PATH_MAX];
    game_path(gsc, sizeof(gsc), disc_path, ".GSC");
    game_path(ter, sizeof(ter), disc_path, "");
    char *buf = buffer;
    NuRndrInitWorld();
    step("scene", gsc);
    struct nugscn_s *sc = NuGScnRead(&buf, buffer + SCENE_BUFFER, gsc);
    if (!sc) {
        fprintf(stderr, "%s does not load\n", gsc);
        failures++;
        return;
    }
    levels++;
    if (!overlay_has(ter)) {
        fprintf(stderr, "%s: no NOME_PC.TER in the overlay\n", ter);
        missing++;
    } else {
        /* The disc's .TER, as InitWorld loads it. */
        step("disc terrain", ter);
        SDL_setenv_unsafe("NUWORLD_TERPC", "off", 1);
        noterraininit();
        char *at = (char *)(((uintptr_t)buf + 15) & ~(uintptr_t)15);
        short *store = (short *)at;
        TerrainSetType *disc = (TerrainSetType *)terraininit(0, &store, (short *)(buffer + SCENE_BUFFER), 0, ter, sc, 0);
        s32 disc_count = situtotal;
        /* The NOME_PC.TER, in a buffer of its own. */
        step("pc terrain", ter);
        SDL_setenv_unsafe("NUWORLD_TERPC", "on", 1);
        unsigned loaded = nw_terpc_loaded_files();
        noterraininit();
        short *pc_store = (short *)pc_buffer;
        TerrainSetType *pc = (TerrainSetType *)terraininit(0, &pc_store, (short *)(pc_buffer + TERRAIN_BUFFER), 0, ter,
                                                           sc, 0);
        s32 pc_count = situtotal;
        step("compare", ter);
        char why[256] = "";
        if (nw_terpc_loaded_files() != loaded + 1) {
            SDL_strlcpy(why, "the game fell back on the .TER: NOME_PC.TER did not load", sizeof(why));
        }
        bool ok = !why[0] && disc && pc && nw_terpc_same(disc, pc, 0, disc_count, pc_count, why, sizeof(why)) &&
                  same_built(disc, pc, why, sizeof(why));
        if (ok) {
            same++;
            pieces += (unsigned)disc_count;
        } else {
            fprintf(stderr, "%s: NOME_PC.TER differs: %s\n", ter, why[0] ? why : "it does not load");
            failures++;
        }
        printf("%s %s pieces=%d\n", ter, ok ? "same" : "DIFFERENT", disc_count);
    }
    SDL_unsetenv_unsafe("NUWORLD_TERPC");
    step("remove", gsc);
    nw_gscn_remove(sc);
    drain_gpu();
}

static int retail_main(int argc, char **argv)
{
    (void)argc, (void)argv;
    char *buffer = SDL_malloc(SCENE_BUFFER), *pc_buffer = SDL_malloc(TERRAIN_BUFFER);
    CHECK(buffer && pc_buffer);
    NuFileInitEx(1, 1);
    NuTexInit();
    NuMtlInit();
    buildBitCountTable();
    for (size_t i = 0; buffer && pc_buffer && i < nw_disc_manifest.count; i++) {
        const NwManifestEntry *e = &nw_disc_manifest.entries[i];
        size_t n = strlen(e->path);
        if (n < 4 || SDL_strcasecmp(e->path + n - 4, ".TER") != 0 || (e->flags & NW_MANIFEST_SKIP)) {
            continue;
        }
        check_level(e->path, buffer, pc_buffer);
    }
    SDL_free(buffer);
    SDL_free(pc_buffer);
    return 0;
}

#ifdef _WIN32
#include <windows.h>
/* A crash's address, for llvm-nm -n on this executable. */
static LONG WINAPI report_crash(EXCEPTION_POINTERS *info)
{
    if (info->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        fprintf(stderr, "crash at %p (image base %p), reading %p\n", info->ExceptionRecord->ExceptionAddress,
                (void *)GetModuleHandleA(NULL), (void *)info->ExceptionRecord->ExceptionInformation[1]);
        void *frames[32];
        USHORT n = RtlCaptureStackBackTrace(0, 32, frames, NULL);
        for (USHORT i = 0; i < n; i++) {
            HMODULE module = NULL;
            char name[MAX_PATH] = "?";
            GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)frames[i], &module);
            GetModuleFileNameA(module, name, sizeof(name));
            fprintf(stderr, "  #%u %s+0x%llx\n", i, strrchr(name, '\\') ? strrchr(name, '\\') + 1 : name,
                    (unsigned long long)((char *)frames[i] - (char *)module));
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

int main(void)
{
#ifdef _WIN32
    AddVectoredExceptionHandler(1, report_crash);
#endif
    setvbuf(stdout, NULL, _IONBF, 0);
    trace = getenv("NUWORLD_TERPC_TEST_TRACE") != NULL;
    const char *dir = getenv("NUWORLD_TEST_DATA"), *overlay = getenv("NUWORLD_TERPC_TEST_OVERLAY");
    if (!dir || !overlay) {
        printf("NUWORLD_TEST_DATA or NUWORLD_TERPC_TEST_OVERLAY is not set: skipped\n");
        return 77;
    }
    char path[1024], err[512];
    size_t size = 0;
    NwImageStats stats;
    SDL_snprintf(path, sizeof(path), "%s/SLES_503.86", dir);
    void *elf = SDL_LoadFile(path, &size);
    if (!elf || !nw_vfs_mount(&retail_vfs, NW_VFS_DISC, dir)) {
        fprintf(stderr, "NUWORLD_TEST_DATA: %s\n", SDL_GetError());
        return 1;
    }
    retail_vfs.manifest = &nw_disc_manifest; /* the files as the game reads them */
    retail_vfs.canon = &nw_canon_table;
    if (!nw_vfs_overlay(&retail_vfs, overlay, NULL, NULL)) {
        fprintf(stderr, "NUWORLD_TERPC_TEST_OVERLAY: %s\n", SDL_GetError());
        SDL_free(elf);
        return 1;
    }
    nw_shim_file_init(&retail_vfs);
    nw_newlib_init();
    bool loaded = nw_image_load(&nw_image_tables, elf, size, &stats, err, sizeof(err));
    SDL_free(elf);
    if (!loaded) {
        fprintf(stderr, "data image: %s\n", err);
        return 1;
    }
    CHECK(nw_game_init(NW_CLOCK_REALTIME, 60));
    CHECK(nw_game_start(retail_main, 0, NULL));
    NwGameState state;
    while ((state = nw_game_state()) == NW_GAME_RUNNING) {
        SDL_Delay(10);
    }
    if (state == NW_GAME_FATAL) {
        fprintf(stderr, "retail: %s\n", nw_game_error());
        failures++;
    }
    CHECK(state == NW_GAME_RETURNED);
    printf("TOTAL levels=%u same=%u missing=%u pieces=%u\n", levels, same, missing, pieces);
    CHECK(levels > 0 && missing == 0);
    return failures ? 1 : 0;
}
