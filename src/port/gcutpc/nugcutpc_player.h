/* NuGCutPC movies: the chain of shots MOVIES.TXT and the TXTs describe, and that chain played (docs/csp-spec.md,
   docs/cutscene-pc-player.md).

   Pure C, like the rest of src/port/gcutpc: no game, no SDL, no files of its own. The host gives the bytes of the
   files a movie names, and is told, frame by frame, what happens: a shot starts or ends, a sound or the music is due,
   an event is reached. Everything that is drawn the host samples from the shot's scene at the time the player gives
   (NuGCutPCCameraMatrix, NuGCutPCRigidMatrix, ...).

   The clock is the old engine's, so a movie played here keeps the timing the game's own cutscenes had:
   - a shot's first update after it starts only marks it started; it advances from the next one;
   - each update adds the host's speed, times the shot's fpsec over 30;
   - at its last frame a shot hands what it ran past its end to the next shot (not more than a whole shot), or
     loops by the same rule, or stops there;
   - a shot that holds for its audio (holdaudio, with a sound) does not advance until the host says the audio plays. */
#ifndef NUGCUTPC_PLAYER_H
#define NUGCUTPC_PLAYER_H

#include "port/gcutpc/nugcutpc_config.h"

/* The host's files: the bytes of a disc path as a TXT writes it ("levels\b\intro2\surf.csp"). The bytes are only
   read until release. False: the file is not there. */
typedef struct NUGCUTPCFILES_s {
    void *context;
    bool (*read)(void *context, const char *path, const void **bytes, size_t *size, void **owner);
    void (*release)(void *context, void *owner);
} NUGCUTPCFILES_s;

/* A shot: its CSP and its TXT (base: the path without extension, as MOVIES.TXT and next_cut_scene write it). */
typedef struct NUGCUTPCSHOT_s {
    const char *base;
    NUGCUTPCSCENE_s *scene;
    NUGCUTPCCONFIG_s *config;
    /* the shots its play_beside lines name, played alongside it: one each in the movie, shared by every shot that
       names it */
    const struct NUGCUTPCSHOT_s *const *beside;
    uint32_t beside_count;
} NUGCUTPCSHOT_s;

typedef struct NUGCUTPCMOVIEDEF_s NUGCUTPCMOVIEDEF_s;

/* Movie number's shots: from MOVIES.TXT's first, each next_cut_scene in turn. NULL, with the reason in error, when
   the movie is not listed, a file is missing or does not read, or the chain runs back on itself. */
NUGCUTPCMOVIEDEF_s *NuGCutPCMovieOpen(const NUGCUTPCMOVIES_s *movies, int32_t number, const NUGCUTPCFILES_s *files,
                                      NUGCUTPCERROR_s *error);
void NuGCutPCMovieFree(NUGCUTPCMOVIEDEF_s *movie);
uint32_t NuGCutPCMovieShotCount(const NUGCUTPCMOVIEDEF_s *movie);
const NUGCUTPCSHOT_s *NuGCutPCMovieShot(const NUGCUTPCMOVIEDEF_s *movie, uint32_t shot);

/* What the player tells the host. Any of them may be NULL. */
typedef struct NUGCUTPCPLAYHOST_s {
    void *context;
    void (*shot_start)(void *context, uint32_t shot);
    /* A shot reached its last frame; how: its on_end (title_menu opens the menu as the next shot plays). */
    void (*shot_end)(void *context, uint32_t shot, NuGCutPCOnEnd how);
    void (*sound)(void *context, uint32_t shot, const NUGCUTPCSFX_s *sfx);
    void (*music)(void *context, int32_t id);
    void (*event)(void *context, uint32_t shot, const char *name);
    /* The last shot, looping, went round again: its frame 1 plus what it ran past its end. */
    void (*shot_loop)(void *context, uint32_t shot);
    /* A shot beside the current one, looping, went round again. */
    void (*beside_loop)(void *context, uint32_t beside);
    /* Whether the sound a held shot waits for is playing: until then the shot does not advance. NULL: always. */
    bool (*audio_started)(void *context, uint32_t shot);
} NUGCUTPCPLAYHOST_s;

typedef struct instNUGCUTPCMOVIE_s instNUGCUTPCMOVIE_s;

/* The definition and the host are borrowed for the instance's life. */
instNUGCUTPCMOVIE_s *instNuGCutPCMovieCreate(const NUGCUTPCMOVIEDEF_s *movie, const NUGCUTPCPLAYHOST_s *host);
void instNuGCutPCMovieDestroy(instNUGCUTPCMOVIE_s *inst);
/* The first shot at frame 1: its sounds without a frame, its music, its events at frame 1. */
void instNuGCutPCMovieStart(instNUGCUTPCMOVIE_s *inst);
/* One update of the host's clock: speed frames at 30 a second (the game plays its cuts at 0.6 a 50 Hz frame), the
   shots beside first, then the current shot. */
void instNuGCutPCMovieUpdate(instNUGCUTPCMOVIE_s *inst, float speed);
/* The two halves of an update, for a host whose clocks differ: the current shot alone (it may hold for its audio),
   the shots beside it alone (they never hold). */
void instNuGCutPCMovieUpdateShot(instNUGCUTPCMOVIE_s *inst, float speed);
void instNuGCutPCMovieUpdateBeside(instNUGCUTPCMOVIE_s *inst, float speed);
/* The current shot to frame time, as a jump: what lies on the way is not due, and nothing at or before time will be
   (events, frame sounds). Whether it has started stays as it was. */
void instNuGCutPCMovieSeek(instNUGCUTPCMOVIE_s *inst, float time);
/* The shot's skip line: on to its frame (to: else its last), the events and sounds on the way due. False: the shot
   has no skip, or it is off. */
bool instNuGCutPCMovieSkip(instNUGCUTPCMOVIE_s *inst);

uint32_t instNuGCutPCMovieShotIndex(const instNUGCUTPCMOVIE_s *inst);
const NUGCUTPCSHOT_s *instNuGCutPCMovieShot(const instNUGCUTPCMOVIE_s *inst);
float instNuGCutPCMovieTime(const instNUGCUTPCMOVIE_s *inst);
bool instNuGCutPCMovieHeld(const instNUGCUTPCMOVIE_s *inst);     /* waiting for its audio */
bool instNuGCutPCMovieFinished(const instNUGCUTPCMOVIE_s *inst); /* its last shot ended, not looping */

/* The shots playing alongside the current one, each on its own clock. A shot whose play_beside names a shot already
   playing beside the one before it goes on with that one's clock. */
uint32_t instNuGCutPCMovieBesideCount(const instNUGCUTPCMOVIE_s *inst);
const NUGCUTPCSHOT_s *instNuGCutPCMovieBesideShot(const instNUGCUTPCMOVIE_s *inst, uint32_t beside);
float instNuGCutPCMovieBesideTime(const instNUGCUTPCMOVIE_s *inst, uint32_t beside);

/* The subtitle block the current shot shows now (its frames, no start its first, no end its last), with the seconds
   since it appeared and until it goes (INFINITY without that bound). False: none. The host turns a text_id into
   words in its language. */
bool instNuGCutPCMovieSubtitle(const instNUGCUTPCMOVIE_s *inst, const NUGCUTPCSUBTITLE_s **block, float *since,
                               float *left);

#endif /* NUGCUTPC_PLAYER_H */
