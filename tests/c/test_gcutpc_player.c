/* The PC movie player (src/port/gcutpc/movie.c, player.c, docs/formats/cut-nxg.md) on synthetic movies: NXG cuts
   with only their length, TXTs written here, files from memory. What is checked is the clock the game's cuts keep
   (instNuGCutSceneUpdate, UpdateCutMovie) and what the host is told. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pcf_builder.h"
#include "port/gcutpc/nugcutpc_player.h"

static int failures;

#define CHECK(x)                                                                                                     \
    do {                                                                                                             \
        if (!(x)) {                                                                                                  \
            fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #x);                                                 \
            failures++;                                                                                              \
        }                                                                                                            \
    } while (0)

static bool near(float a, float b)
{
    return fabsf(a - b) <= 1e-4f;
}

/* Files in memory: an NXG CUT is only its length; a TXT its text. */

typedef struct File {
    const char *path;
    float duration; /* a _nxg.cut */
    const char *text; /* a .txt */
} File;

typedef struct Disc {
    const File *files;
    int count;
    int open; /* reads not yet released */
} Disc;

static bool disc_read(void *context, const char *path, const void **bytes, size_t *size, void **owner)
{
    Disc *disc = context;
    for (int i = 0; i < disc->count; i++) {
        const File *f = &disc->files[i];
        if (strcmp(f->path, path)) continue;
        if (f->text) {
            char *copy = strdup(f->text);
            *bytes = copy;
            *size = strlen(copy);
            *owner = copy;
        } else {
            PcfBuilder b = { 0 };
            pcf_spec_types(&b);
            PcfTable *meta = pcf_table(&b, "META", "meta", 1);
            pcf_set_str(&b, meta, 0, "name", "test");
            pcf_set(&b, meta, 0, "duration", 0, f->duration);
            pcf_set(&b, meta, 0, "units", 0, 1);
            uint8_t *data = pcf_finish(&b, size);
            pcf_free(&b);
            *bytes = data;
            *owner = data;
        }
        disc->open++;
        return true;
    }
    return false;
}

static void disc_release(void *context, void *owner)
{
    Disc *disc = context;
    memset(owner, 0xAB, 1); /* nothing kept of the bytes */
    free(owner);
    disc->open--;
}

static NUGCUTPCMOVIEDEF_s *open_movie(Disc *disc, const char *movies_txt, int32_t number, NUGCUTPCERROR_s *error)
{
    NUGCUTPCFILES_s files = { disc, disc_read, disc_release };
    NUGCUTPCMOVIES_s *movies = NuGCutPCMoviesRead(movies_txt, strlen(movies_txt), "MOVIES.TXT", error);
    if (!movies) return NULL;
    NUGCUTPCMOVIEDEF_s *movie = NuGCutPCMovieOpen(movies, number, &files, error);
    NuGCutPCMoviesFree(movies);
    CHECK(disc->open == 0);
    return movie;
}

/* What the host is told, as a line of text. */

typedef struct Log {
    char text[2048];
    bool audio; /* audio_started's answer */
} Log;

static void say(Log *log, const char *line)
{
    size_t n = strlen(log->text);
    snprintf(log->text + n, sizeof(log->text) - n, "%s;", line);
}

static void on_start(void *c, uint32_t shot)
{
    char line[32];
    snprintf(line, sizeof(line), "start %u", shot);
    say(c, line);
}

static void on_end(void *c, uint32_t shot, NuGCutPCOnEnd how)
{
    char line[32];
    snprintf(line, sizeof(line), "end %u/%d", shot, (int)how);
    say(c, line);
}

static void on_sound(void *c, uint32_t shot, const NUGCUTPCSFX_s *sfx)
{
    char line[32];
    snprintf(line, sizeof(line), "sfx %u/%d", shot, (int)sfx->id);
    say(c, line);
}

static void on_music(void *c, int32_t id)
{
    char line[32];
    snprintf(line, sizeof(line), "music %d", (int)id);
    say(c, line);
}

static void on_event(void *c, uint32_t shot, const char *name)
{
    char line[64];
    snprintf(line, sizeof(line), "event %u/%s", shot, name);
    say(c, line);
}

