/* NuGCutPC: the .TXT beside a _NXG.CUT and MOVIES.TXT (docs/formats/cut-nxg.md, "The text"), read into plain data.

   A configuration says how a cutscene is put together: its scenes and models, its sound, its timing, its look and
   what comes after it. It is data: whoever uses it reads the fields, nothing interprets the text again. A value the
   file does not give has the "not given" value written beside its field. */
#ifndef NUGCUTPC_CONFIG_H
#define NUGCUTPC_CONFIG_H

#include "port/gcutpc/nugcutpc.h"

#define NUGCUTPC_NOT_GIVEN (-1) /* an integer or colour the file does not give; a float the file does not give is NAN */

typedef enum NuGCutPCOnEnd {
    NUGCUTPC_END_NOT_GIVEN,
    NUGCUTPC_END_TITLE_MENU,
    NUGCUTPC_END_MOVIE,
    NUGCUTPC_END_NEXT,
} NuGCutPCOnEnd;

typedef enum NuGCutPCAlign {
    NUGCUTPC_ALIGN_CENTRE,
    NUGCUTPC_ALIGN_TOP,
    NUGCUTPC_ALIGN_TOP_RIGHT,
    NUGCUTPC_ALIGN_RIGHT,
    NUGCUTPC_ALIGN_BOTTOM_RIGHT,
    NUGCUTPC_ALIGN_BOTTOM,
    NUGCUTPC_ALIGN_BOTTOM_LEFT,
    NUGCUTPC_ALIGN_LEFT,
    NUGCUTPC_ALIGN_TOP_LEFT,
} NuGCutPCAlign;

typedef struct NUGCUTPCSCENEFILE_s {
    const char *name, *path;
} NUGCUTPCSCENEFILE_s;

typedef struct NUGCUTPCBESIDE_s {
    const char *cut;
    bool looping;
} NUGCUTPCBESIDE_s;

typedef struct NUGCUTPCMODEL_s {
    const char *path, *name;
} NUGCUTPCMODEL_s;

typedef struct NUGCUTPCSFX_s {
    int32_t id;
    bool per_language;
} NUGCUTPCSFX_s;

typedef struct NUGCUTPCSETTINGS_s {
    float frame, farclip, nearclip; /* NAN: not given */
} NUGCUTPCSETTINGS_s;

typedef struct NUGCUTPCLIGHT_s {
    int32_t index;
    float dir[3], colour[3]; /* NAN: not given */
} NUGCUTPCLIGHT_s;

typedef struct NUGCUTPCTEXANIM_s {
    int32_t bit;
    bool on;
} NUGCUTPCTEXANIM_s;

/* The colours the game's own font has, in the order of its Text3D colours. */
typedef enum NuGCutPCTextColour {
    NUGCUTPC_TEXT_ORANGE, NUGCUTPC_TEXT_RED, NUGCUTPC_TEXT_GOLD, NUGCUTPC_TEXT_BLUE, NUGCUTPC_TEXT_GREEN
} NuGCutPCTextColour;

typedef struct NUGCUTPCSUBTITLE_s {
    int32_t text_id; /* NUGCUTPC_NOT_GIVEN with a text */
    const char *text;
    float start_time, end_time, scale; /* NAN: not given */
    float pos[2];                                 /* NAN: not given */
    int32_t colour, speaker;                      /* an NuGCutPCTextColour: the words, and speaker_colour, the
                                                     "Name:" before them; NUGCUTPC_NOT_GIVEN: not given */
    int32_t align;                                /* an NuGCutPCAlign, NUGCUTPC_NOT_GIVEN: not given */
} NUGCUTPCSUBTITLE_s;

/* Widescreen: while the shot is between from and to, the character is drawn as at frame at (wider pictures show
   what 4:3 left out). */
typedef struct NUGCUTPCWIDEHOLD_s {
    const char *character;
    float from, to, at;
} NUGCUTPCWIDEHOLD_s;

/* Widescreen: an object parked out of a 4:3 picture until it flies off at frame at is already flying from frame from
   (its way at at, back along its speed there), so wider pictures see it come in past their edge; the locators listed
   (its exhaust) go with it, and before from stay where it is. */
/* widen: an object (a name, or a prefix ending in '*') made wider with the picture: its axes times factor and the
   picture's width over 640 (the cards' fade planes, which the 4:3 picture's edges hid). */
