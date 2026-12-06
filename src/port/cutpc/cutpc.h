/* NXG CUT shots played by the game's cut runtime (docs/formats/cut-nxg.md, "Modo 2"). A loaded NXG CUT becomes a
   descriptor (a NUGCUTSCENE_s with names, counts, flags and locator bindings, no animation) that the game's cut system
   plays like a CUT's definition; the numbers it asks for (camera, objects, characters, locators) come from the NXG CUT.
   One registry holds every loaded shot. Generic: no movie is named here. Game thread. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "port/gcutpc/nugcutpc.h"

struct NUGCUTSCENE_s;
struct NUGCUTCHAR_s;
struct NUGCUTRIGID_s;
struct NUGCUTLOCATORSYS_s;
struct NUHGOBJ_s;
struct NUGCUTPCCONFIG_s;
struct instNUGCUTSCENE_s;
struct numtx_s;
struct csc_s;
struct NwMorphWeights;
struct NwSubtitleShown;

typedef struct NwNxgShot NwNxgShot;

/* A registered shot from clip (borrowed: the caller's, e.g. the PC player's movie, kept for as long as the shot
   lives; else the shot frees it), its descriptor built; group: who releases it with nw_cutpc_release_group. NULL
   when the clip does not fit the cut runtime (logged by the caller). */
NwNxgShot *nw_cutpc_open(NUGCUTPCSCENE_s *clip, bool borrowed, const char *group);
/* The shot's characters bound to the models (by name) and their skeletons checked against the NXG CUT. False: the cast
   does not fit; the shot stays registered, unbound. */
bool nw_cutpc_bind(NwNxgShot *shot, struct csc_s *models);
/* The shot's TXT (config, borrowed; NULL to read the one beside the NXG CUT at path), its port rules and its
   cut.NAME.frame signal with the TXT's events. */
void nw_cutpc_configure(NwNxgShot *shot, const char *path, const struct NUGCUTPCCONFIG_s *config);
/* open, bind, configure: the NXG CUT at path (or scene, borrowed, when the PC player's movie has already read it); its
   descriptor, NULL (logged) when it cannot be played. label: the log's name for the sequence. */
struct NUGCUTSCENE_s *nw_cutpc_load(const char *path, struct csc_s *models, const char *group, const char *label,
                                    const struct NUGCUTPCCONFIG_s *config, const NUGCUTPCSCENE_s *scene);
void nw_cutpc_release(NwNxgShot *shot);
void nw_cutpc_release_group(const char *group);

struct NUGCUTSCENE_s *nw_cutpc_definition(NwNxgShot *shot);
unsigned nw_cutpc_character_count(const NwNxgShot *shot);
/* The registered shot of a descriptor, NULL for a CUT's definition. */
NwNxgShot *nw_cutpc_shot(const struct NUGCUTSCENE_s *def);
bool nw_cutpc_owns(const struct NUGCUTSCENE_s *def);
/* The TXT of an NXG CUT shot (NULL for another), for how it is played: rate, render group. */
const struct NUGCUTPCCONFIG_s *nw_cutpc_shot_config(const struct NUGCUTSCENE_s *def);

/* The numbers the cut runtime asks for, from the NXG CUT; false for what is not an NXG CUT shot's. */
bool nw_cutpc_camera(struct NUGCUTSCENE_s *def, int index, float time, struct numtx_s *out);
bool nw_cutpc_body(struct NUGCUTCHAR_s *desc, float time, NUGCUTPCCHARPOSE_s *pose);
bool nw_cutpc_rigid(struct NUGCUTRIGID_s *desc, float time, struct numtx_s *out);
bool nw_cutpc_palette(struct NUGCUTCHAR_s *character, float time, struct numtx_s *out);
bool nw_cutpc_faces(struct NUGCUTCHAR_s *character, float time, struct NwMorphWeights *faces); /* 8 */
bool nw_cutpc_locator(struct NUGCUTSCENE_s *def, unsigned index, float time, NUGCUTPCLOCATORPOSE_s *pose);
bool nw_cutpc_update_camera(struct instNUGCUTSCENE_s *scene, float time);
bool nw_cutpc_render(struct instNUGCUTSCENE_s *scene, struct NUGCUTCHAR_s *c, float time);


/* The port's rules by name for every cut, NXG CUT or CUT: one table, defined by their owner (the opening,
   src/port/opening/opening.c), called by the cut runtime's functions here after the numbers are known: an object's
   matrix (rigid), a character's root and visibility (character; nxg: from an NXG CUT), and once a frame a scene's camera
   and scene effects (camera). A null entry: no rule. */
typedef struct NwCutpcRules {
    void (*rigid)(struct NUGCUTRIGID_s *rigid, float time, struct numtx_s *mtx);
    void (*character)(struct NUGCUTCHAR_s *desc, float time, struct numtx_s *mtx, int *is_visible, bool nxg);
    void (*camera)(struct instNUGCUTSCENE_s *scene, float time);
} NwCutpcRules;
extern const NwCutpcRules nw_cutpc_rules;

/* A main shot the registry does not hold, played by its owner: its clip, frame signal and TXT while scene is it,
   else NULL. One source, set by that owner. */
typedef const NUGCUTPCSCENE_s *(*NwNxgUnlistedFn)(const struct instNUGCUTSCENE_s *scene, float **frame,
                                                   const struct NUGCUTPCCONFIG_s **config);
void nw_cutpc_set_unlisted(NwNxgUnlistedFn source);

/* The main shot's SIGS signals and cut.NAME.frame published to the registry; restore puts the values back. */
void nw_cutpc_signals_apply(const struct instNUGCUTSCENE_s *current);
void nw_cutpc_signals_restore(void);
/* The main shot's FOV and clip planes on the game camera; restore gives the game camera its own lens back. */
void nw_cutpc_lens_apply(const struct instNUGCUTSCENE_s *current);
void nw_cutpc_lens_restore(void);
/* The line the main shot's TXT shows now, in the language for a text_id. */
bool nw_cutpc_subtitle(int language, struct NwSubtitleShown *out);
/* The shot's frame signal cut.NAME.frame (NAME: the NXG CUT's file name) and its TXT's events on it. */
float *nw_cutpc_events(const char *nxg_path, const struct NUGCUTPCCONFIG_s *config);
/* A movie (game/cut.c's number) as its TXTs say: MOVIES.TXT's first shot and the chain of next_cut_scene, in place of
   game/cut.c's tables. The shots it loaded, or -1 (nothing done) when MOVIES.TXT does not list it or its TXTs do not
   make a movie: the tables then. */
int nw_cutpc_movie_load(int movie);
/* The speed of a shot as its TXT gives it (fpsec), game_speed for one without a TXT. */
float nw_cutpc_shot_speed(const struct NUGCUTSCENE_s *def, float game_speed);
/* StartCutMovie has started a movie: its first shot's fade_in applies at its first camera update. */
void nw_cutpc_movie_started(void);
/* Everything the module holds for the signals, at movie close. */
void nw_cutpc_close(void);