static void on_shot_loop(void *c, uint32_t shot)
{
    char line[32];
    snprintf(line, sizeof(line), "loop %u", shot);
    say(c, line);
}

static void on_beside_loop(void *c, uint32_t beside)
{
    char line[32];
    snprintf(line, sizeof(line), "beside loop %u", beside);
    say(c, line);
}

static bool on_audio(void *c, uint32_t shot)
{
    (void)shot;
    return ((Log *)c)->audio;
}

static NUGCUTPCPLAYHOST_s host_of(Log *log)
{
    return (NUGCUTPCPLAYHOST_s){ .context = log, .shot_start = on_start, .shot_end = on_end, .sound = on_sound,
                                 .music = on_music, .event = on_event, .shot_loop = on_shot_loop,
                                 .beside_loop = on_beside_loop, .audio_started = on_audio };
}

/* A chain of three shots: the clock, the overrun, the sounds, the events, the end. */
static void test_chain(void)
{
    static const File files[] = {
        { "a_nxg.cut", 10, NULL },
        { "a.txt", 0, "sfx 7\nmusic 3\nevent flash 4\nnext_cut_scene b\non_end next\n" },
        { "b_nxg.cut", 5, NULL },
        { "b.txt", 0, "fpsec 60\nevent here 1\nnext_cut_scene c\non_end title_menu\n" },
        { "c_nxg.cut", 3, NULL },
        { "c.txt", 0, "on_end end_movie\n" },
    };
    Disc disc = { files, 6, 0 };
    NUGCUTPCERROR_s error;
    NUGCUTPCMOVIEDEF_s *movie = open_movie(&disc, "movie 2 a\n", 2, &error);
    CHECK(movie != NULL);
    if (!movie) {
        fprintf(stderr, "  %s\n", error.text);
        return;
    }
    CHECK(NuGCutPCMovieShotCount(movie) == 3);
    CHECK(!strcmp(NuGCutPCMovieShot(movie, 1)->base, "b"));
    CHECK(near(NuGCutPCSceneDuration(NuGCutPCMovieShot(movie, 2)->scene), 3));

    Log log = { .audio = true };
    NUGCUTPCPLAYHOST_s host = host_of(&log);
    instNUGCUTPCMOVIE_s *inst = instNuGCutPCMovieCreate(movie, &host);
    instNuGCutPCMovieStart(inst);
    CHECK(!strcmp(log.text, "start 0;sfx 0/7;music 3;"));
    CHECK(near(instNuGCutPCMovieTime(inst), 1) && !instNuGCutPCMovieHeld(inst));

    log.text[0] = '\0';
    instNuGCutPCMovieUpdate(inst, 2); /* the first update only starts the shot */
    CHECK(near(instNuGCutPCMovieTime(inst), 1));
    instNuGCutPCMovieUpdate(inst, 2); /* 3 */
    CHECK(near(instNuGCutPCMovieTime(inst), 3) && log.text[0] == '\0');
    instNuGCutPCMovieUpdate(inst, 2); /* 5: the event at 4 */
    CHECK(!strcmp(log.text, "event 0/flash;"));
    log.text[0] = '\0';
    instNuGCutPCMovieUpdate(inst, 2);    /* 7 */
    instNuGCutPCMovieUpdate(inst, 2);    /* 9 */
    instNuGCutPCMovieUpdate(inst, 2.5f); /* 11.5: 1.5 past a's end, b starts at 2.5, already started */
    CHECK(!strcmp(log.text, "end 0/3;start 1;event 1/here;"));
    CHECK(instNuGCutPCMovieShotIndex(inst) == 1 && near(instNuGCutPCMovieTime(inst), 2.5f));

    log.text[0] = '\0';
    instNuGCutPCMovieUpdate(inst, 1); /* b at 60 a second: 2 frames, 4.5 */
    CHECK(near(instNuGCutPCMovieTime(inst), 4.5f));
    instNuGCutPCMovieUpdate(inst, 20); /* 44.5: more than all of b past its end, so c starts at 1 */
    CHECK(!strcmp(log.text, "end 1/1;start 2;"));
    CHECK(instNuGCutPCMovieShotIndex(inst) == 2 && near(instNuGCutPCMovieTime(inst), 1));

    log.text[0] = '\0';
    instNuGCutPCMovieUpdate(inst, 1); /* 2 */
    instNuGCutPCMovieUpdate(inst, 1); /* 3: the end of the movie */
    CHECK(!strcmp(log.text, "end 2/2;"));
    CHECK(instNuGCutPCMovieFinished(inst) && near(instNuGCutPCMovieTime(inst), 3));
    instNuGCutPCMovieUpdate(inst, 1);
    CHECK(near(instNuGCutPCMovieTime(inst), 3) && !strcmp(log.text, "end 2/2;"));
    instNuGCutPCMovieDestroy(inst);
    NuGCutPCMovieFree(movie);
}