typedef struct NUGCUTPCWIDEN_s {
    const char *rigid;
    float factor;
} NUGCUTPCWIDEN_s;

typedef struct NUGCUTPCWIDELEAD_s {
    const char *rigid;
    float from, at;
    int32_t *locators;
    uint32_t locator_count;
} NUGCUTPCWIDELEAD_s;

/* The intro's storm over the volcano's sky, the port's weather curves: gathering (SUNNY), closing (STORM). */
typedef enum NuGCutPCStorm { NUGCUTPC_STORM_NONE, NUGCUTPC_STORM_GATHER, NUGCUTPC_STORM_CLOSE } NuGCutPCStorm;

typedef struct NUGCUTPCEVENT_s {
    const char *name;
    float frame;
} NUGCUTPCEVENT_s;

typedef struct NUGCUTPCCONFIG_s {
    /* Time */
    float fpsec;             /* 30 when not given */
    bool looping;
    float resume_before_end; /* seconds, NAN: not given */
    bool skip_given, skip_on;
    float skip_to, skip_hint; /* NAN: not given */
    float fade_in;            /* NAN: not given */
    bool snap_out, wipe_out;
    /* Scenes and models */
    const NUGCUTPCSCENEFILE_s *scenes;
    uint32_t scene_count;
    const NUGCUTPCBESIDE_s *beside;
    uint32_t beside_count;
    const NUGCUTPCMODEL_s *characters;
    uint32_t character_count;
    /* Sound */
    const NUGCUTPCSFX_s *sfx;
    uint32_t sfx_count;
    int32_t music; /* NUGCUTPC_NOT_GIVEN: none */
    bool holdaudio;
    /* Look */
    float farclip, nearclip;               /* NAN: the game's */
    const NUGCUTPCSETTINGS_s *settings;
    uint32_t settings_count;
    float ambient[3];                      /* NAN: the game's lights */
    const NUGCUTPCLIGHT_s *lights;
    uint32_t light_count;
    /* Effects */
    const char **ats;
    uint32_t ats_count;
    const NUGCUTPCTEXANIM_s *tex_anim;
    uint32_t tex_anim_count;
    int32_t render_group; /* NUGCUTPC_NOT_GIVEN: the game's */
    /* Text */
    const NUGCUTPCSUBTITLE_s *subtitles;
    uint32_t subtitle_count;
    /* Direction */
    const NUGCUTPCEVENT_s *events;
    uint32_t event_count;
    const char *next_cut_scene;
    NuGCutPCOnEnd on_end;
    /* The port's own: what it does with this shot beyond the PS2's */
    const NUGCUTPCWIDEHOLD_s *wide_holds;
    uint32_t wide_hold_count;
    const NUGCUTPCWIDELEAD_s *wide_leads;
    uint32_t wide_lead_count;
    NuGCutPCStorm storm;
    bool silhouette; /* the heroes stand in the door as a picture until they come into sight (port/silhouette.c) */
    const NUGCUTPCWIDEN_s *widens;
    uint32_t widen_count;
    const char **root_scales; /* characters whose root animation keeps the scale of their file matrix */
    uint32_t root_scale_count;

    struct NUCOREPCARENA_s *arena; /* where all of the above lives */
} NUGCUTPCCONFIG_s;

/* A .TXT's text (size bytes, not kept); where names the file in an error ("STATION.TXT:12: ..."). */
NUGCUTPCCONFIG_s *NuGCutPCConfigure(const char *text, size_t size, const char *where, NUGCUTPCERROR_s *error);
void NuGCutPCConfigFree(NUGCUTPCCONFIG_s *config);

/* MOVIES.TXT: the first cut of each movie by its number. */
typedef struct NUGCUTPCMOVIE_s {
    int32_t number;
    const char *cut;
} NUGCUTPCMOVIE_s;

typedef struct NUGCUTPCMOVIES_s {
    const NUGCUTPCMOVIE_s *movies;
    uint32_t count;
    struct NUCOREPCARENA_s *arena;
} NUGCUTPCMOVIES_s;

NUGCUTPCMOVIES_s *NuGCutPCMoviesRead(const char *text, size_t size, const char *where, NUGCUTPCERROR_s *error);
void NuGCutPCMoviesFree(NUGCUTPCMOVIES_s *movies);
const char *NuGCutPCMovieCut(const NUGCUTPCMOVIES_s *movies, int32_t number); /* NULL: not a PC movie */

#endif /* NUGCUTPC_CONFIG_H */
