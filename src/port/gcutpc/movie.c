/* A movie's shots (nugcutpc_player.h): from MOVIES.TXT's first, each next_cut_scene in turn, each an NXG CUT and its TXT,
   with the shots it plays alongside. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port/gcutpc/nugcutpc_player.h"

enum { MOVIE_SHOTS = 64, BESIDE_SHOTS = 64, PATH = 260 };

struct NUGCUTPCMOVIEDEF_s {
    NUGCUTPCSHOT_s *shots;
    uint32_t count;
    NUGCUTPCSHOT_s *besides[BESIDE_SHOTS]; /* each shot played beside others, read once */
    uint32_t beside_count;
};

static void shot_free(NUGCUTPCSHOT_s *shot)
{
    free((void *)shot->beside); /* the shots it points to are the movie's */
    NuGCutPCSceneFree(shot->scene);
    NuGCutPCConfigFree(shot->config);
    free((void *)shot->base);
    memset(shot, 0, sizeof(*shot));
}

static bool read_file(const NUGCUTPCFILES_s *files, const char *base, const char *suffix, const void **bytes,
                      size_t *size, void **owner, char *path, NUGCUTPCERROR_s *error)
{
    if (snprintf(path, PATH, "%s%s", base, suffix) >= PATH) return NuCorePCFail(error, "%s: path too long", base);
    if (!files->read(files->context, path, bytes, size, owner)) return NuCorePCFail(error, "%s: not found", path);
    return true;
}

static bool shot_load(NUGCUTPCSHOT_s *shot, const char *base, const NUGCUTPCFILES_s *files,
                      NUGCUTPCMOVIEDEF_s *movie, NUGCUTPCERROR_s *error);

/* The shot named base played beside another: the movie's, read the first time a shot names it. */
static const NUGCUTPCSHOT_s *beside_shot(NUGCUTPCMOVIEDEF_s *movie, const char *base, const NUGCUTPCFILES_s *files,
                                         NUGCUTPCERROR_s *error)
{
    for (uint32_t i = 0; i < movie->beside_count; i++)
        if (!strcmp(movie->besides[i]->base, base)) return movie->besides[i];
    if (movie->beside_count == BESIDE_SHOTS) {
        NuCorePCFail(error, "more than %d shots played beside others", BESIDE_SHOTS);
        return NULL;
    }
    NUGCUTPCSHOT_s *shot = calloc(1, sizeof(*shot));
    if (!shot) {
        NuCorePCFail(error, "out of memory");
        return NULL;
    }
    movie->besides[movie->beside_count++] = shot;
    return shot_load(shot, base, files, NULL, error) ? shot : NULL;
}

/* The shot named base: its TXT and its NXG CUT; with movie, the shots it plays alongside (one level: those play none). */
static bool shot_load(NUGCUTPCSHOT_s *shot, const char *base, const NUGCUTPCFILES_s *files,
                      NUGCUTPCMOVIEDEF_s *movie, NUGCUTPCERROR_s *error)
{
    char path[PATH];
    const void *bytes;
    size_t size;
    void *owner;
    shot->base = strdup(base);
    if (!shot->base) return NuCorePCFail(error, "out of memory");
    if (!read_file(files, base, ".txt", &bytes, &size, &owner, path, error)) return false;
    shot->config = NuGCutPCConfigure(bytes, size, path, error);
    files->release(files->context, owner);
    if (!shot->config) return false;
    if (!read_file(files, base, "_nxg.cut", &bytes, &size, &owner, path, error)) return false;
    shot->scene = NuGCutPCSceneLoad(bytes, size, error);
    files->release(files->context, owner);
    if (!shot->scene) return false;
    if (!movie || !shot->config->beside_count) return true;
    const NUGCUTPCSHOT_s **with = calloc(shot->config->beside_count, sizeof(*with));
    if (!with) return NuCorePCFail(error, "out of memory");
    shot->beside = with;
    for (uint32_t i = 0; i < shot->config->beside_count; i++) {
        with[i] = beside_shot(movie, shot->config->beside[i].cut, files, error);
        if (!with[i]) return false;
        shot->beside_count = i + 1;
    }
    return true;
}

NUGCUTPCMOVIEDEF_s *NuGCutPCMovieOpen(const NUGCUTPCMOVIES_s *movies, int32_t number, const NUGCUTPCFILES_s *files,
                                      NUGCUTPCERROR_s *error)
{
    NUGCUTPCERROR_s ignored;
    error = error ? error : &ignored;
    error->text[0] = '\0';
    const char *base = movies ? NuGCutPCMovieCut(movies, number) : NULL;
    if (!base) {
        NuCorePCFail(error, "movie %d is not in MOVIES.TXT", (int)number);
        return NULL;
    }
    NUGCUTPCMOVIEDEF_s *movie = calloc(1, sizeof(*movie));
    if (movie) movie->shots = calloc(MOVIE_SHOTS, sizeof(*movie->shots));
    if (!movie || !movie->shots) {
        free(movie);
        NuCorePCFail(error, "out of memory");
        return NULL;
    }
    while (base) {
        for (uint32_t i = 0; i < movie->count; i++) {
            if (!strcmp(movie->shots[i].base, base)) {
                NuCorePCFail(error, "%s: next_cut_scene runs back to a shot already in the movie", base);
                NuGCutPCMovieFree(movie);
                return NULL;
            }
        }
        if (movie->count == MOVIE_SHOTS) {
            NuCorePCFail(error, "more than %d shots in movie %d", MOVIE_SHOTS, (int)number);
            NuGCutPCMovieFree(movie);
            return NULL;
        }
        NUGCUTPCSHOT_s *shot = &movie->shots[movie->count++];
        if (!shot_load(shot, base, files, movie, error)) {
            NuGCutPCMovieFree(movie);
            return NULL;
        }
        base = shot->config->next_cut_scene;
    }
    return movie;
}

void NuGCutPCMovieFree(NUGCUTPCMOVIEDEF_s *movie)
{
    if (!movie) return;
    for (uint32_t i = 0; i < movie->count; i++) shot_free(&movie->shots[i]);
    for (uint32_t i = 0; i < movie->beside_count; i++) {
        shot_free(movie->besides[i]);
        free(movie->besides[i]);
    }
    free(movie->shots);
    free(movie);
}

uint32_t NuGCutPCMovieShotCount(const NUGCUTPCMOVIEDEF_s *movie)
{
    return movie ? movie->count : 0;
}

const NUGCUTPCSHOT_s *NuGCutPCMovieShot(const NUGCUTPCMOVIEDEF_s *movie, uint32_t shot)
{
    return movie && shot < movie->count ? &movie->shots[shot] : NULL;
}