/* holdaudio: the shot waits for the host's audio, and only with a sound to wait for. */
static void test_hold(void)
{
    static const File files[] = {
        { "h_nxg.cut", 10, NULL },
        { "h.txt", 0, "sfx 9\nholdaudio\nnext_cut_scene n\n" },
        { "n_nxg.cut", 10, NULL },
        { "n.txt", 0, "holdaudio\n" }, /* no sound: nothing to wait for */
    };
    Disc disc = { files, 4, 0 };
    NUGCUTPCMOVIEDEF_s *movie = open_movie(&disc, "movie 0 h\n", 0, NULL);
    CHECK(movie != NULL);
    if (!movie) return;
    Log log = { .audio = false };
    NUGCUTPCPLAYHOST_s host = host_of(&log);
    instNUGCUTPCMOVIE_s *inst = instNuGCutPCMovieCreate(movie, &host);
    instNuGCutPCMovieStart(inst);
    CHECK(instNuGCutPCMovieHeld(inst));
    for (int i = 0; i < 5; i++) instNuGCutPCMovieUpdate(inst, 1);
    CHECK(instNuGCutPCMovieHeld(inst) && near(instNuGCutPCMovieTime(inst), 1));
    log.audio = true;
    instNuGCutPCMovieUpdate(inst, 1); /* the audio plays: this update starts the shot */
    CHECK(!instNuGCutPCMovieHeld(inst) && near(instNuGCutPCMovieTime(inst), 1));
    instNuGCutPCMovieUpdate(inst, 1);
    CHECK(near(instNuGCutPCMovieTime(inst), 2));
    for (int i = 0; i < 8; i++) instNuGCutPCMovieUpdate(inst, 1);
    CHECK(instNuGCutPCMovieShotIndex(inst) == 1 && !instNuGCutPCMovieHeld(inst));
    instNuGCutPCMovieDestroy(inst);
    NuGCutPCMovieFree(movie);
}

