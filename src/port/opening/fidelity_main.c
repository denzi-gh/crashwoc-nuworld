/* nuworld_csp_fidelity: the fidelity samples of a CSP shot (docs/csp-spec.md), measured from the CUT it was made
   from by the game's own code. The editor stores them in the CSP (csp_tool.py fidelity), and the PC player then
   shows the CUT's exact camera and skeletons at those times.

       nuworld_csp_fidelity DATA CAST.TXT SHOT OUT [--step FRAMES] [--camera-only] [--all]

   The CSP is played as its own TXT says (engine_angles), and a sample is written only where its curves do not
   already give the CUT's very numbers; --all writes every one. --engine-angles plays it in the engine's angle
   steps whatever its TXT says (for a TXT that does not have the word yet). --tolerance T leaves a skeleton to the
   curves when all its numbers are within T of the CUT's (relative to each number, absolute below 1).

   DATA      the game's data folder (the one holding disc/)
   CAST.TXT  the TXT whose character lines name the models, as a disc path (levels\b\intro2\stationr.txt)
   SHOT      the shot without extension, as a disc path (levels\b\intro2\surf): SHOT.csp and SHOT.cut
   OUT       the samples, a text file

   No window, no sound: it reads the files and writes the text. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>
#include "port/opening/internal.h"
#include "port/opening/logos.h"
#include "port/gcutpc/nugcutpc_config.h"
#include "port/game.h"
#include "game/cut.h"
#include "nucore/nufile.h"
#include "nu3d/numtl.h"
#include "nu3d/nutex.h"
#include "shim/shim.h"
#include "vfs/vfs.h"

struct NUGCUTSCENE_s *NuGCutSceneLoad(char *path, union variptr_u *heap, union variptr_u *end);
struct NUHGOBJ_s *NuGHGRead(union variptr_u *heap, char *path);
void NuTrigInit(void);

enum { CUT_HEAP = 32 << 20, MODEL_HEAP = 256 << 20, CAST = 32 };

static int usage(void)
{
    fputs("nuworld_csp_fidelity DATA CAST.TXT SHOT OUT [--step FRAMES] [--camera-only] [--all] [--engine-angles]\n", stderr);
    return 2;
}

int main(int argc, char **argv)
{
    float step = 0.5f;
    bool palettes = true, all = false, angles = false;
    float tolerance = 0;
    if (argc < 5) return usage();
    for (int i = 5; i < argc; i++) {
        if (!strcmp(argv[i], "--camera-only")) palettes = false;
        else if (!strcmp(argv[i], "--all")) all = true;
        else if (!strcmp(argv[i], "--engine-angles")) angles = true;
        else if (!strcmp(argv[i], "--tolerance") && i + 1 < argc) tolerance = (float)SDL_atof(argv[++i]);
        else if (!strcmp(argv[i], "--step") && i + 1 < argc) step = (float)SDL_atof(argv[++i]);
        else return usage();
    }
    if (!(step > 0)) return usage();
    nw_game_host_enter();
    NwVfs vfs;
    if (!nw_vfs_init(&vfs, argv[1])) { fprintf(stderr, "%s: %s\n", argv[1], SDL_GetError()); return 1; }
    nw_shim_file_init(&vfs);
    NuFileInitEx(1, 1);
    NuTrigInit(); /* the angles of every curve go through its tables */
    NuTexInit();
    NuMtlInit();

    NwTexAnimFile file;
    const NwTexAnimIO *io = &nw_opening_io;
    if (!io->read(io->context, argv[2], &file)) { fprintf(stderr, "%s: %s\n", argv[2], SDL_GetError()); return 1; }
    NUGCUTPCERROR_s error = {0};
    NUGCUTPCCONFIG_s *config = NuGCutPCConfigure(file.bytes, file.size, argv[2], &error);
    io->release(io->context, &file);
    if (!config || config->character_count > CAST) {
        fprintf(stderr, "%s: %s\n", argv[2], config ? "too many characters" : error.text);
        return 1;
    }
    char *models = SDL_malloc(MODEL_HEAP), *cuts = SDL_malloc(CUT_HEAP);
    if (!models || !cuts) { fputs("out of memory\n", stderr); return 1; }
    union variptr_u heap = {.charptr = models};
    struct csc_s cast[CAST + 1] = {0};
    for (unsigned i = 0; palettes && i < config->character_count; i++) {
        const NUGCUTPCMODEL_s *model = &config->characters[i];
        cast[i] = (struct csc_s){NuGHGRead(&heap, (char *)model->path), (char *)model->path, (char *)model->name};
        if (!cast[i].obj || heap.charptr > models + MODEL_HEAP) { fprintf(stderr, "%s: cannot read the model\n", model->path); return 1; }
    }
    char csp[256], cut[256];
    if (SDL_snprintf(csp, sizeof(csp), "%s.csp", argv[3]) >= (int)sizeof(csp)) return usage();
    SDL_snprintf(cut, sizeof(cut), "%s.cut", argv[3]);
    heap.charptr = cuts;
    union variptr_u end = {.charptr = cuts + CUT_HEAP};
    struct NUGCUTSCENE_s *reference = NuGCutSceneLoad(cut, &heap, &end);
    if (!reference) { fprintf(stderr, "%s: cannot read the CUT\n", cut); return 1; }
    SDL_IOStream *out = SDL_IOFromFile(argv[4], "w");
    if (!out) { fprintf(stderr, "%s: %s\n", argv[4], SDL_GetError()); return 1; }
    unsigned cameras = 0, objects = 0, poses = 0;
    bool ok = nw_csp_fidelity(csp, reference, cast, step, palettes, all, angles, tolerance, out, &cameras, &objects, &poses);
    ok = SDL_CloseIO(out) && ok;
    if (!ok) { fprintf(stderr, "%s: %s\n", argv[3], SDL_GetError()); return 1; }
    printf("%s: %u camera samples, %u object samples, %u skeleton samples, every %g frames\n", argv[3], cameras,
           objects, poses, step);
    return 0;
}
