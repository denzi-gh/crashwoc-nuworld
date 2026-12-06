/* A movie as its TXTs say (port/cutpc/cutpc.h, nw_cutpc_movie_load): MOVIES.TXT's first shot and the chain of each
   shot's next_cut_scene give the shots, their scenes, sounds and render groups, the cast and the ATS scripts, in place
   of game/cut.c's tables. Each shot plays its NXG CUT if it has one beside its .cut (port/gcutscn.c), else the .cut. */
#include "port/cutpc/cutpc.h"

#include <SDL3/SDL.h>

#include "nu_types.h"
#include "nucore/nucoretypes.h"
#include "nu3d/nutexanm.h"
#include "gamelib/gcutscn.h"
#include "game/cut.h"
#include "game/cut.retail.h"
#include "port/cutrules.h"
#include "port/nutexanm.h"
#include "port/gcutpc/nugcutpc_config.h"

extern const NwTexAnimIO nw_opening_io; /* port/opening/config.c: disc first, then the built-in assets */
extern struct instNUGCUTSCENE_s *CutInst[];
extern u8 texanimbuff[];
void *NuDatOpen(char *name, char **memory, s32 *used);
void NuDatSet(void *archive);
void NuDatClose(void *archive);
s32 LoadCutComponents(struct cutscenedesc_s *csd, struct csc_s *chars);

enum { SHOTS = 31, CAST = 32 };

/* The movie loaded from TXTs: its shots' TXTs (they own every string the tables below point at). */
static struct {
    NUGCUTPCCONFIG_s *txt[SHOTS];
    char cut[SHOTS][256];
    struct cutscenedesc_s csd[SHOTS + 1];
    struct csc_s csc[CAST + 1];
    int count;
} loaded;

static void release(void)
{
    for (int i = 0; i < loaded.count; i++) NuGCutPCConfigFree(loaded.txt[i]);
    SDL_zero(loaded);
}

static NUGCUTPCCONFIG_s *read_txt(const char *base)
{
    char path[256];
    NwTexAnimFile file;
    if (SDL_snprintf(path, sizeof(path), "%s.txt", base) >= (int)sizeof(path) ||
        !nw_opening_io.read(nw_opening_io.context, path, &file)) return NULL;
    NUGCUTPCERROR_s error = {0};
    NUGCUTPCCONFIG_s *config = NuGCutPCConfigure(file.bytes, file.size, path, &error);
    nw_opening_io.release(nw_opening_io.context, &file);
    if (!config) SDL_Log("movie: %s", error.text);
    return config;
}

/* The chain of shots from first: false (logged) when a TXT is missing or does not read, a shot has no scene, or the
   chain is longer than the game's tables can hold or comes back on itself. */
static bool read_chain(const char *first)
{
    const char *base = first;
    while (base) {
        if (loaded.count == SHOTS) return SDL_Log("movie: more than %d shots from %s", SHOTS, first), false;
        for (int i = 0; i < loaded.count; i++)
            if (!SDL_strcasecmp(loaded.cut[i], base)) return SDL_Log("movie: %s comes back to %s", first, base), false;
        NUGCUTPCCONFIG_s *txt = read_txt(base);
        if (!txt || !txt->scene_count) {
            if (txt) SDL_Log("movie: %s.txt names no scene", base);
            NuGCutPCConfigFree(txt);
            return false;
        }
        int i = loaded.count++;
        loaded.txt[i] = txt;
        SDL_strlcpy(loaded.cut[i], base, sizeof(loaded.cut[i]));
        base = txt->on_end == NUGCUTPC_END_NEXT ? txt->next_cut_scene : NULL;
    }
    return loaded.count > 0;
}

int nw_cutpc_movie_load(int movie)
{
    NwTexAnimFile file;
    const char *index = "levels/b/movies.txt";
    if (!nw_opening_io.read(nw_opening_io.context, index, &file)) return -1;
    NUGCUTPCERROR_s error = {0};
    NUGCUTPCMOVIES_s *movies = NuGCutPCMoviesRead(file.bytes, file.size, index, &error);
    nw_opening_io.release(nw_opening_io.context, &file);
    const char *first = movies ? NuGCutPCMovieCut(movies, movie) : NULL;
    release();
    bool ok = first && read_chain(first);
    NuGCutPCMoviesFree(movies);
    if (!ok) {
        if (first) SDL_Log("movie %d: its TXTs do not make a movie: game/cut.c's tables", movie);
        release();
        return -1;
    }
    /* The shots' table, and the cast of the first shot's TXT. */
    for (int i = 0; i < loaded.count; i++) {
        const NUGCUTPCCONFIG_s *txt = loaded.txt[i];
        int32_t sfx = txt->sfx_count ? txt->sfx[0].id : -1;
        SDL_strlcat(loaded.cut[i], ".cut", sizeof(loaded.cut[i]));
        loaded.csd[i] = (struct cutscenedesc_s){(char *)txt->scenes[0].path, loaded.cut[i], sfx,
                                                txt->render_group != NUGCUTPC_NOT_GIVEN ? txt->render_group : -1};
    }
    const NUGCUTPCCONFIG_s *head = loaded.txt[0];
    for (uint32_t i = 0; i < head->character_count && i < CAST; i++)
        loaded.csc[i] = (struct csc_s){NULL, (char *)head->characters[i].path, (char *)head->characters[i].name};
    /* The game's own start of a movie (its arrays, scenes and ATS emptied): movie 2 has nothing else to load. */
    LoadCutMovie__retail(2);
    void *dat = NuDatOpen("ats.dat", NULL, NULL);
    NuDatSet(dat);
    union variptr_u buf = {.voidptr = texanimbuff};
    for (uint32_t i = 0; i < head->ats_count; i++) NuTexAnimProgReadScript(&buf, (char *)head->ats[i]);
    NuDatSet(NULL);
    if (dat) NuDatClose(dat);
    int count = LoadCutComponents(loaded.csd, loaded.csc);
    /* The chain and the end are the tables' (CutSceneNextFunction, CutSceneEndFunction); a last shot that loops
       starts again instead of ending the movie. */
    if (count > 0 && loaded.txt[count - 1]->looping) {
        CutInst[count - 1]->flags |= NUGCUTSCENE_LOOP;
        instNuGCutSceneSetEndCallback(CutInst[count - 1], NULL);
    }
    SDL_Log("movie %d: %d shots from the TXTs, from %s", movie, count, loaded.cut[0]);
    return count;
}

extern int nw_hz; /* the game's ticks a second: 50 or 60 (src/port/hz.c) */

/* The speed of the shot drawn as its TXT gives it, in place of the game's SetCutMovieRate and by the same steps:
   0.5 frames a tick, times fpsec / 30 (the outros' first shot: 24, 0.8), times 1.2 at 50 Hz (30 frames a second)
   or 1 at 60 Hz (the port's NW_HZ: 30 a second too). Shots without a TXT keep the game's. */
float nw_cutpc_shot_speed(const struct NUGCUTSCENE_s *def, float game_speed)
{
    const NUGCUTPCCONFIG_s *txt = nw_cut_config(def);
    if (!txt || !(txt->fpsec > 0)) return game_speed;
    float speed = 0.5f;
    if (txt->fpsec != 30.0f) speed *= txt->fpsec / 30.0f;
    return speed * (nw_hz == 60 ? 1.0f : 1.2f);
}