/* A looping last shot: round again by the overrun, its frame sounds and events again; a skip. */
static void test_loop_and_skip(void)
{
    static const File files[] = {
        { "l_nxg.cut", 4, NULL },
        { "l.txt", 0, "looping\nevent mid 3\nskip on to 3.5\n" },
        { "s_nxg.cut", 8, NULL },
        { "s.txt", 0, "event a 2\nevent b 6\nskip on\n" },
        { "o_nxg.cut", 8, NULL },
        { "o.txt", 0, "skip off\n" },
    };
    Disc disc = { files, 6, 0 };
    NUGCUTPCMOVIEDEF_s *movie = open_movie(&disc, "movie 0 l\nmovie 1 s\nmovie 2 o\n", 0, NULL);
    CHECK(movie != NULL);
    if (!movie) return;
    Log log = { .audio = true };
    NUGCUTPCPLAYHOST_s host = host_of(&log);
    instNUGCUTPCMOVIE_s *inst = instNuGCutPCMovieCreate(movie, &host);
    instNuGCutPCMovieStart(inst);
    instNuGCutPCMovieUpdate(inst, 1);
    instNuGCutPCMovieUpdate(inst, 2.5f); /* 3.5: mid */
    instNuGCutPCMovieUpdate(inst, 1);    /* 4.5: 0.5 past, round to 1.5 */
    CHECK(near(instNuGCutPCMovieTime(inst), 1.5f) && !instNuGCutPCMovieFinished(inst));
    instNuGCutPCMovieUpdate(inst, 2); /* 3.5: mid again */
    CHECK(!strcmp(log.text, "start 0;event 0/mid;end 0/0;loop 0;event 0/mid;"));
    instNuGCutPCMovieDestroy(inst);

    /* skip to 3.5 from 1.5 of the next round */
    inst = instNuGCutPCMovieCreate(movie, &host);
    log.text[0] = '\0';
    instNuGCutPCMovieStart(inst);
    CHECK(instNuGCutPCMovieSkip(inst) && near(instNuGCutPCMovieTime(inst), 3.5f));
    CHECK(!strcmp(log.text, "start 0;event 0/mid;"));
    instNuGCutPCMovieDestroy(inst);
    NuGCutPCMovieFree(movie);

    /* skip without to: to the last frame, the events on the way due */
    movie = open_movie(&disc, "movie 0 l\nmovie 1 s\nmovie 2 o\n", 1, NULL);
    CHECK(movie && NuGCutPCMovieShotCount(movie) == 1);
    if (!movie) return;
    inst = instNuGCutPCMovieCreate(movie, &host);
    log.text[0] = '\0';
    instNuGCutPCMovieStart(inst);
    CHECK(instNuGCutPCMovieSkip(inst) && near(instNuGCutPCMovieTime(inst), 8));
    CHECK(!strcmp(log.text, "start 0;event 0/a;event 0/b;"));
    instNuGCutPCMovieUpdate(inst, 1); /* at its end: it ends */
    CHECK(instNuGCutPCMovieFinished(inst));
    instNuGCutPCMovieDestroy(inst);
    NuGCutPCMovieFree(movie);

    movie = open_movie(&disc, "movie 0 l\nmovie 1 s\nmovie 2 o\n", 2, NULL);
    CHECK(movie != NULL);
    if (!movie) return;
    inst = instNuGCutPCMovieCreate(movie, &host);
    instNuGCutPCMovieStart(inst);
    CHECK(!instNuGCutPCMovieSkip(inst) && near(instNuGCutPCMovieTime(inst), 1));
    instNuGCutPCMovieDestroy(inst);
    NuGCutPCMovieFree(movie);
}

/* play_beside: shots on their own clocks, looping or held at their end. */
static void test_beside(void)
{
    static const File files[] = {
        { "m_nxg.cut", 20, NULL },
        { "m.txt", 0, "play_beside w looping\nplay_beside x\n" },
        { "w_nxg.cut", 3, NULL },
        { "w.txt", 0, "fpsec 15\n" },
        { "x_nxg.cut", 2, NULL },
        { "x.txt", 0, "" },
    };
    Disc disc = { files, 6, 0 };
    NUGCUTPCMOVIEDEF_s *movie = open_movie(&disc, "movie 0 m\n", 0, NULL);
    CHECK(movie != NULL);
    if (!movie) return;
    CHECK(NuGCutPCMovieShot(movie, 0)->beside_count == 2);
    Log log = { .audio = true };
    NUGCUTPCPLAYHOST_s host = host_of(&log);
    instNUGCUTPCMOVIE_s *inst = instNuGCutPCMovieCreate(movie, &host);
    instNuGCutPCMovieStart(inst);
    CHECK(instNuGCutPCMovieBesideCount(inst) == 2);
    CHECK(!strcmp(instNuGCutPCMovieBesideShot(inst, 0)->base, "w"));
    instNuGCutPCMovieUpdate(inst, 1);
    for (int i = 0; i < 3; i++) instNuGCutPCMovieUpdate(inst, 1);
    /* w at half speed: 2.5; x: 4 past its 2, held at 2 */
    CHECK(near(instNuGCutPCMovieBesideTime(inst, 0), 2.5f));
    CHECK(near(instNuGCutPCMovieBesideTime(inst, 1), 2));
    log.text[0] = '\0';
    instNuGCutPCMovieUpdate(inst, 1); /* w 3: round to 1 */
    CHECK(near(instNuGCutPCMovieBesideTime(inst, 0), 1));
    CHECK(near(instNuGCutPCMovieTime(inst), 5));
    CHECK(!strcmp(log.text, "beside loop 0;"));

    /* the halves: the shot beside goes on while the current shot waits */
    instNuGCutPCMovieUpdateBeside(inst, 2); /* w: 2 */
    CHECK(near(instNuGCutPCMovieBesideTime(inst, 0), 2) && near(instNuGCutPCMovieTime(inst), 5));
    instNuGCutPCMovieUpdateShot(inst, 2);
    CHECK(near(instNuGCutPCMovieBesideTime(inst, 0), 2) && near(instNuGCutPCMovieTime(inst), 7));
    instNuGCutPCMovieDestroy(inst);
    NuGCutPCMovieFree(movie);
}

