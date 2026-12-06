/* MOVIES.TXT (docs/formats/cut-nxg.md, "The text"): which movies the PC system plays, by the number game/cut.c gives them,
   and the first cut of each; a movie is that cut and the chain of its next_cut_scene. A movie not listed stays the
   PS2 cutscenes'. */
#include "port/gcutpc/internal.h"
#include "port/gcutpc/nugcutpc_config.h"
#include "port/nucorepc/nucorepc_txt.h"

static bool word_movie(NUCOREPCTXT_s *txt, void *t)
{
    NUGCUTPCMOVIES_s *movies = t;
    int32_t number;
    if (!NuCorePCTxtInt(txt, &number)) {
        return false;
    }
    if (NuGCutPCMovieCut(movies, number)) {
        return NuCorePCTxtFail(txt, "movie %d twice", number);
    }
    NUGCUTPCMOVIE_s *movie = NUCOREPC_PUSH(txt, movies->movies, movies->count);
    if (!movie) {
        return false;
    }
    movie->number = number;
    return NuCorePCTxtString(txt, &movie->cut);
}

static const NUCOREPCWORD_s movies_words[] = {
    { .name = "movie", .read = word_movie, .repeat = true },
};
static const NUCOREPCVOCABULARY_s movies_vocabulary = { movies_words, 1 };

NUGCUTPCMOVIES_s *NuGCutPCMoviesRead(const char *text, size_t size, const char *where, NUGCUTPCERROR_s *error)
{
    NUGCUTPCERROR_s ignored;
    error = error ? error : &ignored;
    error->text[0] = '\0';
    NUCOREPCARENA_s *arena = NuCorePCArenaCreate();
    NUGCUTPCMOVIES_s *movies = arena ? NuCorePCArenaAlloc(arena, 1, sizeof(*movies)) : NULL;
    if (!movies) {
        NuCorePCArenaDestroy(arena);
        NuCorePCFail(error, "out of memory");
        return NULL;
    }
    movies->arena = arena;
    NUCOREPCTXT_s txt = { .text = text, .size = size, .where = where ? where : "MOVIES.TXT", .arena = arena,
                          .error = error };
    if (!NuCorePCTxtRead(&txt, &movies_vocabulary, movies)) {
        NuCorePCArenaDestroy(arena);
        return NULL;
    }
    return movies;
}

void NuGCutPCMoviesFree(NUGCUTPCMOVIES_s *movies)
{
    if (movies) {
        NuCorePCArenaDestroy(movies->arena);
    }
}

const char *NuGCutPCMovieCut(const NUGCUTPCMOVIES_s *movies, int32_t number)
{
    for (uint32_t i = 0; i < movies->count; i++) {
        if (movies->movies[i].number == number) {
            return movies->movies[i].cut;
        }
    }
    return NULL;
}