/* A shot beside two shots in turn goes on with its clock; one new to the next shot starts. */
static void test_beside_goes_on(void)
{
    static const File files[] = {
        { "a_nxg.cut", 4, NULL },
        { "a.txt", 0, "play_beside w looping\nnext_cut_scene b\n" },
        { "b_nxg.cut", 10, NULL },
        { "b.txt", 0, "play_beside x\nplay_beside w looping\n" },
        { "w_nxg.cut", 30, NULL },
        { "w.txt", 0, "" },
        { "x_nxg.cut", 30, NULL },
        { "x.txt", 0, "" },
    };
    Disc disc = { files, 8, 0 };
    NUGCUTPCMOVIEDEF_s *movie = open_movie(&disc, "movie 0 a\n", 0, NULL);
    CHECK(movie != NULL);
    if (!movie) return;
    Log log = { .audio = true };
    NUGCUTPCPLAYHOST_s host = host_of(&log);
    instNUGCUTPCMOVIE_s *inst = instNuGCutPCMovieCreate(movie, &host);
    instNuGCutPCMovieStart(inst);
    for (int i = 0; i < 5; i++) instNuGCutPCMovieUpdate(inst, 1); /* a: 4, its end: b at 1; w: 5 */
    /* w, named by both shots, read once: the same shot for both */
    CHECK(NuGCutPCMovieShot(movie, 0)->beside[0] == NuGCutPCMovieShot(movie, 1)->beside[1]);
    CHECK(NuGCutPCMovieShot(movie, 1)->beside[0] != NuGCutPCMovieShot(movie, 1)->beside[1]);
    CHECK(instNuGCutPCMovieShotIndex(inst) == 1 && instNuGCutPCMovieBesideCount(inst) == 2);
    CHECK(!strcmp(instNuGCutPCMovieBesideShot(inst, 0)->base, "x") && near(instNuGCutPCMovieBesideTime(inst, 0), 1));
    CHECK(!strcmp(instNuGCutPCMovieBesideShot(inst, 1)->base, "w") && near(instNuGCutPCMovieBesideTime(inst, 1), 5));
    instNuGCutPCMovieUpdate(inst, 1); /* x, started by the update before, advances; w goes on */
    CHECK(near(instNuGCutPCMovieBesideTime(inst, 0), 2) && near(instNuGCutPCMovieBesideTime(inst, 1), 6));
    instNuGCutPCMovieDestroy(inst);
    NuGCutPCMovieFree(movie);
}

/* Seek: a jump, nothing on the way due, nothing behind it due later; started stays as it was. */
static void test_seek(void)
{
    static const File files[] = {
        { "s_nxg.cut", 20, NULL },
        { "s.txt", 0, "event a 3\nevent b 8\n" },
    };
    Disc disc = { files, 2, 0 };
    NUGCUTPCMOVIEDEF_s *movie = open_movie(&disc, "movie 0 s\n", 0, NULL);
    CHECK(movie != NULL);
    if (!movie) return;
    Log log = { .audio = true };
    NUGCUTPCPLAYHOST_s host = host_of(&log);
    instNUGCUTPCMOVIE_s *inst = instNuGCutPCMovieCreate(movie, &host);
    instNuGCutPCMovieStart(inst);
    log.text[0] = '\0';
    instNuGCutPCMovieSeek(inst, 7);
    CHECK(near(instNuGCutPCMovieTime(inst), 7) && log.text[0] == '\0');
    instNuGCutPCMovieUpdate(inst, 1); /* not started before the seek: this update only starts it */
    CHECK(near(instNuGCutPCMovieTime(inst), 7) && log.text[0] == '\0');
    instNuGCutPCMovieUpdate(inst, 1); /* 8: b only */
    CHECK(!strcmp(log.text, "event 0/b;"));
    instNuGCutPCMovieDestroy(inst);
    NuGCutPCMovieFree(movie);
}

/* Subtitles: the block on now, and the seconds around it. */
static void test_subtitles(void)
{
    static const File files[] = {
        { "t_nxg.cut", 100, NULL },
        { "t.txt", 0,
          "subtitle {\n text \"Coco: here\"\n start_time 10\n end_time 40\n}\n"
          "subtitle {\n text_id 5\n start_time 70\n}\n" },
    };
    Disc disc = { files, 2, 0 };
    NUGCUTPCMOVIEDEF_s *movie = open_movie(&disc, "movie 0 t\n", 0, NULL);
    CHECK(movie != NULL);
    if (!movie) return;
    NUGCUTPCPLAYHOST_s host = { 0 };
    instNUGCUTPCMOVIE_s *inst = instNuGCutPCMovieCreate(movie, &host);
    instNuGCutPCMovieStart(inst);
    const NUGCUTPCSUBTITLE_s *block;
    float since, left;
    CHECK(!instNuGCutPCMovieSubtitle(inst, &block, &since, &left));
    instNuGCutPCMovieUpdate(inst, 0);
    instNuGCutPCMovieUpdate(inst, 15); /* 16 */
    CHECK(instNuGCutPCMovieSubtitle(inst, &block, &since, &left));
    CHECK(block && block->text && !strcmp(block->text, "Coco: here"));
    CHECK(near(since, 0.2f) && near(left, 0.8f));
    instNuGCutPCMovieUpdate(inst, 24); /* 40: gone */
    CHECK(!instNuGCutPCMovieSubtitle(inst, &block, &since, &left));
    instNuGCutPCMovieUpdate(inst, 33); /* 73 */
    CHECK(instNuGCutPCMovieSubtitle(inst, &block, &since, &left));
    CHECK(block->text_id == 5 && near(since, 0.1f) && isinf(left));
    instNuGCutPCMovieDestroy(inst);
    NuGCutPCMovieFree(movie);
}

/* Movies that do not open, and why. */
static void refused(const File *files, int count, const char *movies, const char *reason)
{
    Disc disc = { files, count, 0 };
    NUGCUTPCERROR_s error;
    NUGCUTPCMOVIEDEF_s *movie = open_movie(&disc, movies, 0, &error);
    CHECK(movie == NULL);
    if (movie) {
        NuGCutPCMovieFree(movie);
        return;
    }
    if (!strstr(error.text, reason)) {
        fprintf(stderr, "refused: \"%s\" does not say \"%s\"\n", error.text, reason);
        failures++;
    }
}

static void test_refused(void)
{
    static const File loop[] = {
        { "p_nxg.cut", 5, NULL }, { "p.txt", 0, "next_cut_scene q\n" },
        { "q_nxg.cut", 5, NULL }, { "q.txt", 0, "next_cut_scene p\n" },
    };
    refused(loop, 4, "movie 0 p\n", "runs back");
    static const File missing_nxg[] = { { "p.txt", 0, "" } };
    refused(missing_nxg, 1, "movie 0 p\n", "p_nxg.cut: not found");
    static const File missing_next[] = { { "p_nxg.cut", 5, NULL }, { "p.txt", 0, "next_cut_scene z\n" } };
    refused(missing_next, 2, "movie 0 p\n", "z.txt: not found");
    static const File missing_beside[] = { { "p_nxg.cut", 5, NULL }, { "p.txt", 0, "play_beside y\n" } };
    refused(missing_beside, 2, "movie 0 p\n", "y.txt: not found");
    static const File bad_txt[] = { { "p_nxg.cut", 5, NULL }, { "p.txt", 0, "fpsec many\n" } };
    refused(bad_txt, 2, "movie 0 p\n", "p.txt");
    refused(bad_txt, 2, "movie 3 p\n", "movie 0 is not in MOVIES.TXT");
}

int main(void)
{
    (void)pcf_set_matrix; /* pcf_builder.h's, not needed here */
    test_chain();
    test_hold();
    test_loop_and_skip();
    test_beside();
    test_beside_goes_on();
    test_seek();
    test_subtitles();
    test_refused();
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    printf("gcutpc player: ok\n");
    return 0;
}
